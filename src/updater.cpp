#include "updater.hpp"
#include "json_mini.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>

#if defined(_WIN32)
#include "win32_util.hpp"
#include <windows.h>
#include <winhttp.h>
#else
#include <curl/curl.h>
#endif

namespace mt {

namespace {

std::array<int, 3> parse_semver_parts(std::string_view s) {
    if (!s.empty() && (s.front() == 'v' || s.front() == 'V')) {
        s.remove_prefix(1);
    }
    size_t dash = s.find('-');
    if (dash != std::string_view::npos) s = s.substr(0, dash);

    std::array<int, 3> out{0, 0, 0};
    size_t pos = 0;
    for (int i = 0; i < 3 && pos < s.size(); ++i) {
        size_t dot = s.find('.', pos);
        std::string_view tok = (dot == std::string_view::npos) ? s.substr(pos) : s.substr(pos, dot - pos);
        int val = 0;
        auto res = std::from_chars(tok.data(), tok.data() + tok.size(), val);
        if (res.ec == std::errc{}) out[static_cast<size_t>(i)] = val;
        if (dot == std::string_view::npos) break;
        pos = dot + 1;
    }
    return out;
}

std::string to_lower_copy(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

bool asset_matches_platform(std::string_view filename, TargetPlatform platform) {
    const std::string low = to_lower_copy(filename);
    switch (platform) {
        case TargetPlatform::Windows:
            return low.ends_with(".exe") || low.ends_with(".msi") || low.find("windows") != std::string::npos;
        case TargetPlatform::MacOS:
            return low.ends_with(".dmg") || low.ends_with(".pkg") || low.find("macos") != std::string::npos;
        case TargetPlatform::Linux:
            return low.ends_with(".appimage") || low.ends_with(".deb") || low.find("linux") != std::string::npos;
    }
    return false;
}

#if defined(_WIN32)
bool http_get_github(std::string_view path_utf8, std::string& body_out, int& status_out, std::string& err_out) {
    HINTERNET sess = WinHttpOpen(L"MeTranslate-Updater/1.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (!sess) {
        err_out = "WinHttpOpen failed";
        return false;
    }
    WinHttpSetTimeouts(sess, 5000, 6000, 8000, 10000);
    HINTERNET conn = WinHttpConnect(sess, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!conn) {
        WinHttpCloseHandle(sess);
        err_out = "WinHttpConnect failed";
        return false;
    }
    std::wstring wpath = utf8_to_wide(path_utf8);
    HINTERNET req = WinHttpOpenRequest(conn, L"GET", wpath.c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE);
    if (!req) {
        WinHttpCloseHandle(conn);
        WinHttpCloseHandle(sess);
        err_out = "WinHttpOpenRequest failed";
        return false;
    }
    std::wstring hdrs = L"Accept: application/vnd.github+json\r\nUser-Agent: MeTranslate-Updater/1.1\r\n";
    BOOL ok = WinHttpSendRequest(req, hdrs.c_str(), static_cast<DWORD>(hdrs.size()), nullptr, 0, 0, 0)
              && WinHttpReceiveResponse(req, nullptr);
    if (!ok) {
        WinHttpCloseHandle(req);
        WinHttpCloseHandle(conn);
        WinHttpCloseHandle(sess);
        err_out = "Network error while checking updates";
        return false;
    }
    DWORD code = 0;
    DWORD sz = sizeof(code);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
    status_out = static_cast<int>(code);

    char buf[4096];
    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(req, &avail) && avail > 0) {
        DWORD to_read = std::min<DWORD>(avail, sizeof(buf));
        DWORD got = 0;
        if (!WinHttpReadData(req, buf, to_read, &got) || got == 0) break;
        body_out.append(buf, got);
        if (body_out.size() > 512 * 1024) break;
    }
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    WinHttpCloseHandle(sess);
    return true;
}
#else
size_t curl_write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    size_t n = size * nmemb;
    if (out->size() + n <= 512 * 1024) out->append(ptr, n);
    return n;
}

bool http_get_github(std::string_view path_utf8, std::string& body_out, int& status_out, std::string& err_out) {
    CURL* curl = curl_easy_init();
    if (!curl) {
        err_out = "curl_easy_init failed";
        return false;
    }
    std::string url = "https://api.github.com" + std::string(path_utf8);
    struct curl_slist* hdrs = nullptr;
    hdrs = curl_slist_append(hdrs, "Accept: application/vnd.github+json");
    hdrs = curl_slist_append(hdrs, "User-Agent: MeTranslate-Updater/1.1");

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body_out);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);

    CURLcode res = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    status_out = static_cast<int>(code);

    curl_slist_free_all(hdrs);
    curl_easy_cleanup(curl);
    if (res != CURLE_OK) {
        err_out = curl_easy_strerror(res);
        return false;
    }
    return true;
}
#endif

} // namespace

TargetPlatform current_platform() {
#if defined(_WIN32)
    return TargetPlatform::Windows;
#elif defined(__APPLE__)
    return TargetPlatform::MacOS;
#else
    return TargetPlatform::Linux;
#endif
}

int compare_semver(std::string_view a, std::string_view b) {
    auto pa = parse_semver_parts(a);
    auto pb = parse_semver_parts(b);
    for (size_t i = 0; i < 3; ++i) {
        if (pa[i] != pb[i]) return (pa[i] < pb[i]) ? -1 : 1;
    }
    return 0;
}

std::optional<ReleaseInfo> parse_github_release(
    std::string_view release_json,
    TargetPlatform platform) {
    auto parsed = json::parse(release_json);
    if (!parsed || !parsed->is_object()) return std::nullopt;

    const auto* tag = parsed->get("tag_name");
    if (!tag || !tag->is_string() || tag->as_string()->empty()) return std::nullopt;

    ReleaseInfo info;
    info.version = *tag->as_string();
    if (!info.version.empty() && (info.version[0] == 'v' || info.version[0] == 'V')) {
        info.version.erase(0, 1);
    }
    if (const auto* html = parsed->get("html_url"); html && html->is_string()) {
        info.html_url = *html->as_string();
    }

    if (const auto* assets = parsed->get("assets"); assets && assets->is_array()) {
        for (const auto& item : *assets->as_array()) {
            const auto* name = item.get("name");
            const auto* dl = item.get("browser_download_url");
            if (name && name->is_string() && dl && dl->is_string()) {
                if (asset_matches_platform(*name->as_string(), platform)) {
                    info.asset_name = *name->as_string();
                    info.asset_url = *dl->as_string();
                    break;
                }
            }
        }
    }
    return info;
}

UpdateCheckResult check_for_updates(
    std::string_view repo_slug,
    std::string_view current_version) {
    UpdateCheckResult out;
    if (repo_slug.empty() || repo_slug.find('/') == std::string_view::npos) {
        out.error_message = "Set GitHub repo (owner/repo) in Settings";
        return out;
    }

    std::string path = "/repos/" + std::string(repo_slug) + "/releases/latest";
    std::string body;
    int status = 0;
    if (!http_get_github(path, body, status, out.error_message)) {
        return out;
    }
    if (status == 404) {
        out.error_message = "No releases published yet";
        return out;
    }
    if (status != 200) {
        out.error_message = "Update check HTTP " + std::to_string(status);
        return out;
    }

    auto rel = parse_github_release(body, current_platform());
    if (!rel) {
        out.error_message = "Invalid release metadata";
        return out;
    }

    out.ok = true;
    out.latest = std::move(*rel);
    out.update_available = (compare_semver(current_version, out.latest.version) < 0);
    return out;
}

} // namespace mt
