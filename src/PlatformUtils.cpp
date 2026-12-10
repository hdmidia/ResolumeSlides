#include "PlatformUtils.h"

#include <algorithm>
#include <cstdlib>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <shellapi.h>
#elif defined(__APPLE__)
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <spawn.h>
#include <sys/types.h>
#include <unistd.h>
extern char** environ;
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#endif

namespace fs = std::filesystem;

namespace rslides {

namespace {

int ipv4Priority(const std::string& ip) {
    if (ip.rfind("192.168.", 0) == 0) return 0;
    if (ip.rfind("10.", 0) == 0) return 1;
    if (ip.rfind("172.", 0) == 0) {
        size_t dot = ip.find('.', 4);
        if (dot != std::string::npos) {
            int second = std::atoi(ip.substr(4, dot - 4).c_str());
            if (second >= 16 && second <= 31) return 2;
        }
    }
    return 3;
}

bool isUsableLanIpv4(const std::string& ip) {
    if (ip.empty()) return false;
    if (ip == "0.0.0.0" || ip == "127.0.0.1") return false;
    if (ip.rfind("127.", 0) == 0) return false;
    if (ip.rfind("169.254.", 0) == 0) return false; // APIPA / link-local
    return true;
}

} // namespace

void openUrlInBrowser(const std::string& url) {
    if (url.empty()) return;
#if defined(_WIN32)
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    pid_t pid = 0;
    char cmd[] = "/usr/bin/open";
    std::string urlCopy = url;
    char* argv[] = { cmd, urlCopy.data(), nullptr };
    posix_spawn(&pid, cmd, nullptr, nullptr, argv, environ);
#else
    std::string cmd = "xdg-open \"" + url + "\" &";
    (void)std::system(cmd.c_str());
#endif
}

fs::path getAppDataDir() {
    std::error_code ec;
    fs::path base;
#if defined(_WIN32)
    if (const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA")) {
        base = fs::path(localAppData) / L"ResolumeSlides";
    } else if (const wchar_t* userProfile = _wgetenv(L"USERPROFILE")) {
        base = fs::path(userProfile) / L"AppData" / L"Local" / L"ResolumeSlides";
    }
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME")) {
        base = fs::path(home) / "Library" / "Application Support" / "ResolumeSlides";
    }
#else
    if (const char* home = std::getenv("HOME")) {
        base = fs::path(home) / ".local" / "share" / "ResolumeSlides";
    }
#endif
    if (base.empty()) {
        base = fs::temp_directory_path(ec) / "ResolumeSlides";
    }
    fs::create_directories(base, ec);
    return base;
}

std::vector<std::string> getLocalLanIpv4Addresses() {
    std::vector<std::string> result;

#if defined(_WIN32)
    ULONG bufSize = 16384;
    std::vector<unsigned char> buffer(bufSize);
    auto* adapters = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
    ULONG ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                     nullptr, adapters, &bufSize);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buffer.resize(bufSize);
        adapters = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
        ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                   nullptr, adapters, &bufSize);
    }

    if (ret == NO_ERROR) {
        for (PIP_ADAPTER_ADDRESSES a = adapters; a != nullptr; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp) continue;
            if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (PIP_ADAPTER_UNICAST_ADDRESS u = a->FirstUnicastAddress; u != nullptr; u = u->Next) {
                if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
                auto* sin = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
                char buf[INET_ADDRSTRLEN] = {};
                if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
                    std::string ip(buf);
                    if (isUsableLanIpv4(ip)) {
                        result.push_back(std::move(ip));
                    }
                }
            }
        }
    }
#else
    struct ifaddrs* ifaddr = nullptr;
    if (getifaddrs(&ifaddr) == 0 && ifaddr != nullptr) {
        for (struct ifaddrs* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
            if ((ifa->ifa_flags & IFF_UP) == 0 || (ifa->ifa_flags & IFF_LOOPBACK) != 0) continue;
            auto* sin = reinterpret_cast<struct sockaddr_in*>(ifa->ifa_addr);
            char buf[INET_ADDRSTRLEN] = {};
            if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
                std::string ip(buf);
                if (isUsableLanIpv4(ip)) {
                    result.push_back(std::move(ip));
                }
            }
        }
        freeifaddrs(ifaddr);
    }
#endif

    // Deduplicate and prioritize private LAN addresses (192.168.x.x first)
    std::sort(result.begin(), result.end(), [](const std::string& a, const std::string& b) {
        const int pa = ipv4Priority(a);
        const int pb = ipv4Priority(b);
        if (pa != pb) return pa < pb;
        return a < b;
    });
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

} // namespace rslides
