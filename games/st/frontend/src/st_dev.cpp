// Spirit Tracks's side of the shared developer menu (dev_menu.hpp): the read-only inspector (plan Phase 2). It reads,
// once a frame and only in developer mode, where Link is (scene, room, spawn, on foot or on the train), his hearts and
// inventory, the songs and the overlays loaded, and shows them on the debug overlay; it keeps the game's flag words for
// the flag diff (which bit an item, an event or a track sets); and a hook logs each scene change the game asks for.
// It writes nothing. Its addresses and offsets come from zeldaret/st (st_hooks.hpp) and are checked here, live: what
// the checks find goes in ST-PORT.md ("Developer inspector"). No warps yet: they come once these are settled.
#include "dev_menu.hpp"
#include "game.hpp"
#include "st_actions.hpp"
#include "st_hooks.hpp"
#include "st_scenes.hpp"

#include <array>
#include <atomic>
#include <cstdio>
#include <mutex>

#include "ntr/recomp.h"

namespace st {
namespace {

std::atomic<bool> g_on{false};  // developer mode (set_on)

// The last scene change the game asked for (st_dev_warp_request), for the overlay:
// scene | room << 16 | spawn << 24 | cutscene << 32 | 1 << 40 (0: none yet).
std::atomic<uint64_t> g_request{0};

bool in_ram(uint32_t p) { return p - 0x02000000u < 0x00400000u; }  // (main RAM: where the game's objects are)

// The flag words the flag diff compares, by group.
struct Flags {
    std::array<uint32_t, 2> items{};   // Inventory::mFlags: the items owned and collected
    std::array<uint32_t, 32> story{};  // data_027e09b8 +0x14: the adventure flags
    std::array<uint32_t, 4> tracks{};  // the spirit track flags (+0x30) and the track flags [3] (+0x38)
    std::array<uint32_t, 3> misc{};    // MiscAdvManager: songs (+0x8C), letters read (+0x84), stamps (+0x88)
    bool have_items = false, have_story = false, have_tracks = false, have_misc = false;
};

// What frame() read.
struct Seen {
    bool scene_ok = false;
    int scene = -1, room = -1, spawn = -1, cs = 0;
    bool player_ok = false;
    int health = 0, health_max = 0;
    bool train = false, land = false;
    bool inventory_ok = false;
    uint32_t equipped = 0;
    int rupees = 0, tears = 0, keys = 0, arrows = 0, bombs = 0, potion1 = 0, potion2 = 0;
    std::array<uint32_t, actions::kOverlaySlots> overlays{};
    std::array<int32_t, 3> land_pos{}, train_pos{};  // (fx32; the offsets still to check)
    Flags flags;
};

class DevAdapter final : public ntr::dev::Adapter {
public:
    void set_on(bool on) override { g_on = on; }

    void frame(const std::function<uint32_t(uint32_t)>& peek32) override {
        if (!g_on.load(std::memory_order_relaxed)) return;
        const auto rd8 = [&](uint32_t a) { return (peek32(a & ~3u) >> ((a & 3u) * 8)) & 0xFFu; };
        const auto rd16 = [&](uint32_t a) { return (peek32(a & ~3u) >> ((a & 2u) * 8)) & 0xFFFFu; };
        Seen s;
        // Where: the current EntranceInfo (UnkStruct_027e09a4 +0x00).
        if (const uint32_t p = peek32(kSceneState); in_ram(p)) {
            s.scene_ok = true;
            s.scene = int32_t(peek32(p));
            s.room = int(rd8(p + 0x0A));
            s.spawn = int(rd8(p + 0x0B));
            s.cs = int(rd8(p + 0x0C));
        }
        // Link: hearts, on the train or on foot, and the inventory (UnkStruct_027e0ce0, ItemManager's Inventory).
        if (const uint32_t p = peek32(kPlayerState); in_ram(p)) {
            s.player_ok = true;
            s.health = int(rd8(p + 0x00));
            s.health_max = int(rd8(p + 0x01));
            s.train = peek32(p + 0x38) != 0;
            s.land = peek32(p + 0x40) != 0;
            if (const uint32_t inv = peek32(p + 0x28); in_ram(inv)) {
                s.inventory_ok = true;
                s.equipped = peek32(inv + 0x00);
                s.flags.items = {peek32(inv + 0x08), peek32(inv + 0x0C)};
                s.flags.have_items = true;
                s.rupees = int(rd16(inv + 0x10));
                s.tears = int(rd8(inv + 0x16));
                s.keys = int(rd8(inv + 0x17));
                s.arrows = int(rd8(inv + 0x1A));
                s.bombs = int(rd8(inv + 0x1B));
                s.potion1 = int(rd8(inv + 0x1C));
                s.potion2 = int(rd8(inv + 0x1D));
            }
            if (const uint32_t t = peek32(p + 0x34); in_ram(t)) {
                s.flags.tracks = {peek32(t + 0x30), peek32(t + 0x38), peek32(t + 0x3C), peek32(t + 0x40)};
                s.flags.have_tracks = true;
            }
        }
        if (const uint32_t p = peek32(kAdventure); in_ram(p)) {
            for (size_t i = 0; i < s.flags.story.size(); i++) s.flags.story[i] = peek32(p + 0x14 + 4 * uint32_t(i));
            s.flags.have_story = true;
        }
        if (const uint32_t p = peek32(addresses().misc_adv_manager); in_ram(p)) {
            s.flags.misc = {rd16(p + 0x8C), peek32(p + 0x84), peek32(p + 0x88)};
            s.flags.have_misc = true;
        }
        for (int i = 0; i < actions::kOverlaySlots; i++)
            s.overlays[size_t(i)] = peek32(addresses().overlay_manager + 4u * uint32_t(i));
        // Link's position (data_027e0478: on foot at 0x027E05CC, the train at 0x027E0494; from the headers' sizes only).
        for (uint32_t i = 0; i < 3; i++) {
            s.land_pos[i] = int32_t(peek32(0x027E05CCu + 4 * i));
            s.train_pos[i] = int32_t(peek32(0x027E0494u + 4 * i));
        }
        std::lock_guard<std::mutex> lock(mutex_);
        seen_ = s;
    }

    ntr::dev::Where where() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!seen_.scene_ok) return {};
        return {seen_.scene, seen_.room};
    }

    void overlay_lines(std::vector<std::string>& out) const override {
        Seen s;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            s = seen_;
        }
        char line[200];
        if (s.scene_ok) {
            std::snprintf(line, sizeof line, "scene %d %s  room %d  spawn %d%s  %s", s.scene, scene_name(s.scene), s.room,
                          s.spawn, s.cs ? "  cutscene" : "", s.train ? "Train" : s.land ? "On foot" : "-");
            out.push_back(line);
        } else {
            out.push_back("scene: none (title or file select)");
        }
        if (s.player_ok) {
            std::snprintf(line, sizeof line, "health %d / %d", s.health, s.health_max);
            std::string l = line;
            if (s.inventory_ok) {
                std::snprintf(line, sizeof line, "  rupees %d  keys %d  tears %d", s.rupees, s.keys, s.tears);
                l += line;
            }
            out.push_back(l);
        }
        if (s.inventory_ok) {
            std::snprintf(line, sizeof line, "arrows %d  bombs %d  potions %d %d  item %u  items %08X %08X", s.arrows,
                          s.bombs, s.potion1, s.potion2, unsigned(s.equipped), unsigned(s.flags.items[0]),
                          unsigned(s.flags.items[1]));
            out.push_back(line);
        }
        if (s.flags.have_misc) {
            std::snprintf(line, sizeof line, "songs %04X  tracks %08X %08X %08X %08X", unsigned(s.flags.misc[0]),
                          unsigned(s.flags.tracks[0]), unsigned(s.flags.tracks[1]), unsigned(s.flags.tracks[2]),
                          unsigned(s.flags.tracks[3]));
            out.push_back(line);
        }
        std::string ov = "overlays";
        for (int i = 0; i < actions::kOverlaySlots; i++) {
            const uint32_t v = s.overlays[size_t(i)];
            if (v == 0xFFFFFFFFu) continue;
            ov += " " + std::to_string(i) + ":" + std::to_string(int32_t(v));
        }
        out.push_back(ov);
        const auto fx = [](int32_t v) { return double(v) / 4096.0; };
        std::snprintf(line, sizeof line, "pos foot %.1f %.1f %.1f  train %.1f %.1f %.1f (unchecked)", fx(s.land_pos[0]),
                      fx(s.land_pos[1]), fx(s.land_pos[2]), fx(s.train_pos[0]), fx(s.train_pos[1]), fx(s.train_pos[2]));
        out.push_back(line);
        if (const uint64_t r = g_request.load(); r) {
            const int scene = int(r & 0xFFFF);
            std::snprintf(line, sizeof line, "last change asked: scene %d %s  room %d  spawn %d%s", scene,
                          scene_name(scene), int((r >> 16) & 0xFF), int((r >> 24) & 0xFF),
                          (r >> 32) & 1 ? "  cutscene" : "");
            out.push_back(line);
        }
    }

    bool has_flag_diff() const override { return true; }

    void flag_snapshot() override {
        std::lock_guard<std::mutex> lock(mutex_);
        snapshot_ = seen_.flags;
        have_snapshot_ = true;
    }

    std::vector<std::string> flag_compare() override {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> out;
        if (!have_snapshot_) {
            std::fprintf(stderr, "dev: flag diff: no snapshot yet (Snapshot first)\n");
            return out;
        }
        const Flags& a = snapshot_;
        const Flags& b = seen_.flags;
        // Each changed bit: "story[3] bit 17 (flag 113): 0 -> 1".
        const auto words = [&](const char* group, const uint32_t* x, const uint32_t* y, size_t n, bool numbered) {
            for (size_t w = 0; w < n; w++) {
                const uint32_t changed = x[w] ^ y[w];
                for (int bit = 0; bit < 32; bit++) {
                    if (!(changed >> bit & 1u)) continue;
                    char line[120];
                    const unsigned from = x[w] >> bit & 1u, to = y[w] >> bit & 1u;
                    if (numbered)
                        std::snprintf(line, sizeof line, "%s[%zu] bit %d (flag %zu): %u -> %u", group, w, bit,
                                      w * 32 + size_t(bit), from, to);
                    else
                        std::snprintf(line, sizeof line, "%s[%zu] bit %d: %u -> %u", group, w, bit, from, to);
                    out.push_back(line);
                }
            }
        };
        if (a.have_items && b.have_items) words("items", a.items.data(), b.items.data(), a.items.size(), true);
        if (a.have_story && b.have_story) words("story", a.story.data(), b.story.data(), a.story.size(), true);
        if (a.have_tracks && b.have_tracks) words("tracks", a.tracks.data(), b.tracks.data(), a.tracks.size(), false);
        if (a.have_misc && b.have_misc) {
            words("songs", &a.misc[0], &b.misc[0], 1, false);
            words("letters_read", &a.misc[1], &b.misc[1], 1, false);
            words("stamps", &a.misc[2], &b.misc[2], 1, false);
        }
        // Which groups were compared (both copies read), so "0 bits changed" is told apart from "nothing could be read".
        std::string groups;
        const auto group = [&](const char* name, bool x, bool y) {
            groups += std::string(groups.empty() ? "" : ", ") + name + (x && y ? "" : " (not readable)");
        };
        group("items", a.have_items, b.have_items);
        group("story", a.have_story, b.have_story);
        group("tracks", a.have_tracks, b.have_tracks);
        group("songs/letters/stamps", a.have_misc, b.have_misc);
        std::fprintf(stderr, "dev: flag diff compared: %s\n", groups.c_str());
        return out;
    }

private:
    mutable std::mutex mutex_;
    Seen seen_;
    Flags snapshot_;
    bool have_snapshot_ = false;
};

}  // namespace
}  // namespace st

// Hook (hooks.txt, before func_ov000_02070a9c): a scene change the game asks for. Logs its registers and, where r0
// or r1 points into RAM, the EntranceInfo there (scene s32 +0, room +0x0A, spawn +0x0B, cutscene +0x0C), to settle
// which argument is the destination (plan G1). Reads only; nothing outside developer mode.
extern "C" void st_dev_warp_request(NtrCpu* c) {
    if (!st::g_on.load(std::memory_order_relaxed)) return;
    const uint32_t r0 = c->r[0], r1 = c->r[1];
    std::fprintf(stderr, "dev: scene change asked: r0 %08X r1 %08X lr %08X\n", unsigned(r0), unsigned(r1),
                 unsigned(c->r[14]));
    for (const uint32_t p : {r0, r1}) {
        if (!st::in_ram(p)) continue;
        const int scene = int32_t(ntr_rd32(c, p));
        const int room = int(ntr_rd8(c, p + 0x0A)), spawn = int(ntr_rd8(c, p + 0x0B)), cs = int(ntr_rd8(c, p + 0x0C));
        std::fprintf(stderr, "dev:   at %08X: scene %d %s  room %d  spawn %d  cutscene %d\n", unsigned(p), scene,
                     st::scene_name(scene), room, spawn, cs);
        if (p == r1 && scene >= 0 && scene < st::kSceneCount)
            st::g_request = uint64_t(uint32_t(scene) & 0xFFFF) | uint64_t(room & 0xFF) << 16 |
                            uint64_t(spawn & 0xFF) << 24 | uint64_t(cs ? 1 : 0) << 32 | uint64_t(1) << 40;
    }
}

namespace ntr::game {

ntr::dev::Adapter* dev_tools() {
    static st::DevAdapter adapter;
    return &adapter;
}

}  // namespace ntr::game
