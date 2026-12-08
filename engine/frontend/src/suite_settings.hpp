// Scoped INI settings helpers for Phantom Tracks (All games shared.ini + per-game settings.ini).
#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace ntr::suite_cfg {

inline std::map<std::string, std::string> load_ini(const std::filesystem::path& p) {
    std::map<std::string, std::string> m;
    std::ifstream f(p);
    for (std::string line; std::getline(f, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        m[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return m;
}

inline void save_ini(const std::filesystem::path& p, const std::map<std::string, std::string>& m) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::trunc);
    for (const auto& [k, v] : m) f << k << '=' << v << '\n';
}

inline std::map<std::string, std::string> merged_for_game(const std::filesystem::path& shared_ini,
                                                          const std::filesystem::path& game_ini) {
    auto m = load_ini(shared_ini);
    for (const auto& [k, v] : load_ini(game_ini)) m[k] = v;
    return m;
}

// The same setting spelled two ways: the OpenGL renderer is "gpu" in Phantom Hourglass's settings.ini and "opengl"
// in Spirit Tracks's and the launcher's.
inline bool same_setting(const std::string& key, const std::string& a, const std::string& b) {
    if (a == b) return true;
    if (key == "renderer") return (a == "gpu" || a == "opengl") && (b == "gpu" || b == "opengl");
    return false;
}

// Writes `key = val` for either scope 0 (All games -> updates shared.ini and propagates to every game that does not
// override it: no value, or the old shared value), or scope > 0 (specific game -> writes only game_ini). A game writes
// every key to its settings.ini, so before shared.ini has the key (no All-games value yet) a game's value is not an
// override and is replaced.
inline void write_scoped_key(const std::filesystem::path& shared_ini,
                             const std::vector<std::filesystem::path>& game_inis, int scope,
                             const std::string& key, const std::string& val) {
    if (scope <= 0) {
        auto sh = load_ini(shared_ini);
        const auto old_it = sh.find(key);
        const bool had_old = (old_it != sh.end());
        const std::string old_val = had_old ? old_it->second : "";
        sh[key] = val;
        save_ini(shared_ini, sh);
        for (const auto& gp : game_inis) {
            auto gc = load_ini(gp);
            auto git = gc.find(key);
            if (git == gc.end() || !had_old || same_setting(key, git->second, old_val)) {
                gc[key] = val;
                save_ini(gp, gc);
            }
        }
        return;
    }
    const size_t idx = size_t(scope - 1);
    if (idx < game_inis.size()) {
        auto gc = load_ini(game_inis[idx]);
        gc[key] = val;
        save_ini(game_inis[idx], gc);
    }
}

// Restores a list of keys in the active scope back to built-in defaults (scope 0) or shared.ini (scope > 0).
inline void restore_scoped_keys(const std::filesystem::path& shared_ini,
                                const std::vector<std::filesystem::path>& game_inis, int scope,
                                const std::vector<std::pair<std::string, std::string>>& defaults) {
    if (scope <= 0) {
        auto sh = load_ini(shared_ini);
        for (const auto& [k, def_v] : defaults) {
            sh[k] = def_v;
        }
        save_ini(shared_ini, sh);
        for (const auto& gp : game_inis) {
            auto gc = load_ini(gp);
            for (const auto& [k, def_v] : defaults) gc[k] = def_v;
            save_ini(gp, gc);
        }
        return;
    }
    const size_t idx = size_t(scope - 1);
    if (idx < game_inis.size()) {
        const auto sh = load_ini(shared_ini);
        auto gc = load_ini(game_inis[idx]);
        for (const auto& [k, def_v] : defaults) {
            auto it = sh.find(k);
            gc[k] = (it != sh.end()) ? it->second : def_v;
        }
        save_ini(game_inis[idx], gc);
    }
}

}  // namespace ntr::suite_cfg
