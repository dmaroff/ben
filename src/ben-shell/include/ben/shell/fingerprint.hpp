// Collecting the machine fingerprint's platform facts (ARCHITECTURE.md, "Machine
// fingerprint", FP-1 to FP-4).
//
// The operating system, the kernel version and the CPU architecture come from one
// `uname(2)` call; the distribution and its version from `/etc/os-release`, or
// `/usr/lib/os-release` when that file does not exist. No other program is started. The
// Bash version is not collected here: the Bash running inside Ben reports it through the
// authenticated integration channel, so outside a session it stays unknown.

#pragma once

#include "ben/fingerprint.hpp"

namespace ben::shell
{

// The platform facts of this machine, read now. A fact that cannot be read is left empty,
// and the Bash version is always empty. The facts are raw: `ai::MachineFingerprint` checks
// them.
[[nodiscard]] ai::MachineFacts collect_platform_facts();

} // namespace ben::shell
