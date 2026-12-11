// The crest door's automatic lid (frontend/src/ph_crest.hpp): fired once when a sea chart is opened in that room,
// never for the Sea Chart's overview, the floor map, another room or another course. The RAM values are those of save states taken there.
#include <cstdint>
#include <cstdio>
#include <map>

#include "ph_crest.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

namespace {

using ph::crest::Seen;

// The screens of the save states, at the crest door (course 37, map 8).
Seen playing() { return {37, 8, 0x20006u, 0}; }
Seen floor_map() { return {37, 8, 0x20009u, 0}; }
Seen overview() { return {37, 8, 0x20009u, 1}; }   // the Sea Chart's four quadrants: closing here stamps nothing
Seen sea_chart() { return {37, 8, 0x20009u, 2}; }  // the Southwestern chart opened from it
Seen island() { return {37, 8, 0x20009u, 0}; }     // an island's map

void test_only_the_sea_chart_at_the_door() {
    CHECK(!ph::crest::chart_at_crest(playing()));
    CHECK(!ph::crest::chart_at_crest(floor_map()));
    CHECK(!ph::crest::chart_at_crest(overview()));
    CHECK(!ph::crest::chart_at_crest(island()));
    CHECK(ph::crest::chart_at_crest(sea_chart()));
    Seen other_floor = sea_chart();
    other_floor.map = 6;
    CHECK(!ph::crest::chart_at_crest(other_floor));
    Seen other_course = sea_chart();
    other_course.course = 0;  // (the sea)
    CHECK(!ph::crest::chart_at_crest(other_course));
    Seen stray_view = playing();
    stray_view.chart_view = 2;  // (the value without a map screen: not the chart)
    CHECK(!ph::crest::chart_at_crest(stray_view));
}

void test_fires_once_per_opening() {
    ph::crest::AutoLid lid;
    CHECK(!lid.step(playing()));
    CHECK(!lid.step(floor_map()));
    CHECK(!lid.step(overview()));   // the overview: not yet
    for (int i = 1; i < ph::crest::kSettleFrames; i++) CHECK(!lid.step(sea_chart()));  // zooming in: not yet
    CHECK(lid.step(sea_chart()));   // fully in view: the lid
    for (int i = 0; i < 100; i++) CHECK(!lid.step(sea_chart()));  // (asleep and after: still up, not again)
    CHECK(!lid.step(overview()));   // back to the overview (another quadrant was opened, say),
    for (int i = 1; i < ph::crest::kSettleFrames; i++) CHECK(!lid.step(sea_chart()));
    CHECK(lid.step(sea_chart()));   // a chart again: again
    CHECK(!lid.step(playing()));
    for (int i = 1; i < ph::crest::kSettleFrames; i++) CHECK(!lid.step(sea_chart()));
    CHECK(!lid.step(overview()));   // gone before it settled (backed out mid-zoom): never
    CHECK(!lid.step(sea_chart()));
}

void test_reads_only_at_the_door() {
    std::map<uint32_t, uint32_t> ram = {{ph::crest::kGameScreen, 0x20009u},
                                        {ph::crest::kChartViewUsa, 2},
                                        {ph::crest::kChartViewEur, 0}};
    int reads = 0;
    auto peek = [&](uint32_t a) {
        reads++;
        return ram[a];
    };
    Seen s = ph::crest::read(peek, 37, 8, false);
    CHECK(ph::crest::chart_at_crest(s));
    s = ph::crest::read(peek, 37, 8, true);  // Europe: its own slot (0 here)
    CHECK(!ph::crest::chart_at_crest(s));
    reads = 0;
    s = ph::crest::read(peek, 11, 0, false);  // elsewhere: nothing is read
    CHECK(reads == 0 && !ph::crest::chart_at_crest(s));
}

}  // namespace

int main() {
    test_only_the_sea_chart_at_the_door();
    test_fires_once_per_opening();
    test_reads_only_at_the_door();
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("crest: all tests passed\n");
    return 0;
}
