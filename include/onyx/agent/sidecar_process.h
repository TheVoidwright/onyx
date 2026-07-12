#pragma once

#include <expected>
#include <string>

#include <sys/types.h>

namespace onyx::agent {

// Owns an on-demand sidecar child process. EnsureStarted first pings the
// configured UDS: if a sidecar is already listening it is reused and this
// object owns nothing. Otherwise it spawns the configured command (split on
// spaces, with --uds/--core-uds/--model appended) and polls Ping until the
// sidecar is ready. Only a child this object spawned is terminated in the
// destructor (SIGTERM, then SIGKILL after a bounded wait).
class SidecarProcess {
 public:
  SidecarProcess() = default;
  ~SidecarProcess();

  SidecarProcess(const SidecarProcess&) = delete;
  SidecarProcess& operator=(const SidecarProcess&) = delete;

  std::expected<void, std::string> EnsureStarted(const std::string& command,
                                                 const std::string& uds_path,
                                                 const std::string& core_uds_path,
                                                 const std::string& model);

 private:
  void TerminateChild();

  pid_t child_pid_ = -1;
};

}  // namespace onyx::agent
