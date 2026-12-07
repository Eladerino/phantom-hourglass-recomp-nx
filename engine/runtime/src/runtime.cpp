// Core of the runtime: guest memory, the system scheduler, IRQ delivery, CPU modes and guest threads.
//
// Execution model: the recompiled ARM9 code is the master. It counts ARM9 cycles in NtrCpu::cycles (the same
// time base as melonDS's ARM9Timestamp) and calls ntr_poll() once that passes the next scheduled event. poll()
// then lets melonDS catch up: timers, the 3D engine, the ARM7 interpreter and every scheduled event up to now.
// IRQs are delivered by emulating the BIOS IRQ entry at a high level on top of the recompiled game handler.
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "Args.h"
#include "GPU.h"
#ifndef __SWITCH__  // (Switch: GPU_OpenGL.h pulls in PlatformOGL.h, whose MELONDS_GL_HEADER fallback is
                     // "frontend/glad/glad.h" — devkitA64 GCC keeps the escaped quotes as literal filename
                     // characters, so the include fails. The OpenGL renderers are not built on Switch and
                     // every GLRenderer use in this file is already __SWITCH__-guarded.)
#include "GPU_OpenGL.h"
#endif
#include "GPU_Soft.h"
#ifdef __SWITCH__  // (DekoRenderer is Switch-only: it includes <deko3d.h>. Built always on Switch, Slice 0.)
#include "deko_renderer.hpp"
#endif
#include "NDSCart.h"
#include "SPU.h"
#include "gx_hook.hpp"
#include "ntr/hash.hpp"
#include "ntr/rom.hpp"
#include "runtime_internal.hpp"

namespace melonDS {
extern int FfccComputeOutputWidth;
// (frame-time probe, sys split: third_party/CMakeLists.txt patches NDS.cpp to time each fired scheduler event
// inside RunSystem into these arrays — raw clock ticks (ntr::ftclock::kHz per second) per event id since boot,
// read-and-reset by report_frame_time(). The flag gates the clock reads, so the probe costs nothing when it is
// off. The array was double seconds (FfccEventTime) before the probe moved to raw ticks; it is renamed with the
// type change so a stale patched NDS.cpp fails to link instead of being read as the wrong type.)
extern bool FfccFrameTimeEvents;
extern u64 FfccEventTicks[];
extern u64 FfccEventCalls[];
extern u64 FfccEventFuncCalls[][MaxEventFunctions];  // (event split: firings per id and handler)
extern u64 FfccEventFuncTicks[][MaxEventFunctions];  // (opt17 gpu2d split: per-handler ticks, Event_LCD only)
// (--arm7-pc probe: third_party/CMakeLists.txt patches ARMv4::JumpTo to call this with R[15] before the jump and the
// target, bit 0 = Thumb. Null = off: one load and compare per ARM7 jump.)
extern void (*FfccArm7JumpHook)(void* context, u32 r15, u32 to);
extern void* FfccArm7JumpHookContext;
extern s32 FfccMaxIterationCycles;  // (sync interval: NDS.cpp NextTarget cap, settings sync_cycles)
extern int FfccRtcBatch;  // (RTC.cpp: RTC ticks per event, settings rtc_batch)
extern int FfccSpuBatch;  // (SPU.cpp: output samples per event, settings spu_batch)
extern bool FfccSpiInstant;  // (SPI.cpp: touchscreen/mic SPI bytes complete at once, settings spi_instant)
extern bool FfccMicIrqOff;  // (NDS.cpp SetIRQ: ARM7 timer-3 IRQ dropped while set, settings mic_fast)

// ARM7 idle-loop skip (arm7_idle.hpp): called by the patched ARMv4::Execute at every instruction boundary while
// FfccArm7IdleN > 0. True = the ARM7 sits in a proven fixed point: jump to the slice target.
bool FfccArm7IdleCheck(ARMv4* a) {
    auto& st = ntr::arm7idle::state;
    const u32 pc = a->R[15];
    for (int i = 0; i < FfccArm7IdleN; i++) {
        ntr::arm7idle::Cand& c = st.cands[i];
        if (c.r15 != pc) continue;
        if (c.armed && c.slice == st.slice && c.touch == FfccArm7Touch && c.cpsr == a->CPSR &&
            std::memcmp(c.regs, a->R, sizeof c.regs) == 0) {
            c.skips++;
            st.skips++;
            if (a->NDS.ARM7Target > a->NDS.ARM7Timestamp) st.skipped_cycles += a->NDS.ARM7Target - a->NDS.ARM7Timestamp;
            c.armed = false;
            return true;
        }
        c.armed = true;
        c.slice = st.slice;
        c.touch = FfccArm7Touch;
        c.cpsr = a->CPSR;
        std::memcpy(c.regs, a->R, sizeof c.regs);
        return false;
    }
    return false;
}
extern int FfccDrawnScreenSwap;
}

namespace ntr {

using melonDS::CPUExecuteMode;

void log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fflush(stderr);
}

static char g_last_fatal[512];

const char* last_fatal() { return g_last_fatal; }

[[noreturn]] void fatal(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(g_last_fatal, sizeof g_last_fatal, fmt, ap);
    va_end(ap);
    std::fprintf(stderr, "fatal: %s\n", g_last_fatal);
    std::fflush(stderr);
    std::abort();
}

static bool is_token(u32 pc) { return (pc & kFiberTokenMask) == kFiberTokenBase; }

// ---------------------------------------------------------------------------------------------------------------
// Setup

std::unique_ptr<Runtime> Runtime::create(std::vector<uint8_t> rom, const GameCode& code, Host& host,
                                         RuntimeOptions options) {
    return std::make_unique<RuntimeImpl>(std::move(rom), code, host, std::move(options));
}

RuntimeImpl::RuntimeImpl(std::vector<uint8_t> rom, const GameCode& code, Host& h, RuntimeOptions opts)
    : host(h), options(std::move(opts)) {
    build_function_index(code);
    if (options.trace_files) {
        const Rom r = Rom::from_bytes(rom);
        for (const NitroFile& f : r.files()) rom_spans_.push_back({f.offset, f.offset + f.size, f.path});
        for (const OverlayEntry& ov : r.overlays9()) {
            const auto bytes = r.fat_file(ov.file_id);
            const u32 off = u32(bytes.data() - r.bytes().data());
            rom_spans_.push_back({off, off + u32(bytes.size()), "overlay " + std::to_string(ov.id)});
        }
    }

    set_fast_cart(options.fast_cart);
    melonDS::NDSArgs args;
#ifndef JIT_ENABLED
    // (JIT off: the ARM7 stays on the interpreter, exactly as before this spike.)
    args.JIT = std::nullopt;
#endif
    args.OutputSampleRate = 48000.0;
    {
        // The language the game plays in: the firmware's setting, in both copies of the user data.
        for (auto& user : args.Firmware.GetUserData()) {
            user.Settings = u16((user.Settings & ~7u) | (options.language & 7u));
            user.UpdateChecksum();
        }
        args.Firmware.UpdateChecksums();
    }
    if (!options.console_name.empty()) {
        // The console's nickname (the firmware's, which games may show): both copies of the firmware's user data.
        char16_t nick[10] = {};
        unsigned n = 0;
        for (size_t i = 0; i < options.console_name.size() && n < 10;) {
            const unsigned char c = (unsigned char)options.console_name[i];
            const int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
            unsigned cp = len == 1 ? c : c & (0xFF >> (len + 1));
            for (int k = 1; k < len && i + k < options.console_name.size(); k++)
                cp = (cp << 6) | ((unsigned char)options.console_name[i + k] & 0x3F);
            nick[n++] = cp < 0x10000 ? char16_t(cp) : u'?';
            i += len;
        }
        for (auto& user : args.Firmware.GetUserData()) {
            std::memcpy(user.Nickname, nick, sizeof nick);
            user.NameLength = u16(n);
            user.UpdateChecksum();
        }
        args.Firmware.UpdateChecksums();
    }
    nds = std::make_unique<RecompNDS>(std::move(args), this);

    // (ARM7 JIT spike: upstream sets NDS::Current in RunFrame, which the fork never calls, and the
    // Switch fault handler routes through it — a null Current would deref null on the first fastmem
    // fault. The NDS is advanced only on the game thread (game_thread -> run() -> poll/halt ->
    // advance()), and Current is thread-local, so one assignment here covers the fault path. Setting
    // it unconditionally is harmless when the JIT is off: nothing reads it then.)
    melonDS::NDS::Current = nds.get();
#ifdef JIT_ENABLED
    // The JIT's code memory is mapped in the Compiler ctor; a null JitRWStart means the mapping
    // failed and the JIT must never run — the advance loop falls back to the interpreter instead.
    jit_ok_ = nds->JIT.JITCompiler.JitRWStart != nullptr;
    if (!jit_ok_) log("JIT: code memory did not map, ARM7 stays on the interpreter\n");
#endif

    // (opt17: gpu2d_split implies frame_time — the gpu2d bucket only exists with the event probe armed.)
    if (options.gpu2d_split && !options.frame_time) {
        log("gpu2d-split: gpu2d_split=1 implies frame_time; the frame-time probe is on for this run\n");
        options.frame_time = true;
    }
    // --frame-time (sys split): melonDS times each fired scheduler event inside RunSystem only while this is set.
    melonDS::FfccFrameTimeEvents = options.frame_time;
    // (sync_after_frame: melonDS's 64 through the boot handshakes, which livelock at 256 — Opt 3 flight D: the ARM7
    // spun in the BIOS at 0x115c with the ARM9 waiting on it — then the setting from that frame on, in end_frame)
    melonDS::FfccMaxIterationCycles = options.sync_after_frame ? 64 : std::clamp(options.sync_cycles, 16, 4096);
    if (options.sync_cycles != 64)
        log("sync: CPU sync interval %d system cycles (melonDS default 64)%s\n", std::clamp(options.sync_cycles, 16, 4096),
            options.sync_after_frame ? " from sync_after_frame on" : "");
    melonDS::FfccSpiInstant = options.spi_instant;
    melonDS::FfccRtcBatch = std::clamp(options.rtc_batch, 1, 64);
    melonDS::FfccSpuBatch = std::clamp(options.spu_batch, 1, 32);
    if (options.rtc_batch > 1 || options.spu_batch > 1)
        log("events: RTC ticks x%d, SPU samples x%d per event\n", melonDS::FfccRtcBatch, melonDS::FfccSpuBatch);
    if (options.spi_instant) log("spi: touchscreen/mic SPI transfers complete at once\n");
    melonDS::FfccMicIrqOff = false;
    if (options.mic_fast) log("mic-fast: enabled (native silent mic sampler while the game samples and no mic input)\n");
    if (options.frame_time) calibrate_probe_clock();

    melonDS::NDSCart::NDSCartArgs cart_args;
    if (!options.save_data.empty()) {
        cart_args.SRAMLength = u32(options.save_data.size());
        cart_args.SRAM = std::make_unique<u8[]>(options.save_data.size());
        std::memcpy(cart_args.SRAM.get(), options.save_data.data(), options.save_data.size());
    }
    auto cart = melonDS::NDSCart::ParseROM(rom.data(), u32(rom.size()), this, std::move(cart_args));
    if (!cart) fatal("melonDS could not parse the ROM");
    nds->SetNDSCart(std::move(cart));
    nds->Reset();
    if (options.arm7_hot) {
        arm7hot_ = std::make_unique<Arm7HotProbe>(&ntr::log);
        log("arm7-hot: probe on (settings arm7_hot=1 or --arm7-hot; summary every %llu frames)\n",
            (unsigned long long)Arm7HotProbe::kFrames);
    }
    if (options.arm7_pc) {
        // --arm7-pc: after Reset (which sets MainRAMMask), before SetupDirectBoot (whose JumpTo to the ARM7 entry
        // point opens the first run). write_pages_ does not exist yet: map_pages() applies the watch list below.
        arm7pc_ = std::make_unique<Arm7PcProbe>(nds->MainRAMMask, &ntr::log);
        melonDS::FfccArm7JumpHookContext = this;
        melonDS::FfccArm7JumpHook = &RuntimeImpl::arm7pc_jump_hook;
        const auto& h = nds->NDSCartSlot.GetCart()->GetHeader();
        log("arm7-pc: hdr arm7.rom=%08x arm7.ram=%08x arm7.entry=%08x arm7.size=%08x mainmask=%08x jit=%d "
            "near=%u (probe on: settings arm7_pc=1 or --arm7-pc; one win line every 60 frames)\n",
            h.ARM7ROMOffset, h.ARM7RAMAddress, h.ARM7EntryAddress, h.ARM7Size, nds->MainRAMMask,
#ifdef JIT_ENABLED
            jit_ok_ ? 1 : 0,
#else
            0,
#endif
            Arm7PcProbe::kNearBytes);
#ifdef JIT_ENABLED
        if (jit_ok_)
            log("arm7-pc: WARNING the ARM7 JIT is active: compiled blocks branch without JumpTo, the counts undercount "
                "and the verdict is not valid. Fly this probe on the default (interpreter) build.\n");
#endif
    }
    apply_cpu_speed(options.cpu_speed);
    nds->SetupDirectBoot("game.nds");
    nds->Start();
    log("[diag] Runtime: apply_video %s...\n", renderer_name(options.video.renderer));
    apply_video(options.video);
    log("[diag] Runtime: apply_video done\n");
    if ((options.gx_probe || options.gx_check || options.gx_dump_at_frame) && !gx_) gx_ = std::make_unique<gx::Streams>(nds->GPU.GPU3D);
    if (gx_) {
        gx_->probe = options.gx_probe;
        gx_->check = options.gx_check;
        gx_->dump_at_vblank = options.gx_dump_at_frame;
        gx_->interpolate = video_.interpolate && !video_.display_rate && !options.gx_check;
        gx_->display_rate = video_.display_rate && !options.gx_check;
    }

    read_pages_.assign(1u << 20, nullptr);
    write_pages_.assign(1u << 20, nullptr);
    cpu.read_pages = read_pages_.data();
    cpu.write_pages = write_pages_.data();
    cpu.runtime = this;
    map_pages();

    // ARM9 state after the firmware hands over to the cartridge (see melonDS NDS::SetupDirectBoot).
    const u32 entry = nds->NDSCartSlot.GetCart()->GetHeader().ARM9EntryAddress;
    cpu.cpsr_ctrl = 0xD3;
    cpu.r[12] = entry;
    cpu.r[13] = 0x03002F7C;
    cpu.r[14] = entry;
    bank_usr_[0] = 0x03003FC0;
    bank_irq_[0] = 0x03003F80;
    bank_svc_[2] = bank_irq_[2] = bank_abt_[2] = bank_und_[2] = bank_fiq_[7] = 0x10;

    cpu.cycles = int64_t(nds->ARM9Timestamp);
    nds->GPU.StartFrame();
    nds->ARM9Target = nds->next_target() << nds->ARM9ClockShift;
    cpu.next_event = int64_t(nds->ARM9Target);

    fibers_.push_back({nullptr, entry, true, false});
}

RuntimeImpl::~RuntimeImpl() {
    if (!options.profile_path.empty()) {
        if (FILE* f = std::fopen(options.profile_path.c_str(), "w")) {
            std::fprintf(f, "# address first_frame last_frame calls cycles (%llu frames)\n", (unsigned long long)frames_);
            std::vector<std::pair<u32, FuncProfile>> v(profile_.begin(), profile_.end());
            std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first < b.first; });
            for (auto& [a, p] : v)
                std::fprintf(f, "%08x %llu %llu %llu %llu\n", a, (unsigned long long)p.first, (unsigned long long)p.last,
                             (unsigned long long)p.count, (unsigned long long)p.cycles);
            std::fclose(f);
        }
    }
    if (!interp_stats_.empty()) {
        std::vector<std::pair<u32, InterpStat>> v(interp_stats_.begin(), interp_stats_.end());
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second.steps > b.second.steps; });
        log("interpreter coverage: %zu entry points, %llu calls, %llu instructions\n", v.size(),
            (unsigned long long)interp_calls_, (unsigned long long)interp_steps_);
        for (auto& [a, st] : v)
            log("  %08x  %10llu calls  %12llu instructions\n", a, (unsigned long long)st.calls, (unsigned long long)st.steps);
    }
    for (GuestFiber& f : fibers_)
        if (f.fiber) fiber_destroy(f.fiber);
}

void RuntimeImpl::build_function_index(const GameCode& code) {
    for (size_t i = 0; i < code.function_count; i++) functions_[code.functions[i].addr].push_back(&code.functions[i]);
    for (size_t i = 0; i < code.overlay_count; i++) {
        const NtrOverlayInfo& ov = code.overlays[i];
        if (ov.id >= overlays_by_id_.size()) overlays_by_id_.resize(ov.id + 1, nullptr);
        overlays_by_id_[ov.id] = &ov;
        if (ov.flags & NTR_OVERLAY_INTERPRET) interpreted_.push_back(&ov);
    }
}

void RuntimeImpl::map_pages() {
    std::fill(read_pages_.begin(), read_pages_.end(), nullptr);
    melonDS::NDS& n = *nds;
    // Main RAM, mirrored across 0x02000000-0x02FFFFFF.
    for (u32 a = 0x02000000; a < 0x03000000; a += 0x1000) read_pages_[a >> 12] = n.MainRAM + (a & n.MainRAMMask);
    // DTCM and ITCM take priority over the bus (as in ARMv5::DataRead32).
    melonDS::ARMv5& arm9 = n.ARM9;
    if (arm9.DTCMMask) {
        u32 size = ~arm9.DTCMMask + 1;
        for (u32 off = 0; off < size; off += 0x1000)
            read_pages_[(arm9.DTCMBase + off) >> 12] = arm9.DTCM + (off & (melonDS::DTCMPhysicalSize - 1));
    }
    for (u32 a = 0; a < std::min<u32>(arm9.ITCMSize, 0x02000000); a += 0x1000)
        read_pages_[a >> 12] = arm9.ITCM + (a & (melonDS::ITCMPhysicalSize - 1));
    write_pages_ = read_pages_;
    cpu.read_pages = read_pages_.data();
    cpu.write_pages = write_pages_.data();
    // --arm7-pc: the pages the ARM7 has run code in stay off the ARM9 store fast path (every remap rebuilds it).
    if (arm7pc_) {
        arm7pc_->for_each_watched([this](u32 p) { arm7pc_unmap(p); });
        arm7pc_->new_watch.clear();
    }
}

void RuntimeImpl::arm7pc_jump_hook(void* context, u32 r15, u32 to) {
    RuntimeImpl* self = static_cast<RuntimeImpl*>(context);
    self->arm7pc_->on_jump(r15, to);
    if (!self->arm7pc_->new_watch.empty()) self->arm7pc_apply_watch();
}

void RuntimeImpl::arm7pc_apply_watch() {
    if (write_pages_.size() == (1u << 20))  // (before the first map_pages, map_pages applies them)
        for (u32 p : arm7pc_->new_watch) arm7pc_unmap(p);
    arm7pc_->new_watch.clear();
}

// Every mirror of physical main RAM page `page` in 0x02000000-0x02FFFFFF whose store goes straight to that page (a
// DTCM page over it keeps its own mapping: the ARM9's DTCM stores never reach main RAM).
void RuntimeImpl::arm7pc_unmap(u32 page) {
    melonDS::NDS& n = *nds;
    u8* const host = n.MainRAM + (u32(page) << 12);
    for (u32 a = 0x02000000u + (u32(page) << 12); a < 0x03000000u; a += n.MainRAMMask + 1)
        if (write_pages_[a >> 12] == host) write_pages_[a >> 12] = nullptr;
}

// ---------------------------------------------------------------------------------------------------------------
// Memory slow paths (I/O, VRAM, WRAM, BIOS, ...)

u32 RuntimeImpl::bus_read32(u32 a) {
    if ((a & ~3u) == 0x04000130u) keys_read_ = true;
    nds->ARM9Timestamp = u64(cpu.cycles);
    return nds->ARM9Read32(a);
}
u32 RuntimeImpl::bus_read16(u32 a) {
    if ((a & ~3u) == 0x04000130u) keys_read_ = true;
    nds->ARM9Timestamp = u64(cpu.cycles);
    return nds->ARM9Read16(a);
}
u32 RuntimeImpl::bus_read8(u32 a) {
    if ((a & ~3u) == 0x04000130u) keys_read_ = true;
    nds->ARM9Timestamp = u64(cpu.cycles);
    return nds->ARM9Read8(a);
}
void RuntimeImpl::bus_write32(u32 a, u32 v) {
    if (options.trace_files && (a & ~0xFu) == 0x040001A0u) trace_cart_write(a, v, 4);
    nds->ARM9Timestamp = u64(cpu.cycles);
    if (arm7pc_ && arm7pc_->watched(a)) arm7pc_->on_a9_write(a, 4, v, nds->MainRAM);  // (--arm7-pc: before the store)
    nds->ARM9Write32(a, v);
    sync_after_io(a);
}
void RuntimeImpl::bus_write16(u32 a, u32 v) {
    if (options.trace_files && (a & ~0xFu) == 0x040001A0u) trace_cart_write(a, v, 2);
    nds->ARM9Timestamp = u64(cpu.cycles);
    if (arm7pc_ && arm7pc_->watched(a)) arm7pc_->on_a9_write(a, 2, v, nds->MainRAM);  // (--arm7-pc: before the store)
    nds->ARM9Write16(a, u16(v));
    sync_after_io(a);
}
void RuntimeImpl::bus_write8(u32 a, u32 v) {
    if (options.trace_files && (a & ~0xFu) == 0x040001A0u) trace_cart_write(a, v, 1);
    nds->ARM9Timestamp = u64(cpu.cycles);
    if (arm7pc_ && arm7pc_->watched(a)) arm7pc_->on_a9_write(a, 1, v, nds->MainRAM);  // (--arm7-pc: before the store)
    nds->ARM9Write8(a, u8(v));
    sync_after_io(a);
}

void RuntimeImpl::trace_cart_write(u32 a, u32 v, u32 size) {
    bool start = false;
    for (u32 i = 0; i < size; i++) {
        const u32 b = a + i;
        const u8 byte = u8(v >> (8 * i));
        if (b >= 0x040001A8u && b < 0x040001B0u) cart_cmd_[b - 0x040001A8u] = byte;
        if (b == 0x040001A7u && (byte & 0x80)) start = true;  // ROMCTRL bit 31: start the transfer
    }
    if (!start || cart_cmd_[0] != 0xB7) return;
    const u32 off = u32(cart_cmd_[1]) << 24 | u32(cart_cmd_[2]) << 16 | u32(cart_cmd_[3]) << 8 | cart_cmd_[4];
    std::string name = "?";
    for (const RomSpan& s : rom_spans_)
        if (off >= s.begin && off < s.end) {
            name = s.name;
            break;
        }
    if (name == last_traced_file_) return;
    last_traced_file_ = name;
    log("frame %llu: cart read %08x  %s\n", (unsigned long long)frames_, off, name.c_str());
}

void RuntimeImpl::sync_after_io(u32 addr) {
    melonDS::NDS& n = *nds;
    // A started DMA or a full GX FIFO stalls the ARM9 until it is done: run the system until then.
    if (n.CPUStop & (melonDS::CPUStop_DMA9 | melonDS::CPUStop_GXStall)) {
        cpu.next_event = 0;
        advance();
    }
    cpu.cycles = int64_t(n.ARM9Timestamp);
    // Writes may have scheduled an earlier event (melonDS lowers ARM9Target) or unmasked an IRQ.
    cpu.next_event = std::min<int64_t>(cpu.next_event, int64_t(n.ARM9Target));
    if ((addr & 0xFFFFF000) == 0x04000000 && (addr & 0xFFF) >= 0x208 && (addr & 0xFFF) < 0x218) cpu.next_event = 0;
}

// ---------------------------------------------------------------------------------------------------------------
// Scheduler

void RuntimeImpl::advance() {
    melonDS::NDS& n = *nds;
    RecompNDS& r = *nds;
    if (u64(cpu.cycles) > n.ARM9Timestamp) n.ARM9Timestamp = u64(cpu.cycles);
    const u32 arm9_stall = melonDS::CPUStop_DMA9 | melonDS::CPUStop_GXStall;
    // --frame-time (sys split): chain one clock through this call's sections, pausing around end_frame()
    // below. Each boundary read ends one section and starts the next, so N sections cost N+1 reads instead
    // of 2N; the delta also accumulates into advance, so advance stays the exact sum of its sections (the
    // host callbacks and the pace wait inside end_frame are not emulation; counting them here would make
    // ARM9 = emu - advance go negative by a whole wait). The sections: the DMA9 stall, RunTimers(0),
    // GPU3D, the ARM7 loop (Execute / DMA7 / RunTimers(1) per iteration), RunSystem, and the tail (other).
    // (ft_advance_calls_ counts timed segments: one per advance() call, plus one more per frame boundary
    // inside it.)
    // (raw clock ticks: ftclock::now() is one counter read, see ft_clock.hpp; converted to seconds per window)
    u64 adv_t0 = 0;
    auto ft_tick = [&](u64& acc) {
        const u64 now = ftclock::now();
        const u64 d = now - adv_t0;
        acc += d;
        ft_advance_t_ += d;
        adv_t0 = now;
    };
    if (options.frame_time) adv_t0 = ftclock::now();
    while (n.ARM9Timestamp >= n.ARM9Target || (n.CPUStop & arm9_stall)) {
        if (n.CPUStop & melonDS::CPUStop_GXStall) {
            int32_t cycles = n.GPU.GPU3D.CyclesToRunFor();
            n.ARM9Timestamp = std::min(n.ARM9Target, n.ARM9Timestamp + (u64(cycles) << n.ARM9ClockShift));
            // (a few nanoseconds of bookkeeping, untimed: it lands in the RunTimers(0) section below)
        } else if (n.CPUStop & melonDS::CPUStop_DMA9) {
            for (int i = 0; i < 4; i++)
                if (!(n.CPUStop & melonDS::CPUStop_GXStall)) r.dma(i).Run();
            // --frame-time: the DMA9 stall, timed only when it happens (rare: only while the ARM9 waits on DMA).
            if (options.frame_time) {
                ft_tick(ft_dma_t_);
                ft_dma_calls_++;
            }
        }
        n.RunTimers(0);
        if (options.frame_time) {
            ft_tick(ft_tmr_t_);
            ft_tmr_calls_++;
        }
        if (options.frame_time) {
            // The 3D engine step: the GX FIFO plus the software rasterization when a frame completes.
            n.GPU.GPU3D.Run();
            ft_tick(ft_gpu3d_t_);
            ft_gpu3d_calls_++;
        } else {
            n.GPU.GPU3D.Run();
        }

        u64 target = n.ARM9Timestamp >> n.ARM9ClockShift;
        n.CurCPU = 1;
        while (n.ARM7Timestamp < target) {
            n.ARM7Target = target;
            if (n.CPUStop & melonDS::CPUStop_DMA7) {
                for (int i = 4; i < 8; i++) r.dma(i).Run();
                // --frame-time: the DMA7 stall, timed only when it happens.
                if (options.frame_time) {
                    ft_tick(ft_dma_t_);
                    ft_dma_calls_++;
                }
            } else {
                // --arm7-hot: the slice's entry state, for the sampler after Execute.
                const bool hot_halted_in = arm7hot_ && n.ARM7.Halted;
                const u64 hot_t0 = n.ARM7Timestamp;
                const bool idle_running_in = options.arm7_idle && !n.ARM7.Halted;
                if (options.arm7_idle) arm7idle::state.slice++;  // (a new slice: every idle proof starts over)
#ifdef JIT_ENABLED
                // (ARM7 JIT spike: the JIT is usable only if its code memory mapped — checked once
                // after NDS construction, in jit_ok_. A failed init falls back to the interpreter
                // here, so a boot that cannot map code memory still plays. The fork-side gate is
                // required: a no-op CompileBlock would infinite-loop, because ARMv4::Execute<JIT>
                // calls CompileBlock when LookUpBlock returns null, then loops, and with no block
                // ever created the ARM7 timestamp would never advance.)
                if (jit_ok_) n.ARM7.Execute<CPUExecuteMode::JIT>();
                else n.ARM7.Execute<CPUExecuteMode::Interpreter>();
#else
                n.ARM7.Execute<CPUExecuteMode::Interpreter>();
#endif
                if (options.arm7_idle) {
                    if (idle_running_in) arm7idle::state.run_cycles += n.ARM7Timestamp - hot_t0;
                    if (!n.ARM7.Halted) arm7idle::state.sample(n.ARM7.R[15]);
                }
                if (arm7hot_)
                    arm7hot_->slice(hot_halted_in, n.ARM7Timestamp - hot_t0, n.ARM7.R[15], n.ARM7.CPSR,
                                    n.ARM7.Halted != 0);
                // --frame-time: one ARM7 step (the JIT candidate when enabled: this is the arm7 bucket).
                if (options.frame_time) {
                    ft_tick(ft_arm7_t_);
                    ft_arm7_calls_++;
                }
            }
            n.RunTimers(1);
            if (options.frame_time) {
                ft_tick(ft_tmr_t_);
                ft_tmr_calls_++;
            }
        }
        // --arm7-pc: the ARM9 runs next; watch the pages under the ARM7's open run first. (Untimed by
        // --frame-time on purpose: it lands in runsys, a few nanoseconds when the probe is off.)
        if (arm7pc_) {
            arm7pc_->on_slice_end(n.ARM7.R[15]);
            if (!arm7pc_->new_watch.empty()) arm7pc_apply_watch();
        }
        r.run_system(target);
        if (options.frame_time) {
            ft_tick(ft_runsys_t_);
            ft_runsys_calls_++;
        }
        n.CurCPU = 0;
        if (n.GPU.CaptureEnable) probe_capture_ = true;  // cleared by the hardware when the capture ends

        if (n.GPU.TotalScanlines != 0) {
            if (options.frame_time) {
                // Pause the chain: end_frame runs the host (audio, present, pace wait), not the system.
                // (the post-RunSystem tail lands in other; the resume read below restarts the chain)
                ft_tick(ft_other_t_);
                ft_advance_calls_++;
            }
            end_frame();
            n.GPU.StartFrame();
            if (options.frame_time) adv_t0 = ftclock::now();  // (resume)
        }
        n.ARM9Target = r.next_target() << n.ARM9ClockShift;
        // While stalled the ARM9 makes no progress, so time jumps to the next event.
        if ((n.CPUStop & melonDS::CPUStop_GXStall) == 0 && (n.CPUStop & melonDS::CPUStop_DMA9) == 0) break;
    }
    if (options.frame_time) {
        // (the loop tail — NextTarget and the break check — lands in other)
        ft_tick(ft_other_t_);
        ft_advance_calls_++;
    }
    cpu.cycles = int64_t(n.ARM9Timestamp);
    cpu.next_event = int64_t(n.ARM9Target);
}

// --arm7-idle: re-pick the candidates every 60 frames, log every 600 (arm7_idle.hpp).
void RuntimeImpl::report_arm7_idle() {
    auto& st = arm7idle::state;
    if (frames_ % arm7idle::kLogFrames == 0) {
        const double k = 1.0 / double(arm7idle::kLogFrames);
        char buf[256];
        int len = 0;
        for (int i = 0; i < melonDS::FfccArm7IdleN && len < int(sizeof buf) - 32; i++)
            len += std::snprintf(buf + len, sizeof buf - len, " %08x:%.1f", st.cands[i].r15, double(st.cands[i].skips) * k);
        log("arm7-idle: frames %llu-%llu: skips %.1f/f, skipped %.0f cycles/f (%.1f%% of the ARM7's running time) | "
            "candidates (R[15]:skips/f):%s\n",
            (unsigned long long)(frames_ - arm7idle::kLogFrames + 1), (unsigned long long)frames_, double(st.skips) * k,
            double(st.skipped_cycles) * k,
            st.run_cycles ? 100.0 * double(st.skipped_cycles) / double(st.run_cycles) : 0.0, len ? buf : " none");
        st.skips = st.skipped_cycles = st.run_cycles = 0;
        for (auto& c : st.cands) c.skips = 0;
    }
    if (frames_ % arm7idle::kPickFrames == 0) st.pick();
}

// mic_fast: PH's ARM7 runs the SDK mic auto-sampler all game: timer 3 at 8 kHz, each IRQ one SPI read of the
// touchscreen controller's mic channel into a 1 KB looping buffer in main RAM, ~134 IRQs a frame. With no mic input
// the samples are all 0x80. The ARM9 only reads that buffer back from the "last sampling address" the handler keeps in
// shared RAM (no full-buffer callback, no restart, no watchdog). So while the game samples and the player gives no
// mic input, the timer-3 IRQ is masked (FfccMicIrqOff) and this does the handler's stores once a frame, exactly as
// the handler would (8-bit mode: every second sample stores the byte pair and the pair's address). Any mismatch with
// the layout below (another build or mode), or mic input, and the real handler runs. The struct and the handler are
// in the ARM7 binary in the ROM, so the addresses are fixed for this game.
namespace micfast {
constexpr u32 kState = 0x0380AD9Cu;     // the ARM7 sampler's state
constexpr u32 kLastAddr = 0x027FFF90u;  // last sampling address (ARM9 reads it), u16 pair at +4
constexpr u32 kBuffer = 0x020EE800u, kSize = 0x400u;
constexpr u64 kFrameCycles = 560190;    // 33.51 MHz cycles per DS frame (263 lines x 2130)
}  // namespace micfast

void RuntimeImpl::mic_fast_frame() {
    melonDS::NDS& n = *nds;
    using namespace micfast;
    const char* why = nullptr;
    const melonDS::Timer& t3 = n.Timers[7];
    const u32 state = n.ARM7Read32(kState + 0x20);
    const u16 flags = n.ARM7Read16(kState + 0x24), mode = n.ARM7Read16(kState + 0x26);
    const u32 buf = n.ARM7Read32(kState + 0x28), size = n.ARM7Read32(kState + 0x30);
    if (state != 2) why = "not sampling";
    else if (!(flags & 0x10)) why = "not loop mode";
    else if (mode & 0x3) why = "not 8-bit unsigned";
    else if (buf != kBuffer || size != kSize) why = "buffer differs";
    else if ((t3.Cnt & 0xC0) != 0xC0) why = "timer 3 off or no IRQ";
    else if (ntr::mic_blow() || ntr::mic_sample_active()) why = "mic input";
    const int want = why ? 0 : 1;
    if (want != mic_fast_state_ || (why && why != mic_fast_why_)) {
        if (mic_fast_frames_ < 36000 || (frames_ % 60) == 0)  // (rate limit: a flapping cause logs once a second)
            log("mic-fast: frame %llu %s%s%s\n", (unsigned long long)frames_, want ? "on" : "off", why ? ": " : "",
                why ? why : "");
        mic_fast_state_ = want;
        mic_fast_why_ = why;
    }
    melonDS::FfccMicIrqOff = want != 0;
    if (!want) { mic_fast_acc_ = 0; return; }

    static const u32 kPrescale[4] = {1, 64, 256, 1024};
    const u64 period = u64(0x10000u - t3.Reload) * kPrescale[t3.Cnt & 3];
    mic_fast_acc_ += kFrameCycles;
    u64 count = mic_fast_acc_ / period;
    mic_fast_acc_ %= period;
    u32 idx = n.ARM7Read32(kState + 0x2C);
    u16 prev = n.ARM7Read16(kState + 0x38);  // the pending even sample (the handler's r6)
    for (u64 i = 0; i < count; i++) {
        const u16 s = 0x80;
        if (idx & 1) {  // odd: store the pair at idx-1, publish its address and value
            const u16 pair = u16((prev & 0xFF) | (s << 8));
            n.ARM7Write16(buf + idx - 1, pair);
            n.ARM7Write32(kLastAddr, buf + idx - 1);
            n.ARM7Write16(kLastAddr + 4, pair);
        } else {
            prev = s;
        }
        idx++;
        if (idx >= size) idx = 0;  // (loop mode; the ARM7's "full" message has no ARM9 listener in PH)
    }
    n.ARM7Write16(kState + 0x38, prev);
    n.ARM7Write16(kState + 0x3A, 0x80);
    n.ARM7Write32(kState + 0x2C, idx);
    mic_fast_samples_ += count;
    if (++mic_fast_frames_ % 600 == 0)
        log("mic-fast: %llu native samples in %llu frames\n", (unsigned long long)mic_fast_samples_,
            (unsigned long long)mic_fast_frames_);
}

void RuntimeImpl::end_frame() {
    melonDS::NDS& n = *nds;
    frames_++;
    const auto emulated_until = std::chrono::steady_clock::now();
    if (arm7pc_) arm7pc_->frame = frames_;
    if (arm7hot_) arm7hot_->end_frame(frames_);
    if (options.arm7_idle) report_arm7_idle();
    if (options.mic_fast) mic_fast_frame();
    if (options.sync_after_frame && frames_ == options.sync_after_frame) {
        melonDS::FfccMaxIterationCycles = std::clamp(options.sync_cycles, 16, 4096);
        log("sync: frame %llu: CPU sync interval now %d system cycles\n", (unsigned long long)frames_,
            melonDS::FfccMaxIterationCycles);
    }

    // --frame-time: the emulation interval ends here (the same interval --perf reports: the end of the last
    // end_frame to now). The SPU read and on_audio below are audio time, not emulation.
    if (options.frame_time && perf_mark_ != std::chrono::steady_clock::time_point{}) {
        const double emu_s = std::chrono::duration<double>(emulated_until - perf_mark_).count();
        ft_emu_s_ += emu_s;
        ft_max_emu_s_ = std::max(ft_max_emu_s_, emu_s);
        if (ft_window_start_ == std::chrono::steady_clock::time_point{}) ft_window_start_ = emulated_until;
    }
    const auto audio_t0 =
        options.frame_time ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    int avail = n.SPU.GetOutputSize();
    if (avail > 0) {
        audio_buf_.resize(size_t(avail) * 2);
        int got = n.SPU.ReadOutput(audio_buf_.data(), avail);
        if (got > 0) host.on_audio(audio_buf_.data(), size_t(got));
    }
    if (options.frame_time)
        ft_audio_s_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - audio_t0).count();

    if (options.perf) report_perf();
    if (options.fps_probe) probe_frame();
    if (gx_) gx_->report(frames_);
    if (options.dump_at_frame && frames_ == options.dump_at_frame) dump_state();
    for (const auto& d : options.ram_dumps) {
        if (d.first != frames_) continue;
        if (FILE* f = std::fopen(d.second.c_str(), "wb")) {
            std::fwrite(n.MainRAM, 1, size_t(n.MainRAMMask) + 1, f);
            std::fclose(f);
        }
    }

    Frame frame;
    void* top = nullptr;
    void* bottom = nullptr;
    if (n.GPU.GetFramebuffers(&top, &bottom)) {
        frame.top = static_cast<const uint32_t*>(top);
        frame.bottom = static_cast<const uint32_t*>(bottom);
        // (deko3d hands its pixels over like the software renderer, at its internal resolution)
        frame.scale = video_.renderer == Renderer::Deko ? video_.scale : 1;
#ifdef __SWITCH__
        // (opt12: with the presenter thread on, GetFramebuffers did not wait this frame's fence:
        // hand the presenter the staging slot so it can wait the fence itself, on its own thread.)
        if (video_.present_thread)
            if (auto* deko = dynamic_cast<DekoRenderer*>(&n.GetRenderer())) frame.fb_slot = deko->last_slot_index();
#endif
    }
#ifndef __SWITCH__  // (the GL renderers are not built on Switch: the software renderer's GetFramebuffers
                     // always returns the two framebuffers, so this branch — the GL array texture and its
                     // scale/wide fields — never runs. Gating it also keeps GLuint, undeclared since Phase D
                     // gated the GPU_OpenGL.h include, out of the Switch build.)
    else {
        frame.gl_texture = *static_cast<const GLuint*>(top);
        frame.scale = video_.scale;
        frame.wide_extra = video_.wide_extra;
        // (POWCNT1 bit 15: engine A on the top screen; as the frame was drawn, third_party/CMakeLists.txt)
        const bool drawn_swap = melonDS::FfccDrawnScreenSwap >= 0 ? melonDS::FfccDrawnScreenSwap != 0 : n.GPU.ScreenSwap;
        frame.wide_layer = drawn_swap ? 0 : 1;
        // (FfccHudSeen and the HUD moves live in GPU2D_OpenGL.cpp, not built on Switch)
        frame.hud_absent = melonDS::FfccHudSeen;
        if (melonDS::FfccHudEdges) {
            frame.hud_moves = std::clamp(melonDS::FfccHudMovedCount, 0, 32);
            for (int i = 0; i < frame.hud_moves; i++) {
                const int* m = melonDS::FfccHudMoved[i];
                frame.hud_move[i] = {m[0], m[1], m[2], m[3], m[4]};
            }
        }
    }
#endif
    if (perf_mark_ != std::chrono::steady_clock::time_point{})
        frame.emu_ms = std::chrono::duration<double, std::milli>(emulated_until - perf_mark_).count();
    frame.render_ms = double(melonDS::FfccRenderNs) / 1e6;  // (0 unless set_render_timing)
    melonDS::FfccRenderNs = 0;
    frame.interp_steps = interp_steps_ - frame_steps_mark_;
    frame_steps_mark_ = interp_steps_;
    if (options.frame_hash) {
        // The main RAM and the two work RAMs hold everything the game computes; the clock catches a run that is
        // late or early without any memory differing yet.
        uint64_t h = ntr::hash64(n.MainRAM, size_t(n.MainRAMMask) + 1);
        h = ntr::hash64(n.SharedWRAM, n.SharedWRAMSize, h);
        h = ntr::hash64(n.ARM7WRAM, n.ARM7WRAMSize, h);
        const uint64_t clock[2] = {uint64_t(cpu.cycles), frames_};
        frame.state_hash = ntr::hash64(clock, sizeof clock, h);
    }
    if (!host.on_frame(frame)) {
        quit_ = true;
        fiber_switch(fibers_[current_fiber_].fiber, root_fiber_);
    }
    // --frame-time: the present time for this frame (Host::draw, measured by the host during on_frame).
    if (options.frame_time) ft_present_s_ += host.last_present_ms() / 1000.0;
    // The input the host set during on_frame, which ends when the next frame is due: the freshest sample for the
    // frame about to run.
    // (Half a second without the game reading the keys counts as a read, so that no button can stay stuck.)
    const bool read = keys_read_ || ++frames_unread_ >= 30;
    if (read) frames_unread_ = 0;
    keys_read_ = false;
    const uint32_t keys = latch_.step(buttons_ & 0xFFF, presses_ & 0xFFF, read);
    presses_ = 0;
    n.SetKeyMask(~keys & 0xFFF);
    if (touch_x_ >= 0)
        n.TouchScreen(u16(touch_x_), u16(touch_y_));
    else
        n.ReleaseScreen();
    if (const bool closed = ntr::lid_closed(); closed != n.IsLidClosed()) n.SetLidClosed(closed);
    if (video_dirty_) {
        video_dirty_ = false;
        apply_video(pending_video_);
    }
    if (pending_cpu_speed_) {
        apply_cpu_speed(pending_cpu_speed_);
        pending_cpu_speed_ = 0;
    }
    perf_mark_ = std::chrono::steady_clock::now();  // the frontend's frame pacing is not emulation time
    if (options.frame_time) track_event_frame();  // (event split: before the 60-frame read-and-reset)
    if (options.frame_time && frames_ % 60 == 0) report_frame_time();
    if (arm7pc_ && frames_ % 60 == 0) arm7pc_->report(frames_ - 59, frames_);
    age_save_request();
    if (load_requested_) {
        // A save state replaces every guest thread's host stack, this one's too: run() loads it.
        load_requested_ = false;
        load_pending_ = true;
        fiber_switch(fibers_[current_fiber_].fiber, root_fiber_);
    }
}

// The widescreen state the geometry engine keeps (third_party/CMakeLists.txt patch): a scene is drawn wide only while
// ffcc_wide_scene is counting down and ffcc_wide_block (a scene of orthographic geometry only) is not.
extern "C" int ffcc_wide_scene;
extern "C" int ffcc_wide_block;

void RuntimeImpl::probe_frame() {
    melonDS::NDS& n = *nds;
    probe_wide_ += ffcc_wide_block > 0 ? 'B' : ffcc_wide_scene > 0 ? 'W' : '4';
    // RenderFrameIdentical is false when this frame's VBlank swapped in a new polygon list (a geometry flush).
    const bool new3d = !n.GPU.GPU3D.RenderFrameIdentical;
    const bool top = n.GPU.ScreenSwap;  // POWCNT1 bit 15: engine A (the 3D one) on the top screen
    probe_pattern_ += new3d ? (probe_capture_ ? 'C' : '#') : (probe_capture_ ? 'c' : '.');
    // How busy the ARM9 was this frame (0-9, tenths of the frame not spent halted): a frame without a new scene and
    // a low digit is the game waiting on purpose, a high one is the game running out of time.
    const u64 now_cycles = u64(cpu.cycles);
    if (probe_cycles_mark_ && now_cycles > probe_cycles_mark_) {
        const double busy = 1.0 - double(halted_cycles_ - probe_halted_mark_) / double(now_cycles - probe_cycles_mark_);
        probe_busy_ += char('0' + std::clamp(int(busy * 10), 0, 9));
    }
    probe_cycles_mark_ = now_cycles;
    probe_halted_mark_ = halted_cycles_;
    probe_new3d_ += new3d;
    probe_capture_frames_ += probe_capture_;
    probe_top_ += top;
    probe_swaps_ += frames_ > 1 && top != probe_last_top_;
    probe_last_top_ = top;
    probe_capture_ = false;
    if (frames_ % 60) return;
    log("fps-probe: frame %llu: new 3D %d/60, capture %d/60, 3D on top %d/60, screen swaps %d  %s\n",
        (unsigned long long)frames_, probe_new3d_, probe_capture_frames_, probe_top_, probe_swaps_,
        probe_pattern_.c_str());
    log("fps-probe: frame %llu: ARM9 busy (tenths) %s\n", (unsigned long long)frames_, probe_busy_.c_str());
    log("fps-probe: frame %llu: 3D width (W wide, 4 = 4:3, B held at 4:3) %s\n", (unsigned long long)frames_,
        probe_wide_.c_str());
    probe_pattern_.clear();
    probe_busy_.clear();
    probe_wide_.clear();
    probe_new3d_ = probe_capture_frames_ = probe_top_ = probe_swaps_ = 0;
}

void RuntimeImpl::report_perf() {
    const auto now = std::chrono::steady_clock::now();
    if (perf_mark_ != std::chrono::steady_clock::time_point{}) {
        const double s = std::chrono::duration<double>(now - perf_mark_).count();
        perf_host_s_ += s;
        perf_max_s_ = std::max(perf_max_s_, s);
        // A frame that took most of a DS frame to emulate shows as a hitch: name it.
        if (s > 0.010) log("perf: frame %llu: slow, %.2f ms emulating\n", (unsigned long long)frames_, s * 1000.0);
    }
    constexpr u64 kFrames = 60;
    if (frames_ % kFrames) return;
    const double ms = perf_host_s_ * 1000.0 / kFrames;
    log("perf: frame %llu: %.2f ms/frame emulating (%.0f%% of a DS frame, slowest %.2f ms), interpreter %llu calls, "
        "%llu instructions/frame\n",
        (unsigned long long)frames_, ms, ms / (1000.0 / 59.8261) * 100.0, perf_max_s_ * 1000.0,
        (unsigned long long)(interp_calls_ - perf_calls_mark_), (unsigned long long)((interp_steps_ - perf_steps_mark_) / kFrames));
    perf_host_s_ = 0;
    perf_max_s_ = 0;
    perf_calls_mark_ = interp_calls_;
    perf_steps_mark_ = interp_steps_;
}

// --frame-time event split. The 60-frame line's "ev" is every fired scheduler event; this names them. Expected
// fixed rates per DS frame (560,190 system cycles = 263 lines x 2,130), from melonDS at the pin:
//   LCD  526    = 263 StartHBlank + 262 StartScanline + 1 FinishFrame (line 0's StartScanline is a direct call
//                 from StartFrame, not an event)                                             GPU.cpp:1180-1182, 1337
//   SPU  547.06 = 560,190 / 1,024 (MixInterval 1,024 system cycles at 32 kHz output; Mix gets 512 SPU cycles,
//                 the >>1 is the SPU's half-speed clock, not a second event)                 SPU.cpp:224, 307-311, 1022
//   RTC  547.72 = 560,190 / (33,513,982 / 32,768) — a 32 kHz tick, always scheduled from reset  RTC.cpp:63, 513-544
//   sum  1,620.78. Everything else is load-dependent: Wifi 2,089.4/f while powered (8 us ticks, Wifi.cpp:319-329),
//   display FIFO 6,336/f while RunFIFO (33 per visible line, GPU.cpp:1105-1124), cart ROM 1 per 4-byte word
//   (NDSCart.cpp:893, fast cart too), Div/Sqrt 1 per completed hardware divide/root (NDS.cpp:1869-1921), SPI 1 per byte.
static const char* const kEventNames[] = {
    "lcd", "spu", "wifi", "rtc", "dispfifo", "rom9", "cspi9", "rom7", "cspi7", "spi", "div", "sqrt",
    "dsi_sdmmc", "dsi_sdio", "dsi_nwifi", "dsi_camirq", "dsi_camxfer", "dsi_dsp", "dsi_dsphle",
    "dsi_rom9b", "dsi_cspi9b", "dsi_rom7b", "dsi_cspi7b", "dsi_c1pwr", "dsi_c2pwr"};
static_assert(sizeof(kEventNames) / sizeof(kEventNames[0]) == melonDS::Event_MAX, "event names out of step with NDS.h");

// Once per emulated frame (after FinishFrame's RunSystem, outside the emu interval): this frame's firings per id and
// handler, as the difference from the last boundary. Tracks the window's busiest and quietest frame, and logs any
// frame of 3,500+ events by name (a burst: the steady rate is ~2,130), at most 60 such lines per 60-frame window.
void RuntimeImpl::track_event_frame() {
    u64 cnt[melonDS::Event_MAX][melonDS::MaxEventFunctions];
    u64 total = 0;
    for (int i = 0; i < melonDS::Event_MAX; i++)
        for (u32 f = 0; f < melonDS::MaxEventFunctions; f++) {
            const u64 now = melonDS::FfccEventFuncCalls[i][f];
            cnt[i][f] = now - evf_prev_[i][f];
            evf_prev_[i][f] = now;
            total += cnt[i][f];
        }
    evf_min_total_ = std::min(evf_min_total_, total);
    if (total > evf_peak_total_) {
        evf_peak_total_ = total;
        evf_peak_frame_ = frames_;
        std::memcpy(evf_peak_, cnt, sizeof cnt);
    }
    if (total < 3500 || evf_burst_lines_ >= 60) return;
    evf_burst_lines_++;
    char buf[512];
    int len = 0;
    for (int i = 0; i < melonDS::Event_MAX && len < int(sizeof buf) - 48; i++) {
        const u64 c = cnt[i][0] + cnt[i][1] + cnt[i][2];
        if (!c) continue;
        len += std::snprintf(buf + len, sizeof buf - len, " %s %llu", kEventNames[i], (unsigned long long)c);
        if (cnt[i][1] || cnt[i][2])  // (multi-handler ids: lcd hblank/scanline/finish, rom recv/send/end)
            len += std::snprintf(buf + len, sizeof buf - len, " (%llu/%llu/%llu)", (unsigned long long)cnt[i][0],
                                 (unsigned long long)cnt[i][1], (unsigned long long)cnt[i][2]);
    }
    log("event-burst: frame %llu: %llu events:%s\n", (unsigned long long)frames_, (unsigned long long)total, buf);
}

// --frame-time: one line every 60 frames splitting the frame's host time into ARM9 emulation, software 3D
// rasterization, other system work, presenting, and audio. The split is exact by construction: emu is the
// --perf interval (end of the last end_frame to this one), advance is the time inside advance() with end_frame()
// paused out, gpu3d is the time inside GPU3D.Run(), so arm9 = emu - advance and sys = advance - gpu3d are
// residuals. A residual a few microseconds negative is clock granularity, not a bug: the timer reads sit inside
// both the outer and the inner interval, so their cost cancels in the subtraction.
void RuntimeImpl::report_frame_time() {
    constexpr u64 kFrames = 60;
    const auto now = std::chrono::steady_clock::now();
    const double window_s = ft_window_start_ == std::chrono::steady_clock::time_point{}
                                ? 0
                                : std::chrono::duration<double>(now - ft_window_start_).count();
    // The first window starts at the second frame's end_frame (the first has no perf_mark_ yet), so its fps is
    // ~one frame short; later windows run print to print, exactly 60 frames apart.
    const double period_ms = window_s > 0 ? window_s * 1000.0 / double(kFrames) : 0;
    const double fps = window_s > 0 ? double(kFrames) / window_s : 0;
    const double emu = ft_emu_s_ * 1000.0 / double(kFrames);
    // (ticks to ms/frame: the chain and event accumulators are raw clock ticks)
    const auto tick_ms = [&](u64 t) { return ftclock::to_s(t) * 1000.0 / double(kFrames); };
    const double advance_s = ftclock::to_s(ft_advance_t_);
    const double gpu3d = tick_ms(ft_gpu3d_t_);
    const double sys = tick_ms(ft_advance_t_ - ft_gpu3d_t_);
    const double arm9 = (ft_emu_s_ - advance_s) * 1000.0 / double(kFrames);
    const double present = ft_present_s_ * 1000.0 / double(kFrames);
    const double audio = ft_audio_s_ * 1000.0 / double(kFrames);
    // Whatever is left of the wall period is the pace wait (plus the unmeasured gaps: input handling in on_frame,
    // the key latch and the video/cpu-speed application in end_frame's tail — all small).
    const double wait = period_ms - (emu + present + audio);
    // The sys split: read melonDS's per-event times (seconds since boot, accumulated inside RunSystem) and fold
    // them into this window, resetting them so the next window starts clean. The events are single-threaded
    // (game thread only), so the read-and-reset here — between advance() calls, inside end_frame — cannot lose
    // a firing. gpu2d is Event_LCD (the 2D scanline stepping: StartHBlank's DrawScanline/DrawSprites,
    // StartScanline, FinishFrame), spu is Event_SPU (SPU::Mix); evt is every other fired event (RTC, Wifi,
    // display FIFO, cart transfers, SPI, Div, Sqrt, DSi). The scheduler-loop overhead inside RunSystem
    // (run_system total minus the events it fired) joins tmr with the RunTimers calls.
    u64 ev_spu = 0, ev_lcd = 0, ev_rest = 0;
    u64 ev_calls = 0;
    // Event split: the window's firings per id (per frame), the handlers of the multi-handler ids, and the busiest
    // frame. Read before the reset below; the per-handler arrays reset with it, and so does the frame-boundary
    // snapshot (both restart from zero together, so the next frame's difference stays exact).
    {
        const double k = 1.0 / double(kFrames);
        u64 id_calls[melonDS::Event_MAX];
        char buf[768];
        int len = 0;
        u64 rest = 0;
        for (int i = 0; i < melonDS::Event_MAX; i++) {
            const u64* fc = melonDS::FfccEventFuncCalls[i];
            id_calls[i] = fc[0] + fc[1] + fc[2];
            if (i > melonDS::Event_Sqrt) rest += id_calls[i];
        }
        const u64* lcd = melonDS::FfccEventFuncCalls[melonDS::Event_LCD];
        const u64* rom9 = melonDS::FfccEventFuncCalls[melonDS::Event_CartROMTransfer9];
        len += std::snprintf(buf + len, sizeof buf - len,
                             "lcd %.1f (hblank %.1f scanline %.1f finish %.1f) spu %.1f rtc %.1f wifi %.1f dispfifo %.1f "
                             "rom9 %.1f (recv %.1f send %.1f end %.1f) cspi9 %.1f rom7 %.1f cspi7 %.1f spi %.1f div %.1f "
                             "sqrt %.1f dsi %.1f",
                             id_calls[melonDS::Event_LCD] * k, lcd[0] * k, lcd[1] * k, lcd[2] * k,
                             id_calls[melonDS::Event_SPU] * k, id_calls[melonDS::Event_RTC] * k,
                             id_calls[melonDS::Event_Wifi] * k, id_calls[melonDS::Event_DisplayFIFO] * k,
                             id_calls[melonDS::Event_CartROMTransfer9] * k, rom9[0] * k, rom9[1] * k, rom9[2] * k,
                             id_calls[melonDS::Event_CartSPITransfer9] * k, id_calls[melonDS::Event_CartROMTransfer7] * k,
                             id_calls[melonDS::Event_CartSPITransfer7] * k, id_calls[melonDS::Event_SPITransfer] * k,
                             id_calls[melonDS::Event_Div] * k, id_calls[melonDS::Event_Sqrt] * k, rest * k);
        len += std::snprintf(buf + len, sizeof buf - len, " | peak frame %llu: %llu (", (unsigned long long)evf_peak_frame_,
                             (unsigned long long)evf_peak_total_);
        // (the busiest frame's top three ids by count)
        u64 pk[melonDS::Event_MAX];
        for (int i = 0; i < melonDS::Event_MAX; i++) pk[i] = evf_peak_[i][0] + evf_peak_[i][1] + evf_peak_[i][2];
        for (int n = 0; n < 3; n++) {
            int best = -1;
            for (int i = 0; i < melonDS::Event_MAX; i++)
                if (pk[i] && (best < 0 || pk[i] > pk[best])) best = i;
            if (best < 0) break;
            len += std::snprintf(buf + len, sizeof buf - len, "%s%s %llu", n ? " " : "", kEventNames[best],
                                 (unsigned long long)pk[best]);
            pk[best] = 0;
        }
        std::snprintf(buf + len, sizeof buf - len, ") quietest %llu", (unsigned long long)evf_min_total_);
        if (!ft_header_logged_)
            log("frame-events: per-frame firings by scheduler event over the window; fixed rates: lcd 526, spu 547.06, "
                "rtc 547.72 (sum 1,620.78); the rest is load: wifi 2,089.4 while powered, dispfifo 6,336 while on, "
                "rom 1 per 4-byte cart word, div/sqrt 1 per hardware op, spi 1 per byte\n");
        log("frame-events: frames %llu-%llu: %s\n", (unsigned long long)(frames_ - kFrames + 1),
            (unsigned long long)frames_, buf);
        std::memset(melonDS::FfccEventFuncCalls, 0, sizeof(u64) * melonDS::Event_MAX * melonDS::MaxEventFunctions);
        std::memset(evf_prev_, 0, sizeof evf_prev_);
        std::memset(evf_peak_, 0, sizeof evf_peak_);
        evf_peak_total_ = evf_peak_frame_ = 0;
        evf_min_total_ = ~u64(0);
        evf_burst_lines_ = 0;
    }
    u64 lcd_ft[melonDS::MaxEventFunctions] = {};  // (opt17: this window's Event_LCD per-handler ticks)
    for (int i = 0; i < melonDS::Event_MAX; i++) {
        const u64 t = melonDS::FfccEventTicks[i];
        const u64 c = melonDS::FfccEventCalls[i];
        melonDS::FfccEventTicks[i] = 0;
        melonDS::FfccEventCalls[i] = 0;
        if (i == melonDS::Event_LCD) {
            for (melonDS::u32 f = 0; f < melonDS::MaxEventFunctions; f++) {
                lcd_ft[f] = melonDS::FfccEventFuncTicks[i][f];
                melonDS::FfccEventFuncTicks[i][f] = 0;
            }
        }
        ev_calls += c;
        if (i == melonDS::Event_SPU) ev_spu += t;
        else if (i == melonDS::Event_LCD) ev_lcd += t;
        else ev_rest += t;
    }
    ft_spu_t_ += ev_spu;
    ft_gpu2d_t_ += ev_lcd;
    ft_evt_t_ += ev_rest;
    ft_ev_calls_ += ev_calls;
    // (sys = arm7 + dma + tmr + spu + gpu2d + evt + other, exactly, up to clock granularity: tmr is the
    // RunTimers calls plus the RunSystem loop overhead, other is the post-RunSystem and loop tails.)
    const double arm7 = tick_ms(ft_arm7_t_);
    const double dma = tick_ms(ft_dma_t_);
    // (signed: the RunSystem loop overhead is run_system minus its events, both measured, so clock granularity
    // can push it a tick below zero — do the subtraction in double, not in u64)
    const double tmr = (ftclock::to_s(ft_tmr_t_ + ft_runsys_t_) - ftclock::to_s(ft_spu_t_ + ft_gpu2d_t_ + ft_evt_t_)) *
                       1000.0 / double(kFrames);
    const double spu = tick_ms(ft_spu_t_);
    const double gpu2d = tick_ms(ft_gpu2d_t_);
    const double evt = tick_ms(ft_evt_t_);
    const double other = tick_ms(ft_other_t_);
    // Clock reads this window, per frame: the advance() chain reads once per segment start (ft_advance_calls_
    // segments) and once per tick (every timed section, other included: one other tick per segment), and the
    // event timers read twice per fired event. Times the boot-calibrated cost below, this is the probe's own
    // overhead estimate for the window.
    const u64 chain_reads = ft_advance_calls_ * 2 + ft_dma_calls_ + ft_tmr_calls_ + ft_gpu3d_calls_ +
                            ft_arm7_calls_ + ft_runsys_calls_;
    const double reads_pf = double(chain_reads + ft_ev_calls_ * 2) / double(kFrames);
    if (!ft_header_logged_) {
        ft_header_logged_ = true;
        log("frame-time: emu=ARM9+3D+sys host time per emulated frame; present=copy+draw+swap; audio=SPU read+queue; "
            "wait=pace wait + unmeasured gaps; budget 16.71 ms/frame at 59.83 Hz\n");
        log("frame-time: sys=arm7+DMA+timers+SPU+2D+events+other (arm7=ARM7 interpreter, DMA=channel loops, "
            "timers=RunTimers + RunSystem loop, SPU=SPU::Mix events, 2D=scanline events, events=other events, "
            "other=stall bookkeeping + NextTarget + loop overhead)\n");
    }
    log("frame-time: frames %llu-%llu (%llu f, %.1f fps): emu %.2f ms/f (arm9 %.2f, gpu3d %.2f, sys %.2f) "
        "present %.2f audio %.2f wait %.2f | sys: arm7 %.2f dma %.2f tmr %.2f spu %.2f gpu2d %.2f evt %.2f other %.2f "
        "| slowest emu %.2f ms | timed adv %llu gpu3d %llu arm7 %llu dma %llu tmr %llu runsys %llu ev %llu "
        "| probe reads/f %.0f ~%.2f ms/f\n",
        (unsigned long long)(frames_ - kFrames + 1), (unsigned long long)frames_, kFrames, fps, emu, arm9, gpu3d, sys,
        present, audio, wait, arm7, dma, tmr, spu, gpu2d, evt, other, ft_max_emu_s_ * 1000.0,
        (unsigned long long)ft_advance_calls_, (unsigned long long)ft_gpu3d_calls_,
        (unsigned long long)ft_arm7_calls_, (unsigned long long)ft_dma_calls_, (unsigned long long)ft_tmr_calls_,
        (unsigned long long)ft_runsys_calls_, (unsigned long long)ft_ev_calls_, reads_pf,
        reads_pf * ft_tick_ns_ * 1e-6);
    // opt17 gpu2d-split witness: one line per window, only when armed. Renderer buckets are the
    // deko renderer's region timers over its own VBlank count; handler buckets are this window's
    // Event_LCD per-handler ticks. resid/closure use the non-overlapping set (scan + sprites +
    // parent + 3d + vb_total + capsync) against the legacy gpu2d number.
    if (options.gpu2d_split) {
#ifdef __SWITCH__
        if (nds) {
            if (auto* deko = dynamic_cast<DekoRenderer*>(&nds->GetRenderer())) {
                const DekoRenderer::G2dSplit g2 = deko->take_gpu2d_split();
                const double gf = g2.frames ? double(g2.frames) : double(kFrames);
                const auto gms = [&](u64 t) { return ftclock::to_s(t) * 1000.0 / gf; };
                const double hb = tick_ms(lcd_ft[0]);
                const double sl = tick_ms(lcd_ft[1]);
                const double fin = tick_ms(lcd_ft[2]);
                const double scan = gms(g2.ticks[DekoRenderer::G2D_SCAN]);
                const double flat = gms(g2.ticks[DekoRenderer::G2D_FLAT]);
                const double spans = gms(g2.ticks[DekoRenderer::G2D_SPANS]);
                const double cfg = gms(g2.ticks[DekoRenderer::G2D_CFG]);
                const double upl = gms(g2.ticks[DekoRenderer::G2D_UPLOAD]);
                const double pre = gms(g2.ticks[DekoRenderer::G2D_PRE]);
                const double spr = gms(g2.ticks[DekoRenderer::G2D_SPRITES]);
                const double parent = gms(g2.ticks[DekoRenderer::G2D_PARENT]);
                const double r3d = gms(g2.ticks[DekoRenderer::G2D_3D]);
                const double vbrec = gms(g2.ticks[DekoRenderer::G2D_VBREC]);
                const double slotwait = gms(g2.ticks[DekoRenderer::G2D_SLOTWAIT]);
                const double cap = gms(g2.ticks[DekoRenderer::G2D_CAPSYNC]);
                const double sum = scan + spr + parent + r3d + vbrec + slotwait + cap;
                const double resid = gpu2d - sum;
                const double closure = gpu2d > 0 ? (sum - gpu2d) / gpu2d * 100.0 : 0.0;
                log("gpu2d-split: lcd %.2f = hblank %.2f (scan %.2f flat %.2f spans %.2f cfg %.2f upl %.2f "
                    "pre %.2f spr %.2f parent %.2f 3d %.2f) scanline %.2f (vbrec %.2f slotwait %.2f) "
                    "finish %.2f | resid %.2f capsync %.2f (n=%llu) closure %+.1f%%\n",
                    gpu2d, hb, scan, flat, spans, cfg, upl, pre, spr, parent, r3d, sl, vbrec, slotwait,
                    fin, resid, cap, (unsigned long long)g2.cap_calls, closure);
            }
        }
#endif
    }
    ft_emu_s_ = ft_audio_s_ = ft_present_s_ = 0;
    ft_advance_t_ = ft_gpu3d_t_ = 0;
    ft_max_emu_s_ = 0;
    ft_arm7_t_ = ft_dma_t_ = ft_tmr_t_ = ft_runsys_t_ = ft_spu_t_ = ft_gpu2d_t_ = ft_evt_t_ = ft_other_t_ = 0;
    ft_advance_calls_ = ft_gpu3d_calls_ = 0;
    ft_arm7_calls_ = ft_dma_calls_ = ft_tmr_calls_ = ft_runsys_calls_ = ft_ev_calls_ = 0;
    ft_window_start_ = now;
}

// --frame-time: measure the probe clock's own cost once at boot, so the overhead is a logged number instead of
// an assumption. Three back-to-back loops, each timed with the raw counter: (1) a bare
// std::chrono::steady_clock::now() — the read the probe used through Phase O; (2) the Phase N ft_tick shape — that
// read, the delta converted to double seconds (a divide by 1e9), and two double accumulates through memory;
// (3) the ft_tick this probe uses now — one counter read and two integer accumulates through memory.
// Back-to-back loops are a lower bound on the in-situ cost (warm caches and predictors, no surrounding work to
// evict them), so the logged numbers are a floor for the overhead, not a ceiling. kReads reads each, a few tens of ms
// at most, once, before the first frame.
void RuntimeImpl::calibrate_probe_clock() {
    constexpr int kReads = 100000;
    const auto per_read_ns = [&](u64 t0, u64 t1) { return ftclock::to_s(t1 - t0) * 1e9 / double(kReads); };
    volatile int64_t sink = 0;

    u64 a0 = ftclock::now();
    for (int i = 0; i < kReads; i++) sink = sink + std::chrono::steady_clock::now().time_since_epoch().count();
    u64 a1 = ftclock::now();

    volatile double acc_a = 0, acc_b = 0;
    auto old_t0 = std::chrono::steady_clock::now();
    u64 b0 = ftclock::now();
    for (int i = 0; i < kReads; i++) {
        const auto now = std::chrono::steady_clock::now();
        const double d = std::chrono::duration<double>(now - old_t0).count();
        acc_a = acc_a + d;
        acc_b = acc_b + d;
        old_t0 = now;
    }
    u64 b1 = ftclock::now();

    volatile u64 acc_c = 0, acc_d = 0;
    u64 new_t0 = ftclock::now();
    u64 c0 = ftclock::now();
    for (int i = 0; i < kReads; i++) {
        const u64 now = ftclock::now();
        const u64 d = now - new_t0;
        acc_c = acc_c + d;
        acc_d = acc_d + d;
        new_t0 = now;
    }
    u64 c1 = ftclock::now();

    ft_tick_ns_ = per_read_ns(c0, c1);
    log("frame-time: probe clock cost (boot, %d back-to-back each, a floor): steady_clock::now %.1f ns, "
        "old tick (now + double divide + 2 double adds) %.1f ns, raw tick (counter + 2 integer adds) %.1f ns\n",
        kReads, per_read_ns(a0, a1), per_read_ns(b0, b1), ft_tick_ns_);
}

void RuntimeImpl::poll() {
    advance();
    if (irq_pending()) take_irq();
}

void RuntimeImpl::halt(bool from_os_halt) {
    // CP15 wait-for-interrupt: sleep until an enabled IRQ is raised (IME is not required to wake up).
    melonDS::NDS& n = *nds;
    while (!(n.IE[0] & n.IF[0])) {
        const int64_t before = cpu.cycles;
        cpu.cycles = std::max<int64_t>(cpu.cycles, int64_t(n.ARM9Target));
        halted_cycles_ += u64(cpu.cycles - before);
        advance();
    }
    cpu.next_event = 0;
    // The IRQ that woke the CPU, taken here (as the hardware does, right after the wait) rather than at the next
    // poll: the thread it interrupts is then at a known guest PC, OS_Halt's return, which lets a save state be taken
    // while the idle thread is the one interrupted (savestate.cpp).
    if (from_os_halt && irq_pending()) {
        halt_pc_ = os_halt_return_pc();
        take_irq();
        halt_pc_ = 0;
    }
}

// OS_Halt's return address (cpu.r[14] in its mcr), if the call before it really is to NitroSDK's OS_Halt
// (mov r0, #0; mcr p15, 0, r0, c7, c0, 4; bx lr), else 0.
u32 RuntimeImpl::os_halt_return_pc() {
    const u32 lr = cpu.r[14];
    u32 target = 0;
    if (lr & 1) {  // a Thumb caller: BL or BLX, two halfwords
        const u32 at = (lr & ~1u) - 4;
        const u32 hi = ntr_rd16(&cpu, at), lo = ntr_rd16(&cpu, at + 2);
        if ((hi & 0xF800) != 0xF000 || (lo & 0xE800) != 0xE800) return 0;
        int32_t off = int32_t((hi & 0x7FF) << 21) >> 9;  // (sign-extended, << 12)
        off |= int32_t((lo & 0x7FF) << 1);
        target = at + 4 + u32(off);
        if ((lo & 0xF800) == 0xE800) target &= ~3u;  // BLX: to ARM
    } else {  // ARM: BL, or BLX with an immediate
        const u32 insn = ntr_rd32(&cpu, lr - 4);
        const int32_t off = int32_t(insn << 8) >> 6;
        if ((insn & 0x0F000000) == 0x0B000000 && (insn >> 28) != 0xF) target = lr - 4 + 8 + u32(off);
        else if ((insn & 0xFE000000) == 0xFA000000) target = lr - 4 + 8 + u32(off) + ((insn >> 23) & 2);
        else return 0;
    }
    const bool ok = ntr_rd32(&cpu, target) == 0xE3A00000u && ntr_rd32(&cpu, target + 4) == 0xEE070F90u &&
                    ntr_rd32(&cpu, target + 8) == 0xE12FFF1Eu;
    if (!halt_known_) {
        halt_known_ = ok ? 1 : -1;
        log(ok ? "state: OS_Halt at %08x (called from %08x)\n" : "state: halt from %08x not through a known OS_Halt\n",
            ok ? target : lr, lr);
    }
    return ok ? lr : 0;
}

bool RuntimeImpl::irq_pending() const {
    const melonDS::NDS& n = *nds;
    return (n.IME[0] & 1) && (n.IE[0] & n.IF[0]) && !(cpu.cpsr_ctrl & 0x80);
}

// BIOS IRQ entry at a high level:
//   stmfd sp!, {r0-r3, r12, lr}; r0 = DTCM end; lr = return; ldr pc, [r0, #-4]
//   ldmfd sp!, {r0-r3, r12, lr}; subs pc, lr, #4
// The interrupted "PC" is the current fiber's token, so if the game's handler switches threads (it rewrites
// this frame), the PC it returns to names the fiber to resume.
void RuntimeImpl::take_irq() {
    const u32 old = cpsr();
    swap_banks(old & 0x1F, 0x12);
    cpu.cpsr_ctrl = 0x92 | (old & 0x40);
    bank_irq_[2] = old;
    fibers_[current_fiber_].saved = true;
    fibers_[current_fiber_].voluntary = false;  // (if the handler switches threads, this one's PC is not guest code)
    fibers_[current_fiber_].irq_pc = halt_pc_;   // (unless the IRQ woke OS_Halt: then it is that return address)
    cpu.r[14] = current_token() + 4;

    u32 sp = cpu.r[13] - 24;
    const u32 frame[6] = {cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3], cpu.r[12], cpu.r[14]};
    for (int i = 0; i < 6; i++) ntr_wr32(&cpu, sp + 4 * i, frame[i]);
    cpu.r[13] = sp;

    const u32 dtcm_end = (nds->ARM9.DTCMSetting & 0xFFFFF000) + 0x4000;
    cpu.r[0] = dtcm_end;
    cpu.r[14] = kBiosIrqReturn;
    call(ntr_rd32(&cpu, dtcm_end - 4));

    if ((cpu.cpsr_ctrl & 0x1F) != 0x12) fatal("IRQ handler returned in mode %02x", cpu.cpsr_ctrl & 0x1F);
    sp = cpu.r[13];
    cpu.r[0] = ntr_rd32(&cpu, sp);
    cpu.r[1] = ntr_rd32(&cpu, sp + 4);
    cpu.r[2] = ntr_rd32(&cpu, sp + 8);
    cpu.r[3] = ntr_rd32(&cpu, sp + 12);
    cpu.r[12] = ntr_rd32(&cpu, sp + 16);
    cpu.r[14] = ntr_rd32(&cpu, sp + 20);
    cpu.r[13] = sp + 24;
    const u32 pc = cpu.r[14] - 4;
    const u32 spsr = bank_irq_[2];
    set_cpsr(spsr, 0xFFFFFFFF);
    resume_at(pc | ((spsr >> 5) & 1));
}

// ---------------------------------------------------------------------------------------------------------------
// CPU modes

void RuntimeImpl::swap_banks(u32 old_mode, u32 new_mode) {
    old_mode &= 0x1F;
    new_mode &= 0x1F;
    if (old_mode == new_mode) return;
    auto bank = [&](u32 mode) -> u32* {
        switch (mode) {
        case 0x11: return &bank_fiq_[5];
        case 0x12: return bank_irq_;
        case 0x13: return bank_svc_;
        case 0x17: return bank_abt_;
        case 0x1B: return bank_und_;
        default: return bank_usr_;
        }
    };
    if (old_mode == 0x11)
        for (int i = 0; i < 5; i++) {
            bank_fiq_[i] = cpu.r[8 + i];
            cpu.r[8 + i] = fiq_usr_[i];
        }
    u32* ob = bank(old_mode);
    ob[0] = cpu.r[13];
    ob[1] = cpu.r[14];
    u32* nb = bank(new_mode);
    cpu.r[13] = nb[0];
    cpu.r[14] = nb[1];
    if (new_mode == 0x11)
        for (int i = 0; i < 5; i++) {
            fiq_usr_[i] = cpu.r[8 + i];
            cpu.r[8 + i] = bank_fiq_[i];
        }
}

void RuntimeImpl::set_cpsr(u32 value, u32 mask) {
    const u32 old = cpsr();
    const u32 nv = (old & ~mask) | (value & mask);
    cpu.n = nv >> 31;
    cpu.z = (nv >> 30) & 1;
    cpu.c = (nv >> 29) & 1;
    cpu.v = (nv >> 28) & 1;
    cpu.q = (nv >> 27) & 1;
    swap_banks(old & 0x1F, nv & 0x1F);
    cpu.cpsr_ctrl = nv & 0xFF;
    if ((old & 0x80) && !(nv & 0x80)) cpu.next_event = 0;  // IRQs unmasked: check for pending ones
}

u32* RuntimeImpl::spsr_slot() {
    static u32 dummy;
    switch (cpu.cpsr_ctrl & 0x1F) {
    case 0x11: return &bank_fiq_[7];
    case 0x12: return &bank_irq_[2];
    case 0x13: return &bank_svc_[2];
    case 0x17: return &bank_abt_[2];
    case 0x1B: return &bank_und_[2];
    default: dummy = cpsr(); return &dummy;
    }
}

u32 RuntimeImpl::user_reg(u32 r) {
    const u32 mode = cpu.cpsr_ctrl & 0x1F;
    if (mode == 0x10 || mode == 0x1F) return cpu.r[r];
    if (r >= 13 && r <= 14) return bank_usr_[r - 13];
    if (mode == 0x11 && r >= 8 && r <= 12) return fiq_usr_[r - 8];
    return cpu.r[r];
}

void RuntimeImpl::set_user_reg(u32 r, u32 v) {
    const u32 mode = cpu.cpsr_ctrl & 0x1F;
    if (mode == 0x10 || mode == 0x1F)
        cpu.r[r] = v;
    else if (r >= 13 && r <= 14)
        bank_usr_[r - 13] = v;
    else if (mode == 0x11 && r >= 8 && r <= 12)
        fiq_usr_[r - 8] = v;
    else
        cpu.r[r] = v;
}

void RuntimeImpl::exception_return(u32 target) {
    fatal("exception return to %08x from mode %02x is not supported", target, cpu.cpsr_ctrl & 0x1F);
}

// ---------------------------------------------------------------------------------------------------------------
// Calls

bool RuntimeImpl::overlay_resident(const NtrOverlayInfo& ov) {
    for (u32 i = 0; i < ov.nprobes; i++)
        if (ntr_rd32(&cpu, ov.probe_addr[i]) != ov.probe_val[i]) return false;
    return true;
}

const NtrFuncEntry* RuntimeImpl::lookup(u32 target) {
    for (const NtrOverlayInfo* ov : interpreted_)
        if ((target & ~1u) - ov->base < ov->size && overlay_resident(*ov)) return nullptr;
    auto it = functions_.find(target);
    if (it == functions_.end()) return nullptr;
    const auto& cands = it->second;
    if (cands.size() == 1) {
        // A function of one overlay only: still only if that overlay is the one in memory. Overlays share run
        // addresses, so another one may be resident with real code there that the recompiler has no entry for; it is
        // then interpreted. (Dragon Quest IX: a call to 021d8e1c ran overlay 29's "function" there, which is data,
        // while another overlay of the 021d8a40 slot was loaded.)
        const NtrFuncEntry* e = cands[0];
        if (e->module >= NTR_MODULE_OVERLAY(0)) {
            const u32 id = e->module - NTR_MODULE_OVERLAY(0);
            if (id < overlays_by_id_.size() && overlays_by_id_[id] && !overlay_resident(*overlays_by_id_[id])) return nullptr;
        }
        return e;
    }
    // A resident overlay (or code region copied over static code) wins over the static module beneath it.
    const NtrFuncEntry* fixed = nullptr;
    for (const NtrFuncEntry* e : cands) {
        if (e->module < NTR_MODULE_OVERLAY(0)) {
            fixed = e;
            continue;
        }
        u32 id = e->module - NTR_MODULE_OVERLAY(0);
        if (id < overlays_by_id_.size() && overlays_by_id_[id] && overlay_resident(*overlays_by_id_[id])) return e;
    }
    return fixed;
}

void RuntimeImpl::call(u32 target) {
    if (is_token(target)) fatal("call to suspended-thread token %08x (lr %08x)", target, cpu.r[14]);
    const NtrFuncEntry* e = lookup(target);
    if (!e) {
        if (target == kBiosIrqReturn || target == kHleCallReturn)
            fatal("unbalanced return to %08x (sp %08x)", target, cpu.r[13]);
        if (!can_interpret(target)) {
            dump_state();
            fatal("no recompiled function at %08x (lr %08x, sp %08x)", target, cpu.r[14], cpu.r[13]);
        }
        interpret(target, cpu.r[14]);
        return;
    }
    if (options.trace_calls) log("call %08x\n", target);
    e->fn(&cpu);
}

namespace {
// Function entries recorded by generated code built with NTR_TRACE_ENTRY (fiber, address, lr, sp).
struct EntryRecord { u32 fiber, addr, lr, sp; };
EntryRecord g_entries[64];
u32 g_entry_pos = 0;
}  // namespace

void RuntimeImpl::dump_state() {
    log("thread %u, cpsr %08x, cycles %lld, frame %llu\n", current_fiber_, cpsr(), (long long)cpu.cycles, (unsigned long long)frames_);
    for (int i = 0; i < 16; i += 4)
        log("  r%-2d %08x  r%-2d %08x  r%-2d %08x  r%-2d %08x\n", i, cpu.r[i], i + 1, cpu.r[i + 1], i + 2, cpu.r[i + 2], i + 3, cpu.r[i + 3]);
    log("  banks: usr sp/lr %08x %08x  irq %08x %08x spsr %08x  svc %08x %08x spsr %08x\n", bank_usr_[0], bank_usr_[1],
        bank_irq_[0], bank_irq_[1], bank_irq_[2], bank_svc_[0], bank_svc_[1], bank_svc_[2]);
    u32 sp = cpu.r[13] & ~3u;
    for (int i = -8; i < 24; i += 4) {
        log("  [sp%+4d]", i * 4);
        for (int j = 0; j < 4; j++) log(" %08x", ntr_rd32(&cpu, sp + (i + j) * 4));
        log("\n");
    }
    if (g_entry_pos) {
        log("  last function entries (oldest first):\n");
        for (u32 i = g_entry_pos > 64 ? g_entry_pos - 64 : 0; i < g_entry_pos; i++) {
            const EntryRecord& e = g_entries[i % 64];
            log("    thread %u  %08x  lr %08x  sp %08x\n", e.fiber, e.addr, e.lr, e.sp);
        }
    }
}

void RuntimeImpl::jump(u32 target, u32 from, u32 entry_lr) {
    if (options.trace_calls) log("jump %08x -> %08x\n", from, target);
    // (one lookup: call() would repeat it — the interpreted-overlay scan, the hash lookup and the overlay residency
    // probes — for every computed jump. call()'s token check and trace line are kept.)
    if (const NtrFuncEntry* e = lookup(target)) {
        if (is_token(target)) fatal("call to suspended-thread token %08x (lr %08x)", target, cpu.r[14]);
        if (options.trace_calls) log("call %08x\n", target);
        e->fn(&cpu);
        return;
    }
    if (!can_interpret(target)) {
        dump_state();
        fatal("jump from %08x to %08x: no recompiled function there (lr %08x, sp %08x)", from, target, cpu.r[14], cpu.r[13]);
    }
    interpret(target, entry_lr);
}

bool RuntimeImpl::can_interpret(u32 target) const {
    // Guest code with no recompiled function: hand-written code reached through computed jumps and
    // continuation-style returns (the ITCM code that overlay 24 installs). Anywhere in RAM, ITCM or DTCM.
    const u32 a = target & ~1u;
    return a >= 0x01000000 && a < 0x03000000 && !is_token(a);
}

void RuntimeImpl::interpret(u32 target, u32 stop) {
    melonDS::ARMv5& arm = nds->ARM9;
    const u32 ctrl = cpu.cpsr_ctrl;
    const u32 stop_sp = cpu.r[13];
    stop &= ~1u;
    interp_calls_++;
    InterpStat& stat = interp_stats_[target];
    if (stat.calls++ == 0) log("interpreter: first entry at %08x (returns to %08x)\n", target, stop);
    const u64 steps_before = interp_steps_;
    if (options.trace_calls) log("interpret %08x until %08x\n", target, stop);

    auto load = [&](u32 pc) {
        for (int i = 0; i < 15; i++) arm.R[i] = cpu.r[i];
        // IRQs stay masked inside the interpreter; they are delivered by poll() through the HLE BIOS path.
        arm.CPSR = (cpsr() & ~0x20u) | 0x80;
        nds->ARM9Timestamp = u64(cpu.cycles);
        arm.Cycles = 0;
        arm.JumpTo(pc);
    };
    auto store = [&] {
        for (int i = 0; i < 15; i++) cpu.r[i] = arm.R[i];
        cpu.n = arm.CPSR >> 31 & 1;
        cpu.z = arm.CPSR >> 30 & 1;
        cpu.c = arm.CPSR >> 29 & 1;
        cpu.v = arm.CPSR >> 28 & 1;
        cpu.q = arm.CPSR >> 27 & 1;
        cpu.cpsr_ctrl = ctrl;
        cpu.cycles = int64_t(nds->ARM9Timestamp);
    };
    auto pc_of = [&] { return arm.R[15] - ((arm.CPSR & 0x20) ? 2 : 4); };

    load(target);
    const u32 stall = melonDS::CPUStop_DMA9 | melonDS::CPUStop_GXStall;
    for (;;) {
        const u32 pc = pc_of();
        if (pc == stop && arm.R[13] >= stop_sp) break;
        if ((arm.CPSR & 0x1F) != (ctrl & 0x1F) || pc >= 0xFFFF0000u) {
            store();
            dump_state();
            log("  cp15 control %08x, PU data rw %08x, regions:", arm.CP15Control, arm.PU_DataRW);
            for (u32 r : arm.PU_Region) log(" %08x", r);
            log("\n");
            fatal("interpreter left guest code at %08x (cpsr %08x), started at %08x", pc, arm.CPSR, target);
        }
        const u64 saved_target = nds->ARM9Target;
        nds->ARM9Target = nds->ARM9Timestamp + 1;
        arm.Execute<melonDS::CPUExecuteMode::Interpreter>();
        nds->ARM9Target = saved_target;
        interp_steps_++;
        if (arm.Halted) fatal("interpreted code halted the CPU at %08x", pc);
        if (int64_t(nds->ARM9Timestamp) >= cpu.next_event || (nds->CPUStop & stall)) {
            store();
            const u32 resume = pc_of() | ((arm.CPSR >> 5) & 1);
            poll();  // may run IRQ handlers and switch guest threads; `cpu` holds this thread's state again after
            load(resume);
        }
    }
    stat.steps += interp_steps_ - steps_before;  // unordered_map references stay valid across inserts
    store();
}

void RuntimeImpl::call_guest(u32 target) {
    const u32 lr = cpu.r[14];
    cpu.r[14] = kHleCallReturn;
    fibers_[current_fiber_].hle_depth++;
    call(target);
    fibers_[current_fiber_].hle_depth--;
    cpu.r[14] = lr;
}

// ---------------------------------------------------------------------------------------------------------------
// Guest threads

void RuntimeImpl::fiber_main(void* arg) {
    RuntimeImpl* self = static_cast<RuntimeImpl*>(arg);
    self->cleanup_dead_fibers();
    const u32 pc = self->fibers_[self->current_fiber_].start_pc;
    if (self->resume_pcs_.count(pc)) {  // a thread of a loaded save state, in the middle of a function
        self->interpret_resume(pc);
        fatal("resumed thread at %08x returned", pc);
    }
    const u32 lr = self->cpu.r[14];
    if (self->options.trace_threads)
        log("thread %u starts at %08x (lr %08x, sp %08x, cpsr %08x)\n", self->current_fiber_, pc, lr, self->cpu.r[13], self->cpsr());
    self->call(pc);
    if (self->options.trace_threads) log("thread %u returned to %08x\n", self->current_fiber_, lr);
    // The thread function returned to its initial LR (OS_ExitThread for NitroSDK threads).
    self->call(lr);
    fatal("guest thread started at %08x ran past its exit function %08x", pc, lr);
}

void RuntimeImpl::resume_at(u32 pc) {
    u32 k;
    if (is_token(pc & ~1u)) {
        k = ((pc & ~1u) - kFiberTokenBase) / 4;
        if (k == current_fiber_) {
            fibers_[k].saved = false;
            return;
        }
        if (k >= fibers_.size() || !fibers_[k].alive) fatal("resume of a dead guest thread (token %08x)", pc);
    } else {
        k = u32(fibers_.size());
        fibers_.push_back({fiber_create(1u << 20, &RuntimeImpl::fiber_main, this), pc, true, false});
    }
    const u32 prev = current_fiber_;
    if (!fibers_[prev].saved) fibers_[prev].alive = false;  // nothing can resume it any more
    if (options.trace_threads)
        log("switch thread %u -> %u (%s%08x)%s\n", prev, k, is_token(pc & ~1u) ? "resume " : "new at ", pc,
            fibers_[prev].alive ? "" : ", previous one ended");
    current_fiber_ = k;
    fibers_[k].saved = false;
    fiber_switch(fibers_[prev].fiber, fibers_[k].fiber);
    cleanup_dead_fibers();
}

void RuntimeImpl::discard_token(u32 pc) {
    if (!is_token(pc & ~1u)) return;
    u32 k = ((pc & ~1u) - kFiberTokenBase) / 4;
    if (k < fibers_.size() && k != current_fiber_) fibers_[k].alive = false;
    cleanup_dead_fibers();
}

void RuntimeImpl::cleanup_dead_fibers() {
    for (u32 i = 0; i < fibers_.size(); i++) {
        GuestFiber& f = fibers_[i];
        if (!f.alive && f.fiber && i != current_fiber_) {
            fiber_destroy(f.fiber);
            f.fiber = nullptr;
        }
    }
}

int RuntimeImpl::run() {
    root_fiber_ = fiber_init_thread();
    fibers_[0].fiber = fiber_create(1u << 20, &RuntimeImpl::fiber_main, this);
    current_fiber_ = 0;
    fiber_switch(root_fiber_, fibers_[0].fiber);
    // Back here to quit, or to load a save state (end_frame): on this stack, as every guest thread's is replaced.
    while (!quit_ && load_pending_) {
        load_pending_ = false;
        std::string error;
        const bool ok = load_state_now(error);
        if (!ok) log("state: not loaded: %s\n", error.c_str());
        host.on_state_loaded(ok, error);
        fiber_switch(root_fiber_, fibers_[current_fiber_].fiber);  // the loaded state's first thread, or the same one
    }
    return exit_code_;
}

void RuntimeImpl::set_buttons(uint32_t held, uint32_t pressed) {
    buttons_ = held;
    presses_ |= pressed;
}

void RuntimeImpl::set_video(const VideoSettings& settings) {
    pending_video_ = settings;
    video_dirty_ = true;
}

void RuntimeImpl::set_fast_cart(bool on) {
    melonDS::FfccFastCart = on;  // (read when a transfer starts)
}

// The ARM9 clock as melonDS's shift from the system clock (33 MHz): 1 is the DS's 67 MHz. Timestamps are converted as
// melonDS does when the DSi changes its clock.
void RuntimeImpl::apply_cpu_speed(int multiplier) {
    melonDS::NDS& n = *nds;
    const u32 shift = multiplier >= 4 ? 3 : multiplier >= 2 ? 2 : 1;
    if (shift == n.ARM9ClockShift) return;
    n.ARM9Timestamp = (n.ARM9Timestamp >> n.ARM9ClockShift) << shift;
    n.ARM9Target = (n.ARM9Target >> n.ARM9ClockShift) << shift;
    n.ARM9ClockShift = shift;
    n.ARM9.UpdateRegionTimings(0x00000, 0x100000);  // (the interpreter's memory timings, in ARM9 cycles)
    log("cpu: ARM9 at %d times the DS's clock\n", 1 << (shift - 1));
    cpu.cycles = int64_t(n.ARM9Timestamp);
    cpu.next_event = int64_t(n.ARM9Target);
}

// Whether the compute renderer can run: desktop OpenGL 4.3, or on the phone OpenGL ES 3.1+ with its compute functions
// (the shaders are made GLSL ES by third_party/gles_compute_fixes.cmake). Logged once.
static bool compute_available() {
#ifdef __SWITCH__
    return false;  // (Switch: no OpenGL renderer — the software renderer only — so the compute renderer can never run)
#else
#ifdef __ANDROID__
    static int ok = -1;
    if (ok < 0) {
        GLint major = 0, minor = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        const bool es31 = major > 3 || (major == 3 && minor >= 1);
        ok = es31 && glDispatchCompute && glDispatchComputeIndirect && glBindImageTexture && glMemoryBarrier && glTexBuffer;
        log("video: OpenGL ES %d.%d: the compute renderer is %s\n", int(major), int(minor), ok ? "available" : "not available");
    }
    return ok != 0;
#else
    return GLAD_GL_VERSION_4_3 != 0;
#endif
#endif
}

// Switches melonDS's renderer (between frames). Falls back to OpenGL when the context lacks compute shaders, and to
// opt12: the presenter thread waits the deko frame fence for the slot it was handed (Frame::fb_slot).
void RuntimeImpl::wait_frame_fence(int slot) {
    if (!nds || slot < 0) return;
#ifdef __SWITCH__
    melonDS::NDS& n = *nds;
    if (auto* deko = dynamic_cast<DekoRenderer*>(&n.GetRenderer())) deko->WaitPresentSlot(slot);
#else
    (void)slot;
#endif
}

// Software when there is no usable context at all.
void RuntimeImpl::apply_video(VideoSettings s) {
    melonDS::NDS& n = *nds;
    s.scale = std::clamp(s.scale, 1, 16);
#ifdef __SWITCH__
    // (Switch: the OpenGL renderers are not built — no dynamic loading under libnx — so the software renderer
    // is the only one. Forcing it here keeps the GL paths below, and their glad/GLRenderer references, out of
    // the Switch link entirely. Deko is the exception: the deko3d GPU-slot backend, which runs on its own
    // device rather than the presenter's GL context.)
    if (s.renderer != Renderer::Software && s.renderer != Renderer::Deko) {
        log("video: Switch build: the software renderer only, using it\n");
        s.renderer = Renderer::Software;
    }
#else
    if (s.renderer != Renderer::Software && !glEnable) {
        log("video: no OpenGL context, using the software renderer\n");
        s.renderer = Renderer::Software;
    }
    if (s.renderer == Renderer::Compute && !compute_available()) {
        log("video: the compute renderer cannot run here (it needs OpenGL 4.3, or OpenGL ES 3.1), using OpenGL\n");
        s.renderer = Renderer::OpenGL;
    }
#endif
    // (The widescreen picture is made by the OpenGL and compute renderers only.)
#ifndef __SWITCH__  // (FfccComputeOutputWidth lives in GPU3D_Compute.cpp, not built on Switch)
    if (s.renderer != Renderer::Compute) melonDS::FfccComputeOutputWidth = 0;
#endif
    if (s.renderer == Renderer::Software || s.renderer == Renderer::Deko) s.wide_extra = 0;  // (Deko is 1x in Phase 1: no widescreen until Phase 2)
    s.wide_extra = std::clamp(s.wide_extra, 0, 256);
    melonDS::FfccWideExtra = s.wide_extra;
    melonDS::FfccStableUV = s.stable_textures;
    // (texture smoothing: the OpenGL renderer's 3D shader, and deko3d's port of it on Switch)
    melonDS::FfccSmoothTex = s.renderer == Renderer::OpenGL || s.renderer == Renderer::Deko ? int(s.texture_smoothing) : 0;
    s.hud_scale = std::clamp(s.hud_scale, 50, 200);
    melonDS::FfccHudEdges = s.hud_edges && s.wide_extra;
    melonDS::FfccHudScale = s.hud_scale;
#ifndef __SWITCH__  // (FfccHudSides lives in GPU2D_OpenGL.cpp, not built on Switch; the software renderer has no HUD moves)
    melonDS::FfccHudSides = s.hud_sides && melonDS::FfccHudEdges;
    melonDS::FfccHudProfile = (s.hud_profile.menu_bar_right ? 1 : 0) | (s.hud_profile.hanging_from_top ? 2 : 0) |
                              (s.hud_profile.hearts_top_left ? 4 : 0);
#endif
    melonDS::FfccWideFollowScene = s.wide_follow_scene;
    // (A new width needs the renderer's textures made again: a new renderer does that.)
#ifdef __SWITCH__
    // (deko3d: its targets are made at one scale, so a new scale is a new renderer, as a new width is.)
    if (s.renderer == Renderer::Deko) s.scale = std::clamp(s.scale, 1, int(DekoRenderer::kMaxScale));
    const bool deko_rescale = s.renderer == Renderer::Deko && video_applied_ && s.scale != video_.scale;
    g_deko_diag = s.deko_diag;
#else
    const bool deko_rescale = false;
#endif
    if (!video_applied_ || s.renderer != video_.renderer || s.wide_extra != video_.wide_extra || deko_rescale) {
        if (s.renderer == Renderer::Software)
            n.SetRenderer(std::make_unique<melonDS::SoftRenderer>(n));
#ifdef __SWITCH__
        // (Slice 0: the Deko arm is permanent, not build-gated. NOTE on the guard: the design's
        // `#ifdef PH_SWITCH` is a CMake cache variable, never a C++ define in this fork — __SWITCH__
        // is the compiler-defined Switch guard (the spike's own note).)
        else if (s.renderer == Renderer::Deko)
            n.SetRenderer(std::make_unique<DekoRenderer>(n, s.scale));
#endif
#ifndef __SWITCH__
        else
            n.SetRenderer(std::make_unique<melonDS::GLRenderer>(n, s.renderer == Renderer::Compute));
        if (s.renderer != Renderer::Software && !dynamic_cast<melonDS::GLRenderer*>(&n.GetRenderer())) {
            log("video: the %s renderer failed to start, using the software renderer\n", renderer_name(s.renderer));
            s.renderer = Renderer::Software;
        }
#endif
#ifdef __SWITCH__
        // (The core's SetRenderer falls back to SoftRenderer on its own if DekoRenderer::Init()
        // fails (melonDS GPU.cpp SetRenderer), but it does not tell apply_video — the same check
        // the GL path above already has, so the menu/settings never claim Deko while software runs.)
        if (s.renderer == Renderer::Deko && dynamic_cast<DekoRenderer*>(&n.GetRenderer()) == nullptr) {
            log("video: the deko3d renderer failed to start, using the software renderer\n");
            s.renderer = Renderer::Software;
        }
#endif
    }
    melonDS::RendererSettings rs{s.scale, s.threaded, s.hires_coordinates, s.better_polygons};
    n.GetRenderer().SetRenderSettings(rs);
    int current = 0, count = 0;
    while (n.GetRenderer().NeedsShaderCompile()) n.GetRenderer().ShaderCompileStep(current, count);
    if (s.renderer == Renderer::Software) s.scale = 1;  // (deko3d keeps its scale: its frames are that size)
    s.display_rate = s.display_rate && s.interpolate && s.renderer != Renderer::Software;
    if (s.interpolate && !gx_) gx_ = std::make_unique<gx::Streams>(n.GPU.GPU3D);
    if (gx_) {
        gx_->interpolate = s.interpolate && !s.display_rate && !options.gx_check;
        gx_->display_rate = s.display_rate && !options.gx_check;
    }
#ifdef __SWITCH__
    // (opt12: the presenter-thread gate lives on the live deko renderer, whichever apply created it.)
    if (auto* deko = dynamic_cast<DekoRenderer*>(&n.GetRenderer())) {
        deko->set_present_thread(s.present_thread);
        deko->set_render_split(s.render_split);  // (opt16 instrument gate, same route)
        deko->set_gpu2d_split(options.gpu2d_split);  // (opt17 instrument gate, same route)
    }
    if (s.present_thread) log("video: presenter thread on: the deko fence wait moves to the presenter thread\n");
#endif
    video_ = s;
    video_applied_ = true;
    log("video: %s renderer, %dx (%dx%d per screen)%s\n", renderer_name(s.renderer), s.scale,
        (256 + 2 * s.wide_extra) * s.scale, 192 * s.scale,
        s.display_rate  ? ", 3D interpolated to the display's refresh rate"
        : s.interpolate ? ", 3D interpolated to 60 fps"
                        : "");
}

unsigned RuntimeImpl::render_between(double x) {
#ifdef __SWITCH__
    (void)x;
    return 0;  // (Switch: display_rate is always off with the software renderer, so this is never reached)
#else
    if (!gx_ || !gx_->display_rate) return 0;
    auto* gl = dynamic_cast<melonDS::GLRenderer*>(&nds->GetRenderer());
    if (!gl) return 0;
    if (!between_) between_ = std::make_unique<GlBetween>();
    return gx_->render_between(x, [&] { return between_->render(*gl); });
#endif
}

const char* renderer_name(Renderer r) {
    switch (r) {
    case Renderer::Software: return "software";
    case Renderer::OpenGL: return "OpenGL";
    case Renderer::Compute: return "compute";
    case Renderer::Deko: return "deko3d";
    }
    return "?";
}
void RuntimeImpl::touch(int x, int y) {
    touch_x_ = std::clamp(x, 0, 255);
    touch_y_ = std::clamp(y, 0, 191);
}
void RuntimeImpl::release_touch() { touch_x_ = touch_y_ = -1; }

uint32_t RuntimeImpl::peek32(uint32_t a) const {
    const size_t page = a >> 12;
    if (page >= read_pages_.size() || !read_pages_[page]) return 0;
    u32 v;
    std::memcpy(&v, read_pages_[page] + (a & 0xFFCu), 4);
    return v;
}

// ---------------------------------------------------------------------------------------------------------------
// Coprocessor

u32 RuntimeImpl::mrc(u32 cp, u32 op1, u32 crn, u32 crm, u32 op2) {
    if (cp != 15) fatal("mrc p%u", cp);
    return nds->ARM9.CP15Read((crn << 8) | (crm << 4) | op2);
}

void RuntimeImpl::mcr(u32 cp, u32 op1, u32 crn, u32 crm, u32 op2, u32 v) {
    if (cp != 15) fatal("mcr p%u", cp);
    const u32 id = (crn << 8) | (crm << 4) | op2;
    if (id == 0x704 || id == 0x782) {  // wait for interrupt
        halt(true);
        return;
    }
    nds->ARM9.CP15Write(id, v);
    if (id == 0x100 || id == 0x910 || id == 0x911) map_pages();
}

}  // namespace ntr

// ---------------------------------------------------------------------------------------------------------------
// C services called by recompiled code (ntr/recomp.h)

using namespace ntr;

extern "C" {

void ntr_trace_enter(NtrCpu* c, uint32_t addr) {
    g_entries[g_entry_pos++ % 64] = {(rt(c).current_token() - kFiberTokenBase) >> 2, addr, c->r[14], c->r[13]};
    rt(c).note_entry(addr);
}

uint32_t ntr_read32_slow(NtrCpu* c, uint32_t a) { return rt(c).bus_read32(a); }
uint32_t ntr_read16_slow(NtrCpu* c, uint32_t a) { return rt(c).bus_read16(a); }
uint32_t ntr_read8_slow(NtrCpu* c, uint32_t a) { return rt(c).bus_read8(a); }
void ntr_write32_slow(NtrCpu* c, uint32_t a, uint32_t v) { rt(c).bus_write32(a, v); }
void ntr_write16_slow(NtrCpu* c, uint32_t a, uint32_t v) { rt(c).bus_write16(a, v); }
void ntr_write8_slow(NtrCpu* c, uint32_t a, uint32_t v) { rt(c).bus_write8(a, v); }

void ntr_call(NtrCpu* c, uint32_t target) { rt(c).call(target); }
void ntr_jump(NtrCpu* c, uint32_t target, uint32_t from, uint32_t entry_lr) { rt(c).jump(target, from, entry_lr); }
void ntr_swi(NtrCpu* c, uint32_t number, uint32_t pc) { rt(c).swi(number, pc); }
void ntr_poll(NtrCpu* c) { rt(c).poll(); }
uint32_t ntr_get_spsr(NtrCpu* c) { return *rt(c).spsr_slot(); }
void ntr_set_cpsr(NtrCpu* c, uint32_t value, uint32_t mask) { rt(c).set_cpsr(value, mask); }
void ntr_set_spsr(NtrCpu* c, uint32_t value, uint32_t mask) {
    uint32_t* s = rt(c).spsr_slot();
    *s = (*s & ~mask) | (value & mask);
}
void ntr_exception_return(NtrCpu* c, uint32_t target) { rt(c).exception_return(target); }
uint32_t ntr_get_user_reg(NtrCpu* c, uint32_t r) { return rt(c).user_reg(r); }
void ntr_set_user_reg(NtrCpu* c, uint32_t r, uint32_t v) { rt(c).set_user_reg(r, v); }
uint32_t ntr_mrc(NtrCpu* c, uint32_t cp, uint32_t op1, uint32_t crn, uint32_t crm, uint32_t op2) {
    return rt(c).mrc(cp, op1, crn, crm, op2);
}
void ntr_mcr(NtrCpu* c, uint32_t cp, uint32_t op1, uint32_t crn, uint32_t crm, uint32_t op2, uint32_t v) {
    rt(c).mcr(cp, op1, crn, crm, op2, v);
}
void ntr_undefined(NtrCpu* c, uint32_t pc, uint32_t opcode) { fatal("undefined instruction %08x at %08x", opcode, pc); }
void ntr_bad_jump(NtrCpu* c, uint32_t pc, uint32_t target) { fatal("jump table at %08x: unexpected target %08x", pc, target); }
void ntr_unimplemented(NtrCpu* c, uint32_t addr) {
    fatal("function %08x is not recompiled (DS Protect or a missing hook), lr %08x", addr, c->r[14]);
}

void ntr_fill_host_api(NtrHostApi* api) {
    *api = NtrHostApi{};
    api->abi = NTR_ABI_VERSION;
    api->size = sizeof(NtrHostApi);
#define NTR_FILL_SERVICE(ret, name, args) api->name = ntr_##name;
    NTR_RUNTIME_SERVICES(NTR_FILL_SERVICE)
#undef NTR_FILL_SERVICE
}

}  // extern "C"
