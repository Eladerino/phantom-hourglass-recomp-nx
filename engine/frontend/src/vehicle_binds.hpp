// The vehicles' own controls (the launcher's Controller Mapping page, its Train and Boat pages): the controller
// button and the key each of a vehicle's actions is while the player drives it - Spirit Tracks's train, Phantom
// Hourglass's ship. Their own, apart from the On foot map (button_map.hpp, the DS's buttons, one for both games):
// while the vehicle runs, a button or key it has is its action and not the DS button the On foot map makes it. Kept in
// the game's settings.ini ("train_map" in Spirit Tracks's, "boat_map" in Phantom Hourglass's). Plain data and logic,
// no SDL (tests/test_vehicle_binds.cpp): pad buttons are button_map.hpp's PadButton (SDL's values), keys scancodes.
#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "vehicle_input.hpp"

namespace ntr {

enum class VehicleSet : uint8_t { Train, Boat };

// One action of a vehicle: its VehicleButton bit, its name as shown (and short, on the controller drawing), its
// default controller button and key.
struct VehicleAction {
    uint32_t bit;
    const char* label;
    const char* short_label;
    int default_pad;  // a PadButton
    int default_key;  // a scancode
};

constexpr int kMaxVehicleActions = 8;
int vehicle_action_count(VehicleSet set);
const VehicleAction& vehicle_action(VehicleSet set, int i);
const char* vehicle_set_name(VehicleSet set);  // "Train", "Boat"
const char* vehicle_set_game(VehicleSet set);  // "Spirit Tracks", "Phantom Hourglass"
const char* vehicle_set_key(VehicleSet set);   // "train_map", "boat_map"

// Each action's controller button (kPadNone: none) and key (0: none), in vehicle_action order.
struct VehicleBinds {
    std::array<int, kMaxVehicleActions> pad{};
    std::array<int, kMaxVehicleActions> key{};
    bool operator==(const VehicleBinds&) const = default;
};
VehicleBinds default_vehicle_binds(VehicleSet set);
// Binds an action's controller button / key; another action that had it gets this one's old one (a swap). False (no
// change) for an action out of range, a reserved pad button (Home, L3, R3: button_map.hpp) or no key.
bool bind_vehicle_pad(VehicleBinds& b, VehicleSet set, int action, int pad);
bool bind_vehicle_key(VehicleBinds& b, VehicleSet set, int action, int scancode);
// The action a controller button is (-1: none).
int vehicle_action_of_pad(const VehicleBinds& b, VehicleSet set, int pad);
// The VehicleButton bits a controller button / a key presses (0: none).
uint32_t vehicle_pad_bits(const VehicleBinds& b, VehicleSet set, int pad);
uint32_t vehicle_key_bits(const VehicleBinds& b, VehicleSet set, int scancode);

// settings.ini: "train_map=up:82,down:81,left:80,right:79,west:44" (each action's controller button, as pad_map names
// them, and key, in action order; "none" / 0 unbound). Parsing starts from the default, so a missing or bad entry
// keeps the default for that action.
std::string vehicle_binds_string(const VehicleBinds& b, VehicleSet set);
void parse_vehicle_binds(const std::string& s, VehicleSet set, VehicleBinds& b);

}  // namespace ntr
