// The HMI's own build, shown on the waiting / LINK SEARCH screens and logged at start (user, 2026-12-04: "which build
// is the Mac running?"): the git short hash, a "+" when built with local hmi-cpp changes, and the commit date.
#pragma once

namespace ksphmi {

/// "a5a53c5 2026-12-04", "a5a53c5+ 2026-12-04" or "unknown" (no git, or a build without the generated header).
const char* build_id();

}  // namespace ksphmi
