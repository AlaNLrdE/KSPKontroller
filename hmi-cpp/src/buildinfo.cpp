#include "buildinfo.hpp"

// generated/buildinfo.hpp is written at build time by cmake/buildinfo.cmake (hmi-cpp/CMakeLists.txt); a build that
// does not generate it (hmi-ios) reports "unknown".
#if defined(__has_include)
#if __has_include("buildinfo_generated.hpp")
#include "buildinfo_generated.hpp"
#endif
#endif
#ifndef KSPHMI_BUILD
#define KSPHMI_BUILD "unknown"
#endif

namespace ksphmi {

const char* build_id() { return KSPHMI_BUILD; }

}  // namespace ksphmi
