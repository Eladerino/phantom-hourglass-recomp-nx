// The vehicles' own controls (frontend/src/vehicle_binds.cpp): defaults, rebinding, the settings file.
#include <cstdio>

#include "button_map.hpp"
#include "vehicle_binds.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

using namespace ntr;
constexpr int kSpace = 44, kUp = 82, kKeyY = 28;

static void test_defaults() {
    const VehicleBinds t = default_vehicle_binds(VehicleSet::Train);
    // The train: the D-pad's Up / Down the lever, Left / Right the switch, the left face button (X on Xbox) the
    // whistle; the arrows and Space on the keyboard.
    CHECK(vehicle_pad_bits(t, VehicleSet::Train, kPadUp) == kVbGearUp);
    CHECK(vehicle_pad_bits(t, VehicleSet::Train, kPadDown) == kVbGearDown);
    CHECK(vehicle_pad_bits(t, VehicleSet::Train, kPadLeft) == kVbSwitchLeft);
    CHECK(vehicle_pad_bits(t, VehicleSet::Train, kPadRight) == kVbSwitchRight);
    CHECK(vehicle_pad_bits(t, VehicleSet::Train, kPadWest) == kVbWhistle);
    CHECK(vehicle_pad_bits(t, VehicleSet::Train, kPadSouth) == 0);
    CHECK(vehicle_key_bits(t, VehicleSet::Train, kUp) == kVbGearUp);
    CHECK(vehicle_key_bits(t, VehicleSet::Train, kSpace) == kVbWhistle);
    CHECK(vehicle_key_bits(t, VehicleSet::Train, 0) == 0);
    CHECK(vehicle_binds_string(t, VehicleSet::Train) == "up:82,down:81,left:80,right:79,west:44");
    // The ship: its own, Jump on the bottom face button and Space (the right one is the pointer's A), the cannon on the
    // left one and F, the chart on the top one and R.
    const VehicleBinds b = default_vehicle_binds(VehicleSet::Boat);
    CHECK(vehicle_action_count(VehicleSet::Boat) == 5);
    CHECK(vehicle_pad_bits(b, VehicleSet::Boat, kPadSouth) == kVbJump);
    CHECK(vehicle_pad_bits(b, VehicleSet::Boat, kPadEast) == 0);
    CHECK(vehicle_pad_bits(b, VehicleSet::Boat, kPadWest) == kVbFire);
    CHECK(vehicle_pad_bits(b, VehicleSet::Boat, kPadNorth) == kVbMap);
    CHECK(vehicle_binds_string(b, VehicleSet::Boat) == "up:82,down:81,south:44,west:9,north:21");
    CHECK(vehicle_action_of_pad(t, VehicleSet::Train, kPadWest) == 4);
    CHECK(vehicle_action_of_pad(t, VehicleSet::Train, kPadNone) == -1);
}

static void test_bind() {
    VehicleBinds t = default_vehicle_binds(VehicleSet::Train);
    // The whistle on the top face button: the left one is free again.
    CHECK(bind_vehicle_pad(t, VehicleSet::Train, 4, kPadNorth));
    CHECK(vehicle_pad_bits(t, VehicleSet::Train, kPadNorth) == kVbWhistle);
    CHECK(vehicle_pad_bits(t, VehicleSet::Train, kPadWest) == 0);
    // The whistle on D-pad Up: Speed up takes the whistle's old button, a swap.
    CHECK(bind_vehicle_pad(t, VehicleSet::Train, 4, kPadUp));
    CHECK(vehicle_pad_bits(t, VehicleSet::Train, kPadUp) == kVbWhistle);
    CHECK(vehicle_pad_bits(t, VehicleSet::Train, kPadNorth) == kVbGearUp);
    // Keys swap too.
    CHECK(bind_vehicle_key(t, VehicleSet::Train, 0, kSpace));
    CHECK(vehicle_key_bits(t, VehicleSet::Train, kSpace) == kVbGearUp);
    CHECK(vehicle_key_bits(t, VehicleSet::Train, kUp) == kVbWhistle);
    CHECK(!bind_vehicle_pad(t, VehicleSet::Train, 0, kPadGuide));      // (reserved)
    CHECK(!bind_vehicle_pad(t, VehicleSet::Train, 0, kPadRightStick));  // (reserved: R3 blows)
    CHECK(!bind_vehicle_pad(t, VehicleSet::Train, 5, kPadSouth));       // (no sixth action)
    CHECK(!bind_vehicle_key(t, VehicleSet::Train, 0, 0));
    CHECK(!bind_vehicle_pad(t, VehicleSet::Boat, 5, kPadSouth));        // (the ship has five)
    // The train's and the ship's are apart.
    const VehicleBinds b = default_vehicle_binds(VehicleSet::Boat);
    CHECK(vehicle_pad_bits(b, VehicleSet::Boat, kPadUp) == kVbGearUp);
}

static void test_settings() {
    VehicleBinds t;
    parse_vehicle_binds("north:28, down:81,none:0,rb:79,west:44", VehicleSet::Train, t);
    CHECK(vehicle_binds_string(t, VehicleSet::Train) == "north:28,down:81,none:0,rb:79,west:44");
    CHECK(vehicle_pad_bits(t, VehicleSet::Train, kPadLeft) == 0);
    CHECK(vehicle_key_bits(t, VehicleSet::Train, kKeyY) == kVbGearUp);
    // Missing, bad and old (DS button) entries keep the default.
    parse_vehicle_binds("start:40,bogus,x", VehicleSet::Train, t);
    CHECK(vehicle_binds_string(t, VehicleSet::Train) == "start:40,down:81,left:80,right:79,west:44");
    parse_vehicle_binds("up,down,left,right,x", VehicleSet::Train, t);
    CHECK(t == default_vehicle_binds(VehicleSet::Train));
    // A reserved button: that action keeps its default button.
    parse_vehicle_binds("guide:82", VehicleSet::Train, t);
    CHECK(t == default_vehicle_binds(VehicleSet::Train));
    // One button twice (edited by hand): all the default.
    parse_vehicle_binds("west:82,west:81", VehicleSet::Train, t);
    CHECK(t == default_vehicle_binds(VehicleSet::Train));
    parse_vehicle_binds("", VehicleSet::Boat, t);
    CHECK(t == default_vehicle_binds(VehicleSet::Boat));
}

int main() {
    test_defaults();
    test_bind();
    test_settings();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("vehicle_binds: ok");
    return 0;
}
