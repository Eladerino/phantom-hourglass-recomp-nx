// The vehicle controls' own buttons (frontend/src/vehicle_binds.cpp): defaults, rebinding, the settings file.
#include <cstdio>

#include "button_map.hpp"
#include "ntr/runtime.hpp"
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

static void test_defaults() {
    const VehicleBinds t = default_vehicle_binds(VehicleSet::Train);
    // The train as before: the D-pad's Up / Down the lever, Left / Right the switch, X the whistle.
    CHECK(vehicle_bits(t, VehicleSet::Train, ntr::KeyUp) == kVbGearUp);
    CHECK(vehicle_bits(t, VehicleSet::Train, ntr::KeyDown) == kVbGearDown);
    CHECK(vehicle_bits(t, VehicleSet::Train, ntr::KeyLeft) == kVbSwitchLeft);
    CHECK(vehicle_bits(t, VehicleSet::Train, ntr::KeyRight) == kVbSwitchRight);
    CHECK(vehicle_bits(t, VehicleSet::Train, ntr::KeyX) == kVbWhistle);
    CHECK(vehicle_bits(t, VehicleSet::Train, ntr::KeyA | ntr::KeyB | ntr::KeyL) == 0);
    CHECK(vehicle_keys(t, VehicleSet::Train) == (ntr::KeyUp | ntr::KeyDown | ntr::KeyLeft | ntr::KeyRight | ntr::KeyX));
    CHECK(vehicle_binds_string(t, VehicleSet::Train) == "up,down,left,right,x");
    CHECK(vehicle_action_count(VehicleSet::Boat) == 3);
    CHECK(vehicle_binds_string(default_vehicle_binds(VehicleSet::Boat), VehicleSet::Boat) == "up,down,b");
    CHECK(vehicle_action_of(t, VehicleSet::Train, kDsX) == 4);
    CHECK(vehicle_action_of(t, VehicleSet::Train, kDsA) == -1);
}

static void test_bind() {
    VehicleBinds t = default_vehicle_binds(VehicleSet::Train);
    // The whistle on Y: X is free again.
    CHECK(bind_vehicle(t, VehicleSet::Train, 4, kDsY));
    CHECK(vehicle_bits(t, VehicleSet::Train, ntr::KeyY) == kVbWhistle);
    CHECK(vehicle_bits(t, VehicleSet::Train, ntr::KeyX) == 0);
    // The whistle on Up: Speed up takes the whistle's old button (Y), a swap.
    CHECK(bind_vehicle(t, VehicleSet::Train, 4, kDsUp));
    CHECK(vehicle_bits(t, VehicleSet::Train, ntr::KeyUp) == kVbWhistle);
    CHECK(vehicle_bits(t, VehicleSet::Train, ntr::KeyY) == kVbGearUp);
    CHECK(!bind_vehicle(t, VehicleSet::Train, 5, kDsA));   // (no sixth action)
    CHECK(!bind_vehicle(t, VehicleSet::Train, 0, 12));     // (no 13th DS button)
    CHECK(!bind_vehicle(t, VehicleSet::Boat, 3, kDsA));    // (the boat has three)
}

static void test_settings() {
    VehicleBinds t;
    parse_vehicle_binds("y, down,none,R,x", VehicleSet::Train, t);
    CHECK(vehicle_binds_string(t, VehicleSet::Train) == "y,down,none,r,x");
    CHECK(vehicle_bits(t, VehicleSet::Train, ntr::KeyLeft) == 0);
    // Missing and bad entries keep the default.
    parse_vehicle_binds("start,bogus", VehicleSet::Train, t);
    CHECK(vehicle_binds_string(t, VehicleSet::Train) == "start,down,left,right,x");
    // One DS button twice (edited by hand): all the default.
    parse_vehicle_binds("x,x", VehicleSet::Train, t);
    CHECK(t == default_vehicle_binds(VehicleSet::Train));
    parse_vehicle_binds("", VehicleSet::Boat, t);
    CHECK(t == default_vehicle_binds(VehicleSet::Boat));
}

static void test_pack() {
    VehicleBinds t = default_vehicle_binds(VehicleSet::Train);
    bind_vehicle(t, VehicleSet::Train, 2, kDsSelect);
    t.ds[3] = -1;
    CHECK(unpack_vehicle_binds(pack_vehicle_binds(t)) == t);
    CHECK(unpack_vehicle_binds(pack_vehicle_binds(default_vehicle_binds(VehicleSet::Boat))) ==
          default_vehicle_binds(VehicleSet::Boat));
}

int main() {
    test_defaults();
    test_bind();
    test_settings();
    test_pack();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("vehicle_binds: ok");
    return 0;
}
