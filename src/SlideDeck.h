#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace rslides {

enum class TransitionType : int {
    Cut = 0,
    Crossfade = 1,
    SlideLeft = 2,
    SlideRight = 3,
    ZoomFade = 4,
    DipToBlack = 5,
    PushUp = 6,
    PushDown = 7
};

enum class ScaleMode : int {
    Fit = 0,
    Fill = 1,
    Stretch = 2
};

struct SlideItem {
    uint64_t id = 0;
    std::string name;
    int width = 0;
    int height = 0;
    // Decoded RGBA8 pixels (flipped vertically for OpenGL bottom-left origin)
    std::vector<uint8_t> rgba;
    // Original encoded PNG/JPEG bytes (for serving thumbnails in the web UI & disk cache)
    std::vector<uint8_t> encodedBytes;
    std::string mimeType = "image/png";
    // Filename under <AppDataDir>/media/ for session persistence
    std::string cacheFile;
};

struct TabSummary {
    uint64_t id = 0;
    std::string name;
    int slideCount = 0;
    int currentIndex = -1;
    bool active = false;
};

struct DeckStateSnapshot {
    uint64_t activeTabId = 0;
    std::string activeTabName;
    int currentIndex = -1;
    int totalSlides = 0;
    bool blackout = false;
    TransitionType transitionType = TransitionType::Crossfade;
    float transitionDuration = 0.45f;
    ScaleMode scaleMode = ScaleMode::Fit;
    std::string sourceLabel;
    int serverPort = 0;
    bool mobileEnabled = true;
    std::string mobilePin;
    bool restoredFromDisk = false;
};

struct RenderFrameState {
    std::shared_ptr<const SlideItem> currentSlide;
    std::shared_ptr<const SlideItem> previousSlide;
    bool blackout = false;
    TransitionType transitionType = TransitionType::Crossfade;
    float transitionDuration = 0.45f;
    ScaleMode scaleMode = ScaleMode::Fit;
    uint64_t transitionSequence = 0;
};

struct SlideMeta {
    uint64_t id = 0;
    int index = 0;
    std::string name;
    int width = 0;
    int height = 0;
};

class SlideDeck {
public:
    SlideDeck();

    // Persistence (enable only for real GL instances, never the FFGL prototype)
    void enablePersistence(bool enabled);
    bool loadSessionFromDisk();
    void saveSessionToDisk();

    // Presentation Tabs (Speakers / Playlists)
    uint64_t createTab(const std::string& name);
    bool renameTab(uint64_t tabId, const std::string& newName);
    bool selectTab(uint64_t tabId);
    bool deleteTab(uint64_t tabId);
    std::vector<TabSummary> listTabs() const;

    // Load all supported images from a local directory (or a single image file) into active tab.
    int loadFromPath(const std::string& path, std::string* errorOut = nullptr);

    // Add a slide from encoded image bytes (PNG/JPEG/BMP/etc.) into active tab.
    uint64_t addEncodedSlide(const std::string& name,
                             const uint8_t* data,
                             size_t size,
                             const std::string& mimeType,
                             bool selectIfFirst = true);

    void clear();
    bool removeSlideById(uint64_t id);
    bool moveSlide(int fromIndex, int toIndex);

    // Navigation (on active tab)
    bool goToIndex(int index);
    bool nextSlide();
    bool prevSlide();
    bool firstSlide();

    // Controls
    void setBlackout(bool enabled);
    bool getBlackout() const;
    void toggleBlackout();

    void setTransitionType(TransitionType type);
    TransitionType getTransitionType() const;

    void setTransitionDuration(float seconds);
    float getTransitionDuration() const;

    void setScaleMode(ScaleMode mode);
    ScaleMode getScaleMode() const;

    void setServerPort(int port);
    int getServerPort() const;

    // Mobile remote settings
    void setMobileEnabled(bool enabled);
    bool isMobileEnabled() const;
    void setMobilePin(const std::string& pin);
    std::string getMobilePin() const;
    std::string regenerateMobilePin();

    // Queries for rendering and UI
    RenderFrameState getRenderFrameState() const;
    DeckStateSnapshot getStateSnapshot() const;
    std::vector<SlideMeta> listSlides() const;
    bool getEncodedSlideById(uint64_t id, std::vector<uint8_t>& outBytes, std::string& outMime) const;

private:
    struct PresentationTab {
        uint64_t id = 1;
        std::string name;
        std::vector<std::shared_ptr<SlideItem>> slides;
        int currentIndex = -1;
        std::string sourceLabel;
    };

    PresentationTab& activeTabLocked();
    const PresentationTab& activeTabLocked() const;
    std::shared_ptr<const SlideItem> currentSlideLocked() const;
    void persistMediaFileLocked(SlideItem& item) const;
    void saveSessionUnlocked();
    void pruneUnusedMediaFilesLocked() const;

    mutable std::mutex mutex_;
    std::vector<PresentationTab> tabs_;
    size_t activeTabIndex_ = 0;
    uint64_t nextTabId_ = 2;

    std::shared_ptr<const SlideItem> previousSlide_;
    uint64_t nextSlideId_ = 1;
    uint64_t transitionSequence_ = 0;

    bool blackout_ = false;
    TransitionType transitionType_ = TransitionType::Crossfade;
    float transitionDuration_ = 0.45f;
    ScaleMode scaleMode_ = ScaleMode::Fit;
    int serverPort_ = 0;

    bool mobileEnabled_ = true;
    std::string mobilePin_;
    bool persistenceEnabled_ = false;
    bool restoredFromDisk_ = false;
};

} // namespace rslides
