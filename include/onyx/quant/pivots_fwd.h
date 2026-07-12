#pragma once

// Sole definition of SrZone; pivots.h includes this so scoring/levels can
// name the type without depending on the pivot functions.
namespace onyx::quant {

// A price band representing a cluster of merged swing pivots. Classification
// relative to the current price (support vs. resistance) is the caller's job.
struct SrZone {
  double low;
  double high;
  int touch_count;
};

}  // namespace onyx::quant
