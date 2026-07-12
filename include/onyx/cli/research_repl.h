#pragma once

#include <atomic>
#include <iosfwd>
#include <memory>
#include <string>

#include "onyx/v1/agent.grpc.pb.h"

namespace onyx::cli {

struct ResearchReplOptions {
  // Session id to resume; empty starts a fresh conversation. Sent on the first
  // request so the sidecar can continue a prior session.
  std::string resume_session_id;
  // ANSI-dim the tool-activity status lines. Disabled in tests for stable
  // output assertions.
  bool color = false;
};

// Interactive research REPL over AgentService::ResearchChat. A reader thread
// prints streamed events (text deltas, tool activity) while the main thread
// reads a line at a time from the input stream and drives one turn per line.
// IO is injectable so the loop can be exercised against an in-process fake
// service in tests. RequestInterrupt() is async-signal-safe: the CLI's SIGINT
// handler calls it to interrupt an in-flight turn without exiting the process.
class ResearchRepl {
 public:
  ResearchRepl(const std::string& uds_path, std::istream& in, std::ostream& out,
               ResearchReplOptions options = {});

  ResearchRepl(const ResearchRepl&) = delete;
  ResearchRepl& operator=(const ResearchRepl&) = delete;

  // Runs the REPL until end-of-input ("exit" or EOF/Ctrl-D). Returns a process
  // exit code: 0 on clean shutdown, 1 if the stream failed.
  int Run();

  // Marks that the current turn should be interrupted. Safe to call from a
  // signal handler or another thread; the interrupt request is written by the
  // REPL's own writer thread on its next tick.
  void RequestInterrupt() noexcept;

 private:
  std::unique_ptr<onyx::v1::AgentService::Stub> stub_;
  std::istream& in_;
  std::ostream& out_;
  ResearchReplOptions options_;
  std::atomic<bool> interrupt_requested_{false};
};

}  // namespace onyx::cli
