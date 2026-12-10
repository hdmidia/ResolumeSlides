#include "SlideDeck.h"
#include "PlatformUtils.h"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <unordered_set>

namespace fs = std::filesystem;
using json = nlohmann::json;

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

std::string extFromMime(const std::string& mime) {
    if (mime.find("jpeg") != std::string::npos || mime.find("jpg") != std::string::npos) return ".jpg";
    if (mime.find("bmp") != std::string::npos) return ".bmp";
    return ".png";
}

std::string generateRandomPin4() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<int> dist(1000, 9999);
    return std::to_string(dist(gen));
}

std::string sanitizePin(const std::string& raw) {
    std::string digits;
    for (char c : raw) {
        if (std::isdigit(static_cast<unsigned char>(c)) && digits.size() < 6) {
            digits.push_back(c);
        }
    }
    return digits;
}

bool naturalLess(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (std::isdigit(static_cast<unsigned char>(a[i])) &&
            std::isdigit(static_cast<unsigned char>(b[j]))) {
            size_t iStart = i;
            while (i < a.size() && std::isdigit(static_cast<unsigned char>(a[i]))) ++i;
            size_t jStart = j;
            while (j < b.size() && std::isdigit(static_cast<unsigned char>(b[j]))) ++j;

            size_t iNz = iStart;
            while (iNz < i && a[iNz] == '0') ++iNz;
            size_t jNz = jStart;
            while (jNz < j && b[jNz] == '0') ++jNz;

            size_t iLen = i - iNz;
            size_t jLen = j - jNz;
            if (iLen != jLen) return iLen < jLen;
            int cmp = a.compare(iNz, iLen, b, jNz, jLen);
            if (cmp != 0) return cmp < 0;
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
                                            const std::string& mimeType,
                                            const std::string& cacheFile = {}) {
    if (!data || size == 0) return nullptr;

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
    item->cacheFile = cacheFile;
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

bool writeFileBytes(const fs::path& filePath, const uint8_t* data, size_t size) {
    std::ofstream ofs(filePath, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    return static_cast<bool>(ofs);
}

} // namespace

SlideDeck::SlideDeck() {
    PresentationTab initial;
    initial.id = 1;
    initial.name = "Apresentacao 1";
    tabs_.push_back(std::move(initial));
    activeTabIndex_ = 0;
    nextTabId_ = 2;
    mobilePin_ = generateRandomPin4();
}

SlideDeck::PresentationTab& SlideDeck::activeTabLocked() {
    if (tabs_.empty()) {
        PresentationTab t;
        t.id = nextTabId_++;
        t.name = "Apresentacao 1";
        tabs_.push_back(std::move(t));
        activeTabIndex_ = 0;
    }
    if (activeTabIndex_ >= tabs_.size()) {
        activeTabIndex_ = 0;
    }
    return tabs_[activeTabIndex_];
}

const SlideDeck::PresentationTab& SlideDeck::activeTabLocked() const {
    return tabs_[activeTabIndex_ < tabs_.size() ? activeTabIndex_ : 0];
}

std::shared_ptr<const SlideItem> SlideDeck::currentSlideLocked() const {
    if (tabs_.empty()) return nullptr;
    const auto& tab = activeTabLocked();
    if (tab.currentIndex >= 0 && tab.currentIndex < static_cast<int>(tab.slides.size())) {
        return tab.slides[static_cast<size_t>(tab.currentIndex)];
    }
    return nullptr;
}

void SlideDeck::persistMediaFileLocked(SlideItem& item) const {
    if (!persistenceEnabled_ || item.encodedBytes.empty()) return;
    const fs::path mediaDir = getAppDataDir() / "media";
    std::error_code ec;
    fs::create_directories(mediaDir, ec);

    if (item.cacheFile.empty()) {
        const auto ts = std::chrono::steady_clock::now().time_since_epoch().count();
        item.cacheFile = "slide_" + std::to_string(ts) + "_" + std::to_string(item.id) + extFromMime(item.mimeType);
    }

    const fs::path fullPath = mediaDir / fs::u8path(item.cacheFile);
    if (!fs::exists(fullPath, ec)) {
        writeFileBytes(fullPath, item.encodedBytes.data(), item.encodedBytes.size());
    }
}

void SlideDeck::pruneUnusedMediaFilesLocked() const {
    if (!persistenceEnabled_) return;
    const fs::path mediaDir = getAppDataDir() / "media";
    std::error_code ec;
    if (!fs::is_directory(mediaDir, ec)) return;

    std::unordered_set<std::string> used;
    for (const auto& tab : tabs_) {
        for (const auto& s : tab.slides) {
            if (s && !s->cacheFile.empty()) {
                used.insert(s->cacheFile);
            }
        }
    }

    for (const auto& entry : fs::directory_iterator(mediaDir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::string fname = entry.path().filename().u8string();
        if (used.find(fname) == used.end()) {
            fs::remove(entry.path(), ec);
        }
    }
}

void SlideDeck::saveSessionUnlocked() {
    if (!persistenceEnabled_) return;

    json root;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto& active = activeTabLocked();
        root["version"] = 2;
        root["activeTabId"] = active.id;
        root["blackout"] = blackout_;
        root["transitionType"] = static_cast<int>(transitionType_);
        root["transitionDuration"] = transitionDuration_;
        root["scaleMode"] = static_cast<int>(scaleMode_);
        root["mobileEnabled"] = mobileEnabled_;
        root["mobilePin"] = mobilePin_;

        json jTabs = json::array();
        for (auto& tab : tabs_) {
            json jSlides = json::array();
            for (auto& s : tab.slides) {
                if (!s) continue;
                persistMediaFileLocked(*s);
                jSlides.push_back({
                    {"name", s->name},
                    {"mimeType", s->mimeType},
                    {"cacheFile", s->cacheFile}
                });
            }
            jTabs.push_back({
                {"id", tab.id},
                {"name", tab.name},
                {"currentIndex", tab.currentIndex},
                {"sourceLabel", tab.sourceLabel},
                {"slides", std::move(jSlides)}
            });
        }
        root["tabs"] = std::move(jTabs);
    }

    const fs::path dir = getAppDataDir();
    const fs::path tmpPath = dir / "session.json.tmp";
    const fs::path finalPath = dir / "session.json";
    const std::string dumped = root.dump(2);

    if (writeFileBytes(tmpPath, reinterpret_cast<const uint8_t*>(dumped.data()), dumped.size())) {
        std::error_code ec;
        fs::remove(finalPath, ec);
        fs::rename(tmpPath, finalPath, ec);
    }
}

void SlideDeck::enablePersistence(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    persistenceEnabled_ = enabled;
}

void SlideDeck::saveSessionToDisk() {
    saveSessionUnlocked();
}

bool SlideDeck::loadSessionFromDisk() {
    const fs::path dir = getAppDataDir();
    const fs::path sessionPath = dir / "session.json";
    const fs::path mediaDir = dir / "media";

    std::vector<uint8_t> raw;
    if (!readFileBytes(sessionPath, raw)) {
        return false;
    }

    try {
        const json root = json::parse(raw.begin(), raw.end());
        if (!root.is_object() || !root.contains("tabs") || !root["tabs"].is_array()) {
            return false;
        }

        std::vector<PresentationTab> loadedTabs;
        uint64_t maxTabId = 0;
        uint64_t slideIdCounter = 1;
        int totalSlidesRestored = 0;

        for (const auto& jt : root["tabs"]) {
            if (!jt.is_object()) continue;
            PresentationTab tab;
            tab.id = jt.value("id", maxTabId + 1);
            if (tab.id == 0) tab.id = maxTabId + 1;
            maxTabId = std::max(maxTabId, tab.id);
            tab.name = jt.value("name", "Apresentacao " + std::to_string(loadedTabs.size() + 1));
            tab.sourceLabel = jt.value("sourceLabel", "");

            if (jt.contains("slides") && jt["slides"].is_array()) {
                for (const auto& js : jt["slides"]) {
                    if (!js.is_object()) continue;
                    const std::string cacheFile = js.value("cacheFile", "");
                    if (cacheFile.empty()) continue;
                    const fs::path fullPath = mediaDir / fs::u8path(cacheFile);
                    std::vector<uint8_t> bytes;
                    if (!readFileBytes(fullPath, bytes)) continue;

                    const std::string name = js.value("name", "Slide");
                    const std::string mime = js.value("mimeType", "image/png");
                    auto item = decodeImageBytes(slideIdCounter++, name, bytes.data(), bytes.size(), mime, cacheFile);
                    if (item) {
                        tab.slides.push_back(std::move(item));
                        ++totalSlidesRestored;
                    }
                }
            }

            const int savedIdx = jt.value("currentIndex", tab.slides.empty() ? -1 : 0);
            if (tab.slides.empty()) {
                tab.currentIndex = -1;
            } else {
                tab.currentIndex = std::max(0, std::min(savedIdx, static_cast<int>(tab.slides.size()) - 1));
            }

            loadedTabs.push_back(std::move(tab));
        }

        if (loadedTabs.empty()) {
            return false;
        }

        const uint64_t wantedActiveTabId = root.value("activeTabId", loadedTabs.front().id);
        size_t foundActiveIdx = 0;
        for (size_t i = 0; i < loadedTabs.size(); ++i) {
            if (loadedTabs[i].id == wantedActiveTabId) {
                foundActiveIdx = i;
                break;
            }
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            tabs_ = std::move(loadedTabs);
            activeTabIndex_ = foundActiveIdx;
            nextTabId_ = maxTabId + 1;
            nextSlideId_ = slideIdCounter + 1;
            previousSlide_.reset();
            ++transitionSequence_;

            blackout_ = root.value("blackout", false);
            const int trans = root.value("transitionType", 1);
            if (trans >= 0 && trans <= 7) {
                transitionType_ = static_cast<TransitionType>(trans);
            }
            transitionDuration_ = std::max(0.0f, std::min(5.0f, root.value("transitionDuration", 0.45f)));
            const int sc = root.value("scaleMode", 0);
            if (sc >= 0 && sc <= 2) {
                scaleMode_ = static_cast<ScaleMode>(sc);
            }
            mobileEnabled_ = root.value("mobileEnabled", true);
            const std::string savedPin = sanitizePin(root.value("mobilePin", ""));
            if (savedPin.size() >= 4) {
                mobilePin_ = savedPin;
            }
            restoredFromDisk_ = (totalSlidesRestored > 0 || tabs_.size() > 1);
        }

        return true;
    } catch (...) {
        return false;
    }
}

uint64_t SlideDeck::createTab(const std::string& name) {
    uint64_t newId = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        previousSlide_ = currentSlideLocked();
        PresentationTab tab;
        tab.id = nextTabId_++;
        tab.name = name.empty() ? ("Apresentacao " + std::to_string(tabs_.size() + 1)) : name;
        newId = tab.id;
        tabs_.push_back(std::move(tab));
        activeTabIndex_ = tabs_.size() - 1;
        ++transitionSequence_;
    }
    saveSessionUnlocked();
    return newId;
}

bool SlideDeck::renameTab(uint64_t tabId, const std::string& newName) {
    if (newName.empty()) return false;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& t : tabs_) {
            if (t.id == tabId) {
                t.name = newName;
                found = true;
                break;
            }
        }
    }
    if (found) saveSessionUnlocked();
    return found;
}

bool SlideDeck::selectTab(uint64_t tabId) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (size_t i = 0; i < tabs_.size(); ++i) {
            if (tabs_[i].id == tabId) {
                if (i != activeTabIndex_) {
                    previousSlide_ = currentSlideLocked();
                    activeTabIndex_ = i;
                    ++transitionSequence_;
                    changed = true;
                }
                break;
            }
        }
    }
    if (changed) saveSessionUnlocked();
    return changed;
}

bool SlideDeck::deleteTab(uint64_t tabId) {
    bool modified = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (size_t i = 0; i < tabs_.size(); ++i) {
            if (tabs_[i].id == tabId) {
                previousSlide_ = currentSlideLocked();
                if (tabs_.size() == 1) {
                    tabs_[0].slides.clear();
                    tabs_[0].currentIndex = -1;
                    tabs_[0].sourceLabel.clear();
                    tabs_[0].name = "Apresentacao 1";
                    previousSlide_.reset();
                } else {
                    tabs_.erase(tabs_.begin() + static_cast<std::ptrdiff_t>(i));
                    if (activeTabIndex_ >= tabs_.size()) {
                        activeTabIndex_ = tabs_.size() - 1;
                    } else if (i < activeTabIndex_) {
                        --activeTabIndex_;
                    }
                }
                ++transitionSequence_;
                pruneUnusedMediaFilesLocked();
                modified = true;
                break;
            }
        }
    }
    if (modified) saveSessionUnlocked();
    return modified;
}

std::vector<TabSummary> SlideDeck::listTabs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<TabSummary> out;
    out.reserve(tabs_.size());
    for (size_t i = 0; i < tabs_.size(); ++i) {
        TabSummary s;
        s.id = tabs_[i].id;
        s.name = tabs_[i].name;
        s.slideCount = static_cast<int>(tabs_[i].slides.size());
        s.currentIndex = tabs_[i].currentIndex;
        s.active = (i == activeTabIndex_);
        out.push_back(std::move(s));
    }
    return out;
}

int SlideDeck::loadFromPath(const std::string& pathStr, std::string* errorOut) {
    if (pathStr.empty()) {
        if (errorOut) *errorOut = "Empty path";
        return -1;
    }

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
        previousSlide_ = currentSlideLocked();
        auto& tab = activeTabLocked();
        tab.slides = std::move(decoded);
        tab.currentIndex = 0;
        tab.sourceLabel = target.filename().u8string();
        for (auto& s : tab.slides) {
            persistMediaFileLocked(*s);
        }
        pruneUnusedMediaFilesLocked();
        ++transitionSequence_;
    }

    saveSessionUnlocked();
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
        persistMediaFileLocked(*item);
        auto& tab = activeTabLocked();
        const bool wasEmpty = tab.slides.empty();
        tab.slides.push_back(std::move(item));
        if (wasEmpty && selectIfFirst) {
            previousSlide_.reset();
            tab.currentIndex = 0;
            ++transitionSequence_;
        }
    }
    saveSessionUnlocked();
    return assignedId;
}

void SlideDeck::clear() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& tab = activeTabLocked();
        previousSlide_.reset();
        tab.slides.clear();
        tab.currentIndex = -1;
        tab.sourceLabel.clear();
        pruneUnusedMediaFilesLocked();
        ++transitionSequence_;
    }
    saveSessionUnlocked();
}

bool SlideDeck::removeSlideById(uint64_t id) {
    bool removed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& tab = activeTabLocked();
        auto it = std::find_if(tab.slides.begin(), tab.slides.end(), [id](const auto& s) {
            return s && s->id == id;
        });
        if (it == tab.slides.end()) return false;

        const int removedIdx = static_cast<int>(std::distance(tab.slides.begin(), it));
        previousSlide_ = currentSlideLocked();
        tab.slides.erase(it);

        if (tab.slides.empty()) {
            tab.currentIndex = -1;
            previousSlide_.reset();
        } else if (removedIdx < tab.currentIndex) {
            --tab.currentIndex;
        } else if (tab.currentIndex >= static_cast<int>(tab.slides.size())) {
            tab.currentIndex = static_cast<int>(tab.slides.size()) - 1;
        }
        pruneUnusedMediaFilesLocked();
        ++transitionSequence_;
        removed = true;
    }
    if (removed) saveSessionUnlocked();
    return removed;
}

bool SlideDeck::moveSlide(int fromIndex, int toIndex) {
    bool movedOk = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& tab = activeTabLocked();
        const int n = static_cast<int>(tab.slides.size());
        if (fromIndex < 0 || fromIndex >= n || toIndex < 0 || toIndex >= n || fromIndex == toIndex) {
            return false;
        }

        uint64_t activeId = (tab.currentIndex >= 0 && tab.currentIndex < n)
                                ? tab.slides[static_cast<size_t>(tab.currentIndex)]->id
                                : 0;

        auto moved = tab.slides[static_cast<size_t>(fromIndex)];
        tab.slides.erase(tab.slides.begin() + fromIndex);
        tab.slides.insert(tab.slides.begin() + toIndex, std::move(moved));

        if (activeId != 0) {
            for (int i = 0; i < n; ++i) {
                if (tab.slides[static_cast<size_t>(i)]->id == activeId) {
                    tab.currentIndex = i;
                    break;
                }
            }
        }
        movedOk = true;
    }
    if (movedOk) saveSessionUnlocked();
    return movedOk;
}

bool SlideDeck::goToIndex(int index) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& tab = activeTabLocked();
        const int n = static_cast<int>(tab.slides.size());
        if (n == 0) return false;
        const int clamped = std::max(0, std::min(index, n - 1));
        if (clamped == tab.currentIndex) return true;

        previousSlide_ = currentSlideLocked();
        tab.currentIndex = clamped;
        ++transitionSequence_;
        changed = true;
    }
    if (changed) saveSessionUnlocked();
    return true;
}

bool SlideDeck::nextSlide() {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& tab = activeTabLocked();
        const int n = static_cast<int>(tab.slides.size());
        if (n == 0) return false;
        const int nextIdx = (tab.currentIndex < 0) ? 0 : std::min(tab.currentIndex + 1, n - 1);
        if (nextIdx == tab.currentIndex) return false;
        previousSlide_ = currentSlideLocked();
        tab.currentIndex = nextIdx;
        ++transitionSequence_;
        changed = true;
    }
    if (changed) saveSessionUnlocked();
    return changed;
}

bool SlideDeck::prevSlide() {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& tab = activeTabLocked();
        const int n = static_cast<int>(tab.slides.size());
        if (n == 0) return false;
        const int prevIdx = (tab.currentIndex <= 0) ? 0 : (tab.currentIndex - 1);
        if (prevIdx == tab.currentIndex) return false;
        previousSlide_ = currentSlideLocked();
        tab.currentIndex = prevIdx;
        ++transitionSequence_;
        changed = true;
    }
    if (changed) saveSessionUnlocked();
    return changed;
}

bool SlideDeck::firstSlide() {
    return goToIndex(0);
}

void SlideDeck::setBlackout(bool enabled) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (blackout_ != enabled) {
            blackout_ = enabled;
            changed = true;
        }
    }
    if (changed) saveSessionUnlocked();
}

bool SlideDeck::getBlackout() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return blackout_;
}

void SlideDeck::toggleBlackout() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        blackout_ = !blackout_;
    }
    saveSessionUnlocked();
}

void SlideDeck::setTransitionType(TransitionType type) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (transitionType_ != type) {
            transitionType_ = type;
            changed = true;
        }
    }
    if (changed) saveSessionUnlocked();
}

TransitionType SlideDeck::getTransitionType() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return transitionType_;
}

void SlideDeck::setTransitionDuration(float seconds) {
    const float clamped = std::max(0.0f, std::min(seconds, 5.0f));
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (std::abs(transitionDuration_ - clamped) > 0.001f) {
            transitionDuration_ = clamped;
            changed = true;
        }
    }
    if (changed) saveSessionUnlocked();
}

float SlideDeck::getTransitionDuration() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return transitionDuration_;
}

void SlideDeck::setScaleMode(ScaleMode mode) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (scaleMode_ != mode) {
            scaleMode_ = mode;
            changed = true;
        }
    }
    if (changed) saveSessionUnlocked();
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

void SlideDeck::setMobileEnabled(bool enabled) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        mobileEnabled_ = enabled;
    }
    saveSessionUnlocked();
}

bool SlideDeck::isMobileEnabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return mobileEnabled_;
}

void SlideDeck::setMobilePin(const std::string& pin) {
    const std::string cleaned = sanitizePin(pin);
    if (cleaned.size() < 4) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        mobilePin_ = cleaned;
    }
    saveSessionUnlocked();
}

std::string SlideDeck::getMobilePin() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return mobilePin_;
}

std::string SlideDeck::regenerateMobilePin() {
    std::string newPin = generateRandomPin4();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        mobilePin_ = newPin;
    }
    saveSessionUnlocked();
    return newPin;
}

RenderFrameState SlideDeck::getRenderFrameState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    RenderFrameState st;
    st.currentSlide = currentSlideLocked();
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
    const auto& tab = activeTabLocked();
    DeckStateSnapshot snap;
    snap.activeTabId = tab.id;
    snap.activeTabName = tab.name;
    snap.currentIndex = tab.currentIndex;
    snap.totalSlides = static_cast<int>(tab.slides.size());
    snap.blackout = blackout_;
    snap.transitionType = transitionType_;
    snap.transitionDuration = transitionDuration_;
    snap.scaleMode = scaleMode_;
    snap.sourceLabel = tab.sourceLabel;
    snap.serverPort = serverPort_;
    snap.mobileEnabled = mobileEnabled_;
    snap.mobilePin = mobilePin_;
    snap.restoredFromDisk = restoredFromDisk_;
    return snap;
}

std::vector<SlideMeta> SlideDeck::listSlides() const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto& tab = activeTabLocked();
    std::vector<SlideMeta> out;
    out.reserve(tab.slides.size());
    for (size_t i = 0; i < tab.slides.size(); ++i) {
        SlideMeta m;
        m.id = tab.slides[i]->id;
        m.index = static_cast<int>(i);
        m.name = tab.slides[i]->name;
        m.width = tab.slides[i]->width;
        m.height = tab.slides[i]->height;
        out.push_back(std::move(m));
    }
    return out;
}

bool SlideDeck::getEncodedSlideById(uint64_t id, std::vector<uint8_t>& outBytes, std::string& outMime) const {
    std::lock_guard<std::mutex> lock(mutex_);
    // Search all tabs so thumbnails remain valid across rapid tab switches
    for (const auto& tab : tabs_) {
        for (const auto& s : tab.slides) {
            if (s && s->id == id) {
                outBytes = s->encodedBytes;
                outMime = s->mimeType;
                return !outBytes.empty();
            }
        }
    }
    return false;
}

} // namespace rslides
