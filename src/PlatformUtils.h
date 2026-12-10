#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace rslides {

// Opens a local HTTP URL in the user's default browser (Windows & macOS).
void openUrlInBrowser(const std::string& url);

// Returns a persistent per-user application data directory for caching sessions/slides:
// - Windows: %LOCALAPPDATA%/ResolumeSlides
// - macOS:   ~/Library/Application Support/ResolumeSlides
std::filesystem::path getAppDataDir();

// Returns local IPv4 LAN addresses suitable for mobile devices on the same Wi-Fi network,
// ordered with private LAN ranges (192.168.x.x, 10.x.x.x, 172.16-31.x.x) first.
std::vector<std::string> getLocalLanIpv4Addresses();

} // namespace rslides
