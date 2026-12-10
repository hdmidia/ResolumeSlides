#pragma once

#include "SlideDeck.h"

#include <memory>
#include <string>

namespace rslides {

struct GlobalClickerStatus {
    bool enabled = false;
    bool active = false;
    bool permissionRequired = false;
    std::string message;
};

// Cross-platform listen-only global keyboard listener for USB slide clickers.
// - Windows: WH_KEYBOARD_LL on a dedicated message-loop thread
// - macOS:   CGEventTapCreate (kCGEventTapOptionListenOnly) on a dedicated CFRunLoop thread
class GlobalClicker {
public:
    explicit GlobalClicker(std::shared_ptr<SlideDeck> deck);
    ~GlobalClicker();

    GlobalClicker(const GlobalClicker&) = delete;
    GlobalClicker& operator=(const GlobalClicker&) = delete;

    // Enables or disables global clicker capture. Returns true if active (when enabling) or stopped (when disabling).
    bool setEnabled(bool enabled);
    bool isEnabled() const;
    GlobalClickerStatus getStatus() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rslides
