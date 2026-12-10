#include "HttpServer.h"
#include "EmbeddedWebAssets.h"
#include "PlatformUtils.h"
#include "PptxConverter.h"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using json = nlohmann::json;

namespace rslides {

namespace {

bool isLoopbackClient(const httplib::Request& req) {
    return req.remote_addr == "127.0.0.1" ||
           req.remote_addr == "::1" ||
           req.remote_addr == "::ffff:127.0.0.1" ||
           req.remote_addr == "localhost";
}

json buildStateJson(const SlideDeck& deck, const GlobalClicker* clicker, bool includeAdminInfo) {
    const DeckStateSnapshot snap = deck.getStateSnapshot();
    const std::vector<SlideMeta> slides = deck.listSlides();
    const std::vector<TabSummary> tabs = deck.listTabs();
    const GlobalClickerStatus gc = clicker ? clicker->getStatus() : GlobalClickerStatus{};

    json jSlides = json::array();
    for (const auto& s : slides) {
        jSlides.push_back({
            {"id", s.id},
            {"index", s.index},
            {"name", s.name},
            {"width", s.width},
            {"height", s.height}
        });
    }

    json jTabs = json::array();
    for (const auto& t : tabs) {
        jTabs.push_back({
            {"id", t.id},
            {"name", t.name},
            {"slideCount", t.slideCount},
            {"currentIndex", t.currentIndex},
            {"active", t.active}
        });
    }

    json mobileObj = {
        {"enabled", snap.mobileEnabled}
    };
    if (includeAdminInfo) {
        const auto ips = getLocalLanIpv4Addresses();
        json urls = json::array();
        for (const auto& ip : ips) {
            urls.push_back("http://" + ip + ":" + std::to_string(snap.serverPort) + "/celular");
        }
        mobileObj["pin"] = snap.mobilePin;
        mobileObj["lanIps"] = ips;
        mobileObj["urls"] = std::move(urls);
    }

    return json{
        {"ok", true},
        {"activeTabId", snap.activeTabId},
        {"activeTabName", snap.activeTabName},
        {"currentIndex", snap.currentIndex},
        {"totalSlides", snap.totalSlides},
        {"blackout", snap.blackout},
        {"transitionType", static_cast<int>(snap.transitionType)},
        {"transitionDuration", snap.transitionDuration},
        {"scaleMode", static_cast<int>(snap.scaleMode)},
        {"sourceLabel", snap.sourceLabel},
        {"port", snap.serverPort},
        {"offlinePdfJs", embedded::kPdfJsSize > 0 && embedded::kPdfWorkerSize > 0},
        {"restoredFromDisk", snap.restoredFromDisk},
        {"globalClicker", {
            {"enabled", gc.enabled},
            {"active", gc.active},
            {"permissionRequired", gc.permissionRequired},
            {"message", gc.message}
        }},
        {"mobile", std::move(mobileObj)},
        {"tabs", std::move(jTabs)},
        {"slides", std::move(jSlides)}
    };
}

} // namespace

struct HttpServer::Impl {
    Impl(std::shared_ptr<SlideDeck> d, std::shared_ptr<GlobalClicker> c)
        : deck(std::move(d)), clicker(std::move(c)) {}

    std::shared_ptr<SlideDeck> deck;
    std::shared_ptr<GlobalClicker> clicker;
    httplib::Server server;
    std::thread worker;
    std::atomic<int> boundPort{0};
    std::atomic<bool> running{false};

    bool authorizeRequest(const httplib::Request& req, httplib::Response& res, bool localOnly) const {
        if (isLoopbackClient(req)) {
            return true;
        }
        if (localOnly) {
            res.status = 403;
            res.set_content(R"json({"ok":false,"error":"Acao permitida apenas no painel local"})json",
                            "application/json; charset=utf-8");
            return false;
        }
        if (!deck->isMobileEnabled()) {
            res.status = 403;
            res.set_content(R"json({"ok":false,"disabled":true,"error":"Controle pelo celular desativado no painel principal"})json",
                            "application/json; charset=utf-8");
            return false;
        }

        std::string providedPin = req.get_header_value("X-Pin");
        if (providedPin.empty() && req.has_param("pin")) {
            providedPin = req.get_param_value("pin");
        }

        if (providedPin.empty() || providedPin != deck->getMobilePin()) {
            res.status = 401;
            res.set_content(R"json({"ok":false,"authRequired":true,"error":"PIN invalido ou ausente"})json",
                            "application/json; charset=utf-8");
            return false;
        }
        return true;
    }

    void registerRoutes() {
        // Allow large slide images and heavy PowerPoint .pptx uploads (up to 150 MB)
        server.set_payload_max_length(150 * 1024 * 1024);

        server.Get("/", [](const httplib::Request& req, httplib::Response& res) {
            if (!isLoopbackClient(req)) {
                res.set_redirect("/celular", 302);
                return;
            }
            res.set_content(reinterpret_cast<const char*>(embedded::kIndexHtml),
                            embedded::kIndexHtmlSize,
                            "text/html; charset=utf-8");
        });

        server.Get("/celular", [](const httplib::Request&, httplib::Response& res) {
            res.set_content(reinterpret_cast<const char*>(embedded::kCelularHtml),
                            embedded::kCelularHtmlSize,
                            "text/html; charset=utf-8");
        });

        server.Get("/vendor/pdf.min.mjs", [](const httplib::Request&, httplib::Response& res) {
            if (embedded::kPdfJsSize == 0) {
                res.status = 404;
                res.set_content("PDF.js not embedded", "text/plain");
                return;
            }
            res.set_header("Cache-Control", "public, max-age=86400");
            res.set_content(reinterpret_cast<const char*>(embedded::kPdfJs),
                            embedded::kPdfJsSize,
                            "text/javascript; charset=utf-8");
        });

        server.Get("/vendor/pdf.worker.min.mjs", [](const httplib::Request&, httplib::Response& res) {
            if (embedded::kPdfWorkerSize == 0) {
                res.status = 404;
                res.set_content("PDF.js worker not embedded", "text/plain");
                return;
            }
            res.set_header("Cache-Control", "public, max-age=86400");
            res.set_content(reinterpret_cast<const char*>(embedded::kPdfWorker),
                            embedded::kPdfWorkerSize,
                            "text/javascript; charset=utf-8");
        });

        server.Post("/api/mobile/auth", [this](const httplib::Request& req, httplib::Response& res) {
            if (!deck->isMobileEnabled() && !isLoopbackClient(req)) {
                res.status = 403;
                res.set_content(R"json({"ok":false,"disabled":true,"error":"Controle pelo celular desativado no computador"})json",
                                "application/json; charset=utf-8");
                return;
            }
            try {
                auto body = json::parse(req.body);
                const std::string pin = body.value("pin", "");
                if (isLoopbackClient(req) || pin == deck->getMobilePin()) {
                    res.set_content(R"json({"ok":true})json", "application/json; charset=utf-8");
                } else {
                    res.status = 401;
                    res.set_content(R"json({"ok":false,"error":"PIN incorreto"})json", "application/json; charset=utf-8");
                }
            } catch (...) {
                res.status = 400;
                res.set_content(R"json({"ok":false,"error":"Requisicao invalida"})json", "application/json; charset=utf-8");
            }
        });

        server.Post("/api/mobile/config", [this](const httplib::Request& req, httplib::Response& res) {
            if (!authorizeRequest(req, res, true)) return;
            try {
                auto body = json::parse(req.body);
                if (body.contains("enabled") && body["enabled"].is_boolean()) {
                    deck->setMobileEnabled(body["enabled"].get<bool>());
                }
                if (body.value("regeneratePin", false)) {
                    deck->regenerateMobilePin();
                } else if (body.contains("pin") && body["pin"].is_string()) {
                    deck->setMobilePin(body["pin"].get<std::string>());
                }
                res.set_content(buildStateJson(*deck, clicker.get(), true).dump(), "application/json; charset=utf-8");
            } catch (const std::exception& e) {
                res.status = 400;
                json out = {{"ok", false}, {"error", e.what()}};
                res.set_content(out.dump(), "application/json; charset=utf-8");
            }
        });

        server.Get("/api/state", [this](const httplib::Request& req, httplib::Response& res) {
            if (!authorizeRequest(req, res, false)) return;
            res.set_header("Cache-Control", "no-store");
            res.set_content(buildStateJson(*deck, clicker.get(), isLoopbackClient(req)).dump(),
                            "application/json; charset=utf-8");
        });

        server.Get(R"re(/api/slide/(\d+))re", [this](const httplib::Request& req, httplib::Response& res) {
            if (!authorizeRequest(req, res, false)) return;
            uint64_t id = 0;
            try {
                id = std::stoull(req.matches[1].str());
            } catch (...) {
                res.status = 400;
                res.set_content(R"json({"ok":false,"error":"Invalid slide id"})json", "application/json");
                return;
            }

            std::vector<uint8_t> bytes;
            std::string mime;
            if (!deck->getEncodedSlideById(id, bytes, mime)) {
                res.status = 404;
                res.set_content(R"json({"ok":false,"error":"Slide not found"})json", "application/json");
                return;
            }

            res.set_header("Cache-Control", "public, max-age=3600");
            res.set_content(reinterpret_cast<const char*>(bytes.data()), bytes.size(), mime);
        });

        // Presentation Tabs (Speakers / Playlists)
        server.Post("/api/tabs/create", [this](const httplib::Request& req, httplib::Response& res) {
            if (!authorizeRequest(req, res, true)) return;
            std::string name;
            try {
                if (!req.body.empty()) {
                    auto body = json::parse(req.body);
                    name = body.value("name", "");
                }
            } catch (...) {}
            deck->createTab(name);
            res.set_content(buildStateJson(*deck, clicker.get(), true).dump(), "application/json; charset=utf-8");
        });

        server.Post("/api/tabs/rename", [this](const httplib::Request& req, httplib::Response& res) {
            if (!authorizeRequest(req, res, true)) return;
            try {
                auto body = json::parse(req.body);
                const uint64_t id = body.at("id").get<uint64_t>();
                const std::string name = body.at("name").get<std::string>();
                deck->renameTab(id, name);
                res.set_content(buildStateJson(*deck, clicker.get(), true).dump(), "application/json; charset=utf-8");
            } catch (const std::exception& e) {
                res.status = 400;
                json out = {{"ok", false}, {"error", e.what()}};
                res.set_content(out.dump(), "application/json; charset=utf-8");
            }
        });

        server.Post("/api/tabs/select", [this](const httplib::Request& req, httplib::Response& res) {
            if (!authorizeRequest(req, res, false)) return;
            try {
                auto body = json::parse(req.body);
                const uint64_t id = body.at("id").get<uint64_t>();
                deck->selectTab(id);
                res.set_content(buildStateJson(*deck, clicker.get(), isLoopbackClient(req)).dump(),
                                "application/json; charset=utf-8");
            } catch (const std::exception& e) {
                res.status = 400;
                json out = {{"ok", false}, {"error", e.what()}};
                res.set_content(out.dump(), "application/json; charset=utf-8");
            }
        });

        server.Post("/api/tabs/delete", [this](const httplib::Request& req, httplib::Response& res) {
            if (!authorizeRequest(req, res, true)) return;
            try {
                auto body = json::parse(req.body);
                const uint64_t id = body.at("id").get<uint64_t>();
                deck->deleteTab(id);
                res.set_content(buildStateJson(*deck, clicker.get(), true).dump(), "application/json; charset=utf-8");
            } catch (const std::exception& e) {
                res.status = 400;
                json out = {{"ok", false}, {"error", e.what()}};
                res.set_content(out.dump(), "application/json; charset=utf-8");
            }
        });

        server.Post("/api/slides/upload", [this](const httplib::Request& req, httplib::Response& res) {
            if (!authorizeRequest(req, res, true)) return;
            if (req.body.empty()) {
                res.status = 400;
                res.set_content(R"json({"ok":false,"error":"Empty image body"})json", "application/json");
                return;
            }

            std::string name = req.has_param("name") ? req.get_param_value("name") : "Slide";
            std::string mime = req.has_param("mime") ? req.get_param_value("mime") : req.get_header_value("Content-Type");
            if (mime.empty() || mime == "application/octet-stream") {
                mime = "image/png";
            }

            const uint64_t id = deck->addEncodedSlide(
                name,
                reinterpret_cast<const uint8_t*>(req.body.data()),
                req.body.size(),
                mime,
                true);

            if (id == 0) {
                res.status = 422;
                res.set_content(R"json({"ok":false,"error":"Failed to decode image (use PNG or JPEG)"})json", "application/json");
                return;
            }

            json out = {
                {"ok", true},
                {"id", id},
                {"totalSlides", deck->getStateSnapshot().totalSlides}
            };
            res.set_content(out.dump(), "application/json; charset=utf-8");
        });

        server.Post("/api/slides/import-pptx", [this](const httplib::Request& req, httplib::Response& res) {
            if (!authorizeRequest(req, res, true)) return;
            if (req.body.empty()) {
                res.status = 400;
                res.set_content(R"json({"ok":false,"error":"Arquivo PPTX vazio"})json", "application/json; charset=utf-8");
                return;
            }

            const std::string filename = req.has_param("name") ? req.get_param_value("name") : "presentation.pptx";
            const PptxConversionResult conv = convertPptxBytesToPdf(
                reinterpret_cast<const uint8_t*>(req.body.data()),
                req.body.size(),
                filename);

            if (!conv.ok || conv.pdfBytes.empty()) {
                res.status = 422;
                json out = {
                    {"ok", false},
                    {"error", conv.error.empty() ? "Falha ao converter PPTX para PDF" : conv.error}
                };
                res.set_content(out.dump(), "application/json; charset=utf-8");
                return;
            }

            res.set_header("X-Converter-Method", conv.method);
            res.set_content(reinterpret_cast<const char*>(conv.pdfBytes.data()),
                            conv.pdfBytes.size(),
                            "application/pdf");
        });

        server.Post("/api/slides/clear", [this](const httplib::Request& req, httplib::Response& res) {
            if (!authorizeRequest(req, res, true)) return;
            deck->clear();
            res.set_content(buildStateJson(*deck, clicker.get(), true).dump(), "application/json; charset=utf-8");
        });

        server.Post("/api/slides/load-folder", [this](const httplib::Request& req, httplib::Response& res) {
            if (!authorizeRequest(req, res, true)) return;
            try {
                auto body = json::parse(req.body);
                const std::string path = body.value("path", "");
                std::string err;
                const int loaded = deck->loadFromPath(path, &err);
                if (loaded <= 0) {
                    res.status = 400;
                    json out = {{"ok", false}, {"error", err.empty() ? "No images loaded" : err}};
                    res.set_content(out.dump(), "application/json; charset=utf-8");
                    return;
                }
                res.set_content(buildStateJson(*deck, clicker.get(), true).dump(), "application/json; charset=utf-8");
            } catch (const std::exception& e) {
                res.status = 400;
                json out = {{"ok", false}, {"error", e.what()}};
                res.set_content(out.dump(), "application/json; charset=utf-8");
            }
        });

        server.Post("/api/slides/move", [this](const httplib::Request& req, httplib::Response& res) {
            if (!authorizeRequest(req, res, true)) return;
            try {
                auto body = json::parse(req.body);
                const int fromIdx = body.at("from").get<int>();
                const int toIdx = body.at("to").get<int>();
                deck->moveSlide(fromIdx, toIdx);
                res.set_content(buildStateJson(*deck, clicker.get(), true).dump(), "application/json; charset=utf-8");
            } catch (const std::exception& e) {
                res.status = 400;
                json out = {{"ok", false}, {"error", e.what()}};
                res.set_content(out.dump(), "application/json; charset=utf-8");
            }
        });

        server.Delete(R"re(/api/slide/(\d+))re", [this](const httplib::Request& req, httplib::Response& res) {
            if (!authorizeRequest(req, res, true)) return;
            try {
                const uint64_t id = std::stoull(req.matches[1].str());
                deck->removeSlideById(id);
                res.set_content(buildStateJson(*deck, clicker.get(), true).dump(), "application/json; charset=utf-8");
            } catch (...) {
                res.status = 400;
                res.set_content(R"json({"ok":false,"error":"Invalid slide id"})json", "application/json");
            }
        });

        server.Post("/api/control", [this](const httplib::Request& req, httplib::Response& res) {
            if (!authorizeRequest(req, res, false)) return;
            const bool isLocal = isLoopbackClient(req);
            try {
                auto body = json::parse(req.body);

                if (body.contains("action") && body["action"].is_string()) {
                    const std::string action = body["action"].get<std::string>();
                    if (action == "next") {
                        deck->nextSlide();
                    } else if (action == "prev") {
                        deck->prevSlide();
                    } else if (action == "first") {
                        deck->firstSlide();
                    } else if (action == "goto" && body.contains("index")) {
                        deck->goToIndex(body["index"].get<int>());
                    } else if (action == "toggleBlackout") {
                        deck->toggleBlackout();
                    } else if (isLocal && action == "toggleGlobalClicker" && clicker) {
                        clicker->setEnabled(!clicker->isEnabled());
                    }
                }

                if (body.contains("blackout") && body["blackout"].is_boolean()) {
                    deck->setBlackout(body["blackout"].get<bool>());
                }
                if (isLocal && body.contains("globalClicker") && body["globalClicker"].is_boolean() && clicker) {
                    clicker->setEnabled(body["globalClicker"].get<bool>());
                }
                if (isLocal && body.contains("transitionType") && body["transitionType"].is_number_integer()) {
                    const int t = body["transitionType"].get<int>();
                    if (t >= 0 && t <= 7) {
                        deck->setTransitionType(static_cast<TransitionType>(t));
                    }
                }
                if (isLocal && body.contains("transitionDuration") && body["transitionDuration"].is_number()) {
                    deck->setTransitionDuration(body["transitionDuration"].get<float>());
                }
                if (isLocal && body.contains("scaleMode") && body["scaleMode"].is_number_integer()) {
                    const int m = body["scaleMode"].get<int>();
                    if (m >= 0 && m <= 2) {
                        deck->setScaleMode(static_cast<ScaleMode>(m));
                    }
                }

                res.set_content(buildStateJson(*deck, clicker.get(), isLocal).dump(), "application/json; charset=utf-8");
            } catch (const std::exception& e) {
                res.status = 400;
                json out = {{"ok", false}, {"error", e.what()}};
                res.set_content(out.dump(), "application/json; charset=utf-8");
            }
        });
    }
};

HttpServer::HttpServer(std::shared_ptr<SlideDeck> deck,
                       std::shared_ptr<GlobalClicker> clicker)
    : impl_(std::make_unique<Impl>(std::move(deck), std::move(clicker))) {}

HttpServer::~HttpServer() {
    stop();
}

int HttpServer::start(int startPort, int endPort) {
    if (impl_->running.load()) {
        return impl_->boundPort.load();
    }

    impl_->registerRoutes();

    int chosenPort = 0;
    for (int p = startPort; p <= endPort; ++p) {
        if (impl_->server.bind_to_port("0.0.0.0", p)) {
            chosenPort = p;
            break;
        }
    }

    // Fallback to loopback-only if LAN bind is restricted
    if (chosenPort == 0) {
        for (int p = startPort; p <= endPort; ++p) {
            if (impl_->server.bind_to_port("127.0.0.1", p)) {
                chosenPort = p;
                break;
            }
        }
    }

    if (chosenPort == 0) {
        return 0;
    }

    impl_->boundPort.store(chosenPort);
    impl_->running.store(true);
    impl_->worker = std::thread([this]() {
        impl_->server.listen_after_bind();
        impl_->running.store(false);
    });

    return chosenPort;
}

void HttpServer::stop() {
    if (impl_->running.load()) {
        impl_->server.stop();
    }
    if (impl_->worker.joinable()) {
        impl_->worker.join();
    }
    impl_->boundPort.store(0);
    impl_->running.store(false);
}

int HttpServer::port() const {
    return impl_->boundPort.load();
}

bool HttpServer::isRunning() const {
    return impl_->running.load();
}

} // namespace rslides
