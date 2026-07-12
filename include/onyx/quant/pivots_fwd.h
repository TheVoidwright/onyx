#pragma once

// Wave-3 integration note: W2a owns include/onyx/quant/pivots.h and defines
// SrZone there. This forward header exists so W2b (scoring/levels) can name
// SrZone without depending on W2a's pivot functions. The merge must keep this
// file and have pivots.h include it (or otherwise ensure SrZone is defined
// exactly once) — the struct shape here is the pinned contract.
namespace onyx::quant {

struct SrZone {
  double low;
  double high;
  int touch_count;
};

}  // namespace onyx::quant
