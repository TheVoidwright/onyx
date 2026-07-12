#include "onyx/cli/research_repl.h"

#include <chrono>
#include <condition_variable>
#include <istream>
#include <mutex>
#include <ostream>
#include <string>
#include <thread>

#include <grpcpp/grpcpp.h>

#include "onyx/v1/agent.pb.h"

namespace onyx::cli {
namespace {

using Stream = grpc::ClientReaderWriter<onyx::v1::ResearchRequest, onyx::v1::ResearchEvent>;

constexpr auto kInterruptPollInterval = std::chrono::milliseconds(100);

// Shared state between the event-reader thread and the input-driving main
// thread. `turn_active` gates the main thread's wait for the current turn to
// finish; `stream_closed` releases that wait when the server ends the stream.
struct TurnState {
  std::mutex mu;
  std::condition_variable cv;
  bool turn_active = false;
  bool stream_closed = false;
};

}  // namespace

ResearchRepl::ResearchRepl(const std::string& uds_path, std::istream& in, std::ostream& out,
                           ResearchReplOptions options)
    : stub_(onyx::v1::AgentService::NewStub(
          grpc::CreateChannel("unix:" + uds_path, grpc::InsecureChannelCredentials()))),
      in_(in),
      out_(out),
      options_(std::move(options)) {}

void ResearchRepl::RequestInterrupt() noexcept { interrupt_requested_.store(true); }

int ResearchRepl::Run() {
  grpc::ClientContext context;
  std::unique_ptr<Stream> stream = stub_->ResearchChat(&context);

  TurnState state;

  std::thread reader([&] {
    bool session_printed = false;
    onyx::v1::ResearchEvent event;
    while (stream->Read(&event)) {
      std::lock_guard<std::mutex> lock(state.mu);
      switch (event.event_case()) {
        case onyx::v1::ResearchEvent::kTextDelta:
          out_ << event.text_delta();
          out_.flush();
          break;
        case onyx::v1::ResearchEvent::kTool:
          out_ << "\n";
          if (options_.color) {
            out_ << "\033[2m";
          }
          out_ << "[tool] " << event.tool().tool_name() << ": " << event.tool().summary();
          if (options_.color) {
            out_ << "\033[0m";
          }
          out_ << "\n";
          out_.flush();
          break;
        case onyx::v1::ResearchEvent::kTurnComplete:
          out_ << "\n";
          if (not session_printed) {
            out_ << "[session] " << event.turn_complete() << "\n";
            session_printed = true;
          }
          out_.flush();
          state.turn_active = false;
          state.cv.notify_all();
          break;
        case onyx::v1::ResearchEvent::kError:
          out_ << "\n[error] " << event.error() << "\n";
          out_.flush();
          break;
        case onyx::v1::ResearchEvent::EVENT_NOT_SET:
          break;
      }
    }
    std::lock_guard<std::mutex> lock(state.mu);
    state.stream_closed = true;
    state.turn_active = false;
    state.cv.notify_all();
  });

  bool first_request = true;
  std::string line;
  while (true) {
    {
      std::lock_guard<std::mutex> lock(state.mu);
      if (state.stream_closed) {
        break;
      }
      out_ << "onyx> ";
      out_.flush();
    }
    if (not std::getline(in_, line)) {
      break;  // EOF / Ctrl-D
    }
    if (line == "exit") {
      break;
    }
    if (line.empty()) {
      continue;
    }

    onyx::v1::ResearchRequest request;
    request.set_user_text(line);
    if (first_request and not options_.resume_session_id.empty()) {
      request.set_session_id(options_.resume_session_id);
    }
    first_request = false;

    interrupt_requested_.store(false);
    {
      std::lock_guard<std::mutex> lock(state.mu);
      state.turn_active = true;
    }
    if (not stream->Write(request)) {
      std::lock_guard<std::mutex> lock(state.mu);
      state.stream_closed = true;
      state.turn_active = false;
      break;
    }

    std::unique_lock<std::mutex> lock(state.mu);
    while (state.turn_active and not state.stream_closed) {
      state.cv.wait_for(lock, kInterruptPollInterval);
      if (interrupt_requested_.exchange(false)) {
        lock.unlock();
        onyx::v1::ResearchRequest interrupt;
        interrupt.set_interrupt(true);
        stream->Write(interrupt);
        lock.lock();
      }
    }
    if (state.stream_closed) {
      break;
    }
  }

  stream->WritesDone();
  reader.join();
  const grpc::Status status = stream->Finish();
  return status.ok() ? 0 : 1;
}

}  // namespace onyx::cli
