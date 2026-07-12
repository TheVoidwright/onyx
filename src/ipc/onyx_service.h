#pragma once

#include <expected>
#include <filesystem>
#include <string>

namespace onyx::ipc {

// Serves OnyxService (see proto/onyx/v1/onyx.proto) over a Unix domain
// socket at uds_path. Blocks until SIGINT/SIGTERM requests a clean shutdown.
// Returns an error if the config or store cannot be opened, or the server
// fails to bind.
std::expected<void, std::string> RunServer(const std::string& uds_path,
                                           const std::filesystem::path& db_path,
                                           const std::filesystem::path& config_path);

}  // namespace onyx::ipc
