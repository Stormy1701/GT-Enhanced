// Update check and download from the project's GitHub releases.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#if __has_include("gtversion.h")
#include "gtversion.h"
#endif

#ifndef GT_VERSION
#define GT_VERSION "0.0.0-dev"
#endif
#ifndef GT_UPDATE_REPO
#define GT_UPDATE_REPO "Stormy1701/GT-Enhanced"
#endif

struct UpdateInfo {
    bool ok = false;           // the check reached GitHub and understood the answer
    std::string error;         // why not, for the user
    bool newer = false;        // the latest release is newer than this build
    std::string version;       // "0.2.0" (tag without a leading v)
    std::string title;         // release name
    std::string notes;         // release body (Markdown)
    std::string page_url;      // the release's web page
    std::string asset_name;    // what to download: the installer (*-setup.exe) for an installed copy,
                               // else the portable zip (*-Windows-x64.zip); empty if the release has neither
    bool asset_is_zip = false;
    std::string asset_url;
    std::string sha256;        // hex digest GitHub publishes for the asset, if any
    std::string sha256_url;    // else the release's <asset>.sha256 file, if any
    uint64_t asset_size = 0;
};

const char* app_version();
std::string update_repo();                                  // "owner/name" (ini [update] repo= or built in)
bool version_newer(const std::string& a, const std::string& b);  // a > b
bool app_is_installed();                                    // run from a copy the installer put there
bool managed_by_recomplauncher();                           // started by RecompLauncher (RECOMPLAUNCHER=1), which updates it
// Blocking: GET over HTTPS into `body` (at most `max_bytes`). Returns the HTTP status,
// 0 on a connection error (`err` says why).
int https_get_text(const std::string& url, std::string& body, std::string& err, size_t max_bytes = 4u << 20);
// Blocking: asks GitHub for the latest release of `repo`.
UpdateInfo update_check(const std::string& repo);
// Blocking: downloads the asset (installer or zip) to `dest` and checks size and digest.
// `progress(done, total)` returns false to cancel.
bool update_download(const UpdateInfo& u, const std::wstring& dest,
                     const std::function<bool(uint64_t, uint64_t)>& progress, std::string& err);
// Starts the downloaded installer (silent update, it restarts the game when done).
bool update_run_installer(const std::wstring& setup);
// Blocking: unpacks the downloaded release zip over the program's folder (the
// running exe is renamed to *.old first; settings, saves and mods are not in
// the zip so they stay). `progress(done, total)` counts files.
bool update_apply_zip(const std::wstring& zip, const std::function<void(uint64_t, uint64_t)>& progress, std::string& err);
// Starts the program again with the same command line (after update_apply_zip).
bool update_restart();
// At startup: removes what an earlier update left (the old exe, the unpack folder).
void update_cleanup();
