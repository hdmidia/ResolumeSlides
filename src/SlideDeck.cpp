#include "SlideDeck.h"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace rslides {

namespace {

std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool isSupportedImageExt(const std::string& extLower) {
    return extLower == ".png" || extLower == ".jpg" || extLower == ".jpeg" ||
           extLower == ".bmp" || extLower == ".tga";
}

std::string mimeFromExt(const std::string& extLower) {
    if (extLower == ".jpg" || extLower == ".jpeg") return "image/jpeg";
    if (extLower == ".bmp") return "image/bmp";
    return "image/png";
}

// Natural alphanumeric comparator so "slide2.png" comes before "slide10.png"
bool naturalLess(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (std::isdigit(static_cast<unsigned char>(a[i])) &&
            std::isdigit(static_cast<unsigned char>(b[j]))) {
            size_t iStart = i;
            while (i < a.size() && std::isdigit(static_cast<unsigned char>(a[i]))) ++i;
            size_t jStart = j;
            while (j < b.size() && std::isdigit(static_cast<unsigned char>(b[j]))) ++j;

            // Compare numeric value without overflow by stripping leading zeros
            size_t iNz = iStart;
            while (iNz < i && a[iNz] == '0') ++iNz;
            size_t jNz = jStart;
            while (jNz < j && b[jNz] == '0') ++jNz;

            size_t iLen = i - iNz;
            size_t jLen = j - jNz;
            if (iLen != jLen) return iLen < jLen;
            int cmp = a.compare(iNz, iLen, b, jNz, jLen);
            if (cmp != 0) return cmp < 0;
            // Tie-break on leading zero count
            if ((i - iStart) != (j - jStart)) return (i - iStart) < (j - jStart);
        } else {
            unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
            unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[j])));
            if (ca != cb) return ca < cb;
            ++i;
            ++j;
        }
    }
    return a.size() < b.size();
}

std::shared_ptr<SlideItem> decodeImageBytes(uint64_t id,
                                            const std::string& name,
                                            const uint8_t* data,
                                            size_t size,
                                            const std::string& mimeType) {
    if (!data || size == 0) return nullptr;

    // stbi_set_flip_vertically_on_load is thread-local? No, it's global in stb_image!
    // Protect stb_image decode with a dedicated mutex so flip setting is always safe.
    static std::mutex stbMutex;
    int w = 0, h = 0, channels = 0;
    unsigned char* pixels = nullptr;
    {
        std::lock_guard<std::mutex> lock(stbMutex);
        stbi_set_flip_vertically_on_load(1);
        pixels = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &channels, 4);
    }

    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        return nullptr;
    }

    auto item = std::make_shared<SlideItem>();
    item->id = id;
    item->name = name;
    item->width = w;
    item->height = h;
    item->mimeType = mimeType.empty() ? "image/png" : mimeType;
    const size_t byteCount = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    item->rgba.assign(pixels, pixels + byteCount);
    item->encodedBytes.assign(data, data + size);
    stbi_image_free(pixels);
    return item;
}

bool readFileBytes(const fs::path& filePath, std::vector<uint8_t>& out) {
    std::ifstream ifs(filePath, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    const std::streamsize len = ifs.tellg();
    if (len <= 0) return false;
    out.resize(static_cast<size_t>(len));
    ifs.seekg(0, std::ios::beg);
    return static_cast<bool>(ifs.read(reinterpret_cast<char*>(out.data()), len));
}

} // namespace

int SlideDeck::loadFromPath(const std::string& pathStr, std::string* errorOut) {
    if (pathStr.empty()) {
        if (errorOut) *errorOut = "Empty path";
        return -1;
    }

    // Trim surrounding quotes/spaces if pasted from Explorer/Finder
    std::string cleaned = pathStr;
    while (!cleaned.empty() && (cleaned.front() == ' ' || cleaned.front() == '"' || cleaned.front() == '\'')) {
        cleaned.erase(cleaned.begin());
    }
    while (!cleaned.empty() && (cleaned.back() == ' ' || cleaned.back() == '"' || cleaned.back() == '\'')) {
        cleaned.pop_back();
    }

    std::error_code ec;
    fs::path target = fs::u8path(cleaned);
    if (!fs::exists(target, ec)) {
        if (errorOut) *errorOut = "Path does not exist: " + cleaned;
        return -1;
    }

    std::vector<fs::path> files;
    if (fs::is_regular_file(target, ec)) {
        const std::string ext = toLowerCopy(target.extension().u8string());
        if (isSupportedImageExt(ext)) {
            files.push_back(target);
        }
    } else if (fs::is_directory(target, ec)) {
        for (const auto& entry : fs::directory_iterator(target, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const std::string ext = toLowerCopy(entry.path().extension().u8string());
            if (isSupportedImageExt(ext)) {
                files.push_back(entry.path());
            }
        }
        std::sort(files.begin(), files.end(), [](const fs::path& a, const fs::path& b) {
            return naturalLess(a.filename().u8string(), b.filename().u8string());
        });
    }

    if (files.empty()) {
        if (errorOut) *errorOut = "No supported images (PNG/JPG/BMP/TGA) found at path";
        return 0;
    }

    std::vector<std::shared_ptr<SlideItem>> decoded;
    decoded.reserve(files.size());

    uint64_t baseId = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        baseId = nextSlideId_;
        nextSlideId_ += static_cast<uint64_t>(files.size()) + 1;
    }

    for (size_t i = 0; i < files.size(); ++i) {
        std::vector<uint8_t> bytes;
        if (!readFileBytes(files[i], bytes)) continue;
        const std::string ext = toLowerCopy(files[i].extension().u8string());
        auto item = decodeImageBytes(
            baseId + static_cast<uint64_t>(i),
            files[i].filename().u8string(),
            bytes.data(),
            bytes.size(),
            mimeFromExt(ext));
        if (item) decoded.push_back(std::move(item));
    }

    if (decoded.empty()) {
        if (errorOut) *errorOut = "Failed to decode images at path";
        return 0;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (currentIndex_ >= 0 && currentIndex_ < static_cast<int>(slides_.size())) {
            previousSlide_ = slides_[static_cast<size_t>(currentIndex_)];
        } else {
            previousSlide_.reset();
        }
        slides_ = std::move(decoded);
        currentIndex_ = 0;
        sourceLabel_ = target.filename().u8string();
        ++transitionSequence_;
    }

    return static_cast<int>(files.size());
}

uint64_t SlideDeck::addEncodedSlide(const std::string& name,
                                    const uint8_t* data,
                                    size_t size,
                                    const std::string& mimeType,
                                    bool selectIfFirst) {
    uint64_t assignedId = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        assignedId = nextSlideId_++;
    }

    auto item = decodeImageBytes(assignedId, name, data, size, mimeType);
    if (!item) return 0;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool wasEmpty = slides_.empty();
        slides_.push_back(std::move(item));
        if (wasEmpty && selectIfFirst) {
            previousSlide_.reset();
            currentIndex_ = 0;
            ++transitionSequence_;
        }
    }
    return assignedId;
}

void SlideDeck::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    previousSlide_.reset();
    slides_.clear();
    currentIndex_ = -1;
    sourceLabel_.clear();
    ++transitionSequence_;
}

bool SlideDeck::removeSlideById(uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(slides_.begin(), slides_.end(), [id](const auto& s) {
        return s && s->id == id;
    });
    if (it == slides_.end()) return false;

    const int removedIdx = static_cast<int>(std::distance(slides_.begin(), it));
    if (currentIndex_ >= 0 && currentIndex_ < static_cast<int>(slides_.size())) {
        previousSlide_ = slides_[static_cast<size_t>(currentIndex_)];
    }
    slides_.erase(it);

    if (slides_.empty()) {
        currentIndex_ = -1;
        previousSlide_.reset();
    } else if (removedIdx < currentIndex_) {
        --currentIndex_;
    } else if (currentIndex_ >= static_cast<int>(slides_.size())) {
        currentIndex_ = static_cast<int>(slides_.size()) - 1;
    }
    ++transitionSequence_;
    return true;
}

bool SlideDeck::moveSlide(int fromIndex, int toIndex) {
    std::lock_guard<std::mutex> lock(mutex_);
    const int n = static_cast<int>(slides_.size());
    if (fromIndex < 0 || fromIndex >= n || toIndex < 0 || toIndex >= n || fromIndex == toIndex) {
        return false;
    }

    uint64_t activeId = (currentIndex_ >= 0 && currentIndex_ < n) ? slides_[static_cast<size_t>(currentIndex_)]->id : 0;

    auto moved = slides_[static_cast<size_t>(fromIndex)];
    slides_.erase(slides_.begin() + fromIndex);
    slides_.insert(slides_.begin() + toIndex, std::move(moved));

    if (activeId != 0) {
        for (int i = 0; i < n; ++i) {
            if (slides_[static_cast<size_t>(i)]->id == activeId) {
                currentIndex_ = i;
                break;
            }
        }
    }
    return true;
}

bool SlideDeck::goToIndex(int index) {
    std::lock_guard<std::mutex> lock(mutex_);
    const int n = static_cast<int>(slides_.size());
    if (n == 0) return false;
    const int clamped = std::max(0, std::min(index, n - 1));
    if (clamped == currentIndex_) return true;

    if (currentIndex_ >= 0 && currentIndex_ < n) {
        previousSlide_ = slides_[static_cast<size_t>(currentIndex_)];
    } else {
        previousSlide_.reset();
    }
    currentIndex_ = clamped;
    ++transitionSequence_;
    return true;
}

bool SlideDeck::nextSlide() {
    std::lock_guard<std::mutex> lock(mutex_);
    const int n = static_cast<int>(slides_.size());
    if (n == 0) return false;
    const int nextIdx = (currentIndex_ < 0) ? 0 : std::min(currentIndex_ + 1, n - 1);
    if (nextIdx == currentIndex_) return false;
    if (currentIndex_ >= 0 && currentIndex_ < n) {
        previousSlide_ = slides_[static_cast<size_t>(currentIndex_)];
    }
    currentIndex_ = nextIdx;
    ++transitionSequence_;
    return true;
}

bool SlideDeck::prevSlide() {
    std::lock_guard<std::mutex> lock(mutex_);
    const int n = static_cast<int>(slides_.size());
    if (n == 0) return false;
    const int prevIdx = (currentIndex_ <= 0) ? 0 : (currentIndex_ - 1);
    if (prevIdx == currentIndex_) return false;
    if (currentIndex_ >= 0 && currentIndex_ < n) {
        previousSlide_ = slides_[static_cast<size_t>(currentIndex_)];
    }
    currentIndex_ = prevIdx;
    ++transitionSequence_;
    return true;
}

bool SlideDeck::firstSlide() {
    return goToIndex(0);
}

void SlideDeck::setBlackout(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    blackout_ = enabled;
}

bool SlideDeck::getBlackout() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return blackout_;
}

void SlideDeck::toggleBlackout() {
    std::lock_guard<std::mutex> lock(mutex_);
    blackout_ = !blackout_;
}

void SlideDeck::setTransitionType(TransitionType type) {
    std::lock_guard<std::mutex> lock(mutex_);
    transitionType_ = type;
}

TransitionType SlideDeck::getTransitionType() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return transitionType_;
}

void SlideDeck::setTransitionDuration(float seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    transitionDuration_ = std::max(0.0f, std::min(seconds, 5.0f));
}

float SlideDeck::getTransitionDuration() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return transitionDuration_;
}

void SlideDeck::setScaleMode(ScaleMode mode) {
    std::lock_guard<std::mutex> lock(mutex_);
    scaleMode_ = mode;
}

ScaleMode SlideDeck::getScaleMode() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return scaleMode_;
}

void SlideDeck::setServerPort(int port) {
    std::lock_guard<std::mutex> lock(mutex_);
    serverPort_ = port;
}

int SlideDeck::getServerPort() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return serverPort_;
}

RenderFrameState SlideDeck::getRenderFrameState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    RenderFrameState st;
    if (currentIndex_ >= 0 && currentIndex_ < static_cast<int>(slides_.size())) {
        st.currentSlide = slides_[static_cast<size_t>(currentIndex_)];
    }
    st.previousSlide = previousSlide_;
    st.blackout = blackout_;
    st.transitionType = transitionType_;
    st.transitionDuration = transitionDuration_;
    st.scaleMode = scaleMode_;
    st.transitionSequence = transitionSequence_;
    return st;
}

DeckStateSnapshot SlideDeck::getStateSnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    DeckStateSnapshot snap;
    snap.currentIndex = currentIndex_;
    snap.totalSlides = static_cast<int>(slides_.size());
    snap.blackout = blackout_;
    snap.transitionType = transitionType_;
    snap.transitionDuration = transitionDuration_;
    snap.scaleMode = scaleMode_;
    snap.sourceLabel = sourceLabel_;
    snap.serverPort = serverPort_;
    return snap;
}

std::vector<SlideMeta> SlideDeck::listSlides() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<SlideMeta> out;
    out.reserve(slides_.size());
    for (size_t i = 0; i < slides_.size(); ++i) {
        SlideMeta m;
        m.id = slides_[i]->id;
        m.index = static_cast<int>(i);
        m.name = slides_[i]->name;
        m.width = slides_[i]->width;
        m.height = slides_[i]->height;
        out.push_back(std::move(m));
    }
    return out;
}

bool SlideDeck::getEncodedSlideById(uint64_t id, std::vector<uint8_t>& outBytes, std::string& outMime) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& s : slides_) {
        if (s && s->id == id) {
            outBytes = s->encodedBytes;
            outMime = s->mimeType;
            return !outBytes.empty();
        }
    }
    return false;
}

} // namespace rslides
