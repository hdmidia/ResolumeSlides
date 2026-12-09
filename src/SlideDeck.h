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
    ZoomFade = 4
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
    // Original encoded PNG/JPEG bytes (for serving thumbnails in the web UI)
    std::vector<uint8_t> encodedBytes;
    std::string mimeType = "image/png";
};

struct DeckStateSnapshot {
    int currentIndex = -1;
    int totalSlides = 0;
    bool blackout = false;
    TransitionType transitionType = TransitionType::Crossfade;
    float transitionDuration = 0.45f;
    ScaleMode scaleMode = ScaleMode::Fit;
    std::string sourceLabel;
    int serverPort = 0;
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
    SlideDeck() = default;

    // Load all supported images from a local directory (or a single image file).
    // Returns number of slides loaded, or -1 on error.
    int loadFromPath(const std::string& path, std::string* errorOut = nullptr);

    // Add a slide from encoded image bytes (PNG/JPEG/BMP/etc.) decoded via stb_image.
    // Returns new slide id (>0) on success, or 0 on decode failure.
    uint64_t addEncodedSlide(const std::string& name,
                             const uint8_t* data,
                             size_t size,
                             const std::string& mimeType,
                             bool selectIfFirst = true);

    void clear();
    bool removeSlideById(uint64_t id);
    bool moveSlide(int fromIndex, int toIndex);

    // Navigation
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

    // Queries for rendering and UI
    RenderFrameState getRenderFrameState() const;
    DeckStateSnapshot getStateSnapshot() const;
    std::vector<SlideMeta> listSlides() const;
    bool getEncodedSlideById(uint64_t id, std::vector<uint8_t>& outBytes, std::string& outMime) const;

private:
    mutable std::mutex mutex_;
    std::vector<std::shared_ptr<SlideItem>> slides_;
    int currentIndex_ = -1;
    std::shared_ptr<const SlideItem> previousSlide_;
    uint64_t nextSlideId_ = 1;
    uint64_t transitionSequence_ = 0;

    bool blackout_ = false;
    TransitionType transitionType_ = TransitionType::Crossfade;
    float transitionDuration_ = 0.45f;
    ScaleMode scaleMode_ = ScaleMode::Fit;
    std::string sourceLabel_;
    int serverPort_ = 0;
};

} // namespace rslides
