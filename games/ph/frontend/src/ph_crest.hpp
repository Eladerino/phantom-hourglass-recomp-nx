// The Temple of the Ocean King's crest door (course 37, map 8): the player opens the Sea Chart on the touch screen
// (the Southwestern one) and closes the DS, and the crest on the top screen is stamped onto the chart. Done here for
// them: in that room, the moment the Sea Chart comes up, the lid is closed and opened once (ntr::pulse_lid_close).
// Header only (tests/test_crest.cpp).
//
// What the game shows, from RAM (found by comparing save states in that room: playing, the floor map down, the Sea
// Chart down):
// - gGame + 0xF0 (DTCM 0x027E0708, both releases): its low half is 6 while playing, 9 with a map on the touch screen
//   (the floor map or the Sea Chart).
// - A 2D layer slot in the main binary's bss that only the Sea Chart's screen uses: 1 while it is up, else 0
//   (USA 0x02066E80; Europe's bss is 0x60 further on).
#pragma once

#include <cstdint>

namespace ph::crest {

constexpr int kTempleCourse = 37;  // dngn_main
constexpr int kCrestMap = 8;       // the crest door's floor
constexpr uint32_t kGameScreen = 0x027E0708u;
constexpr uint32_t kMapScreen = 9;
constexpr uint32_t kChartLayerUsa = 0x02066E80u, kChartLayerEur = 0x02066EE0u;

struct Seen {
    int course = -1, map = -1;
    uint32_t game_screen = 0;  // gGame + 0xF0
    uint32_t chart_layer = 0;  // the Sea Chart's layer slot
};

inline bool chart_at_crest(const Seen& s) {
    return s.course == kTempleCourse && s.map == kCrestMap && (s.game_screen & 0xFFFFu) == kMapScreen &&
           s.chart_layer == 1;
}

// Once a frame: true on the frame the Sea Chart comes up at the crest door (then not again until it has gone).
class AutoLid {
public:
    bool step(const Seen& s) {
        const bool now = chart_at_crest(s);
        const bool fire = now && !was_;
        was_ = now;
        return fire;
    }

private:
    bool was_ = false;
};

template <class Peek32>
Seen read(Peek32&& peek32, int course, int map, bool europe) {
    Seen s;
    s.course = course, s.map = map;
    if (course != kTempleCourse || map != kCrestMap) return s;  // (nothing else is read anywhere else)
    s.game_screen = peek32(kGameScreen);
    s.chart_layer = peek32(europe ? kChartLayerEur : kChartLayerUsa);
    return s;
}

}  // namespace ph::crest
