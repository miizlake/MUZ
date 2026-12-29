#pragma once

#include <cstddef>
#include <iostream>
#include <map>
#include <string>
#include <vector>

namespace muz {

class LspServer {
public:
    static constexpr std::size_t kMaxMessageBytes = 4ULL * 1024ULL * 1024ULL;

    LspServer() = default;

    // Handle a single JSON-RPC 2.0 message body; returns optional JSON-RPC response body.
    std::string handleMessage(const std::string& jsonBody, std::vector<std::string>& outNotifications);

    // Run standard LSP JSON-RPC over Content-Length framed streams (stdio).
    int runStdio(std::istream& in = std::cin, std::ostream& out = std::cout);

    static bool readFramedMessage(std::istream& in, std::string& outBody, std::string& outError);
    static void writeFramedMessage(std::ostream& out, const std::string& body);

    bool shutdownRequested() const noexcept { return shutdownRequested_; }
    bool exitRequested() const noexcept { return exitRequested_; }

private:
    struct DocEntry {
        std::string uri;
        std::string text;
        int version = 0;
    };

    std::string makeDiagnosticsNotification(const std::string& uri, const std::string& text) const;
    std::string uriToFilename(const std::string& uri) const;
    std::vector<DocEntry> allSearchableDocs() const;

    std::map<std::string, DocEntry> docs_;
    std::string rootUri_;
    std::string workspacePath_;
    bool initialized_ = false;
    bool shutdownRequested_ = false;
    bool exitRequested_ = false;
};

} // namespace muz
