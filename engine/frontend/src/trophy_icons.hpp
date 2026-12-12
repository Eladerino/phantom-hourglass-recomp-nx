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
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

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

}  // namespace ntr
