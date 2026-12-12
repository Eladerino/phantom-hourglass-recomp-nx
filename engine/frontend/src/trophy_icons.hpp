// Trophy icons the player supplies: PNG files in <data dir>/trophy-icons/, named by the trophy's number as the Trophies
// tab counts them ("7.png" or "07.png"), and optionally a locked look ("7_lock.png"; without one a locked trophy shows
// its icon faded). Nothing of them is in this repository: the pictures are the player's own (for Phantom Hourglass,
// for example, the badges of the RetroAchievements set its trophies follow, which belong to their makers).
//
// They are packed into one picture of square cells for the presenter (one texture, MenuArt's trophy grid). PC only (SDL
// reads the PNGs).
#pragma once

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "http_get.hpp"

namespace ntr {

struct TrophyIcons {
    static constexpr int kCell = 64;      // each icon's cell, in pixels (RetroAchievements' badges are this size)
    int cols = 0, rows = 0;               // the picture: cols x rows cells
    std::vector<uint32_t> argb;           // (cols * kCell) x (rows * kCell), 0xAARRGGBB
    std::vector<int> cell, lock_cell;     // by trophy number (index 0 unused): the cell, -1 none
    bool empty() const { return argb.empty(); }
};

// Reads the icons for trophies 1..count from `dir` (a missing folder: none).
inline TrophyIcons load_trophy_icons(const std::filesystem::path& dir, int count) {
    TrophyIcons t;
    std::error_code ec;
    if (count <= 0 || !std::filesystem::is_directory(dir, ec)) return t;
    struct Pic { int number; bool lock; std::vector<uint32_t> px; };
    std::vector<Pic> pics;
    const auto read = [&](int n, bool lock) {
        for (const std::string& name : {std::to_string(n), (n < 10 ? "0" : "") + std::to_string(n)}) {
            const std::filesystem::path p = dir / (name + (lock ? "_lock.png" : ".png"));
            if (!std::filesystem::is_regular_file(p, ec)) continue;
            SDL_Surface* s = SDL_LoadPNG(p.string().c_str());
            if (!s) continue;
            SDL_Surface* c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_ARGB8888);
            SDL_DestroySurface(s);
            if (!c) continue;
            // (scaled to the cell, each cell pixel the average of the source pixels under it)
            Pic pic{n, lock, std::vector<uint32_t>(size_t(TrophyIcons::kCell) * TrophyIcons::kCell)};
            const int w = c->w, h = c->h;
            for (int y = 0; y < TrophyIcons::kCell; y++)
                for (int x = 0; x < TrophyIcons::kCell; x++) {
                    const int x0 = x * w / TrophyIcons::kCell, x1 = std::max(x0 + 1, (x + 1) * w / TrophyIcons::kCell);
                    const int y0 = y * h / TrophyIcons::kCell, y1 = std::max(y0 + 1, (y + 1) * h / TrophyIcons::kCell);
                    uint32_t sum[4] = {}, k = 0;
                    for (int sy = y0; sy < y1 && sy < h; sy++) {
                        const auto* row = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(c->pixels) +
                                                                            size_t(sy) * size_t(c->pitch));
                        for (int sx = x0; sx < x1 && sx < w; sx++, k++)
                            for (int b = 0; b < 4; b++) sum[b] += (row[sx] >> (b * 8)) & 0xFF;
                    }
                    uint32_t v = 0;
                    if (k)
                        for (int b = 0; b < 4; b++) v |= (sum[b] / k) << (b * 8);
                    pic.px[size_t(y) * TrophyIcons::kCell + size_t(x)] = v;
                }
            SDL_DestroySurface(c);
            pics.push_back(std::move(pic));
            return;
        }
    };
    for (int n = 1; n <= count; n++) read(n, false), read(n, true);
    if (pics.empty()) return t;
    t.cols = 16;
    t.rows = int((pics.size() + 15) / 16);
    const int pw = t.cols * TrophyIcons::kCell;
    t.argb.assign(size_t(pw) * size_t(t.rows * TrophyIcons::kCell), 0);
    t.cell.assign(size_t(count) + 1, -1);
    t.lock_cell.assign(size_t(count) + 1, -1);
    for (size_t i = 0; i < pics.size(); i++) {
        const int cx = int(i) % t.cols, cy = int(i) / t.cols;
        for (int y = 0; y < TrophyIcons::kCell; y++)
            std::copy_n(&pics[i].px[size_t(y) * TrophyIcons::kCell], TrophyIcons::kCell,
                        &t.argb[size_t(cy * TrophyIcons::kCell + y) * size_t(pw) + size_t(cx * TrophyIcons::kCell)]);
        (pics[i].lock ? t.lock_cell : t.cell)[size_t(pics[i].number)] = int(i);
    }
    return t;
}

// ---- the opt-in download: the player's own RetroAchievements Web API key fetches the set's badge list, then each badge
// (and its locked look) is saved into the icons folder. Run on a thread of its own; `progress` says how it goes.

struct TrophyDownload {
    enum State { Idle, Running, Done, NoKey, KeyRefused, NoNetwork, Unsupported };
    std::atomic<int> state{Idle};
    std::atomic<int> done{0}, total{0}, missing{0};
};

// A key as RetroAchievements gives it: letters and digits only (anything else is refused, so it can't change the URL).
inline bool trophy_key_valid(const std::string& key) {
    if (key.size() < 16 || key.size() > 64) return false;
    for (char c : key)
        if (!std::isalnum(static_cast<unsigned char>(c))) return false;
    return true;
}

namespace trophy_detail {
// The JSON string starting at body[at] (at its opening quote); simple escapes, \uXXXX past ASCII as '?'.
inline std::string json_string(const std::string& body, size_t at) {
    std::string out;
    if (at >= body.size() || body[at] != '"') return out;
    for (size_t i = at + 1; i < body.size() && body[i] != '"'; i++) {
        if (body[i] != '\\' || i + 1 >= body.size()) {
            out += body[i];
            continue;
        }
        const char e = body[++i];
        if (e == 'u' && i + 4 < body.size()) {
            const unsigned v = unsigned(std::stoul(body.substr(i + 1, 4), nullptr, 16));
            out += v < 0x80 ? char(v) : '?';
            i += 4;
        } else {
            out += e == 'n' ? '\n' : e == 't' ? '\t' : e;
        }
    }
    return out;
}
// The string value of "name" inside body[from, to), or "".
inline std::string json_field(const std::string& body, size_t from, size_t to, const char* name) {
    const size_t k = body.find(std::string("\"") + name + "\"", from);
    if (k == std::string::npos || k >= to) return {};
    size_t v = body.find(':', k);
    if (v == std::string::npos || v >= to) return {};
    v = body.find_first_not_of(" \t\r\n", v + 1);
    return v != std::string::npos && v < to ? json_string(body, v) : std::string{};
}
inline std::string title_key(const std::string& t) {
    std::string k;
    for (char c : t)
        if (std::isalnum(static_cast<unsigned char>(c))) k += char(std::tolower(static_cast<unsigned char>(c)));
    return k;
}
}  // namespace trophy_detail

// `ours`: each trophy's number and title, matched to the set's by title. `dir`: the icons folder.
inline void download_trophy_icons(int ra_game, const std::string& key, const std::vector<std::pair<int, std::string>>& ours,
                                  const std::filesystem::path& dir, TrophyDownload& progress) {
    using namespace trophy_detail;
    progress.done = 0, progress.missing = 0, progress.total = int(ours.size());
    if (!http_available()) return void(progress.state = TrophyDownload::Unsupported);
    if (!trophy_key_valid(key)) return void(progress.state = TrophyDownload::NoKey);
    progress.state = TrophyDownload::Running;
    std::string body;
    const int status = http_get("https://retroachievements.org/API/API_GetGameExtended.php?i=" + std::to_string(ra_game) +
                                    "&y=" + key,
                                body);
    if (status == 0) return void(progress.state = TrophyDownload::NoNetwork);
    if (status != 200 || body.find("\"Achievements\"") == std::string::npos)
        return void(progress.state = TrophyDownload::KeyRefused);
    // (each achievement is a flat object holding its BadgeName)
    std::vector<std::pair<std::string, std::string>> badges;  // (title key, badge name)
    for (size_t at = body.find("\"BadgeName\""); at != std::string::npos; at = body.find("\"BadgeName\"", at + 1)) {
        const size_t open = body.rfind('{', at), close = body.find('}', at);
        if (open == std::string::npos || close == std::string::npos) continue;
        const std::string badge = json_field(body, open, close, "BadgeName");
        bool digits = !badge.empty();
        for (char c : badge) digits = digits && std::isdigit(static_cast<unsigned char>(c));
        if (digits) badges.emplace_back(title_key(json_field(body, open, close, "Title")), badge);
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    for (const auto& [number, title] : ours) {
        const std::string want = title_key(title);
        const auto it = std::find_if(badges.begin(), badges.end(), [&](const auto& b) { return b.first == want; });
        bool saved = false;
        if (it != badges.end())
            for (const char* suffix : {"", "_lock"}) {
                std::string png;
                if (http_get("https://media.retroachievements.org/Badge/" + it->second + suffix + ".png", png) != 200 ||
                    png.size() < 8 || png.compare(1, 3, "PNG") != 0)
                    continue;
                std::ofstream f(dir / (std::to_string(number) + suffix + ".png"), std::ios::binary);
                f.write(png.data(), std::streamsize(png.size()));
                saved = saved || (f.good() && *suffix == 0);
            }
        if (!saved) progress.missing++;
        progress.done++;
    }
    progress.state = TrophyDownload::Done;
}

}  // namespace ntr
