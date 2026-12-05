// --arm7-hot: where the interpreted ARM7 spends its time (settings arm7_hot=1).
//
// The ARM7 runs in slices: advance() steps it up to the ARM9's timestamp, and that timestamp falls wherever the
// recompiled ARM9 happened to reach its next event, which has nothing to do with the ARM7's code. So the PC a slice
// ends at is a time-random sample of the code the ARM7 was running; counted over thousands of slices a frame it is
// a cycle-weighted profile, at the cost of one hash-map increment per slice. A slice that starts halted and stays
// halted is skipped time (melonDS jumps the timestamp to the target), counted apart.
//
// What it answers: is the ARM7's ~11 ms/frame real work (sound driver, touch, RTC), or a polling loop that an
// idle-loop skip could cut without the JIT? A loop shows as one or two PCs holding most of the running samples.
// Every 600 frames: running/halted share of the ARM7's cycles, slices per frame, and the top PCs and 256-byte
// blocks by share of running samples. Off: one predictable branch per slice.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ntr {

class Arm7HotProbe {
public:
    using LogFn = void (*)(const char* fmt, ...);
    static constexpr uint64_t kFrames = 600;
    static constexpr int kTopPcs = 24, kTopBlocks = 12;

    explicit Arm7HotProbe(LogFn log) : log_(log) { pcs_.reserve(4096); }

    // One ARM7 slice: halted at entry, cycles it moved the ARM7 timestamp, the PC (melonDS R[15],
    // one fetch ahead) and CPSR after it, and whether it ended halted.
    void slice(bool halted_in, uint64_t cycles, uint32_t r15, uint32_t cpsr, bool halted_out) {
        slices_++;
        if (halted_in && halted_out) {
            halted_cycles_ += cycles;
            return;
        }
        if (halted_out) {  // ran, then halted inside the slice: the end PC is the halt, not a running sample
            run_cycles_ += cycles;
            halts_++;
            return;
        }
        run_cycles_ += cycles;
        const bool thumb = (cpsr & 0x20) != 0;
        // (between instructions melonDS's R[15] is the next instruction + 4 (ARM) / + 2 (Thumb), as pc_of in interpret())
        const uint32_t pc = (r15 - (thumb ? 2 : 4)) | (thumb ? 1u : 0u);  // the instruction about to execute
        pcs_[pc]++;
        samples_++;
    }

    void end_frame(uint64_t frame) {
        if (frame % kFrames != 0) return;
        const double k = 1.0 / double(kFrames);
        const uint64_t total = run_cycles_ + halted_cycles_;
        log_("arm7-hot: frames %llu-%llu: run %.1f%% halted %.1f%% (%.0f run cycles/f) slices %.0f/f halts %.0f/f "
             "samples %.0f/f distinct pcs %zu\n",
             (unsigned long long)(frame - kFrames + 1), (unsigned long long)frame,
             total ? 100.0 * double(run_cycles_) / double(total) : 0.0,
             total ? 100.0 * double(halted_cycles_) / double(total) : 0.0, double(run_cycles_) * k,
             double(slices_) * k, double(halts_) * k, double(samples_) * k, pcs_.size());
        if (samples_) {
            std::vector<std::pair<uint32_t, uint64_t>> v(pcs_.begin(), pcs_.end());
            std::unordered_map<uint32_t, uint64_t> blocks;
            for (const auto& [pc, n] : v) blocks[pc & ~0xFFu] += n;
            auto top = [&](std::vector<std::pair<uint32_t, uint64_t>>& list, int count, const char* kind) {
                const size_t m = std::min(list.size(), size_t(count));
                std::partial_sort(list.begin(), list.begin() + m, list.end(),
                                  [](const auto& a, const auto& b) { return a.second > b.second; });
                char buf[1024];
                int len = 0;
                double cum = 0;
                for (size_t i = 0; i < m && len < int(sizeof buf) - 32; i++) {
                    const double share = 100.0 * double(list[i].second) / double(samples_);
                    cum += share;
                    len += std::snprintf(buf + len, sizeof buf - len, " %08x:%.1f", list[i].first, share);
                }
                log_("arm7-hot: top %s (%% of running samples, cum %.1f%%):%s\n", kind, cum, buf);
            };
            top(v, kTopPcs, "pc");
            std::vector<std::pair<uint32_t, uint64_t>> b(blocks.begin(), blocks.end());
            top(b, kTopBlocks, "block256");
        }
        pcs_.clear();
        slices_ = samples_ = halts_ = run_cycles_ = halted_cycles_ = 0;
    }

private:
    LogFn log_;
    std::unordered_map<uint32_t, uint64_t> pcs_;
    uint64_t slices_ = 0, samples_ = 0, halts_ = 0, run_cycles_ = 0, halted_cycles_ = 0;
};

}  // namespace ntr
