#include "onyx/cli/research_repl.h"

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>
#include <unistd.h>

#include "onyx/v1/agent.grpc.pb.h"
#include "onyx/v1/agent.pb.h"

namespace onyx::cli {
namespace {

using ServerStream = grpc::ServerReaderWriter<onyx::v1::ResearchEvent, onyx::v1::ResearchRequest>;

onyx::v1::ResearchEvent TextDelta(const std::string& text) {
  onyx::v1::ResearchEvent event;
  event.set_text_delta(text);
  return event;
}

onyx::v1::ResearchEvent ToolActivity(const std::string& name, const std::string& summary) {
  onyx::v1::ResearchEvent event;
  event.mutable_tool()->set_tool_name(name);
  event.mutable_tool()->set_summary(summary);
  return event;
}

onyx::v1::ResearchEvent TurnComplete(const std::string& session_id) {
  onyx::v1::ResearchEvent event;
  event.set_turn_complete(session_id);
  return event;
}

// AgentService whose ResearchChat body is scripted per test. Captured requests
// are guarded so the test thread can read them after the REPL completes.
class ScriptedResearchService final : public onyx::v1::AgentService::Service {
 public:
  std::function<grpc::Status(ServerStream*)> handler;

  grpc::Status ResearchChat(grpc::ServerContext* /*context*/, ServerStream* stream) override {
    return handler ? handler(stream) : grpc::Status::OK;
  }

  void Record(const onyx::v1::ResearchRequest& request) {
    std::lock_guard<std::mutex> lock(mu_);
    requests_.push_back(request);
  }

  std::vector<onyx::v1::ResearchRequest> requests() {
    std::lock_guard<std::mutex> lock(mu_);
    return requests_;
  }

 private:
  std::mutex mu_;
  std::vector<onyx::v1::ResearchRequest> requests_;
};

class ResearchReplTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // A short path: UDS names must stay under the ~104-char sockaddr_un limit,
    // which TempDir() plus a long test name can blow past.
    static std::atomic<unsigned> counter{0};
    uds_path_ = "/tmp/onyx_repl_" + std::to_string(::getpid()) + "_" +
                std::to_string(counter.fetch_add(1)) + ".sock";
    std::filesystem::remove(uds_path_);

    grpc::ServerBuilder builder;
    builder.AddListeningPort("unix:" + uds_path_, grpc::InsecureServerCredentials());
    builder.RegisterService(&service_);
    server_ = builder.BuildAndStart();
    ASSERT_NE(server_, nullptr);
  }

  void TearDown() override {
    if (server_ != nullptr) {
      server_->Shutdown();
      server_->Wait();
    }
    std::filesystem::remove(uds_path_);
  }

  std::string uds_path_;
  ScriptedResearchService service_;
  std::unique_ptr<grpc::Server> server_;
};

TEST_F(ResearchReplTest, FullTurnPrintsTextToolAndSession) {
  service_.handler = [this](ServerStream* stream) {
    onyx::v1::ResearchRequest request;
    if (stream->Read(&request)) {
      service_.Record(request);
    }
    stream->Write(TextDelta("Hello "));
    stream->Write(TextDelta("world"));
    stream->Write(ToolActivity("analyze", "symbol=AAPL"));
    stream->Write(TurnComplete("sess-1"));
    onyx::v1::ResearchRequest drained;
    while (stream->Read(&drained)) {
    }
    return grpc::Status::OK;
  };

  std::istringstream input("hi\n");
  std::ostringstream output;
  ResearchRepl repl(uds_path_, input, output);
  EXPECT_EQ(repl.Run(), 0);

  const std::string text = output.str();
  EXPECT_NE(text.find("Hello world"), std::string::npos);
  EXPECT_NE(text.find("[tool] analyze: symbol=AAPL"), std::string::npos);
  EXPECT_NE(text.find("[session] sess-1"), std::string::npos);

  const std::vector<onyx::v1::ResearchRequest> requests = service_.requests();
  ASSERT_EQ(requests.size(), 1U);
  EXPECT_EQ(requests[0].user_text(), "hi");
  EXPECT_TRUE(requests[0].session_id().empty());
}

TEST_F(ResearchReplTest, ResumeFlagCarriesSessionIdInFirstRequest) {
  service_.handler = [this](ServerStream* stream) {
    onyx::v1::ResearchRequest request;
    if (stream->Read(&request)) {
      service_.Record(request);
    }
    stream->Write(TurnComplete("sess-9"));
    onyx::v1::ResearchRequest drained;
    while (stream->Read(&drained)) {
    }
    return grpc::Status::OK;
  };

  std::istringstream input("hello\n");
  std::ostringstream output;
  ResearchReplOptions options;
  options.resume_session_id = "prior-session";
  ResearchRepl repl(uds_path_, input, output, options);
  EXPECT_EQ(repl.Run(), 0);

  const std::vector<onyx::v1::ResearchRequest> requests = service_.requests();
  ASSERT_EQ(requests.size(), 1U);
  EXPECT_EQ(requests[0].user_text(), "hello");
  EXPECT_EQ(requests[0].session_id(), "prior-session");
}

TEST_F(ResearchReplTest, CleanShutdownOnEof) {
  bool handler_ran = false;
  service_.handler = [&handler_ran](ServerStream* stream) {
    handler_ran = true;
    onyx::v1::ResearchRequest drained;
    while (stream->Read(&drained)) {
    }
    return grpc::Status::OK;
  };

  std::istringstream input("");  // immediate EOF, no turn
  std::ostringstream output;
  ResearchRepl repl(uds_path_, input, output);
  EXPECT_EQ(repl.Run(), 0);
  EXPECT_TRUE(handler_ran);
  EXPECT_TRUE(service_.requests().empty());
}

TEST_F(ResearchReplTest, InterruptWriteSendsInterruptRequest) {
  std::mutex mu;
  std::condition_variable cv;
  bool server_awaiting_interrupt = false;

  service_.handler = [&](ServerStream* stream) {
    onyx::v1::ResearchRequest request;
    if (stream->Read(&request)) {
      service_.Record(request);
    }
    stream->Write(TextDelta("thinking"));
    {
      std::lock_guard<std::mutex> lock(mu);
      server_awaiting_interrupt = true;
    }
    cv.notify_all();
    onyx::v1::ResearchRequest maybe_interrupt;
    if (stream->Read(&maybe_interrupt)) {
      service_.Record(maybe_interrupt);
    }
    stream->Write(TurnComplete("sess-int"));
    onyx::v1::ResearchRequest drained;
    while (stream->Read(&drained)) {
    }
    return grpc::Status::OK;
  };

  std::istringstream input("go\n");
  std::ostringstream output;
  ResearchRepl repl(uds_path_, input, output);

  std::thread runner([&] { repl.Run(); });
  {
    std::unique_lock<std::mutex> lock(mu);
    cv.wait(lock, [&] { return server_awaiting_interrupt; });
  }
  repl.RequestInterrupt();
  runner.join();

  const std::vector<onyx::v1::ResearchRequest> requests = service_.requests();
  ASSERT_EQ(requests.size(), 2U);
  EXPECT_EQ(requests[0].user_text(), "go");
  EXPECT_TRUE(requests[1].interrupt());
}

}  // namespace
}  // namespace onyx::cli
