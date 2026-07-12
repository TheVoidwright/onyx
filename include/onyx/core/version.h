#pragma once

namespace onyx {

// Code version stamped on every run row (see Run::code_version); the
// ONYX_VERSION compile definition (set on onyx_core) is the single source of
// truth.
extern const char* const kOnyxVersion;

}  // namespace onyx
