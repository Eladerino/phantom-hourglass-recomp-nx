#include "vehicle_binds.hpp"

#include <cctype>
#include <iterator>
#include <sstream>

#include "button_map.hpp"

namespace ntr {

namespace {

// The train (st_train.hpp): the lever's notches, the next junction, the whistle. (The triggers move the lever too,
// the right stick looks around, the pointer and A tap: fixed, not here.)
const VehicleAction kTrain[] = {
    {kVbGearUp, "gear_up", "Speed up", "Fast", kDsUp},
    {kVbGearDown, "gear_down", "Slow down / reverse", "Slow", kDsDown},
    {kVbSwitchLeft, "switch_left", "Switch track left", "Sw<", kDsLeft},
    {kVbSwitchRight, "switch_right", "Switch track right", "Sw>", kDsRight},
    {kVbWhistle, "whistle", "Whistle", "Toot", kDsX},
};
// The ship (the boat controls to come): go, stop, jump.
const VehicleAction kBoat[] = {
    {kVbGearUp, "go", "Go", "Go", kDsUp},
    {kVbGearDown, "stop", "Stop", "Stop", kDsDown},
    {kVbJump, "jump", "Jump", "Jump", kDsB},
};

bool ds_ok(int ds) { return ds >= 0 && ds < kDsButtons; }

int ds_from_name(const std::string& s) {
    for (int d = 0; d < kDsButtons; d++) {
        const char* n = kDsButtonNames[d];
        size_t i = 0;
        while (n[i] && i < s.size() && std::tolower((unsigned char)n[i]) == std::tolower((unsigned char)s[i])) i++;
        if (!n[i] && i == s.size()) return d;
    }
    return -2;  // (not a DS button: "none" is -1)
}

}  // namespace

int vehicle_action_count(VehicleSet set) {
    return set == VehicleSet::Train ? int(std::size(kTrain)) : int(std::size(kBoat));
}

const VehicleAction& vehicle_action(VehicleSet set, int i) {
    const int n = vehicle_action_count(set);
    if (i < 0 || i >= n) i = 0;
    return set == VehicleSet::Train ? kTrain[i] : kBoat[i];
}

const char* vehicle_set_name(VehicleSet set) { return set == VehicleSet::Train ? "Train" : "Boat"; }
const char* vehicle_set_key(VehicleSet set) { return set == VehicleSet::Train ? "train_map" : "boat_map"; }

VehicleBinds default_vehicle_binds(VehicleSet set) {
    VehicleBinds b;
    b.ds.fill(-1);
    for (int i = 0; i < vehicle_action_count(set); i++) b.ds[size_t(i)] = vehicle_action(set, i).default_ds;
    return b;
}

bool bind_vehicle(VehicleBinds& b, VehicleSet set, int action, int ds) {
    if (action < 0 || action >= vehicle_action_count(set) || !ds_ok(ds)) return false;
    const int old = b.ds[size_t(action)];
    for (int i = 0; i < vehicle_action_count(set); i++)
        if (i != action && b.ds[size_t(i)] == ds) b.ds[size_t(i)] = old;
    b.ds[size_t(action)] = ds;
    return true;
}

int vehicle_action_of(const VehicleBinds& b, VehicleSet set, int ds) {
    if (!ds_ok(ds)) return -1;
    for (int i = 0; i < vehicle_action_count(set); i++)
        if (b.ds[size_t(i)] == ds) return i;
    return -1;
}

uint32_t vehicle_bits(const VehicleBinds& b, VehicleSet set, uint32_t held_keys) {
    uint32_t bits = 0;
    for (int i = 0; i < vehicle_action_count(set); i++)
        if (const uint32_t k = ds_bit(b.ds[size_t(i)]); k && (held_keys & k)) bits |= vehicle_action(set, i).bit;
    return bits;
}

uint32_t vehicle_keys(const VehicleBinds& b, VehicleSet set) {
    uint32_t keys = 0;
    for (int i = 0; i < vehicle_action_count(set); i++) keys |= ds_bit(b.ds[size_t(i)]);
    return keys;
}

std::string vehicle_binds_string(const VehicleBinds& b, VehicleSet set) {
    std::string s;
    for (int i = 0; i < vehicle_action_count(set); i++) {
        if (i) s += ',';
        const int ds = b.ds[size_t(i)];
        if (!ds_ok(ds)) {
            s += "none";
            continue;
        }
        for (const char* n = kDsButtonNames[ds]; *n; n++) s += char(std::tolower((unsigned char)*n));
    }
    return s;
}

void parse_vehicle_binds(const std::string& s, VehicleSet set, VehicleBinds& b) {
    b = default_vehicle_binds(set);
    std::stringstream in(s);
    std::string item;
    VehicleBinds parsed = b;
    for (int i = 0; i < vehicle_action_count(set) && std::getline(in, item, ','); i++) {
        while (!item.empty() && std::isspace((unsigned char)item.back())) item.pop_back();
        while (!item.empty() && std::isspace((unsigned char)item.front())) item.erase(0, 1);
        if (item == "none") parsed.ds[size_t(i)] = -1;
        else if (const int ds = ds_from_name(item); ds >= 0) parsed.ds[size_t(i)] = ds;
    }
    // (two actions on one DS button: the file was edited by hand; keep the default)
    for (int i = 0; i < vehicle_action_count(set); i++)
        for (int j = i + 1; j < vehicle_action_count(set); j++)
            if (parsed.ds[size_t(i)] >= 0 && parsed.ds[size_t(i)] == parsed.ds[size_t(j)]) return;
    b = parsed;
}

uint32_t pack_vehicle_binds(const VehicleBinds& b) {
    uint32_t p = 0;
    for (int i = 0; i < kMaxVehicleActions; i++) p |= uint32_t(ds_ok(b.ds[size_t(i)]) ? b.ds[size_t(i)] : 15) << (4 * i);
    return p;
}

VehicleBinds unpack_vehicle_binds(uint32_t packed) {
    VehicleBinds b;
    for (int i = 0; i < kMaxVehicleActions; i++) {
        const int ds = int((packed >> (4 * i)) & 15);
        b.ds[size_t(i)] = ds_ok(ds) ? ds : -1;
    }
    return b;
}

}  // namespace ntr
