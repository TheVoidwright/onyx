#pragma once

#include "onyx/domain/analysis.h"
#include "onyx/domain/enums.h"
#include "onyx/domain/pipeline.h"
#include "onyx/v1/onyx.pb.h"

// Domain <-> proto mapping, kept out of libonyx so protobuf types never leak
// into the core (see plan: "Domain types are plain C++ structs"). Free
// functions rather than a class since mapping is stateless.
namespace onyx::ipc {

onyx::v1::Direction ToProto(Direction direction);
onyx::v1::Timeframe ToProto(Timeframe timeframe);
onyx::v1::Levels ToProto(const Levels& levels);
onyx::v1::Signal ToProto(const Signal& signal);
onyx::v1::IndicatorSnapshot ToProto(const IndicatorSnapshot& snapshot);
onyx::v1::MacroContext ToProto(const MacroContext& macro);
// Sentiment and advisory_md are left at their proto defaults: neither Stage 2
// sentiment nor Stage 3 advisories exist yet at Stage-1-only integration.
onyx::v1::Candidate ToProto(const Candidate& candidate);
onyx::v1::RunInfo ToProto(const Run& run);

}  // namespace onyx::ipc
