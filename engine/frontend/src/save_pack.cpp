// A save pack for the dev sandbox's story save library (save_pack.hpp).
#include "save_pack.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>

namespace ntr::dev {

namespace fs = std::filesystem;

// ---- inflate (RFC 1951; canonical Huffman decoding, after zlib's contrib/puff) ----------------------------------------

namespace {

struct BitIn {
    const uint8_t* d;
    size_t n;
    size_t at = 0;
    uint32_t buf = 0;
    int cnt = 0;
    bool bad = false;
    int bits(int need) {
        uint32_t v = buf;
        while (cnt < need) {
            if (at >= n) {
                bad = true;
                return 0;
            }
            v |= uint32_t(d[at++]) << cnt;
            cnt += 8;
        }
        buf = need < 32 ? v >> need : 0;
        cnt -= need;
        return int(v & ((1u << need) - 1));
    }
};

struct Huff {
    short count[16];
    short symbol[288];
};

bool build(Huff& h, const short* length, int n) {
    std::fill(std::begin(h.count), std::end(h.count), short(0));
    for (int s = 0; s < n; s++) h.count[length[s]]++;
    if (h.count[0] == n) return true;  // (no codes: nothing can be decoded with it)
    int left = 1;
    for (int len = 1; len <= 15; len++) {
        left = (left << 1) - h.count[len];
        if (left < 0) return false;  // (over-subscribed)
    }
    short offs[16] = {};
    for (int len = 1; len < 15; len++) offs[len + 1] = short(offs[len] + h.count[len]);
    for (int s = 0; s < n; s++)
        if (length[s]) h.symbol[offs[length[s]]++] = short(s);
    return true;
}

int decode(BitIn& in, const Huff& h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        code |= in.bits(1);
        if (in.bad) return -1;
        const int count = h.count[len];
        if (code - count < first) return h.symbol[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

constexpr short kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr short kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr int kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                               193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr short kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

bool codes(BitIn& in, std::vector<uint8_t>& out, const Huff& lit, const Huff& dist, size_t limit) {
    for (;;) {
        int sym = decode(in, lit);
        if (sym < 0) return false;
        if (sym < 256) {
            if (out.size() >= limit) return false;
            out.push_back(uint8_t(sym));
        } else if (sym == 256) {
            return true;
        } else {
            sym -= 257;
            if (sym >= 29) return false;
            const int len = kLenBase[sym] + in.bits(kLenExtra[sym]);
            const int ds = decode(in, dist);
            if (ds < 0 || ds >= 30) return false;
            const size_t back = size_t(kDistBase[ds] + in.bits(kDistExtra[ds]));
            if (in.bad || back > out.size() || out.size() + size_t(len) > limit) return false;
            const size_t from = out.size() - back;
            for (int i = 0; i < len; i++) {
                const uint8_t b = out[from + size_t(i)];
                out.push_back(b);
            }
        }
    }
}

}  // namespace

bool inflate(const uint8_t* data, size_t size, std::vector<uint8_t>& out, size_t limit) {
    out.clear();
    BitIn in{data, size};
    int last = 0;
    do {
        last = in.bits(1);
        const int type = in.bits(2);
        if (in.bad) return false;
        if (type == 0) {  // stored
            in.buf = 0, in.cnt = 0;
            if (in.n - in.at < 4) return false;
            const size_t len = size_t(in.d[in.at]) | size_t(in.d[in.at + 1]) << 8;
            const size_t nlen = size_t(in.d[in.at + 2]) | size_t(in.d[in.at + 3]) << 8;
            in.at += 4;
            if (len != (~nlen & 0xFFFF) || in.n - in.at < len || out.size() + len > limit) return false;
            out.insert(out.end(), in.d + in.at, in.d + in.at + len);
            in.at += len;
        } else if (type == 1) {  // fixed codes
            static Huff lit, dist;
            static const bool built = [] {
                short l[288];
                int s = 0;
                for (; s < 144; s++) l[s] = 8;
                for (; s < 256; s++) l[s] = 9;
                for (; s < 280; s++) l[s] = 7;
                for (; s < 288; s++) l[s] = 8;
                build(lit, l, 288);
                for (s = 0; s < 30; s++) l[s] = 5;
                build(dist, l, 30);
                return true;
            }();
            (void)built;
            if (!codes(in, out, lit, dist, limit)) return false;
        } else if (type == 2) {  // dynamic codes
            const int nlen = in.bits(5) + 257, ndist = in.bits(5) + 1, ncode = in.bits(4) + 4;
            if (in.bad || nlen > 286 || ndist > 30) return false;
            static constexpr short kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            short lengths[320] = {};
            for (int i = 0; i < ncode; i++) lengths[kOrder[i]] = short(in.bits(3));
            Huff lencode, lit, dist;
            if (in.bad || !build(lencode, lengths, 19)) return false;
            int at = 0;
            while (at < nlen + ndist) {
                int sym = decode(in, lencode);
                if (sym < 0) return false;
                if (sym < 16) {
                    lengths[at++] = short(sym);
                } else {
                    short len = 0;
                    int rep = 0;
                    if (sym == 16) {
                        if (at == 0) return false;
                        len = lengths[at - 1];
                        rep = 3 + in.bits(2);
                    } else if (sym == 17) {
                        rep = 3 + in.bits(3);
                    } else {
                        rep = 11 + in.bits(7);
                    }
                    if (in.bad || at + rep > nlen + ndist) return false;
                    while (rep--) lengths[at++] = len;
                }
            }
            if (lengths[256] == 0) return false;  // (no end-of-block code)
            if (!build(lit, lengths, nlen) || !build(dist, lengths + nlen, ndist)) return false;
            if (!codes(in, out, lit, dist, limit)) return false;
        } else {
            return false;
        }
    } while (!last);
    return true;
}

// ---- zip --------------------------------------------------------------------------------------------------------------

namespace {

uint32_t le16(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8; }
uint32_t le32(const uint8_t* p) { return le16(p) | le16(p + 2) << 16; }

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

bool read_zip(const std::vector<uint8_t>& zip, const std::vector<std::string>& extensions, std::vector<ZipEntry>& out,
              std::string& error) {
    out.clear();
    constexpr size_t kMaxFile = 64u << 20;  // (no save chip, and no readme, is that large)
    const size_t n = zip.size();
    if (n < 22) return error = "not a zip file", false;
    size_t eocd = n;  // the end of central directory record: at most 64 KB of comment after it
    for (size_t i = n - 22 + 1; i-- > 0 && n - i <= 22 + 0xFFFF;)
        if (le32(&zip[i]) == 0x06054b50u) {
            eocd = i;
            break;
        }
    if (eocd == n) return error = "not a zip file (no central directory)", false;
    const uint32_t entries = le16(&zip[eocd + 10]);
    size_t at = le32(&zip[eocd + 16]);
    for (uint32_t e = 0; e < entries; e++) {
        if (at > n || n - at < 46 || le32(&zip[at]) != 0x02014b50u) return error = "the zip's directory is damaged", false;
        const uint32_t flags = le16(&zip[at + 8]), method = le16(&zip[at + 10]);
        const size_t csize = le32(&zip[at + 20]), usize = le32(&zip[at + 24]);
        const size_t nlen = le16(&zip[at + 28]), xlen = le16(&zip[at + 30]), clen = le16(&zip[at + 32]);
        const size_t local = le32(&zip[at + 42]);
        if (n - at - 46 < nlen) return error = "the zip's directory is damaged", false;
        std::string name(reinterpret_cast<const char*>(&zip[at + 46]), nlen);
        std::replace(name.begin(), name.end(), '\\', '/');
        at += 46 + nlen + xlen + clen;
        if (name.empty() || name.back() == '/') continue;
        const std::string ln = lower(name);
        const bool wanted = std::any_of(extensions.begin(), extensions.end(), [&](const std::string& x) {
            return ln.size() >= x.size() && ln.compare(ln.size() - x.size(), x.size(), lower(x)) == 0;
        });
        if (!wanted) continue;
        if (flags & 1) return error = name + " is encrypted", false;
        if (usize > kMaxFile || csize == 0xFFFFFFFFu) return error = name + " is too large", false;
        if (local > n || n - local < 30 || le32(&zip[local]) != 0x04034b50u) return error = name + ": damaged entry", false;
        const size_t data = local + 30 + le16(&zip[local + 26]) + le16(&zip[local + 28]);
        if (data > n || n - data < csize) return error = name + ": cut short", false;
        ZipEntry z{name, {}};
        if (method == 0) {
            if (csize != usize) return error = name + ": damaged entry", false;
            z.data.assign(zip.begin() + std::ptrdiff_t(data), zip.begin() + std::ptrdiff_t(data + csize));
        } else if (method == 8) {
            if (!inflate(&zip[data], csize, z.data, usize) || z.data.size() != usize)
                return error = name + ": could not be unpacked", false;
        } else {
            return error = name + ": packed in a way this cannot read (method " + std::to_string(method) + ")", false;
        }
        out.push_back(std::move(z));
    }
    return true;
}

// ---- the readme -------------------------------------------------------------------------------------------------------

std::string readme_game(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    for (int i = 0; i < 5 && std::getline(in, line); i++) {
        const std::string l = lower(line);
        if (l.find("phantom hourglass") != std::string::npos) return "ph";
        if (l.find("spirit tracks") != std::string::npos) return "st";
    }
    return "";
}

namespace {

std::string tidy(std::string s) {
    std::replace(s.begin(), s.end(), '\t', ' ');
    std::string out;
    for (char c : s) {
        if (c == '\r') continue;
        if (c == ' ' && (out.empty() || out.back() == ' ')) continue;
        out += c;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

}  // namespace

std::vector<PackPoint> parse_readme(const std::string& text) {
    std::vector<PackPoint> out;
    std::istringstream in(text);
    std::string line;
    std::string last_head;  // "New:" when a line under it carries on its list
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // "7-1: Temple of Wind"
        size_t i = 0;
        while (i < line.size() && std::isdigit(static_cast<unsigned char>(line[i]))) i++;
        if (i > 0 && i + 3 <= line.size() && line[i] == '-' && (line[i + 1] == '1' || line[i + 1] == '2') &&
            line[i + 2] == ':') {
            PackPoint p;
            p.save = std::atoi(line.substr(0, i).c_str());
            p.file = line[i + 1] - '0';
            p.place = tidy(line.substr(i + 3));
            out.push_back(std::move(p));
            last_head.clear();
            continue;
        }
        if (out.empty() || line.empty() || (line[0] != '\t' && line[0] != ' ')) {
            if (!line.empty() && line[0] != '\t' && line[0] != ' ') last_head.clear();
            continue;
        }
        std::string t = tidy(line);
        if (t.empty()) continue;
        // "New:	Oshus's Sword" / "		Wooden Shield" (the list carries on) / "Note:	..."
        const size_t colon = t.find(':');
        if (colon != std::string::npos && colon < 6 && t.find(' ') > colon) {
            last_head = t.substr(0, colon + 1);
            out.back().details.push_back(t);
        } else if (!last_head.empty()) {
            out.back().details.push_back(last_head + " " + t);
        } else {
            out.back().details.push_back(t);
        }
    }
    return out;
}

std::string pack_label(int save, const std::vector<PackPoint>& points) {
    std::string a, b;
    for (const PackPoint& p : points)
        if (p.save == save) (p.file == 1 ? a : b) = p.place;
    char num[8];
    std::snprintf(num, sizeof num, "%02d", save);
    std::string label = num;
    if (a.empty() && b.empty()) return label;
    label += ": " + (a.empty() ? b : a);
    if (!a.empty() && !b.empty()) {
        // the second file's place, without what it shares with the first ("Temple of Wind, before boss" -> "before boss")
        std::string second = b;
        if (b.size() > a.size() + 2 && b.compare(0, a.size(), a) == 0 && b.compare(a.size(), 2, ", ") == 0)
            second = b.substr(a.size() + 2);
        if (second != a) label += " / " + second;
    }
    return label;
}

// ---- import -----------------------------------------------------------------------------------------------------------

namespace {

std::string dir_of(const std::string& path) {
    const size_t s = path.rfind('/');
    return s == std::string::npos ? std::string() : path.substr(0, s);
}

// "Saves07" -> 7; -1 if the name has no number.
int number_in(const std::string& name) {
    size_t i = 0;
    while (i < name.size() && !std::isdigit(static_cast<unsigned char>(name[i]))) i++;
    if (i == name.size()) return -1;
    return std::atoi(name.c_str() + i);
}

bool write_file(const fs::path& p, const void* data, size_t size) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(static_cast<const char*>(data), std::streamsize(size));
    return bool(f);
}

}  // namespace

ImportResult import_save_pack(const std::vector<ZipEntry>& files, const fs::path& games_dir) {
    ImportResult r;
    bool any_readme = false;
    for (const ZipEntry& readme : files) {
        if (lower(readme.name).size() < 4 || lower(readme.name).substr(readme.name.size() - 4) != ".txt") continue;
        const std::string text(readme.data.begin(), readme.data.end());
        const std::string game = readme_game(text);
        if (game.empty()) continue;
        any_readme = true;
        const std::vector<PackPoint> points = parse_readme(text);
        const std::string root = dir_of(readme.name);
        const fs::path dest = games_dir / game / "dev" / "saves";
        std::error_code ec;
        fs::create_directories(dest, ec);
        std::map<int, const ZipEntry*> saves;  // (one per numbered folder: root/SavesNN/<name>.sav)
        for (const ZipEntry& f : files) {
            const std::string ln = lower(f.name);
            if (ln.size() < 4 || ln.substr(ln.size() - 4) != ".sav") continue;
            const std::string dir = dir_of(f.name);
            if (dir_of(dir) != root) continue;
            const int num = number_in(dir.substr(root.empty() ? 0 : root.size() + 1));
            const size_t n = f.data.size();
            if (num < 0 || n < 512 || (n & (n - 1)) != 0) continue;
            saves.emplace(num, &f);
        }
        for (const auto& [num, f] : saves) {
            char stem[16];
            std::snprintf(stem, sizeof stem, "%02d", num);
            std::string txt = pack_label(num, points) + "\n";
            for (const PackPoint& p : points) {
                if (p.save != num) continue;
                txt += "\nFile " + std::to_string(p.file) + ": " + p.place + "\n";
                for (const std::string& d : p.details) txt += "  " + d + "\n";
            }
            if (!write_file(dest / (std::string(stem) + ".sav"), f->data.data(), f->data.size()) ||
                !write_file(dest / (std::string(stem) + ".txt"), txt.data(), txt.size())) {
                r.error = "could not write to " + dest.string();
                return r;
            }
            (game == "ph" ? r.ph : r.st)++;
        }
    }
    if (r.ph + r.st == 0)
        r.error = any_readme ? "the pack's readme was found, but no SavesNN folders with a .sav beside it"
                             : "no readme naming Phantom Hourglass or Spirit Tracks in the pack";
    return r;
}

ImportResult import_save_pack_zip(const fs::path& zip, const fs::path& games_dir) {
    ImportResult r;
    std::error_code ec;
    const auto size = fs::file_size(zip, ec);
    if (ec || size > (512u << 20)) {
        r.error = ec ? "cannot read " + zip.string() : "the zip is too large";
        return r;
    }
    std::ifstream f(zip, std::ios::binary);
    std::vector<uint8_t> bytes(std::istreambuf_iterator<char>(f), {});
    std::vector<ZipEntry> files;
    if (!read_zip(bytes, {".sav", ".txt"}, files, r.error)) return r;
    return import_save_pack(files, games_dir);
}

}  // namespace ntr::dev
