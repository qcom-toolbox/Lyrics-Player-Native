// HTTP(S) through libcurl and a small WebSocket client for Pear's ws://
// endpoint. Blocking calls; run them on worker threads (runAsync).
#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>

struct HttpResponse {
    long status = 0;          // 0 = network error
    std::string body;
    std::string contentType;
    std::string error;        // set when status == 0
};

HttpResponse httpGet(const std::string& url, const std::map<std::string, std::string>& headers = {},
                     long timeoutMs = 15000);

std::string urlEncode(const std::string& s);

// One WebSocket connection on its own thread. Callbacks arrive on the main
// thread. close() drops the connection without calling onClose.
class WebSocketClient {
public:
    std::function<void()> onOpen;
    std::function<void(const std::string&)> onMessage;
    std::function<void()> onClose;

    // url: ws://host:port/path
    void connect(const std::string& url);
    void close();
    ~WebSocketClient();

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
};

void netInit();
