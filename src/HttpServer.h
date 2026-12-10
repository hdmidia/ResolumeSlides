#pragma once

#include "GlobalClicker.h"
#include "SlideDeck.h"

#include <memory>

namespace rslides {

class HttpServer {
public:
    HttpServer(std::shared_ptr<SlideDeck> deck,
               std::shared_ptr<GlobalClicker> clicker);
    ~HttpServer();

    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    // Starts the HTTP server on the first available port in [startPort, endPort].
    // Returns the bound port number (>0) on success, or 0 on failure.
    int start(int startPort = 9876, int endPort = 9920);
    void stop();

    int port() const;
    bool isRunning() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rslides
