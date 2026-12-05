// ARM7 idle-loop skip (settings arm7_idle=1): the interpreter's answer to the JIT's idle-loop detection.
//
// The interpreted ARM7 is ~13.5 ms of a frame. A polling loop (waiting on IPC from the ARM9, on an IRQ flag, on a
// SPI busy bit) spins until advance() ends its slice, and nothing it polls can change before then: the ARM9, the
// timers, DMA and every scheduler event run between ARM7 slices, never inside one. So once the loop has gone around
// once with nothing changed, the rest of the slice is the same iteration again, and jumping the ARM7 timestamp to
// the slice target is exactly what spinning would reach, minus the host time.
//
// Proof, per candidate address (the patched ARMv4::Execute calls melonDS::FfccArm7IdleCheck at every instruction
// boundary while FfccArm7IdleN > 0 and R[15] equals a candidate, compared inline; off: one load and branch):
//   first arrival in a slice  -> snapshot R0-R14, CPSR and FfccArm7Touch;
//   next arrival, same slice  -> skip if all are identical.
// FfccArm7Touch counts every ARM7 store and every read of a value that moves with the timestamp inside a slice (the
// timer counters 04000100-0400010F, the Wi-Fi block 048xxxxx), so a loop that writes memory or watches a timer is
// never skipped. A loop that does neither and comes back to the same registers is a fixed point: deterministic code
// over unchanged state.
//
// Candidates come from a cheap slice-end PC sampler (a 1024-entry direct-mapped table, no allocation): every 60
// frames the addresses holding at least 3% of the running samples become the (up to 4) candidates. A wrong candidate
// costs a few compares per pass through it and never skips (its registers change). Logged every 600 frames.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iterator>

namespace melonDS {
extern int FfccArm7IdleN;
extern uint32_t FfccArm7IdlePcs[4];  // (the candidates' R[15], compared inline in ARMv4::Execute; unused = ~0)
extern uint64_t FfccArm7Touch;
}  // namespace melonDS

namespace ntr::arm7idle {

constexpr int kMaxCands = 4;
constexpr uint64_t kPickFrames = 60, kLogFrames = 600;

struct Cand {
    uint32_t r15 = 0;  // melonDS R[15] at the boundary (the instruction about to run + 4, or + 2 in Thumb)
    bool armed = false;
    uint32_t slice = 0;
    uint64_t touch = 0;
    uint32_t cpsr = 0;
    uint32_t regs[15] = {};
    uint64_t skips = 0;  // since the last log
};

struct State {
    Cand cands[kMaxCands];
    uint32_t slice = 0;  // bumped before every ARM7 Execute
    uint64_t skips = 0, skipped_cycles = 0, run_cycles = 0;  // since the last log
    // The sampler: R[15] at the end of each running slice.
    struct Slot { uint32_t key = 0, count = 0; };
    Slot table[1024];
    uint64_t samples = 0;

    void sample(uint32_t r15) {
        Slot& s = table[(r15 ^ (r15 >> 10)) & 1023];
        if (s.key == r15) s.count++;
        else if (s.count <= 1) s.key = r15, s.count = 1;  // (a hot address evicts a cold one)
        else s.count--;
        samples++;
    }

    // Every kPickFrames: the hottest sampled addresses become the candidates.
    void pick() {
        Slot top[kMaxCands] = {};
        for (const Slot& s : table) {
            if (!s.count || uint64_t(s.count) * 100 < samples * 3) continue;
            int at = kMaxCands;
            while (at > 0 && top[at - 1].count < s.count) at--;
            if (at == kMaxCands) continue;
            for (int i = kMaxCands - 1; i > at; i--) top[i] = top[i - 1];
            top[at] = s;
        }
        int n = 0;
        Cand next[kMaxCands];
        for (const Slot& s : top) {
            if (!s.count) continue;
            next[n].r15 = s.key;
            for (const Cand& c : cands)  // (keep the counts of a candidate that stays)
                if (c.r15 == s.key && melonDS::FfccArm7IdleN) next[n].skips = c.skips;
            n++;
        }
        std::copy(next, next + kMaxCands, cands);
        for (int i = 0; i < kMaxCands; i++) melonDS::FfccArm7IdlePcs[i] = i < n ? cands[i].r15 : 0xFFFFFFFFu;
        melonDS::FfccArm7IdleN = n;
        std::fill(std::begin(table), std::end(table), Slot{});
        samples = 0;
    }
};

inline State state;

}  // namespace ntr::arm7idle
