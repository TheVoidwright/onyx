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
// sentiment and advisory_md are left at their proto defaults when the
// corresponding pointer is null (e.g. Stage 2/3 have not run yet for this
// candidate's symbol).
onyx::v1::Candidate ToProto(const Candidate& candidate, const SentimentRecord* sentiment = nullptr,
                            const Advisory* advisory = nullptr);
onyx::v1::RunInfo ToProto(const Run& run);
onyx::v1::OutcomeRecord ToProto(const Outcome& outcome);

ProvenanceRow FromProto(const onyx::v1::ProvenanceRecord& record);

}  // namespace onyx::ipc
