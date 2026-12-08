// Update check (and, for an installed copy, download) from the project's
// GitHub releases. Ported from Destruction Derby 2 Enhanced.
//
// The check reads https://api.github.com/repos/<repo>/releases/latest at
// startup when [update] check=1 (main.cpp; not for copies RecompLauncher
// manages). The release asset is downloaded over HTTPS with its size and the
// SHA-256 digest GitHub lists checked. A portable copy gets the zip
// (*-Windows-x64.zip): it is unpacked into a folder beside the exe, the
// running exe is renamed to *.old (Windows allows that), the new files are
// moved in place and the game starts again; the next start deletes the old
// exe. A copy an installer put there gets the *-setup.exe, run silently.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <cstdio>
#include <memory>
#include <filesystem>
#include <vector>
#include "updater.h"
#include "zip_read.h"

std::string config_str(const char* key, const char* def);

const char* app_version() { return GT_VERSION; }

std::string update_repo() { return config_str("update.repo", GT_UPDATE_REPO); }

namespace {

// ---------------------------------------------------------------- versions
std::vector<long> version_parts(std::string v, std::string& pre) {
    if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
    size_t dash = v.find_first_of("-+");
    pre = dash == std::string::npos ? "" : v.substr(dash);
    if (dash != std::string::npos) v.resize(dash);
    std::vector<long> out;
    size_t p = 0;
    while (p <= v.size()) {
        size_t e = v.find('.', p);
        out.push_back(strtol(v.substr(p, e - p).c_str(), nullptr, 10));
        if (e == std::string::npos) break;
        p = e + 1;
    }
    while (out.size() < 3) out.push_back(0);
    return out;
}

// ---------------------------------------------------------------- JSON
// Just enough JSON for the releases API.
struct Json {
    enum Type { NUL, BOOL, NUM, STR, ARR, OBJ } t = NUL;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;
    const Json& operator[](const char* k) const {
        static const Json none;
        for (auto& kv : o)
            if (kv.first == k) return kv.second;
        return none;
    }
    std::string str() const { return t == STR ? s : std::string(); }
};

struct Parser {
    const char* p;
    const char* end;
    bool fail = false;
    void ws() { while (p < end && isspace((unsigned char)*p)) p++; }
    bool lit(const char* w) {
        size_t n = strlen(w);
        if ((size_t)(end - p) < n || memcmp(p, w, n)) return fail = true, false;
        p += n;
        return true;
    }
    static void utf8(std::string& s, unsigned c) {
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) s += (char)(0xC0 | c >> 6), s += (char)(0x80 | (c & 63));
        else if (c < 0x10000) s += (char)(0xE0 | c >> 12), s += (char)(0x80 | (c >> 6 & 63)), s += (char)(0x80 | (c & 63));
        else s += (char)(0xF0 | c >> 18), s += (char)(0x80 | (c >> 12 & 63)), s += (char)(0x80 | (c >> 6 & 63)), s += (char)(0x80 | (c & 63));
    }
    unsigned hex4() {
        unsigned v = 0;
        for (int i = 0; i < 4; i++) {
            if (p >= end) { fail = true; return 0; }
            char c = *p++;
            v = v * 16 + (isdigit((unsigned char)c) ? c - '0' : (tolower(c) - 'a' + 10) & 15);
        }
        return v;
    }
    std::string string() {
        std::string s;
        p++;  // "
        while (p < end && *p != '"') {
            char c = *p++;
            if (c != '\\') { s += c; continue; }
            if (p >= end) break;
            c = *p++;
            switch (c) {
            case 'n': s += '\n'; break;
            case 't': s += '\t'; break;
            case 'r': s += '\r'; break;
            case 'b': s += '\b'; break;
            case 'f': s += '\f'; break;
            case 'u': {
                unsigned u = hex4();
                if (u >= 0xD800 && u < 0xDC00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    p += 2;
                    unsigned lo = hex4();
                    u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                }
                utf8(s, u);
                break;
            }
            default: s += c;
            }
        }
        if (p >= end) fail = true;
        else p++;
        return s;
    }
    Json value(int depth = 0) {
        Json j;
        ws();
        if (p >= end || depth > 64) { fail = true; return j; }
        char c = *p;
        if (c == '{') {
            j.t = Json::OBJ;
            p++;
            ws();
            if (p < end && *p == '}') { p++; return j; }
            while (!fail) {
                ws();
                if (p >= end || *p != '"') { fail = true; break; }
                std::string k = string();
                ws();
                if (p >= end || *p != ':') { fail = true; break; }
                p++;
                j.o.emplace_back(std::move(k), value(depth + 1));
                ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == '}') { p++; break; }
                fail = true;
            }
        } else if (c == '[') {
            j.t = Json::ARR;
            p++;
            ws();
            if (p < end && *p == ']') { p++; return j; }
            while (!fail) {
                j.a.push_back(value(depth + 1));
                ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == ']') { p++; break; }
                fail = true;
            }
        } else if (c == '"') {
            j.t = Json::STR;
            j.s = string();
        } else if (c == 't') {
            j.t = Json::BOOL, j.b = true, lit("true");
        } else if (c == 'f') {
            j.t = Json::BOOL, lit("false");
        } else if (c == 'n') {
            lit("null");
        } else {
            char* e = nullptr;
            j.t = Json::NUM;
            j.n = strtod(p, &e);
            if (e == p) fail = true;
            p = e;
        }
        return j;
    }
};

// ---------------------------------------------------------------- HTTP
std::wstring widen(const std::string& s) {
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
    return w;
}

struct Handle {
    HINTERNET h = nullptr;
    ~Handle() { if (h) WinHttpCloseHandle(h); }
};

std::string win_error(const char* what, DWORD e) {
    char msg[256] = {};
    if (e >= 12000 && e < 13000) {
        if (e == ERROR_WINHTTP_NAME_NOT_RESOLVED || e == ERROR_WINHTTP_CANNOT_CONNECT)
            return "Could not reach GitHub. Check the internet connection.";
        if (e == ERROR_WINHTTP_TIMEOUT) return "GitHub did not answer in time. Try again later.";
        if (e == ERROR_WINHTTP_SECURE_FAILURE) return "The secure connection to GitHub could not be made.";
        FormatMessageA(FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS, GetModuleHandleA("winhttp.dll"), e,
                       0, msg, sizeof msg, nullptr);
    } else {
        FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0, msg, sizeof msg, nullptr);
    }
    std::string m = msg;
    while (!m.empty() && (m.back() == '\n' || m.back() == '\r' || m.back() == ' ')) m.pop_back();
    char buf[400];
    snprintf(buf, sizeof buf, "%s failed (%lu%s%s).", what, (unsigned long)e, m.empty() ? "" : ": ", m.c_str());
    return buf;
}

// GET over HTTPS (redirects followed). `sink` receives the body in pieces and
// returns false to stop. Returns the HTTP status, 0 on a connection error.
int https_get(const std::string& url, const wchar_t* accept, uint64_t& length,
              const std::function<bool(const char*, size_t)>& sink, std::string& err) {
    std::wstring w = widen(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof uc;
    wchar_t host[256] = {}, path[2048] = {};
    uc.lpszHostName = host, uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path, uc.dwUrlPathLength = 2048;
    wchar_t extra[2048] = {};
    uc.lpszExtraInfo = extra, uc.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(w.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) {
        err = "Bad update address: " + url;
        return 0;
    }
    std::wstring ua = L"GTEnhanced-Updater/" + widen(GT_VERSION);
    Handle s, c, r;
    s.h = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s.h)  // before Windows 8.1
        s.h = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s.h) { err = win_error("Starting WinHTTP", GetLastError()); return 0; }
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
    protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
    if (!WinHttpSetOption(s.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols)) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(s.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols);
    }
    WinHttpSetTimeouts(s.h, 10000, 10000, 15000, 30000);
    c.h = WinHttpConnect(s.h, host, uc.nPort, 0);
    if (!c.h) { err = win_error("Connecting", GetLastError()); return 0; }
    std::wstring object = std::wstring(path) + extra;
    r.h = WinHttpOpenRequest(c.h, L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                             WINHTTP_FLAG_SECURE);
    if (!r.h) { err = win_error("Opening the request", GetLastError()); return 0; }
    // only https -> https redirects
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(r.h, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy);
    std::wstring headers = std::wstring(L"Accept: ") + accept + L"\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
    if (!WinHttpSendRequest(r.h, headers.c_str(), (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(r.h, nullptr)) {
        err = win_error("Contacting GitHub", GetLastError());
        return 0;
    }
    DWORD status = 0, sz = sizeof status;
    WinHttpQueryHeaders(r.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &sz, WINHTTP_NO_HEADER_INDEX);
    wchar_t lenbuf[32] = {};
    sz = sizeof lenbuf;
    length = 0;
    if (WinHttpQueryHeaders(r.h, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lenbuf, &sz,
                            WINHTTP_NO_HEADER_INDEX))
        length = _wcstoui64(lenbuf, nullptr, 10);
    std::vector<char> buf(1 << 16);
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(r.h, buf.data(), (DWORD)buf.size(), &got)) {
            err = win_error("Downloading", GetLastError());
            return 0;
        }
        if (!got) break;
        if (!sink(buf.data(), got)) { err = "Cancelled."; return 0; }
    }
    return (int)status;
}

bool repo_ok(const std::string& r) {
    size_t slash = r.find('/');
    if (slash == std::string::npos || slash == 0 || slash + 1 >= r.size() || r.find('/', slash + 1) != std::string::npos)
        return false;
    for (char c : r)
        if (!isalnum((unsigned char)c) && c != '-' && c != '_' && c != '.' && c != '/') return false;
    return true;
}

bool ends_with_ci(const std::string& s, const char* suf) {
    size_t n = strlen(suf);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)s[s.size() - n + i]) != tolower((unsigned char)suf[i])) return false;
    return true;
}

// SHA-256 with CNG.
struct Sha256 {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    Sha256() {
        if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0)
            BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0);
    }
    ~Sha256() {
        if (h) BCryptDestroyHash(h);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    }
    void add(const void* d, size_t n) { if (h) BCryptHashData(h, (PUCHAR)d, (ULONG)n, 0); }
    std::string hex() {
        unsigned char out[32] = {};
        if (!h || BCryptFinishHash(h, out, 32, 0)) return "";
        char s[65];
        for (int i = 0; i < 32; i++) snprintf(s + 2 * i, 3, "%02x", out[i]);
        return s;
    }
};

}  // namespace

bool version_newer(const std::string& a, const std::string& b) {
    std::string pa, pb;
    std::vector<long> va = version_parts(a, pa), vb = version_parts(b, pb);
    size_t n = std::max(va.size(), vb.size());
    va.resize(n), vb.resize(n);
    for (size_t i = 0; i < n; i++)
        if (va[i] != vb[i]) return va[i] > vb[i];
    // same numbers: a release beats a pre-release / dev build of it
    if (pa.empty() != pb.empty()) return pa.empty();
    return false;
}

bool managed_by_recomplauncher() {
    const char* e = getenv("RECOMPLAUNCHER");
    return e && strcmp(e, "1") == 0;
}

bool app_is_installed() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    std::wstring dir(buf);
    dir.resize(dir.find_last_of(L"\\/") + 1);
    return GetFileAttributesW((dir + L"unins000.exe").c_str()) != INVALID_FILE_ATTRIBUTES;
}

UpdateInfo update_check(const std::string& repo) {
    UpdateInfo u;
    if (!repo_ok(repo)) {
        u.error = repo.empty() ? "No update source is set for this build." : "The update source \"" + repo + "\" is not a GitHub repository name.";
        return u;
    }
    std::string body, err;
    uint64_t len = 0;
    int status = https_get("https://api.github.com/repos/" + repo + "/releases/latest", L"application/vnd.github+json",
                           len, [&](const char* d, size_t n) { body.append(d, n); return body.size() < (8u << 20); }, err);
    if (status == 0) { u.error = err; return u; }
    if (status == 404) { u.error = "No releases have been published yet."; return u; }
    if (status == 403 || status == 429) { u.error = "GitHub is limiting requests right now. Try again in a while."; return u; }
    if (status != 200) { u.error = "GitHub answered with status " + std::to_string(status) + "."; return u; }
    Parser p{body.data(), body.data() + body.size()};
    Json j = p.value();
    if (p.fail || j.t != Json::OBJ) { u.error = "GitHub's answer could not be read."; return u; }
    std::string tag = j["tag_name"].str();
    if (tag.empty()) { u.error = "The latest release has no version tag."; return u; }
    u.version = (tag[0] == 'v' || tag[0] == 'V') ? tag.substr(1) : tag;
    u.title = j["name"].str();
    u.notes = j["body"].str();
    u.page_url = j["html_url"].str();
    // an installed copy takes the installer; a portable one (or a release
    // without an installer) the Windows zip
    const char* want = app_is_installed() ? "-setup.exe" : "-windows-x64.zip";
    for (const Json& a : j["assets"].a) {
        std::string name = a["name"].str();
        if (!ends_with_ci(name, want)) continue;
        std::string url = a["browser_download_url"].str();
        if (url.rfind("https://github.com/", 0) != 0) continue;  // only from the release itself
        u.asset_name = name;
        u.asset_url = url;
        u.asset_is_zip = ends_with_ci(name, ".zip");
        u.asset_size = (uint64_t)a["size"].n;
        std::string dg = a["digest"].str();
        if (dg.rfind("sha256:", 0) == 0) u.sha256 = dg.substr(7);
        break;
    }
    // no digest from GitHub: the release's own <asset>.sha256 (tools/release.ps1 uploads it)
    if (!u.asset_name.empty() && u.sha256.empty())
        for (const Json& a : j["assets"].a)
            if (a["name"].str() == u.asset_name + ".sha256") {
                std::string url = a["browser_download_url"].str();
                if (url.rfind("https://github.com/", 0) == 0) u.sha256_url = url;
            }
    u.newer = version_newer(u.version, GT_VERSION);
    u.ok = true;
    return u;
}

bool update_download(const UpdateInfo& u, const std::wstring& dest,
                     const std::function<bool(uint64_t, uint64_t)>& progress, std::string& err) {
    if (u.asset_url.empty()) { err = "This release has nothing to download for Windows."; return false; }
    std::string want_sha = u.sha256;
    if (want_sha.empty() && !u.sha256_url.empty()) {
        std::string body;
        uint64_t len = 0;
        if (https_get(u.sha256_url, L"application/octet-stream", len,
                      [&](const char* d, size_t n) { body.append(d, n); return body.size() < 4096; }, err) == 200) {
            size_t e = body.find_first_of(" \t\r\n");
            want_sha = body.substr(0, e);
        }
        if (want_sha.size() != 64) { err = "The release's checksum could not be read. Try again."; return false; }
    }
    std::wstring part = dest + L".part";
    FILE* f = _wfopen(part.c_str(), L"wb");
    if (!f) { err = "Could not write to the temporary folder."; return false; }
    Sha256 sha;
    uint64_t done = 0, total = u.asset_size;
    bool write_ok = true;
    int status = https_get(u.asset_url, L"application/octet-stream", total,
                           [&](const char* d, size_t n) {
                               if (fwrite(d, 1, n, f) != n) { write_ok = false; return false; }
                               sha.add(d, n);
                               done += n;
                               return progress(done, total ? total : u.asset_size);
                           }, err);
    fclose(f);
    if (!write_ok) err = "The disk is full or the temporary folder cannot be written.";
    if (status != 200 || !write_ok) {
        if (status && status != 200) err = "The download failed (status " + std::to_string(status) + ").";
        DeleteFileW(part.c_str());
        return false;
    }
    if (u.asset_size && done != u.asset_size) {
        err = "The download is incomplete. Try again.";
        DeleteFileW(part.c_str());
        return false;
    }
    if (!want_sha.empty()) {
        std::string got = sha.hex(), want = want_sha;
        for (char& c : want) c = (char)tolower((unsigned char)c);
        if (got != want) {
            err = "The download does not match the release's checksum, so it was deleted. Try again.";
            DeleteFileW(part.c_str());
            return false;
        }
    }
    DeleteFileW(dest.c_str());
    if (!MoveFileW(part.c_str(), dest.c_str())) {
        err = "Could not finish the download in the temporary folder.";
        DeleteFileW(part.c_str());
        return false;
    }
    return true;
}

bool update_run_installer(const std::wstring& setup) {
    // /SILENT: progress window only; the installer closes nothing (the game
    // has already exited) and starts the game again when it is done.
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOASYNC;
    sei.lpVerb = L"open";
    sei.lpFile = setup.c_str();
    sei.lpParameters = L"/SILENT /SUPPRESSMSGBOXES /NORESTART /SP-";
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

// ------------------------------------------------------------------ zip update
namespace {

namespace fs = std::filesystem;

fs::path exe_path() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return n && n < MAX_PATH ? fs::path(buf) : fs::path();
}

// A zip entry name that stays inside the folder: relative, no "..", no drive.
bool safe_entry(const std::string& n) {
    if (n.empty() || n[0] == '/' || n[0] == '\\' || n.find(':') != std::string::npos) return false;
    size_t p = 0;
    while (p <= n.size()) {
        size_t e = n.find_first_of("/\\", p);
        std::string part = n.substr(p, e == std::string::npos ? std::string::npos : e - p);
        if (part == ".." || part == ".") return false;
        if (e == std::string::npos) break;
        p = e + 1;
    }
    return true;
}

bool write_file(const fs::path& p, const std::vector<uint8_t>& d) {
    FILE* f = _wfopen(p.c_str(), L"wb");
    if (!f) return false;
    bool ok = fwrite(d.data(), 1, d.size(), f) == d.size();
    return fclose(f) == 0 && ok;
}

constexpr const wchar_t* UNPACK_DIR = L".update-new";

}  // namespace

bool update_apply_zip(const std::wstring& zip, const std::function<void(uint64_t, uint64_t)>& progress, std::string& err) {
    fs::path exe = exe_path();
    if (exe.empty()) { err = "Could not find where the game is."; return false; }
    fs::path dir = exe.parent_path();
    std::string zip8 = fs::path(zip).string();
    std::vector<ZipEntry> entries;
    if (!zip_list(zip8, entries) || entries.empty()) { err = "The downloaded update is not a zip that can be read."; return false; }

    // The release's files may sit in one top folder; the exe says where the program is.
    std::string prefix;
    bool have_exe = false;
    for (const ZipEntry& e : entries) {
        std::string n = e.name;
        size_t s = n.find_last_of('/');
        std::string base = s == std::string::npos ? n : n.substr(s + 1);
        if (_stricmp(base.c_str(), "gtrecomp.exe") == 0 && (!have_exe || n.size() - base.size() < prefix.size())) {
            prefix = n.substr(0, n.size() - base.size());
            have_exe = true;
        }
    }
    if (!have_exe) { err = "The downloaded update has no gtrecomp.exe in it."; return false; }

    // 1. unpack everything beside the exe (same drive, so the moves below are renames)
    fs::path stage = dir / UNPACK_DIR;
    std::error_code ec;
    fs::remove_all(stage, ec);
    if (!fs::create_directories(stage, ec)) {
        err = "Could not write to the game's folder (" + dir.string() + "). Move the game somewhere you can write to, "
              "or unzip the update there yourself.";
        return false;
    }
    struct Item { fs::path rel; bool is_exe; };
    std::vector<Item> items;
    std::vector<uint8_t> data;
    uint64_t total = entries.size(), done = 0;
    for (const ZipEntry& e : entries) {
        progress(done++, total);
        if (e.name.compare(0, prefix.size(), prefix) != 0) continue;   // outside the program folder
        std::string rel8 = e.name.substr(prefix.size());
        if (!safe_entry(rel8)) { err = "The downloaded update has a file name that is not allowed: " + e.name; fs::remove_all(stage, ec); return false; }
        fs::path rel = fs::u8path(rel8).make_preferred();
        bool is_exe = _stricmp(rel8.c_str(), "gtrecomp.exe") == 0;
        if (!zip_read(zip8, e, data)) { err = "The downloaded update is damaged (" + e.name + "). Try again."; fs::remove_all(stage, ec); return false; }
        fs::path out = stage / rel;
        fs::create_directories(out.parent_path(), ec);
        if (!write_file(out, data)) { err = "Could not unpack the update. Is the disk full?"; fs::remove_all(stage, ec); return false; }
        items.push_back({rel, is_exe});
    }
    progress(total, total);

    // 2. everything but the exe moved over the old files
    fs::path new_exe;
    for (const Item& it : items) {
        if (it.is_exe) { new_exe = stage / it.rel; continue; }
        fs::path to = dir / it.rel;
        fs::create_directories(to.parent_path(), ec);
        if (!MoveFileExW((stage / it.rel).c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
            err = "Could not replace " + it.rel.string() + " (" + std::to_string(GetLastError()) +
                  "). Close anything using the game's folder and try again.";
            return false;   // the old exe still runs with the files it can use
        }
    }
    // 3. the running exe renamed out of the way, the new one in its place
    fs::path old = exe;
    old += L".old";
    DeleteFileW(old.c_str());
    if (!MoveFileExW(exe.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        err = "Could not replace the game's program (" + std::to_string(GetLastError()) + ").";
        return false;
    }
    if (!MoveFileExW(new_exe.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
        DWORD e = GetLastError();
        MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);   // put the old one back
        err = "Could not put the new program in place (" + std::to_string(e) + ").";
        return false;
    }
    fs::remove_all(stage, ec);
    DeleteFileW(zip.c_str());
    return true;
}

bool update_restart() {
    fs::path exe = exe_path();
    if (exe.empty()) return false;
    std::wstring cmd = GetCommandLineW();
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    wchar_t cwd[MAX_PATH];
    GetCurrentDirectoryW(MAX_PATH, cwd);
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, cwd, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

void update_cleanup() {
    fs::path exe = exe_path();
    if (exe.empty()) return;
    fs::path old = exe;
    old += L".old";
    std::error_code ec;
    if (fs::exists(old, ec)) {
        // the process that updated us may still be closing
        for (int i = 0; i < 40 && !DeleteFileW(old.c_str()) && GetLastError() == ERROR_ACCESS_DENIED; i++) Sleep(50);
    }
    fs::path stage = exe.parent_path() / UNPACK_DIR;
    if (fs::exists(stage, ec)) fs::remove_all(stage, ec);
}
