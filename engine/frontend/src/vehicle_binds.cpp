#include "vehicle_binds.hpp"

#include <cstdlib>
#include <iterator>
#include <sstream>

#include "button_map.hpp"

namespace ntr {

namespace {

// SDL scancodes (USB HID usage ids).
constexpr int kKeyF = 9, kKeyR = 21, kKeySpace = 44, kKeyRight = 79, kKeyLeft = 80, kKeyDown = 81, kKeyUp = 82;

// The train (st_train.hpp): the lever's notches, the next junction, the whistle. (The triggers move the lever too,
// the right stick looks around, the pointer and A tap: fixed, not here.)
const VehicleAction kTrain[] = {
    {kVbGearUp, "Speed up", "Fast", kPadUp, kKeyUp},
    {kVbGearDown, "Slow down / reverse", "Slow", kPadDown, kKeyDown},
    {kVbSwitchLeft, "Switch track left", "Sw<", kPadLeft, kKeyLeft},
    {kVbSwitchRight, "Switch track right", "Sw>", kPadRight, kKeyRight},
    {kVbWhistle, "Whistle", "Toot", kPadWest, kKeySpace},
};
// The ship (ph_boat.hpp): go, stop, jump, the cannon, the sea chart. (The triggers go and stop too, the right stick
// looks around, the left stick moves the cannon's sight: fixed, not here.) Fire is A, the bottom face button: it
// shoots at the sight (straight ahead without one).
const VehicleAction kBoat[] = {
    {kVbGearUp, "Go", "Go", kPadUp, kKeyUp},
    {kVbGearDown, "Stop", "Stop", kPadDown, kKeyDown},
    {kVbJump, "Jump", "Jump", kPadWest, kKeySpace},
    {kVbFire, "Fire the cannon (at the sight)", "Fire", kPadSouth, kKeyF},
    {kVbMap, "Sea chart (draw a route)", "Chart", kPadNorth, kKeyR},
};

bool action_ok(VehicleSet set, int a) { return a >= 0 && a < vehicle_action_count(set); }

}  // namespace

int vehicle_action_count(VehicleSet set) {
    return set == VehicleSet::Train ? int(std::size(kTrain)) : int(std::size(kBoat));
}

const VehicleAction& vehicle_action(VehicleSet set, int i) {
    if (!action_ok(set, i)) i = 0;
    return set == VehicleSet::Train ? kTrain[i] : kBoat[i];
}

const char* vehicle_set_name(VehicleSet set) { return set == VehicleSet::Train ? "Train" : "Boat"; }
const char* vehicle_set_game(VehicleSet set) { return set == VehicleSet::Train ? "Spirit Tracks" : "Phantom Hourglass"; }
const char* vehicle_set_key(VehicleSet set) { return set == VehicleSet::Train ? "train_map" : "boat_map"; }

VehicleBinds default_vehicle_binds(VehicleSet set) {
    VehicleBinds b;
    b.pad.fill(kPadNone);
    b.key.fill(0);
    for (int i = 0; i < vehicle_action_count(set); i++) {
        b.pad[size_t(i)] = vehicle_action(set, i).default_pad;
        b.key[size_t(i)] = vehicle_action(set, i).default_key;
    }
    return b;
}

bool bind_vehicle_pad(VehicleBinds& b, VehicleSet set, int action, int pad) {
    if (!action_ok(set, action) || pad < 0 || pad >= kPadCount || pad_reserved(pad)) return false;
    const int old = b.pad[size_t(action)];
    for (int i = 0; i < vehicle_action_count(set); i++)
        if (i != action && b.pad[size_t(i)] == pad) b.pad[size_t(i)] = old;
    b.pad[size_t(action)] = pad;
    return true;
}

bool bind_vehicle_key(VehicleBinds& b, VehicleSet set, int action, int scancode) {
    if (!action_ok(set, action) || scancode <= 0 || scancode >= 512) return false;
    const int old = b.key[size_t(action)];
    for (int i = 0; i < vehicle_action_count(set); i++)
        if (i != action && b.key[size_t(i)] == scancode) b.key[size_t(i)] = old;
    b.key[size_t(action)] = scancode;
    return true;
}

int vehicle_action_of_pad(const VehicleBinds& b, VehicleSet set, int pad) {
    if (pad < 0) return -1;
    for (int i = 0; i < vehicle_action_count(set); i++)
        if (b.pad[size_t(i)] == pad) return i;
    return -1;
}

uint32_t vehicle_pad_bits(const VehicleBinds& b, VehicleSet set, int pad) {
    const int a = vehicle_action_of_pad(b, set, pad);
    return a >= 0 ? vehicle_action(set, a).bit : 0;
}

uint32_t vehicle_key_bits(const VehicleBinds& b, VehicleSet set, int scancode) {
    if (scancode <= 0) return 0;
    uint32_t bits = 0;
    for (int i = 0; i < vehicle_action_count(set); i++)
        if (b.key[size_t(i)] == scancode) bits |= vehicle_action(set, i).bit;
    return bits;
}

std::string vehicle_binds_string(const VehicleBinds& b, VehicleSet set) {
    std::string s;
    for (int i = 0; i < vehicle_action_count(set); i++) {
        if (i) s += ',';
        s += pad_id(b.pad[size_t(i)]);
        s += ':';
        s += std::to_string(b.key[size_t(i)] > 0 ? b.key[size_t(i)] : 0);
    }
    return s;
}

void parse_vehicle_binds(const std::string& s, VehicleSet set, VehicleBinds& b) {
    b = default_vehicle_binds(set);
    VehicleBinds parsed = b;
    std::stringstream in(s);
    std::string item;
    for (int i = 0; i < vehicle_action_count(set) && std::getline(in, item, ','); i++) {
        while (!item.empty() && (item.back() == ' ' || item.back() == '\r')) item.pop_back();
        while (!item.empty() && item.front() == ' ') item.erase(0, 1);
        const size_t colon = item.find(':');
        if (colon == std::string::npos) continue;  // (an older "train_map" of DS buttons: the default)
        const std::string pad = item.substr(0, colon), key = item.substr(colon + 1);
        if (pad == "none") parsed.pad[size_t(i)] = kPadNone;
        else if (const int p = pad_from_id(pad); p >= 0 && !pad_reserved(p)) parsed.pad[size_t(i)] = p;
        char* end = nullptr;
        const long k = std::strtol(key.c_str(), &end, 10);
        if (end && *end == 0 && !key.empty() && k >= 0 && k < 512) parsed.key[size_t(i)] = int(k);
    }
    // (one button or key on two actions: the file was edited by hand; keep the default)
    for (int i = 0; i < vehicle_action_count(set); i++)
        for (int j = i + 1; j < vehicle_action_count(set); j++)
            if ((parsed.pad[size_t(i)] >= 0 && parsed.pad[size_t(i)] == parsed.pad[size_t(j)]) ||
                (parsed.key[size_t(i)] > 0 && parsed.key[size_t(i)] == parsed.key[size_t(j)]))
                return;
    b = parsed;
}

}  // namespace ntr
