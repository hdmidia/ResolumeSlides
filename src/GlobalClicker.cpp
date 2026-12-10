#include "GlobalClicker.h"

#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <ApplicationServices/ApplicationServices.h>
#endif

namespace rslides {

namespace {

constexpr auto kDebounceInterval = std::chrono::milliseconds(110);

#if defined(__APPLE__)
constexpr CGKeyCode kMacKeyB = 11;
constexpr CGKeyCode kMacKeyPeriod = 47;
constexpr CGKeyCode kMacKeyPageUp = 116;
constexpr CGKeyCode kMacKeyPageDown = 121;
constexpr CGKeyCode kMacKeyLeftArrow = 123;
constexpr CGKeyCode kMacKeyRightArrow = 124;
#endif

} // namespace

struct GlobalClicker::Impl {
    explicit Impl(std::shared_ptr<SlideDeck> d)
        : deck(std::move(d)) {}

    std::shared_ptr<SlideDeck> deck;
    mutable std::mutex stateMutex;
    std::thread worker;

    bool enabled = false;
    bool active = false;
    bool permissionRequired = false;
    std::string message = "Desativado";

    std::chrono::steady_clock::time_point lastTriggerTime{};

#if defined(_WIN32)
    std::atomic<DWORD> workerThreadId{0};
    HHOOK hookHandle = nullptr;
    inline static thread_local Impl* tlsWinClicker = nullptr;

    static LRESULT CALLBACK lowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
        if (nCode == HC_ACTION && tlsWinClicker != nullptr) {
            const bool isKeyDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
            const bool isKeyUp = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
            if (isKeyDown || isKeyUp) {
                const auto* kbd = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
                if (kbd != nullptr) {
                    const bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                    const bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
                    const bool win = ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
                                     ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
                    const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;

                    if (!ctrl && !alt && !win) {
                        bool handled = false;
                        switch (kbd->vkCode) {
                        case VK_NEXT:  // PageDown
                        case VK_RIGHT: // Right Arrow
                            if (isKeyDown) tlsWinClicker->triggerNext();
                            handled = true;
                            break;
                        case VK_PRIOR: // PageUp
                        case VK_LEFT:  // Left Arrow
                            if (isKeyDown) tlsWinClicker->triggerPrev();
                            handled = true;
                            break;
                        case 'B':
                        case VK_OEM_PERIOD:
                            if (!shift) {
                                if (isKeyDown) tlsWinClicker->triggerBlackout();
                                handled = true;
                            }
                            break;
                        default:
                            break;
                        }

                        // Consume clicker keystrokes while Global Capture is active so the OS / host
                        // does not play an unhandled-key alert beep or type into unfocused windows.
                        if (handled) {
                            return 1;
                        }
                    }
                }
            }
        }
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }
#elif defined(__APPLE__)
    CFRunLoopRef runLoop = nullptr;
    CFMachPortRef eventTap = nullptr;
    bool canConsumeEvents = false;

    static CGEventRef macEventTapCallback(CGEventTapProxy /*proxy*/,
                                          CGEventType type,
                                          CGEventRef event,
                                          void* userInfo) {
        auto* self = static_cast<Impl*>(userInfo);
        if (!self) return event;

        if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
            if (self->eventTap != nullptr) {
                CGEventTapEnable(self->eventTap, true);
            }
            return event;
        }

        if ((type == kCGEventKeyDown || type == kCGEventKeyUp) && event != nullptr) {
            const bool isKeyDown = (type == kCGEventKeyDown);
            const int64_t isAutoRepeat = CGEventGetIntegerValueField(event, kCGKeyboardEventAutorepeat);

            const CGEventFlags flags = CGEventGetFlags(event);
            const bool hasCmdCtrlAlt = (flags & (kCGEventFlagMaskCommand |
                                                 kCGEventFlagMaskControl |
                                                 kCGEventFlagMaskAlternate)) != 0;
            const bool hasShift = (flags & kCGEventFlagMaskShift) != 0;

            if (!hasCmdCtrlAlt) {
                const CGKeyCode keyCode = static_cast<CGKeyCode>(
                    CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode));
                bool handled = false;
                switch (keyCode) {
                case kMacKeyPageDown:
                case kMacKeyRightArrow:
                    if (isKeyDown && isAutoRepeat == 0) self->triggerNext();
                    handled = true;
                    break;
                case kMacKeyPageUp:
                case kMacKeyLeftArrow:
                    if (isKeyDown && isAutoRepeat == 0) self->triggerPrev();
                    handled = true;
                    break;
                case kMacKeyB:
                case kMacKeyPeriod:
                    if (!hasShift) {
                        if (isKeyDown && isAutoRepeat == 0) self->triggerBlackout();
                        handled = true;
                    }
                    break;
                default:
                    break;
                }

                // Consume the event when running an active tap to prevent the macOS alert "bonk" sound.
                if (handled && self->canConsumeEvents) {
                    return nullptr;
                }
            }
        }

        return event;
    }
#endif

    bool allowTriggerNow() {
        const auto now = std::chrono::steady_clock::now();
        if (lastTriggerTime.time_since_epoch().count() != 0 &&
            (now - lastTriggerTime) < kDebounceInterval) {
            return false;
        }
        lastTriggerTime = now;
        return true;
    }

    void triggerNext() {
        if (allowTriggerNow() && deck) {
            deck->nextSlide();
        }
    }

    void triggerPrev() {
        if (allowTriggerNow() && deck) {
            deck->prevSlide();
        }
    }

    void triggerBlackout() {
        if (allowTriggerNow() && deck) {
            deck->toggleBlackout();
        }
    }

    void stopInternal() {
#if defined(_WIN32)
        const DWORD tid = workerThreadId.load();
        if (tid != 0) {
            PostThreadMessageW(tid, WM_QUIT, 0, 0);
        }
#elif defined(__APPLE__)
        {
            std::lock_guard<std::mutex> lock(stateMutex);
            if (runLoop != nullptr) {
                CFRunLoopStop(runLoop);
            }
        }
#endif
        if (worker.joinable()) {
            worker.join();
        }

        std::lock_guard<std::mutex> lock(stateMutex);
        enabled = false;
        active = false;
        permissionRequired = false;
        message = "Desativado";
    }
};

GlobalClicker::GlobalClicker(std::shared_ptr<SlideDeck> deck)
    : impl_(std::make_unique<Impl>(std::move(deck))) {}

GlobalClicker::~GlobalClicker() {
    impl_->stopInternal();
}

bool GlobalClicker::setEnabled(bool enable) {
    if (!enable) {
        impl_->stopInternal();
        return true;
    }

    {
        std::lock_guard<std::mutex> lock(impl_->stateMutex);
        if (impl_->active) {
            impl_->enabled = true;
            return true;
        }
    }

    impl_->stopInternal();

    std::promise<bool> readyPromise;
    std::future<bool> readyFuture = readyPromise.get_future();

#if defined(_WIN32)
    impl_->worker = std::thread([this, ready = std::move(readyPromise)]() mutable {
        MSG msg{};
        PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
        impl_->workerThreadId.store(GetCurrentThreadId());

        Impl::tlsWinClicker = impl_.get();
        HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, &Impl::lowLevelKeyboardProc, GetModuleHandleW(nullptr), 0);
        if (!hook) {
            Impl::tlsWinClicker = nullptr;
            impl_->workerThreadId.store(0);
            {
                std::lock_guard<std::mutex> lock(impl_->stateMutex);
                impl_->enabled = false;
                impl_->active = false;
                impl_->permissionRequired = false;
                impl_->message = "Falha ao instalar hook global de teclado no Windows.";
            }
            ready.set_value(false);
            return;
        }

        impl_->hookHandle = hook;
        {
            std::lock_guard<std::mutex> lock(impl_->stateMutex);
            impl_->enabled = true;
            impl_->active = true;
            impl_->permissionRequired = false;
            impl_->message = "Ativo e silencioso (PageDown/→, PageUp/←, B/.)";
        }
        ready.set_value(true);

        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        UnhookWindowsHookEx(hook);
        impl_->hookHandle = nullptr;
        Impl::tlsWinClicker = nullptr;
        impl_->workerThreadId.store(0);
    });
#elif defined(__APPLE__)
    impl_->worker = std::thread([this, ready = std::move(readyPromise)]() mutable {
        const CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp);

        // Prefer active tap (kCGEventTapOptionDefault) so we can consume clicker keystrokes
        // and prevent macOS from playing its unhandled-key alert beep ("bonk").
        bool canConsume = true;
        CFMachPortRef tap = CGEventTapCreate(
            kCGSessionEventTap,
            kCGHeadInsertEventTap,
            kCGEventTapOptionDefault,
            mask,
            &Impl::macEventTapCallback,
            impl_.get());

        // Fallback to listen-only if only Input Monitoring (not Accessibility) was granted.
        if (!tap) {
            canConsume = false;
            tap = CGEventTapCreate(
                kCGSessionEventTap,
                kCGHeadInsertEventTap,
                kCGEventTapOptionListenOnly,
                mask,
                &Impl::macEventTapCallback,
                impl_.get());
        }

        if (!tap) {
            {
                std::lock_guard<std::mutex> lock(impl_->stateMutex);
                impl_->enabled = false;
                impl_->active = false;
                impl_->permissionRequired = true;
                impl_->message =
                    "Permissao necessaria no macOS: Ajustes do Sistema -> Privacidade e Seguranca -> "
                    "Acessibilidade -> autorize o Resolume.";
            }
            ready.set_value(false);
            return;
        }

        CFRunLoopSourceRef source = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap, 0);
        CFRunLoopRef rl = CFRunLoopGetCurrent();
        CFRetain(rl);

        {
            std::lock_guard<std::mutex> lock(impl_->stateMutex);
            impl_->eventTap = tap;
            impl_->runLoop = rl;
            impl_->canConsumeEvents = canConsume;
            impl_->enabled = true;
            impl_->active = true;
            impl_->permissionRequired = false;
            impl_->message = canConsume
                ? "Ativo e silencioso (PageDown/→, PageUp/←, B/.)"
                : "Ativo em modo escuta (autorize Resolume em Acessibilidade para silenciar o bipe do macOS)";
        }

        CFRunLoopAddSource(rl, source, kCFRunLoopCommonModes);
        CGEventTapEnable(tap, true);
        ready.set_value(true);

        CFRunLoopRun();

        CGEventTapEnable(tap, false);
        CFRunLoopRemoveSource(rl, source, kCFRunLoopCommonModes);
        CFMachPortInvalidate(tap);
        CFRelease(source);
        CFRelease(tap);

        {
            std::lock_guard<std::mutex> lock(impl_->stateMutex);
            impl_->eventTap = nullptr;
            impl_->canConsumeEvents = false;
            if (impl_->runLoop != nullptr) {
                CFRelease(impl_->runLoop);
                impl_->runLoop = nullptr;
            }
        }
    });
#else
    {
        std::lock_guard<std::mutex> lock(impl_->stateMutex);
        impl_->enabled = false;
        impl_->active = false;
        impl_->permissionRequired = false;
        impl_->message = "Captura global disponivel apenas no Windows e macOS.";
    }
    readyPromise.set_value(false);
#endif

    const bool ok = readyFuture.get();
    if (!ok && impl_->worker.joinable()) {
        impl_->worker.join();
    }
    return ok;
}

bool GlobalClicker::isEnabled() const {
    std::lock_guard<std::mutex> lock(impl_->stateMutex);
    return impl_->enabled && impl_->active;
}

GlobalClickerStatus GlobalClicker::getStatus() const {
    std::lock_guard<std::mutex> lock(impl_->stateMutex);
    GlobalClickerStatus st;
    st.enabled = impl_->enabled;
    st.active = impl_->active;
    st.permissionRequired = impl_->permissionRequired;
    st.message = impl_->message;
    return st;
}

} // namespace rslides
