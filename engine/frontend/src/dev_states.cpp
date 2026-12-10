// Developer save states (dev_states.hpp).
#include "dev_states.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <system_error>

namespace fs = std::filesystem;

namespace ntr::dev {

namespace {

std::string json_string(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') out += '\\', out += c;
        else if (c == '\n') out += "\\n";
        else if (u < 0x20) out += ' ';
        else out += c;
    }
    return out + "\"";
}

// The text after "key": in a flat JSON object (the files this writes), or npos.
size_t value_at(const std::string& json, const char* key) {
    const std::string k = std::string("\"") + key + "\"";
    size_t at = json.find(k);
    if (at == std::string::npos) return at;
    at = json.find(':', at + k.size());
    if (at == std::string::npos) return at;
    at++;
    while (at < json.size() && std::isspace(static_cast<unsigned char>(json[at]))) at++;
    return at < json.size() ? at : std::string::npos;
}

bool get_string(const std::string& json, const char* key, std::string& out) {
    size_t at = value_at(json, key);
    if (at == std::string::npos || json[at] != '"') return false;
    std::string s;
    for (at++; at < json.size() && json[at] != '"'; at++) {
        if (json[at] == '\\' && at + 1 < json.size()) {
            at++;
            s += json[at] == 'n' ? '\n' : json[at];
        } else {
            s += json[at];
        }
    }
    if (at >= json.size()) return false;  // (no closing quote)
    out = s;
    return true;
}

bool get_int(const std::string& json, const char* key, int& out) {
    const size_t at = value_at(json, key);
    if (at == std::string::npos) return false;
    char* end = nullptr;
    const long v = std::strtol(json.c_str() + at, &end, 10);
    if (end == json.c_str() + at) return false;
    out = int(v);
    return true;
}

bool get_bool(const std::string& json, const char* key, bool& out) {
    const size_t at = value_at(json, key);
    if (at == std::string::npos) return false;
    if (json.compare(at, 4, "true") == 0) return out = true, true;
    if (json.compare(at, 5, "false") == 0) return out = false, true;
    return false;
}

fs::path beside(const fs::path& state_file, const char* ext) {
    fs::path p = state_file;
    p.replace_extension(ext);
    return p;
}

}  // namespace

fs::path dev_states_dir(const fs::path& data_dir) { return data_dir / "dev_states"; }

std::string state_slug(const std::string& name) {
    std::string out;
    for (const char c : name) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x80 && std::isalnum(u)) out += char(std::tolower(u));
        else if (!out.empty() && out.back() != '-') out += '-';
        if (out.size() >= 40) break;
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out.empty() ? "state" : out;
}

fs::path new_dev_state(const fs::path& dir, std::time_t now, DevStateInfo& info) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (!fs::is_directory(dir, ec)) return {};
    char stamp[32] = "00000000-000000", created[32] = "";
    if (const std::tm* t = std::localtime(&now)) {
        std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", t);
        std::strftime(created, sizeof created, "%Y-%m-%d %H:%M:%S", t);
    }
    if (info.name.empty()) info.name = kQuickStateName;
    info.created = created;
    const std::string base = std::string(stamp) + "-" + state_slug(info.name);
    info.id = base;
    for (int n = 2; n < 1000 && fs::exists(dir / (info.id + ".state"), ec); n++) info.id = base + "-" + std::to_string(n);
    return dir / (info.id + ".state");
}

bool write_dev_state_info(const fs::path& state_file, const DevStateInfo& info) {
    std::ofstream f(beside(state_file, ".json"), std::ios::trunc | std::ios::binary);
    f << "{\n"
      << "  \"id\": " << json_string(info.id) << ",\n"
      << "  \"name\": " << json_string(info.name) << ",\n"
      << "  \"created\": " << json_string(info.created) << ",\n"
      << "  \"game\": " << json_string(info.game) << ",\n"
      << "  \"sandbox\": " << (info.sandbox ? "true" : "false") << ",\n"
      << "  \"scene\": " << info.scene << ",\n"
      << "  \"room\": " << info.room << "\n"
      << "}\n";
    f.flush();
    return bool(f);
}

bool read_dev_state_info(const fs::path& state_file, DevStateInfo& info) {
    std::ifstream f(beside(state_file, ".json"), std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string json = ss.str();
    DevStateInfo in;
    if (!get_string(json, "id", in.id) || !get_string(json, "name", in.name)) return false;
    get_string(json, "created", in.created);
    get_string(json, "game", in.game);
    get_bool(json, "sandbox", in.sandbox);
    get_int(json, "scene", in.scene);
    get_int(json, "room", in.room);
    info = in;
    return true;
}

std::vector<DevState> list_dev_states(const fs::path& dir) {
    std::vector<DevState> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path p = it->path();
        if (p.extension() != ".state") continue;
        DevState d;
        d.file = p;
        if (!read_dev_state_info(p, d.info)) d.info.id = d.info.name = p.stem().string();
        d.info.id = p.stem().string();  // (the file's name is what sorts and what is loaded, whatever the .json says)
        out.push_back(std::move(d));
    }
    std::sort(out.begin(), out.end(), [](const DevState& a, const DevState& b) { return a.info.id > b.info.id; });
    return out;
}

int prune_quick_states(const fs::path& dir, int keep) {
    int kept = 0, removed = 0;
    for (const DevState& d : list_dev_states(dir)) {  // (newest first)
        if (d.info.name != kQuickStateName) continue;
        if (kept < keep) {
            kept++;
            continue;
        }
        delete_dev_state(d.file);
        removed++;
    }
    return removed;
}

std::string dev_state_label(const DevStateInfo& info) {
    // ("YYYY-MM-DD HH:MM:SS": the month, day, hour and minute are enough to tell a few states apart on a menu chip)
    std::string out = info.created.size() >= 16 ? info.created.substr(5, 11) + " " + info.name : info.id;
    if (info.sandbox) out += " [sandbox]";
    if (info.scene >= 0) {
        out += " scene " + std::to_string(info.scene);
        if (info.room >= 0) out += "/" + std::to_string(info.room);
    }
    return out;
}

bool keep_dev_state(const fs::path& state_file) {
    std::error_code ec;
    if (!fs::is_regular_file(state_file, ec)) return false;
    DevStateInfo info;
    const bool described = read_dev_state_info(state_file, info);
    if (described && info.name != kQuickStateName) return true;  // (kept already)
    if (!described) info = DevStateInfo{};                         // (a loose .state: what its file name says)
    info.id = state_file.stem().string();
    info.name = "kept";
    return write_dev_state_info(state_file, info);
}

bool delete_dev_state(const fs::path& state_file) {
    std::error_code ec;
    fs::remove(state_file, ec);
    fs::remove(beside(state_file, ".json"), ec);
    fs::remove(beside(state_file, ".png"), ec);
    return !fs::exists(state_file, ec);
}

}  // namespace ntr::dev
