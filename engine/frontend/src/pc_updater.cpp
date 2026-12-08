#include "pc_updater.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#else
#include <sys/stat.h>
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
        return name == "PhantomTracks-windows.zip" ||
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
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hReq, &avail)) break;
        if (avail == 0) break;
        const DWORD chunk = std::min<DWORD>(avail, DWORD(buf.size()));
        DWORD read_bytes = 0;
        if (!WinHttpReadData(hReq, buf.data(), chunk, &read_bytes) || read_bytes == 0) break;
        if (body_out) body_out->append(buf.data(), read_bytes);
        if (file_out) fout.write(buf.data(), std::streamsize(read_bytes));
        received += read_bytes;
        if (on_progress && total_len > 0) on_progress(std::min(1.0f, float(received) / float(total_len)));
    }
    if (on_progress) on_progress(1.0f);

    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return true;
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
        for (const auto& a : assets) {
            if (wants_asset(a.name, platform)) {
                chosen = a;
                break;
            }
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
#ifdef _WIN32
    if (!winhttp_get(kReleasesUrl, ua, "application/vnd.github+json", &body, nullptr, {}, error_out)) {
        return std::nullopt;
    }
    return find_release(body, current_version, Platform::Windows);
#else
    const std::string cmd = "curl -fsSL -H 'Accept: application/vnd.github+json' -A '" + ua + "' '" +
                            std::string(kReleasesUrl) + "' 2>/dev/null";
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) {
        error_out = "Could not run curl";
        return std::nullopt;
    }
    char buf[4096];
    while (size_t n = std::fread(buf, 1, sizeof(buf), pipe)) body.append(buf, n);
    const int rc = pclose(pipe);
    if (rc != 0 || body.empty()) {
        error_out = "Update check failed";
        return std::nullopt;
    }
    return find_release(body, current_version, Platform::Linux);
#endif
}

bool download_release(const ReleaseInfo& rel, const fs::path& dest_dir,
                      const std::function<void(float)>& on_progress, std::string& error_out) {
    error_out.clear();
    std::error_code ec;
    fs::create_directories(dest_dir, ec);
    const fs::path final_path = dest_dir / rel.asset_name;
    const fs::path part_path = dest_dir / (rel.asset_name + ".part");
    fs::remove(part_path, ec);

#ifdef _WIN32
    if (!winhttp_get(rel.asset_url, "PhantomTracks/1.0", "", nullptr, &part_path, on_progress, error_out)) {
        fs::remove(part_path, ec);
        return false;
    }
    fs::rename(part_path, final_path, ec);
    if (ec) {
        fs::copy_file(part_path, final_path, fs::copy_options::overwrite_existing, ec);
        fs::remove(part_path, ec);
    }
    return !ec;
#else
    const std::string cmd = "curl -fsSL -o '" + part_path.string() + "' '" + rel.asset_url + "' >/dev/null 2>&1";
    if (std::system(cmd.c_str()) != 0) {
        error_out = "Download failed";
        fs::remove(part_path, ec);
        return false;
    }
    if (on_progress) on_progress(1.0f);
    fs::rename(part_path, final_path, ec);
    return !ec;
#endif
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
        std::ofstream sf(script_path, std::ios::trunc);
        sf << "$pidToWait = " << pid << "\n";
        sf << "while (Get-Process -Id $pidToWait -ErrorAction SilentlyContinue) { Start-Sleep -Milliseconds 200 }\n";
        sf << "if (Test-Path '" << stage_dir.string() << "') { Remove-Item -Recurse -Force '" << stage_dir.string() << "' }\n";
        sf << "Expand-Archive -Path '" << downloaded_file.string() << "' -DestinationPath '" << stage_dir.string() << "' -Force\n";
        sf << "$src = Join-Path '" << stage_dir.string() << "' 'PhantomTracks'\n";
        sf << "if (-not (Test-Path $src)) { $src = '" << stage_dir.string() << "' }\n";
        sf << "Copy-Item -Path (Join-Path $src '*') -Destination '" << install_dir.string() << "' -Recurse -Force\n";
        sf << "Remove-Item -Recurse -Force '" << stage_dir.string() << "'\n";
        sf << "Remove-Item -Force '" << downloaded_file.string() << "'\n";
        sf << "Start-Process -FilePath '" << exe_path.string() << "'\n";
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
