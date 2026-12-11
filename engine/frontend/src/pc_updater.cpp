#include "pc_updater.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace ntr::updater {
namespace {

constexpr const char* kReleasesUrl =
    "https://api.github.com/repos/dguillot-gh/phantom-tracks/releases?per_page=20";
constexpr const char* kTagPrefix = "suite-v";

// ---- Minimal JSON scanner for GitHub Releases API ---------------------------------------------------------------

void skip_ws(const std::string& s, size_t& i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
}

bool parse_json_string(const std::string& s, size_t& i, std::string& out) {
    skip_ws(s, i);
    if (i >= s.size() || s[i] != '"') return false;
    i++;
    out.clear();
    while (i < s.size()) {
        const char c = s[i++];
        if (c == '"') return true;
        if (c == '\\' && i < s.size()) {
            const char e = s[i++];
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u':
                    if (i + 4 <= s.size()) i += 4;
                    out.push_back('?');
                    break;
                default: out.push_back(e); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

void skip_json_value(const std::string& s, size_t& i) {
    skip_ws(s, i);
    if (i >= s.size()) return;
    const char c = s[i];
    if (c == '"') {
        std::string tmp;
        parse_json_string(s, i, tmp);
        return;
    }
    if (c == '{' || c == '[') {
        const char open = c;
        const char close = (c == '{') ? '}' : ']';
        int depth = 0;
        while (i < s.size()) {
            if (s[i] == '"') {
                std::string tmp;
                parse_json_string(s, i, tmp);
                continue;
            }
            if (s[i] == open) depth++;
            else if (s[i] == close) {
                depth--;
                i++;
                if (depth <= 0) return;
                continue;
            }
            i++;
        }
        return;
    }
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' && !std::isspace(static_cast<unsigned char>(s[i])))
        i++;
}

bool parse_json_bool(const std::string& s, size_t& i, bool& out) {
    skip_ws(s, i);
    if (s.compare(i, 4, "true") == 0) {
        i += 4;
        out = true;
        return true;
    }
    if (s.compare(i, 5, "false") == 0) {
        i += 5;
        out = false;
        return true;
    }
    skip_json_value(s, i);
    return false;
}

bool parse_json_u64(const std::string& s, size_t& i, uint64_t& out) {
    skip_ws(s, i);
    uint64_t v = 0;
    bool any = false;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
        any = true;
        v = v * 10 + uint64_t(s[i] - '0');
        i++;
    }
    if (!any) {
        skip_json_value(s, i);
        return false;
    }
    out = v;
    return true;
}

struct RawAsset {
    std::string name;
    std::string url;
    uint64_t size = 0;
};

std::vector<RawAsset> parse_assets_array(const std::string& s, size_t& i) {
    std::vector<RawAsset> assets;
    skip_ws(s, i);
    if (i >= s.size() || s[i] != '[') {
        skip_json_value(s, i);
        return assets;
    }
    i++;
    while (i < s.size()) {
        skip_ws(s, i);
        if (i >= s.size() || s[i] == ']') {
            if (i < s.size()) i++;
            break;
        }
        if (s[i] == ',') {
            i++;
            continue;
        }
        if (s[i] != '{') {
            skip_json_value(s, i);
            continue;
        }
        i++;
        RawAsset a;
        while (i < s.size()) {
            skip_ws(s, i);
            if (i >= s.size() || s[i] == '}') {
                if (i < s.size()) i++;
                break;
            }
            if (s[i] == ',') {
                i++;
                continue;
            }
            std::string key;
            if (!parse_json_string(s, i, key)) break;
            skip_ws(s, i);
            if (i < s.size() && s[i] == ':') i++;
            if (key == "name") parse_json_string(s, i, a.name);
            else if (key == "browser_download_url") parse_json_string(s, i, a.url);
            else if (key == "size") parse_json_u64(s, i, a.size);
            else skip_json_value(s, i);
        }
        if (!a.name.empty() && !a.url.empty()) assets.push_back(std::move(a));
    }
    return assets;
}

// ---- Version comparison -----------------------------------------------------------------------------------------

struct ParsedVer {
    std::array<int, 3> nums{};
    std::string pre;
};

ParsedVer parse_ver(const std::string& raw) {
    ParsedVer p;
    std::string s = clean_version(raw);
    const size_t dash = s.find('-');
    std::string core = (dash == std::string::npos) ? s : s.substr(0, dash);
    if (dash != std::string::npos) p.pre = s.substr(dash + 1);
    size_t pos = 0;
    for (int k = 0; k < 3 && pos < core.size(); k++) {
        const size_t dot = core.find('.', pos);
        const std::string part = (dot == std::string::npos) ? core.substr(pos) : core.substr(pos, dot - pos);
        p.nums[size_t(k)] = std::atoi(part.c_str());
        if (dot == std::string::npos) break;
        pos = dot + 1;
    }
    return p;
}

int compare_pre(const std::string& a, const std::string& b) {
    if (a.empty() && b.empty()) return 0;
    if (a.empty()) return 1;   // stable > prerelease
    if (b.empty()) return -1;  // prerelease < stable
    // Split on '.' and compare numeric segments numerically, others lexicographically.
    size_t ia = 0, ib = 0;
    while (ia < a.size() || ib < b.size()) {
        if (ia >= a.size()) return -1;
        if (ib >= b.size()) return 1;
        const size_t da = a.find('.', ia);
        const size_t db = b.find('.', ib);
        const std::string sa = (da == std::string::npos) ? a.substr(ia) : a.substr(ia, da - ia);
        const std::string sb = (db == std::string::npos) ? b.substr(ib) : b.substr(ib, db - ib);
        auto is_num = [](const std::string& t) {
            return !t.empty() && std::all_of(t.begin(), t.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
        };
        if (is_num(sa) && is_num(sb)) {
            const int na = std::atoi(sa.c_str()), nb = std::atoi(sb.c_str());
            if (na != nb) return na < nb ? -1 : 1;
        } else if (sa != sb) {
            // Handle "pre1" vs "pre2" or "rc1" vs "rc2" cleanly: compare prefix then trailing digits if same prefix.
            auto split_prefix = [](const std::string& t, std::string& pfx, int& num) {
                size_t k = t.size();
                while (k > 0 && std::isdigit(static_cast<unsigned char>(t[k - 1]))) k--;
                pfx = t.substr(0, k);
                num = (k < t.size()) ? std::atoi(t.substr(k).c_str()) : -1;
            };
            std::string pa, pb;
            int na = -1, nb = -1;
            split_prefix(sa, pa, na);
            split_prefix(sb, pb, nb);
            if (pa == pb && na >= 0 && nb >= 0) {
                if (na != nb) return na < nb ? -1 : 1;
            } else {
                return sa < sb ? -1 : 1;
            }
        }
        ia = (da == std::string::npos) ? a.size() : da + 1;
        ib = (db == std::string::npos) ? b.size() : db + 1;
    }
    return 0;
}

bool wants_asset(const std::string& name, Platform p) {
    if (p == Platform::Windows) {
        return name == "PhantomTracks.exe" || name == "PhantomTracks-windows.zip" ||
               (name.find("windows") != std::string::npos && name.size() > 4 &&
                name.compare(name.size() - 4, 4, ".zip") == 0);
    }
    return name == "PhantomTracks-x86_64.AppImage" ||
           (name.size() > 9 && name.compare(name.size() - 9, 9, ".AppImage") == 0);
}

// ---- HTTP transport ---------------------------------------------------------------------------------------------

#ifdef _WIN32
std::wstring to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

bool winhttp_get(const std::string& url, const std::string& ua, const std::string& accept, std::string* body_out,
                 const fs::path* file_out, const std::function<void(float)>& on_progress, std::string& err) {
    std::wstring wurl = to_wide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {};
    wchar_t path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(wurl.c_str(), DWORD(wurl.size()), 0, &uc)) {
        err = "Invalid update URL";
        return false;
    }

    HINTERNET hSession = WinHttpOpen(to_wide(ua).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        err = "WinHttpOpen failed";
        return false;
    }
    WinHttpSetTimeouts(hSession, 10000, 10000, 15000, 30000);

    HINTERNET hConnect = WinHttpConnect(hSession, host, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        err = "Could not connect to GitHub";
        return false;
    }

    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                        WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        err = "WinHttpOpenRequest failed";
        return false;
    }

    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

    std::wstring hdrs;
    if (!accept.empty()) hdrs = L"Accept: " + to_wide(accept) + L"\r\n";

    bool ok = WinHttpSendRequest(hReq, hdrs.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : hdrs.c_str(),
                                 DWORD(hdrs.size()), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
              WinHttpReceiveResponse(hReq, nullptr);
    DWORD status = 0;
    DWORD status_sz = sizeof(status);
    if (ok) WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &status_sz, nullptr);

    if (!ok || status < 200 || status >= 300) {
        err = status ? ("HTTP " + std::to_string(status)) : "Network request failed";
        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    uint64_t total_len = 0;
    wchar_t cl_buf[64] = {};
    DWORD cl_sz = sizeof(cl_buf);
    if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CONTENT_LENGTH, nullptr, cl_buf, &cl_sz, nullptr)) {
        total_len = _wcstoui64(cl_buf, nullptr, 10);
    }

    std::ofstream fout;
    if (file_out) {
        std::error_code ec;
        fs::create_directories(file_out->parent_path(), ec);
        fout.open(*file_out, std::ios::binary | std::ios::trunc);
        if (!fout) {
            err = "Cannot write update file";
            WinHttpCloseHandle(hReq);
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return false;
        }
    }

    std::vector<char> buf(65536);
    uint64_t received = 0;
    bool read_ok = true;  // (a dropped connection ends the loop with an error, not as the end of the body)
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hReq, &avail)) {
            read_ok = false;
            break;
        }
        if (avail == 0) break;
        const DWORD chunk = std::min<DWORD>(avail, DWORD(buf.size()));
        DWORD read_bytes = 0;
        if (!WinHttpReadData(hReq, buf.data(), chunk, &read_bytes) || read_bytes == 0) {
            read_ok = false;
            break;
        }
        if (body_out) body_out->append(buf.data(), read_bytes);
        if (file_out) fout.write(buf.data(), std::streamsize(read_bytes));
        received += read_bytes;
        if (on_progress && total_len > 0) on_progress(std::min(1.0f, float(received) / float(total_len)));
    }
    if (file_out) {
        fout.close();
        if (!fout) read_ok = false;
    }

    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    if (!read_ok || (total_len > 0 && received != total_len)) {
        err = "Download interrupted";
        return false;
    }
    if (on_progress) on_progress(1.0f);
    return true;
}
#else
// Runs curl with `args` (no shell: nothing in a path or URL is interpreted), its output into `body_out` if given.
bool run_curl(const std::vector<std::string>& args, std::string* body_out) {
    int fds[2] = {-1, -1};
    if (body_out && pipe(fds) != 0) return false;
    const pid_t pid = fork();
    if (pid < 0) {
        if (body_out) close(fds[0]), close(fds[1]);
        return false;
    }
    if (pid == 0) {
        if (body_out) {
            dup2(fds[1], STDOUT_FILENO);
            close(fds[0]), close(fds[1]);
        } else {
            const int devnull = open("/dev/null", O_WRONLY);
            if (devnull >= 0) dup2(devnull, STDOUT_FILENO);
        }
        const int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) dup2(devnull, STDERR_FILENO);
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>("curl"));
        for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execvp("curl", argv.data());
        _exit(127);
    }
    if (body_out) {
        close(fds[1]);
        char buf[4096];
        for (;;) {
            const ssize_t n = read(fds[0], buf, sizeof(buf));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            body_out->append(buf, size_t(n));
        }
        close(fds[0]);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
#endif

bool http_get_text(const std::string& url, const std::string& ua, const std::string& accept, std::string& body,
                   std::string& err) {
#ifdef _WIN32
    return winhttp_get(url, ua, accept, &body, nullptr, {}, err);
#else
    std::vector<std::string> args = {"-fsSL", "-A", ua};
    if (!accept.empty()) args.push_back("-H"), args.push_back("Accept: " + accept);
    args.push_back(url);
    if (!run_curl(args, &body) || body.empty()) {
        err = "Network request failed";
        return false;
    }
    return true;
#endif
}

// ---- SHA-256 (FIPS 180-4), to check a download against the release's SHA256SUMS.txt -------------------------------

class Sha256 {
public:
    void update(const uint8_t* p, size_t n) {
        len_ += n;
        while (n > 0) {
            const size_t take = std::min(n, size_t(64) - used_);
            std::memcpy(block_ + used_, p, take);
            used_ += take, p += take, n -= take;
            if (used_ == 64) compress(), used_ = 0;
        }
    }
    std::string hex() {
        const uint64_t bits = len_ * 8;
        const uint8_t one = 0x80, zero = 0;
        update(&one, 1);
        while (used_ != 56) update(&zero, 1);
        uint8_t lb[8];
        for (int i = 0; i < 8; i++) lb[i] = uint8_t(bits >> (56 - 8 * i));
        update(lb, 8);
        static const char* kHex = "0123456789abcdef";
        std::string out;
        for (uint32_t v : h_)
            for (int s = 28; s >= 0; s -= 4) out.push_back(kHex[(v >> s) & 0xF]);
        return out;
    }

private:
    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void compress() {
        static constexpr uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = uint32_t(block_[4 * i]) << 24 | uint32_t(block_[4 * i + 1]) << 16 | uint32_t(block_[4 * i + 2]) << 8 |
                   uint32_t(block_[4 * i + 3]);
        for (int i = 16; i < 64; i++) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4], f = h_[5], g = h_[6], h = h_[7];
        for (int i = 0; i < 64; i++) {
            const uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            h = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
        }
        h_[0] += a, h_[1] += b, h_[2] += c, h_[3] += d, h_[4] += e, h_[5] += f, h_[6] += g, h_[7] += h;
    }
    uint32_t h_[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t block_[64] = {};
    size_t used_ = 0;
    uint64_t len_ = 0;
};

bool is_github_url(const std::string& url) {
    return url.rfind("https://github.com/", 0) == 0 || url.rfind("https://api.github.com/", 0) == 0;
}

#ifdef _WIN32
std::string to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// A path as a PowerShell single-quoted string: ' doubled, so any folder name is taken literally.
std::wstring ps_quote(const fs::path& p) {
    std::wstring out = L"'";
    for (wchar_t c : p.wstring()) {
        out.push_back(c);
        if (c == L'\'' || c == L'‘' || c == L'’' || c == L'‚' || c == L'‛') out.push_back(c);
    }
    out.push_back(L'\'');
    return out;
}
#endif

}  // namespace

std::string clean_version(const std::string& build_label) {
    std::string s = build_label;
    // Strip trailing " (commit)"
    if (const size_t sp = s.find(' '); sp != std::string::npos) s.resize(sp);
    // Strip leading 'v' or 'V'
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
    // Strip "-dirty"
    constexpr const char* kDirty = "-dirty";
    if (s.size() >= 6 && s.compare(s.size() - 6, 6, kDirty) == 0) s.resize(s.size() - 6);
    return s;
}

int compare_versions(const std::string& a, const std::string& b) {
    const ParsedVer pa = parse_ver(a);
    const ParsedVer pb = parse_ver(b);
    for (int i = 0; i < 3; i++) {
        if (pa.nums[size_t(i)] != pb.nums[size_t(i)]) return pa.nums[size_t(i)] < pb.nums[size_t(i)] ? -1 : 1;
    }
    return compare_pre(pa.pre, pb.pre);
}

std::optional<ReleaseInfo> find_release(const std::string& json, const std::string& current_version,
                                        Platform platform) {
    const std::string cur = clean_version(current_version);
    const bool include_pre = (cur.find('-') != std::string::npos);

    size_t i = 0;
    skip_ws(json, i);
    if (i >= json.size() || json[i] != '[') return std::nullopt;
    i++;

    std::optional<ReleaseInfo> best;
    while (i < json.size()) {
        skip_ws(json, i);
        if (i >= json.size() || json[i] == ']') break;
        if (json[i] == ',') {
            i++;
            continue;
        }
        if (json[i] != '{') {
            skip_json_value(json, i);
            continue;
        }
        i++;

        std::string tag, html_url;
        bool draft = false, prerelease = false;
        std::vector<RawAsset> assets;

        while (i < json.size()) {
            skip_ws(json, i);
            if (i >= json.size() || json[i] == '}') {
                if (i < json.size()) i++;
                break;
            }
            if (json[i] == ',') {
                i++;
                continue;
            }
            std::string key;
            if (!parse_json_string(json, i, key)) break;
            skip_ws(json, i);
            if (i < json.size() && json[i] == ':') i++;
            if (key == "tag_name") parse_json_string(json, i, tag);
            else if (key == "html_url") parse_json_string(json, i, html_url);
            else if (key == "draft") parse_json_bool(json, i, draft);
            else if (key == "prerelease") parse_json_bool(json, i, prerelease);
            else if (key == "assets") assets = parse_assets_array(json, i);
            else skip_json_value(json, i);
        }

        if (draft) continue;
        if (prerelease && !include_pre) continue;
        if (tag.rfind(kTagPrefix, 0) != 0) continue;

        const std::string ver = tag.substr(std::char_traits<char>::length(kTagPrefix));
        if (compare_versions(ver, cur) <= 0) continue;

        RawAsset chosen;
        std::string sums_url;
        for (const auto& a : assets) {
            if (a.name == "SHA256SUMS.txt") sums_url = a.url;
            else if ((chosen.url.empty() || a.name == "PhantomTracks.exe") && wants_asset(a.name, platform))
                chosen = a;  // (the one-file exe over a zip when a release has both)
        }
        if (chosen.url.empty()) continue;

        if (!best || compare_versions(ver, best->version) > 0) {
            ReleaseInfo ri;
            ri.tag = tag;
            ri.version = ver;
            ri.html_url = html_url;
            ri.asset_name = chosen.name;
            ri.asset_url = chosen.url;
            ri.asset_size = chosen.size;
            ri.sums_url = sums_url;
            ri.prerelease = prerelease;
            best = std::move(ri);
        }
    }
    return best;
}

std::optional<ReleaseInfo> check_now(const std::string& current_version, std::string& error_out) {
    error_out.clear();
    const std::string ua = "PhantomTracks/" + clean_version(current_version);
    std::string body;
    if (!http_get_text(kReleasesUrl, ua, "application/vnd.github+json", body, error_out)) {
        if (error_out.empty()) error_out = "Update check failed";
        return std::nullopt;
    }
#ifdef _WIN32
    return find_release(body, current_version, Platform::Windows);
#else
    return find_release(body, current_version, Platform::Linux);
#endif
}

std::string sha256_hex(const std::string& data) {
    Sha256 h;
    h.update(reinterpret_cast<const uint8_t*>(data.data()), data.size());
    return h.hex();
}

std::string sha256_file_hex(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    Sha256 h;
    std::vector<char> buf(65536);
    while (f) {
        f.read(buf.data(), std::streamsize(buf.size()));
        const std::streamsize n = f.gcount();
        if (n > 0) h.update(reinterpret_cast<const uint8_t*>(buf.data()), size_t(n));
    }
    if (f.bad()) return {};
    return h.hex();
}

std::string expected_sha256(const std::string& sums, const std::string& asset_name) {
    std::istringstream in(sums);
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.size() < 66) continue;  // 64 hex digits, a separator, a name
        std::string hash = line.substr(0, 64);
        size_t k = 64;
        while (k < line.size() && (line[k] == ' ' || line[k] == '*')) k++;
        std::string name = line.substr(k);
        if (const size_t slash = name.find_last_of("/\\"); slash != std::string::npos) name.erase(0, slash + 1);
        if (name != asset_name) continue;
        std::transform(hash.begin(), hash.end(), hash.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (std::all_of(hash.begin(), hash.end(), [](unsigned char c) { return std::isxdigit(c) != 0; })) return hash;
    }
    return {};
}

bool download_release(const ReleaseInfo& rel, const fs::path& dest_dir,
                      const std::function<void(float)>& on_progress, std::string& error_out) {
    error_out.clear();
    std::error_code ec;
    if (!is_github_url(rel.asset_url) || !is_github_url(rel.sums_url)) {
        // (every suite release carries SHA256SUMS.txt; an update that cannot be checked is not installed)
        error_out = rel.sums_url.empty() ? "Update has no checksum file" : "Unexpected download address";
        return false;
    }
    if (rel.asset_name.find_first_of("/\\") != std::string::npos || rel.asset_name.find("..") != std::string::npos) {
        error_out = "Unexpected update file name";
        return false;
    }

    std::string sums;
    if (!http_get_text(rel.sums_url, "PhantomTracks/1.0", "", sums, error_out)) {
        if (error_out.empty()) error_out = "Could not download the checksum file";
        return false;
    }
    const std::string want_sha = expected_sha256(sums, rel.asset_name);
    if (want_sha.empty()) {
        error_out = "The checksum file does not list " + rel.asset_name;
        return false;
    }

    fs::create_directories(dest_dir, ec);
    const fs::path final_path = dest_dir / rel.asset_name;
    const fs::path part_path = dest_dir / (rel.asset_name + ".part");
    fs::remove(part_path, ec);

#ifdef _WIN32
    if (!winhttp_get(rel.asset_url, "PhantomTracks/1.0", "", nullptr, &part_path, on_progress, error_out)) {
        fs::remove(part_path, ec);
        return false;
    }
#else
    if (!run_curl({"-fsSL", "-o", part_path.string(), rel.asset_url}, nullptr)) {
        error_out = "Download failed";
        fs::remove(part_path, ec);
        return false;
    }
#endif
    const uint64_t got = fs::file_size(part_path, ec);
    if (ec || (rel.asset_size > 0 && got != rel.asset_size)) {
        error_out = "Download incomplete";
        fs::remove(part_path, ec);
        return false;
    }
    if (sha256_file_hex(part_path) != want_sha) {
        error_out = "Download failed its checksum";
        fs::remove(part_path, ec);
        return false;
    }
    if (on_progress) on_progress(1.0f);
    fs::remove(final_path, ec);
    fs::rename(part_path, final_path, ec);
    if (ec) {
        fs::copy_file(part_path, final_path, fs::copy_options::overwrite_existing, ec);
        std::error_code ec2;
        fs::remove(part_path, ec2);
    }
    return !ec;
}

bool apply_and_relaunch(const ReleaseInfo& rel, const fs::path& downloaded_file, std::string& error_out) {
    error_out.clear();
    std::error_code ec;
    if (!fs::is_regular_file(downloaded_file, ec)) {
        error_out = "Downloaded update file is missing";
        return false;
    }

#ifdef _WIN32
    wchar_t exe_buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
    const fs::path exe_path(exe_buf);
    const fs::path install_dir = exe_path.parent_path();

    // Check if install directory is writable; otherwise open release page.
    const fs::path probe = install_dir / ".pt_write_test";
    {
        std::ofstream pf(probe);
        if (!pf) {
            SDL_OpenURL(rel.html_url.c_str());
            return false;
        }
    }
    fs::remove(probe, ec);

    const DWORD pid = GetCurrentProcessId();
    const fs::path stage_dir = downloaded_file.parent_path() / "stage";
    const fs::path script_path = downloaded_file.parent_path() / "apply_update.ps1";
    {
        // Every path is a literal PowerShell string (ps_quote), the script UTF-8 with a BOM (Windows PowerShell reads a
        // file without one in the ANSI code page). Any failure stops the script before files are copied (Stop), and the
        // launcher is started again either way.
        const std::wstring stage = ps_quote(stage_dir), zip = ps_quote(downloaded_file);
        std::wstring s;
        s += L"$ErrorActionPreference = 'Stop'\r\n";
        s += L"$pidToWait = " + std::to_wstring(pid) + L"\r\n";
        s += L"while (Get-Process -Id $pidToWait -ErrorAction SilentlyContinue) { Start-Sleep -Milliseconds 200 }\r\n";
        const bool one_exe = downloaded_file.extension() == ".exe";  // (the one-file release: it replaces this exe)
        s += L"try {\r\n";
        if (one_exe) {
            s += L"  Copy-Item -LiteralPath " + zip + L" -Destination " + ps_quote(exe_path) + L" -Force\r\n";
        } else {
            s += L"  if (Test-Path -LiteralPath " + stage + L") { Remove-Item -LiteralPath " + stage +
                 L" -Recurse -Force }\r\n";
            s += L"  Expand-Archive -LiteralPath " + zip + L" -DestinationPath " + stage + L" -Force\r\n";
            s += L"  $src = Join-Path " + stage + L" 'PhantomTracks'\r\n";
            s += L"  if (-not (Test-Path -LiteralPath $src)) { $src = " + stage + L" }\r\n";
            s += L"  Get-ChildItem -LiteralPath $src | Copy-Item -Destination " + ps_quote(install_dir) +
                 L" -Recurse -Force\r\n";
        }
        s += L"  Remove-Item -LiteralPath " + zip + L" -Force\r\n";
        s += L"} catch {\r\n";
        s += L"  $_ | Out-File -LiteralPath " + ps_quote(downloaded_file.parent_path() / "apply_update.log") +
             L" -Encoding utf8\r\n";
        s += L"} finally {\r\n";
        s += L"  if (Test-Path -LiteralPath " + stage + L") { Remove-Item -LiteralPath " + stage +
             L" -Recurse -Force -ErrorAction SilentlyContinue }\r\n";
        s += L"}\r\n";
        s += L"Start-Process -FilePath " + ps_quote(exe_path) + L"\r\n";
        std::ofstream sf(script_path, std::ios::binary | std::ios::trunc);
        sf << "\xEF\xBB\xBF" << to_utf8(s);
        if (!sf) {
            error_out = "Could not write updater script";
            return false;
        }
    }

    std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" +
                       script_path.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        error_out = "Could not start updater script";
        return false;
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return true;
#else
    const char* appimage = std::getenv("APPIMAGE");
    if (appimage && *appimage) {
        const fs::path target(appimage);
        const fs::path tmp = target.string() + ".new";
        fs::copy_file(downloaded_file, tmp, fs::copy_options::overwrite_existing, ec);
        if (!ec) {
            chmod(tmp.c_str(), 0755);
            fs::rename(tmp, target, ec);
            if (!ec) {
                fs::remove(downloaded_file, ec);
                char* const argv[] = {const_cast<char*>(target.c_str()), nullptr};
                execv(target.c_str(), argv);
            }
        }
    }
    SDL_OpenURL(rel.html_url.c_str());
    return false;
#endif
}

}  // namespace ntr::updater
