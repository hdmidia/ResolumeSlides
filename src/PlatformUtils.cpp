#include "PlatformUtils.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#elif defined(__APPLE__)
#include <spawn.h>
#include <sys/types.h>
#include <unistd.h>
extern char** environ;
#else
#include <cstdlib>
#endif

namespace rslides {

void openUrlInBrowser(const std::string& url) {
    if (url.empty()) return;
#if defined(_WIN32)
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    // Use posix_spawn with /usr/bin/open to avoid shell quoting issues.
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

} // namespace rslides
