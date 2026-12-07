// --arm7-pc probe (settings.ini arm7_pc=1): where the ARM7 executes, and whether recompiled ARM9 code ever rewrites
// ARM7 code behind the JIT's back.
//
// Why: recompiled ARM9 stores reach main RAM through write_pages_ (= read_pages_, runtime.cpp map_pages), a direct
// host store with no ARMJIT::CheckAndInvalidate. melonDS's own ARM9Write* paths invalidate; this one cannot. If the
// ARM7 ever runs code from main RAM that the ARM9 rewrites this way, an ARM7 JIT would keep running the stale
// compiled block. This probe measures that on the interpreter build, where every ARM7 control transfer goes
// through ARMv4::JumpTo (branches, BX, ALU/LDR/LDM writes to pc, IRQ/SWI/undef/abort vectors, direct boot).
//
// How:
//  - A hook in ARMv4::JumpTo (third_party/CMakeLists.txt patch of ARM.cpp) calls on_jump(R[15] before the jump,
//    target). Between two jumps the ARM7 runs straight-line code, so each jump closes one exact run
//    [start, R15 - 2*isize]: per-region instruction counts are exact, not sampled.
//  - Runs in main RAM mark a per-halfword "executed" bitmap and put their 4 KiB pages on a watch list. The runtime
//    nulls write_pages_ for watched pages (every mirror), so ARM9 stores there take the slow path (bus_write*),
//    where on_a9_write classifies them before melonDS's ARM9Write* stores the value. Every other page keeps its
//    fast path: the probe adds no cost to ARM9 stores outside ARM7 code pages.
//  - A changed halfword the ARM7 already executed is an "exact" hit; a changed halfword within kNearBytes after
//    executed code is "near" (a JIT block compiled from that code may already cover it: blocks are up to 32
//    instructions). A later ARM7 run over an exact/near-dirtied halfword is a "stale" execution: under the JIT it
//    would have run the old compiled code.
//
// Interpreter only: with the ARM7 JIT active, compiled blocks branch without JumpTo and the counts undercount.
#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ntr {

class Arm7PcProbe {
public:
    enum Region { kBios, kMain, kSwram, kWram7, kIo, kVwram, kOther, kRegions };
    static constexpr uint32_t kNearBytes = 512;  // > the JIT's 32-instruction block (128 B ARM), with margin
    static constexpr int kMaxHitLogs = 32;       // per class, for the whole run

    using LogFn = void (*)(const char* fmt, ...);

    static const char* region_name(int r) {
        static const char* const names[kRegions] = {"bios", "main", "swram", "wram7", "io", "vwram", "other"};
        return names[r];
    }
    static int region_of(uint32_t a) {
        switch (a >> 24) {
        case 0x00: return kBios;
        case 0x02: return kMain;
        case 0x03: return a < 0x03800000u ? kSwram : kWram7;
        case 0x04: return kIo;
        case 0x06: return kVwram;
        default: return kOther;
        }
    }

    // main_mask: melonDS's MainRAMMask (0x3FFFFF on DS).
    Arm7PcProbe(uint32_t main_mask, LogFn log)
        : mask_(main_mask), pages_((main_mask + 1) >> 12), log_(log) {
        const size_t words = ((size_t(main_mask) + 1) / 2 + 63) / 64;
        exec_.assign(words, 0);
        dirty_exact_.assign(words, 0);
        dirty_near_.assign(words, 0);
        watched_.assign(pages_, 0);
        page_entries_.assign(pages_, 0);
        page_ins_.assign(pages_, 0);
    }

    uint64_t frame = 0;                // set by the runtime each frame, for the event lines
    std::vector<uint32_t> new_watch;   // physical page indices to un-map in write_pages_ (drained by the runtime)

    // ---- ARM7 side (inside ARMv4::Execute, game thread) ----

    // r15: R[15] before the jump (the executing instruction + 2 instruction sizes); to: the target, bit 0 = Thumb.
    void on_jump(uint32_t r15, uint32_t to) {
        w_.jumps++;
        if (run_valid_) close_run(r15);
        const bool thumb = to & 1;
        const uint32_t start = to & (thumb ? ~1u : ~3u);
        const int reg = region_of(start);
        w_.ent[reg]++;
        run_start_ = start;
        run_thumb_ = thumb;
        run_valid_ = true;
        if (reg == kMain) {
            const uint32_t p = (start & mask_) >> 12;
            page_entries_[p]++;
            watch_range(start, start + kNearBytes);  // (the page, and the next one if a block could run into it)
        }
    }

    // The end of one ARM7 Execute slice: the ARM9 runs next. Watch every page the open run has covered so far, so
    // no ARM9 store into code the ARM7 is in the middle of slips through the fast path.
    void on_slice_end(uint32_t r15) {
        if (!run_valid_ || region_of(run_start_) != kMain) return;
        const uint32_t isz = run_thumb_ ? 2 : 4;
        const uint32_t next = r15 - isz;  // the next instruction to execute
        if (next < run_start_ || next - run_start_ > kMaxRun) return;
        watch_range(run_start_, next + kNearBytes);
    }

    // After a save state load: R[15] jumped without a JumpTo, so the open run's end is unknown.
    void invalidate_run() {
        run_valid_ = false;
        loads_++;
    }

    // ---- ARM9 side (bus_write*, before melonDS stores the value) ----

    bool watched(uint32_t a) const { return (a >> 24) == 0x02 && watched_[(a & mask_) >> 12]; }

    void on_a9_write(uint32_t a, uint32_t size, uint32_t value, const uint8_t* main) {
        w_.a9w++;
        const uint32_t phys = a & mask_ & ~(size - 1);  // (melonDS aligns 16/32-bit stores down)
        bool changed_any = false;
        for (uint32_t i = 0; i < size; i += 2) {
            const uint32_t hw_addr = (phys + i) & ~1u;
            uint8_t now[2], after[2];
            std::memcpy(now, main + hw_addr, 2);
            std::memcpy(after, now, 2);
            if (size == 1) after[phys & 1] = uint8_t(value);
            else { after[0] = uint8_t(value >> (8 * i)); after[1] = uint8_t(value >> (8 * i + 8)); }
            if (now[0] == after[0] && now[1] == after[1]) continue;
            changed_any = true;
            const uint32_t h = hw_addr >> 1;
            const uint16_t o = uint16_t(now[0] | now[1] << 8), n = uint16_t(after[0] | after[1] << 8);
            if (test(exec_, h)) {
                w_.exact++;
                set(dirty_exact_, h);
                if (logged_exact_ < kMaxHitLogs) {
                    logged_exact_++;
                    log_("arm7-pc: hit class=exact frame=%llu addr=%08x old=%04x new=%04x size=%u\n",
                         (unsigned long long)frame, 0x02000000u | hw_addr, o, n, size);
                }
            } else if (const uint32_t d = exec_before(h)) {
                w_.near++;
                set(dirty_near_, h);
                if (logged_near_ < kMaxHitLogs) {
                    logged_near_++;
                    log_("arm7-pc: hit class=near frame=%llu addr=%08x old=%04x new=%04x size=%u dist=%u\n",
                         (unsigned long long)frame, 0x02000000u | hw_addr, o, n, size, d);
                }
            } else {
                w_.data++;
            }
        }
        if (!changed_any) w_.a9w_same++;
    }

    // ---- reporting (end_frame, every 60 frames) ----

    void report(uint64_t first, uint64_t last) {
        for (int r = 0; r < kRegions; r++) {
            c_.ins[r] += w_.ins[r];
            c_.ent[r] += w_.ent[r];
        }
        c_.jumps += w_.jumps;
        c_.anom += w_.anom;
        c_.a9w += w_.a9w;
        c_.a9w_same += w_.a9w_same;
        c_.data += w_.data;
        c_.near += w_.near;
        c_.exact += w_.exact;
        c_.stale_near += w_.stale_near;
        c_.stale_exact += w_.stale_exact;
        const int watched_now = int(std::count(watched_.begin(), watched_.end(), uint8_t(1)));
        log_("arm7-pc: win f0=%llu f1=%llu n=%llu"
             " ins.bios=%llu ins.main=%llu ins.swram=%llu ins.wram7=%llu ins.io=%llu ins.vwram=%llu ins.other=%llu"
             " ent.bios=%llu ent.main=%llu ent.swram=%llu ent.wram7=%llu ent.io=%llu ent.vwram=%llu ent.other=%llu"
             " jumps=%llu anom=%llu pages=%d a9w=%llu same=%llu data=%llu near=%llu exact=%llu"
             " stale.near=%llu stale.exact=%llu"
             " cum.ins.main=%llu cum.exact=%llu cum.near=%llu cum.stale.near=%llu cum.stale.exact=%llu"
             " cum.anom=%llu loads=%llu verdict=%s\n",
             (unsigned long long)first, (unsigned long long)last, (unsigned long long)(last - first + 1),
             U(w_.ins[kBios]), U(w_.ins[kMain]), U(w_.ins[kSwram]), U(w_.ins[kWram7]), U(w_.ins[kIo]),
             U(w_.ins[kVwram]), U(w_.ins[kOther]), U(w_.ent[kBios]), U(w_.ent[kMain]), U(w_.ent[kSwram]),
             U(w_.ent[kWram7]), U(w_.ent[kIo]), U(w_.ent[kVwram]), U(w_.ent[kOther]), U(w_.jumps), U(w_.anom),
             watched_now, U(w_.a9w), U(w_.a9w_same), U(w_.data), U(w_.near), U(w_.exact), U(w_.stale_near),
             U(w_.stale_exact), U(c_.ins[kMain]), U(c_.exact), U(c_.near), U(c_.stale_near), U(c_.stale_exact),
             U(c_.anom), U(loads_), verdict());
        w_ = Counts{};
        // Every 30 windows (~30 s), the per-page totals since boot for each page the ARM7 has run code in.
        if (++windows_ % 30 == 0)
            for (uint32_t p = 0; p < pages_; p++)
                if (page_entries_[p] || page_ins_[p])
                    log_("arm7-pc: pagestat f1=%llu page=%08x ent=%llu ins=%llu\n", (unsigned long long)last,
                         0x02000000u | (p << 12), U(page_entries_[p]), U(page_ins_[p]));
    }

    // Cumulative, over everything since boot. FAIL: the ARM7 re-ran code an ARM9 bypass store had changed (a JIT
    // would have run stale code). WARN: bypass stores changed ARM7 code (or code a compiled block may cover), but it
    // was not re-run. PASS-B: the ARM7 runs main RAM code, the ARM9 never changed it. PASS-A: no main RAM execution.
    const char* verdict() const {
        if (c_.stale_exact + c_.stale_near + w_.stale_exact + w_.stale_near) return "FAIL";
        if (c_.exact + c_.near + w_.exact + w_.near) return "WARN";
        if (c_.ins[kMain] + w_.ins[kMain] + c_.ent[kMain] + w_.ent[kMain]) return "PASS-B";
        return "PASS-A";
    }

    template <class F> void for_each_watched(F f) const {
        for (uint32_t p = 0; p < pages_; p++)
            if (watched_[p]) f(p);
    }

    uint64_t cum_ins(int r) const { return c_.ins[r] + w_.ins[r]; }

private:
    static constexpr uint32_t kMaxRun = 1u << 20;  // a longer straight-line "run" is a bookkeeping error (anom)

    struct Counts {
        uint64_t ins[kRegions] = {}, ent[kRegions] = {};
        uint64_t jumps = 0, anom = 0, a9w = 0, a9w_same = 0, data = 0, near = 0, exact = 0, stale_near = 0,
                 stale_exact = 0;
    };

    static unsigned long long U(uint64_t v) { return (unsigned long long)v; }
    static bool test(const std::vector<uint64_t>& b, uint32_t h) { return b[h >> 6] >> (h & 63) & 1; }
    static void set(std::vector<uint64_t>& b, uint32_t h) { b[h >> 6] |= uint64_t(1) << (h & 63); }

    // Distance in bytes from the nearest executed halfword in the kNearBytes before h (0: none).
    uint32_t exec_before(uint32_t h) const {
        const uint32_t span = kNearBytes / 2;
        const uint32_t lo = h >= span ? h - span : 0;
        for (uint32_t k = h; k-- > lo;)
            if (test(exec_, k)) return (h - k) * 2;
        return 0;
    }

    void watch_range(uint32_t from, uint32_t to_excl) {
        for (uint32_t a = from & ~0xFFFu; a < to_excl; a += 0x1000) {
            if ((a >> 24) != 0x02) break;
            const uint32_t p = (a & mask_) >> 12;
            if (watched_[p]) continue;
            watched_[p] = 1;
            new_watch.push_back(p);
            log_("arm7-pc: page frame=%llu page=%08x first=%08x\n", (unsigned long long)frame,
                 0x02000000u | (p << 12), run_start_);
        }
    }

    void close_run(uint32_t r15) {
        run_valid_ = false;
        const uint32_t isz = run_thumb_ ? 2 : 4;
        const uint32_t last = r15 - 2 * isz;  // the last instruction of the run
        if (last + isz == run_start_) return;  // no instruction ran (an IRQ taken right after a branch)
        if (last < run_start_ || last - run_start_ > kMaxRun) {
            w_.anom++;
            return;
        }
        const int reg = region_of(run_start_);
        const uint64_t ins = ((last - run_start_) >> (run_thumb_ ? 1 : 2)) + 1;  // (a shift: isz is 2 or 4)
        w_.ins[reg] += ins;
        if (reg != kMain || region_of(last) != kMain) return;
        page_ins_[(run_start_ & mask_) >> 12] += ins;
        // Mark the run's halfwords executed; any of them an ARM9 bypass store changed since is a stale execution.
        const uint32_t h0 = (run_start_ & mask_) >> 1, h1 = ((last & mask_) + isz) >> 1;  // [h0, h1)
        if (h1 <= h0) {  // (wrapped across the 4 MiB mirror: not real code)
            w_.anom++;
            return;
        }
        watch_range(run_start_, last + kNearBytes);
        // (word at a time: a run is a handful of halfwords, usually inside one 64-bit word)
        for (uint32_t w = h0 >> 6; w <= (h1 - 1) >> 6; w++) {
            const uint32_t lo = w == (h0 >> 6) ? (h0 & 63) : 0, hi = w == ((h1 - 1) >> 6) ? ((h1 - 1) & 63) : 63;
            const uint64_t m = (hi - lo == 63 ? ~uint64_t(0) : ((uint64_t(1) << (hi - lo + 1)) - 1)) << lo;
            if (uint64_t d = dirty_exact_[w] & m) {
                dirty_exact_[w] &= ~m;
                w_.stale_exact += uint64_t(std::popcount(d));
                log_stale("exact", (w << 6) + uint32_t(std::countr_zero(d)));
            }
            if (uint64_t d = dirty_near_[w] & m) {
                dirty_near_[w] &= ~m;
                w_.stale_near += uint64_t(std::popcount(d));
                log_stale("near", (w << 6) + uint32_t(std::countr_zero(d)));
            }
            exec_[w] |= m;
        }
    }

    void log_stale(const char* cls, uint32_t h) {
        if (logged_stale_++ < kMaxHitLogs)
            log_("arm7-pc: stale class=%s frame=%llu addr=%08x run=%08x\n", cls, (unsigned long long)frame,
                 0x02000000u | (h << 1), run_start_);
    }

    uint32_t mask_, pages_;
    LogFn log_;
    std::vector<uint64_t> exec_, dirty_exact_, dirty_near_;  // one bit per main RAM halfword
    std::vector<uint8_t> watched_;
    std::vector<uint64_t> page_entries_, page_ins_;
    uint32_t run_start_ = 0;
    bool run_thumb_ = false, run_valid_ = false;
    Counts w_, c_;
    uint64_t loads_ = 0, windows_ = 0;
    int logged_exact_ = 0, logged_near_ = 0, logged_stale_ = 0;
};

}  // namespace ntr
