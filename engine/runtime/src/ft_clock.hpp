// --frame-time probe clock: a raw monotonic tick read for the hot probe sites (advance() and the per-event
// timers patched into melonDS's NDS.cpp), converted to seconds only when a window is reported.
//
// Why not std::chrono::steady_clock::now(): on Switch (devkitA64 newlib + libnx) it is three calls deep —
// steady_clock::now -> newlib clock_gettime (a weak-pointer check, then a tail call) -> libnx
// __syscall_clock_gettime, which reads CNTPCT_EL0, splits the tick count into seconds and nanoseconds with
// three multiply-high divisions, rounds to the 52 ns clock resolution and writes a timespec that
// steady_clock::now reloads and folds back into nanoseconds with a multiply-add. The probe then turned each
// delta into double seconds with a divide by 1e9. The raw read below is the single instruction at the bottom
// of that chain (no syscall either way: the kernel sets CNTKCTL_EL1.EL0PCTEN, so EL0 reads do not trap).
//
// Resolution is unchanged: both are the 19.2 MHz system counter (52.08 ns per tick).
#pragma once

#include <chrono>
#include <cstdint>

namespace ntr::ftclock {

#if defined(__SWITCH__)
// The Switch system counter runs at 19.2 MHz (CNTFRQ_EL0; libnx's clock_gettime hard-codes the same value).
constexpr uint64_t kHz = 19200000ull;
// "memory": keep the read ordered against the timed calls and the accumulator stores around it, the same
// compiler-level ordering the old opaque steady_clock::now() call gave. (No ISB: the CPU may still execute
// the read a few cycles early or late, far below the 52 ns tick.)
inline uint64_t now() {
    uint64_t t;
    __asm__ __volatile__("mrs %0, cntpct_el0" : "=r"(t) : : "memory");
    return t;
}
#else
// Host builds: steady_clock in nanoseconds (desktop clock reads are vDSO-cheap; this keeps one code path).
constexpr uint64_t kHz = 1000000000ull;
inline uint64_t now() {
    return uint64_t(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}
#endif

inline double to_s(uint64_t ticks) { return double(ticks) / double(kHz); }

}  // namespace ntr::ftclock
