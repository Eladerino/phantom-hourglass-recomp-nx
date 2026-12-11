// The Temple of the Ocean King's crest door (course 37, map 8): the player opens the Sea Chart on the touch screen
// (the Southwestern one) and closes the DS, and the crest on the top screen is stamped onto the chart. Done here for
// them: in that room, once a sea chart opened from the Sea Chart's four-quadrant overview is fully in view (kSettleFrames
// after it opens, past its zoom), the lid is closed for kLidFrames and opened once (ntr::pulse_lid_close). Closing on the overview itself stamps nothing (seen on a phone), so it waits
// for the chart. A quadrant other than the Southwestern one gets a harmless close (the DS sleeps and wakes); going back
// to the overview and opening the Southwestern chart closes it again.
// Header only (tests/test_crest.cpp).
//
// What the game shows, from RAM (found by comparing save states in that room: playing, the floor map down, the Sea
// Chart's overview down, the Southwestern chart down, an island's map down):
// - gGame + 0xF0 (DTCM 0x027E0708, both releases): its low half is 6 while playing, 9 with a map on the touch screen
//   (the floor map or the Sea Chart).
// - The Sea Chart's view, in the main binary's bss: 1 on the four-quadrant overview, 2 with a sea chart opened from it,
//   0 otherwise (an island's map too) (USA 0x020679D8; Europe's bss is 0x60 further on, not yet checked on a Europe
//   game).
#pragma once

#include <cstdint>

namespace ph::crest {

constexpr int kTempleCourse = 37;  // dngn_main
constexpr int kCrestMap = 8;       // the crest door's floor
constexpr uint32_t kGameScreen = 0x027E0708u;
constexpr uint32_t kMapScreen = 9;
constexpr uint32_t kChartViewUsa = 0x020679D8u, kChartViewEur = 0x02067A38u;
constexpr uint32_t kOverview = 1, kSeaChart = 2;
constexpr int kSettleFrames = 60;  // the chart open this long before the lid (its zoom in is done well before; seen on a phone)
constexpr int kLidFrames = 60;     // the lid kept closed (a second; a tap of C or LID is half that)

struct Seen {
    int course = -1, map = -1;
    uint32_t game_screen = 0;  // gGame + 0xF0
    uint32_t chart_view = 0;   // the Sea Chart's view
};

inline bool chart_at_crest(const Seen& s) {
    return s.course == kTempleCourse && s.map == kCrestMap && (s.game_screen & 0xFFFFu) == kMapScreen &&
           s.chart_view == kSeaChart;
}

// Once a frame: true on the frame a sea chart opened at the crest door has been in view for kSettleFrames (then not
// again until it has gone).
class AutoLid {
public:
    bool step(const Seen& s) {
        if (!chart_at_crest(s)) {
            open_ = 0;
            return false;
        }
        if (open_ > kSettleFrames) return false;
        return ++open_ == kSettleFrames;
    }

private:
    int open_ = 0;  // frames the chart has been in view (stops past kSettleFrames)
};

template <class Peek32>
Seen read(Peek32&& peek32, int course, int map, bool europe) {
    Seen s;
    s.course = course, s.map = map;
    if (course != kTempleCourse || map != kCrestMap) return s;  // (nothing else is read anywhere else)
    s.game_screen = peek32(kGameScreen);
    s.chart_view = peek32(europe ? kChartViewEur : kChartViewUsa);
    return s;
}

}  // namespace ph::crest
