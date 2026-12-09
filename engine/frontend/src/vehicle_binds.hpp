// The vehicle controls' own buttons (the launcher's Controls tab, its Train and Boat pages): which DS button each of
// a vehicle's actions is while the player drives it. A DS button stands for whatever pad button and key the player's
// button map gives it (button_map.hpp), so a rebind there carries over here. Kept in settings.ini ("train_map",
// "boat_map"). Plain data and logic, no SDL (tests/test_vehicle_binds.cpp).
#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "vehicle_input.hpp"

namespace ntr {

enum class VehicleSet : uint8_t { Train, Boat };

// One action of a vehicle: its VehicleButton bit, its name in the settings file and as shown, its default DS button.
struct VehicleAction {
    uint32_t bit;
    const char* id;
    const char* label;
    const char* short_label;  // on the controller drawing's button
    int default_ds;           // a DsButton
};

constexpr int kMaxVehicleActions = 8;
int vehicle_action_count(VehicleSet set);
const VehicleAction& vehicle_action(VehicleSet set, int i);
const char* vehicle_set_name(VehicleSet set);  // "Train", "Boat"
const char* vehicle_set_key(VehicleSet set);   // "train_map", "boat_map"

// Each action's DS button (-1: none), in vehicle_action order.
struct VehicleBinds {
    std::array<int, kMaxVehicleActions> ds{};
    bool operator==(const VehicleBinds&) const = default;
};
VehicleBinds default_vehicle_binds(VehicleSet set);
// Binds an action to a DS button; another action that had that button gets this one's old button (a swap). False (no
// change) for an action or DS button out of range.
bool bind_vehicle(VehicleBinds& b, VehicleSet set, int action, int ds);
// The action a DS button is (-1: none).
int vehicle_action_of(const VehicleBinds& b, VehicleSet set, int ds);
// The VehicleButton bits the DS buttons held (ntr::Key bits) press, and the DS buttons the vehicle takes (hidden from
// the game and the pointer while it drives).
uint32_t vehicle_bits(const VehicleBinds& b, VehicleSet set, uint32_t held_keys);
uint32_t vehicle_keys(const VehicleBinds& b, VehicleSet set);

// settings.ini: "train_map=up,down,left,right,x" (the DS buttons in action order, "none" unbound). Parsing starts from
// the default, so a missing or bad entry keeps the default for that action.
std::string vehicle_binds_string(const VehicleBinds& b, VehicleSet set);
void parse_vehicle_binds(const std::string& s, VehicleSet set, VehicleBinds& b);
// Four bits an action (15: none), for an atomic between threads.
uint32_t pack_vehicle_binds(const VehicleBinds& b);
VehicleBinds unpack_vehicle_binds(uint32_t packed);

}  // namespace ntr
