#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace mt {

enum class TargetPlatform {
    Windows,
    MacOS,
    Linux,
};

struct ReleaseInfo {
    std::string version;
    std::string html_url;
    std::string asset_url;
    std::string asset_name;
};

struct UpdateCheckResult {
    bool ok{false};
    bool update_available{false};
    ReleaseInfo latest;
    std::string error_message;
};

TargetPlatform current_platform();

// Returns <0 if a < b, 0 if equal, >0 if a > b. Strips leading 'v'.
int compare_semver(std::string_view a, std::string_view b);

std::optional<ReleaseInfo> parse_github_release(
    std::string_view release_json,
    TargetPlatform platform);

UpdateCheckResult check_for_updates(
    std::string_view repo_slug,
    std::string_view current_version);

} // namespace mt
