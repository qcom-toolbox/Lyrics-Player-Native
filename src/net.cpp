#include "net.h"

#include "core.h"

#include <curl/curl.h>

#include <cstring>
#include <random>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
static const socket_t kBadSocket = INVALID_SOCKET;
static void closeSocket(socket_t s) { closesocket(s); }
#else
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
static const socket_t kBadSocket = -1;
static void closeSocket(socket_t s) { ::close(s); }
#endif

void netInit() {
    curl_global_init(CURL_GLOBAL_DEFAULT);
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
}

// ---------------------------------------------------------------- HTTP

static size_t writeBody(char* ptr, size_t size, size_t n, void* user) {
    static_cast<std::string*>(user)->append(ptr, size * n);
    return size * n;
}

HttpResponse httpGet(const std::string& url, const std::map<std::string, std::string>& headers, long timeoutMs) {
    HttpResponse res;
    CURL* curl = curl_easy_init();
    if (!curl) {
        res.error = "curl init failed";
        return res;
    }
    curl_slist* list = nullptr;
    for (auto& [k, v] : headers) list = curl_slist_append(list, (k + ": " + v).c_str());
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeoutMs);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, std::min(timeoutMs, 5000L));
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeBody);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &res.body);
    CURLcode rc = curl_easy_perform(curl);
    if (rc == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.status);
        char* ct = nullptr;
        curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &ct);
        if (ct) res.contentType = ct;
    } else {
        res.error = curl_easy_strerror(rc);
        res.status = 0;
    }
    curl_slist_free_all(list);
    curl_easy_cleanup(curl);
    return res;
}

std::string urlEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

// ---------------------------------------------------------------- WebSocket

struct WebSocketClient::Shared {
    std::atomic<bool> cancelled{false};
    std::atomic<socket_t> sock{kBadSocket};
};

static std::string base64(const unsigned char* data, size_t len) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < len; i += 3) {
        unsigned v = data[i] << 16;
        if (i + 1 < len) v |= data[i + 1] << 8;
        if (i + 2 < len) v |= data[i + 2];
        out += t[(v >> 18) & 63];
        out += t[(v >> 12) & 63];
        out += i + 1 < len ? t[(v >> 6) & 63] : '=';
        out += i + 2 < len ? t[v & 63] : '=';
    }
    return out;
}

static bool sendAll(socket_t s, const char* data, size_t len) {
    while (len) {
        auto n = ::send(s, data, static_cast<int>(len), 0);
        if (n <= 0) return false;
        data += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

static bool recvAll(socket_t s, unsigned char* buf, size_t len, const std::atomic<bool>& cancelled) {
    while (len) {
        if (cancelled) return false;
        auto n = ::recv(s, reinterpret_cast<char*>(buf), static_cast<int>(len), 0);
        if (n <= 0) return false;
        buf += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

static bool sendFrame(socket_t s, int opcode, const std::string& payload) {
    std::vector<unsigned char> f;
    f.push_back(static_cast<unsigned char>(0x80 | opcode));
    size_t n = payload.size();
    if (n < 126) {
        f.push_back(static_cast<unsigned char>(0x80 | n));
    } else if (n < 65536) {
        f.push_back(0x80 | 126);
        f.push_back(static_cast<unsigned char>(n >> 8));
        f.push_back(static_cast<unsigned char>(n));
    } else {
        f.push_back(0x80 | 127);
        for (int i = 7; i >= 0; i--) f.push_back(static_cast<unsigned char>(static_cast<uint64_t>(n) >> (i * 8)));
    }
    unsigned char mask[4] = {0x12, 0x34, 0x56, 0x78};
    f.insert(f.end(), mask, mask + 4);
    for (size_t i = 0; i < n; i++) f.push_back(static_cast<unsigned char>(payload[i]) ^ mask[i % 4]);
    return sendAll(s, reinterpret_cast<const char*>(f.data()), f.size());
}

void WebSocketClient::connect(const std::string& url) {
    close();
    auto shared = std::make_shared<Shared>();
    shared_ = shared;

    // ws://host:port/path
    std::string rest = url.substr(url.find("://") + 3);
    std::string hostPort = rest.substr(0, rest.find('/'));
    std::string path = rest.find('/') == std::string::npos ? "/" : rest.substr(rest.find('/'));
    std::string host = hostPort;
    std::string port = "80";
    if (!hostPort.empty() && hostPort[0] == '[') { // [ipv6]:port
        auto end = hostPort.find(']');
        host = hostPort.substr(1, end - 1);
        if (end + 1 < hostPort.size() && hostPort[end + 1] == ':') port = hostPort.substr(end + 2);
    } else if (hostPort.find(':') != std::string::npos) {
        host = hostPort.substr(0, hostPort.rfind(':'));
        port = hostPort.substr(hostPort.rfind(':') + 1);
    }

    auto onOpen = this->onOpen;
    auto onMessage = this->onMessage;
    auto onClose = this->onClose;

    std::thread([shared, host, port, path, hostPort, onOpen, onMessage, onClose] {
        auto finish = [&] {
            socket_t s = shared->sock.exchange(kBadSocket);
            if (s != kBadSocket) closeSocket(s);
            if (!shared->cancelled) postToMain([shared, onClose] {
                if (!shared->cancelled && onClose) onClose();
            });
        };

        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* res = nullptr;
        if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
            finish();
            return;
        }
        socket_t s = kBadSocket;
        for (addrinfo* ai = res; ai; ai = ai->ai_next) {
            s = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
            if (s == kBadSocket) continue;
            if (::connect(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen)) == 0) break;
            closeSocket(s);
            s = kBadSocket;
        }
        freeaddrinfo(res);
        if (s == kBadSocket) {
            finish();
            return;
        }
        shared->sock = s;
        if (shared->cancelled) {
            finish();
            return;
        }
        int one = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof one);

        unsigned char keyBytes[16];
        std::random_device rd;
        for (auto& b : keyBytes) b = static_cast<unsigned char>(rd());
        std::string req = "GET " + path + " HTTP/1.1\r\nHost: " + hostPort +
                          "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " +
                          base64(keyBytes, 16) + "\r\nSec-WebSocket-Version: 13\r\n\r\n";
        if (!sendAll(s, req.data(), req.size())) {
            finish();
            return;
        }
        // Response headers, byte by byte up to the blank line.
        std::string head;
        unsigned char ch;
        while (head.size() < 16384) {
            if (!recvAll(s, &ch, 1, shared->cancelled)) {
                finish();
                return;
            }
            head += static_cast<char>(ch);
            if (head.size() >= 4 && head.compare(head.size() - 4, 4, "\r\n\r\n") == 0) break;
        }
        if (head.rfind("HTTP/1.1 101", 0) != 0) {
            finish();
            return;
        }
        postToMain([shared, onOpen] {
            if (!shared->cancelled && onOpen) onOpen();
        });

        std::string message;
        for (;;) {
            unsigned char h[2];
            if (!recvAll(s, h, 2, shared->cancelled)) break;
            int opcode = h[0] & 0x0F;
            bool fin = h[0] & 0x80;
            uint64_t len = h[1] & 0x7F;
            bool masked = h[1] & 0x80;
            if (len == 126) {
                unsigned char e[2];
                if (!recvAll(s, e, 2, shared->cancelled)) break;
                len = (e[0] << 8) | e[1];
            } else if (len == 127) {
                unsigned char e[8];
                if (!recvAll(s, e, 8, shared->cancelled)) break;
                len = 0;
                for (int i = 0; i < 8; i++) len = (len << 8) | e[i];
            }
            unsigned char mask[4] = {0, 0, 0, 0};
            if (masked && !recvAll(s, mask, 4, shared->cancelled)) break;
            if (len > (64u << 20)) break;
            std::string payload(static_cast<size_t>(len), '\0');
            if (len && !recvAll(s, reinterpret_cast<unsigned char*>(payload.data()), payload.size(), shared->cancelled)) break;
            if (masked) for (size_t i = 0; i < payload.size(); i++) payload[i] ^= static_cast<char>(mask[i % 4]);

            if (opcode == 0x8) { // close
                sendFrame(s, 0x8, "");
                break;
            }
            if (opcode == 0x9) { // ping
                sendFrame(s, 0xA, payload);
                continue;
            }
            if (opcode == 0xA) continue;
            if (opcode == 0x1 || opcode == 0x2) message = payload;
            else if (opcode == 0x0) message += payload;
            if (fin && (opcode == 0x0 || opcode == 0x1 || opcode == 0x2)) {
                std::string done = std::move(message);
                message.clear();
                postToMain([shared, onMessage, done] {
                    if (!shared->cancelled && onMessage) onMessage(done);
                });
            }
        }
        finish();
    }).detach();
}

void WebSocketClient::close() {
    if (!shared_) return;
    shared_->cancelled = true;
    socket_t s = shared_->sock.exchange(kBadSocket);
    if (s != kBadSocket) {
#ifdef _WIN32
        shutdown(s, SD_BOTH);
#else
        shutdown(s, SHUT_RDWR);
#endif
        closeSocket(s);
    }
    shared_.reset();
}

WebSocketClient::~WebSocketClient() { close(); }
