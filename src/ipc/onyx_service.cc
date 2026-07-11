#include "onyx/v1/onyx.grpc.pb.h"

namespace onyx::ipc {

// OnyxServiceImpl (domain <-> proto mapping, RPC handlers) lands in a later
// wave; this translation unit exists so onyx_ipc links against onyx_proto
// and gRPC from day one.

}  // namespace onyx::ipc
