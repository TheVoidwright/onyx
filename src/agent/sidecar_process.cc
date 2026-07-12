#include "onyx/agent/sidecar_process.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <sstream>
#include <thread>
#include <vector>

#include <fmt/format.h>
#include <grpcpp/grpcpp.h>
#include <sys/wait.h>
#include <unistd.h>

#include "onyx/v1/agent.grpc.pb.h"

namespace onyx::agent {
namespace {

constexpr auto kReadyDeadline = std::chrono::seconds(20);
constexpr auto kPollInterval = std::chrono::milliseconds(200);
constexpr auto kPingTimeout = std::chrono::milliseconds(500);
constexpr auto kFastPingTimeout = std::chrono::seconds(2);
constexpr auto kTerminateDeadline = std::chrono::seconds(5);

bool TryPing(onyx::v1::AgentService::Stub& stub, std::chrono::milliseconds timeout) {
  grpc::ClientContext context;
  context.set_deadline(std::chrono::system_clock::now() + timeout);
  const onyx::v1::PingRequest request;
  onyx::v1::PingResponse response;
  return stub.Ping(&context, request, &response).ok();
}

std::vector<std::string> SplitCommand(const std::string& command) {
  std::istringstream stream(command);
  std::vector<std::string> tokens;
  std::string token;
  while (stream >> token) {
    tokens.push_back(token);
  }
  return tokens;
}

}  // namespace

SidecarProcess::~SidecarProcess() { TerminateChild(); }

std::expected<void, std::string> SidecarProcess::EnsureStarted(const std::string& command,
                                                               const std::string& uds_path,
                                                               const std::string& core_uds_path,
                                                               const std::string& model) {
  auto channel = grpc::CreateChannel("unix:" + uds_path, grpc::InsecureChannelCredentials());
  auto stub = onyx::v1::AgentService::NewStub(channel);

  if (TryPing(*stub, kFastPingTimeout)) {
    return {};  // already running - reuse it, own nothing
  }

  std::vector<std::string> tokens = SplitCommand(command);
  if (tokens.empty()) {
    return std::unexpected("agent.sidecar_command is empty");
  }
  for (const char* flag :
       {"--uds", uds_path.c_str(), "--core-uds", core_uds_path.c_str(), "--model", model.c_str()}) {
    tokens.emplace_back(flag);
  }

  std::vector<char*> argv;
  argv.reserve(tokens.size() + 1);
  for (std::string& token : tokens) {
    argv.push_back(token.data());
  }
  argv.push_back(nullptr);

  const pid_t pid = fork();
  if (pid < 0) {
    return std::unexpected(fmt::format("fork failed: {}", std::strerror(errno)));
  }
  if (pid == 0) {
    execvp(argv[0], argv.data());
    _exit(127);
  }
  child_pid_ = pid;

  const auto deadline = std::chrono::steady_clock::now() + kReadyDeadline;
  while (std::chrono::steady_clock::now() < deadline) {
    int status = 0;
    if (waitpid(child_pid_, &status, WNOHANG) == child_pid_) {
      child_pid_ = -1;
      return std::unexpected("sidecar exited before becoming ready");
    }
    if (TryPing(*stub, kPingTimeout)) {
      return {};
    }
    std::this_thread::sleep_for(kPollInterval);
  }

  TerminateChild();
  return std::unexpected("sidecar did not become ready within 20s");
}

void SidecarProcess::TerminateChild() {
  if (child_pid_ <= 0) {
    return;
  }
  kill(child_pid_, SIGTERM);
  const auto deadline = std::chrono::steady_clock::now() + kTerminateDeadline;
  while (std::chrono::steady_clock::now() < deadline) {
    if (waitpid(child_pid_, nullptr, WNOHANG) != 0) {
      child_pid_ = -1;
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  kill(child_pid_, SIGKILL);
  waitpid(child_pid_, nullptr, 0);
  child_pid_ = -1;
}

}  // namespace onyx::agent
