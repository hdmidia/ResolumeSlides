#include "HttpServer.h"
#include "EmbeddedWebAssets.h"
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

json buildStateJson(const SlideDeck& deck, const GlobalClicker* clicker) {
    const DeckStateSnapshot snap = deck.getStateSnapshot();
    const std::vector<SlideMeta> slides = deck.listSlides();
    const GlobalClickerStatus gc = clicker ? clicker->getStatus() : GlobalClickerStatus{};

    json arr = json::array();
    for (const auto& s : slides) {
        arr.push_back({
            {"id", s.id},
            {"index", s.index},
            {"name", s.name},
            {"width", s.width},
            {"height", s.height}
        });
    }

    return json{
        {"ok", true},
        {"currentIndex", snap.currentIndex},
        {"totalSlides", snap.totalSlides},
        {"blackout", snap.blackout},
        {"transitionType", static_cast<int>(snap.transitionType)},
        {"transitionDuration", snap.transitionDuration},
        {"scaleMode", static_cast<int>(snap.scaleMode)},
        {"sourceLabel", snap.sourceLabel},
        {"port", snap.serverPort},
        {"offlinePdfJs", embedded::kPdfJsSize > 0 && embedded::kPdfWorkerSize > 0},
        {"globalClicker", {
            {"enabled", gc.enabled},
            {"active", gc.active},
            {"permissionRequired", gc.permissionRequired},
            {"message", gc.message}
        }},
        {"slides", std::move(arr)}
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

    void registerRoutes() {
        // Allow large slide images and heavy PowerPoint .pptx uploads (up to 150 MB)
        server.set_payload_max_length(150 * 1024 * 1024);

        server.Get("/", [](const httplib::Request&, httplib::Response& res) {
            res.set_content(reinterpret_cast<const char*>(embedded::kIndexHtml),
                            embedded::kIndexHtmlSize,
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

        server.Get("/api/state", [this](const httplib::Request&, httplib::Response& res) {
            res.set_header("Cache-Control", "no-store");
            res.set_content(buildStateJson(*deck, clicker.get()).dump(), "application/json; charset=utf-8");
        });

        server.Get(R"re(/api/slide/(\d+))re", [this](const httplib::Request& req, httplib::Response& res) {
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

        server.Post("/api/slides/upload", [this](const httplib::Request& req, httplib::Response& res) {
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

        server.Post("/api/slides/import-pptx", [](const httplib::Request& req, httplib::Response& res) {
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

        server.Post("/api/slides/clear", [this](const httplib::Request&, httplib::Response& res) {
            deck->clear();
            res.set_content(buildStateJson(*deck, clicker.get()).dump(), "application/json; charset=utf-8");
        });

        server.Post("/api/slides/load-folder", [this](const httplib::Request& req, httplib::Response& res) {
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
                res.set_content(buildStateJson(*deck, clicker.get()).dump(), "application/json; charset=utf-8");
            } catch (const std::exception& e) {
                res.status = 400;
                json out = {{"ok", false}, {"error", e.what()}};
                res.set_content(out.dump(), "application/json; charset=utf-8");
            }
        });

        server.Post("/api/slides/move", [this](const httplib::Request& req, httplib::Response& res) {
            try {
                auto body = json::parse(req.body);
                const int fromIdx = body.at("from").get<int>();
                const int toIdx = body.at("to").get<int>();
                deck->moveSlide(fromIdx, toIdx);
                res.set_content(buildStateJson(*deck, clicker.get()).dump(), "application/json; charset=utf-8");
            } catch (const std::exception& e) {
                res.status = 400;
                json out = {{"ok", false}, {"error", e.what()}};
                res.set_content(out.dump(), "application/json; charset=utf-8");
            }
        });

        server.Delete(R"re(/api/slide/(\d+))re", [this](const httplib::Request& req, httplib::Response& res) {
            try {
                const uint64_t id = std::stoull(req.matches[1].str());
                deck->removeSlideById(id);
                res.set_content(buildStateJson(*deck, clicker.get()).dump(), "application/json; charset=utf-8");
            } catch (...) {
                res.status = 400;
                res.set_content(R"json({"ok":false,"error":"Invalid slide id"})json", "application/json");
            }
        });

        server.Post("/api/control", [this](const httplib::Request& req, httplib::Response& res) {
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
                    } else if (action == "toggleGlobalClicker" && clicker) {
                        clicker->setEnabled(!clicker->isEnabled());
                    }
                }

                if (body.contains("blackout") && body["blackout"].is_boolean()) {
                    deck->setBlackout(body["blackout"].get<bool>());
                }
                if (body.contains("globalClicker") && body["globalClicker"].is_boolean() && clicker) {
                    clicker->setEnabled(body["globalClicker"].get<bool>());
                }
                if (body.contains("transitionType") && body["transitionType"].is_number_integer()) {
                    const int t = body["transitionType"].get<int>();
                    if (t >= 0 && t <= 4) {
                        deck->setTransitionType(static_cast<TransitionType>(t));
                    }
                }
                if (body.contains("transitionDuration") && body["transitionDuration"].is_number()) {
                    deck->setTransitionDuration(body["transitionDuration"].get<float>());
                }
                if (body.contains("scaleMode") && body["scaleMode"].is_number_integer()) {
                    const int m = body["scaleMode"].get<int>();
                    if (m >= 0 && m <= 2) {
                        deck->setScaleMode(static_cast<ScaleMode>(m));
                    }
                }

                res.set_content(buildStateJson(*deck, clicker.get()).dump(), "application/json; charset=utf-8");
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
        if (impl_->server.bind_to_port("127.0.0.1", p)) {
            chosenPort = p;
            break;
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
