// Copyright (c) 2026 Greg
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace net {

struct Request {
    std::string method;
    std::string target;
    std::string remote;  // peer address
    std::vector<std::pair<std::string, std::string>> headers;  // names lowercased

    std::string header(const std::string& name) const;
};

class Client {
public:
    explicit Client(intptr_t handle) : handle_(handle) {}

    intptr_t handle() const { return handle_; }
    bool writeAll(const void* data, size_t length);
    bool writeStr(const std::string& text) { return writeAll(text.data(), text.size()); }
    void close();

private:
    intptr_t handle_;
};

using Handler = std::function<void(const Request&, Client&)>;

void init();
void shutdown();

// every ipv4 address of this machine, the most likely lan one first
std::vector<std::string> localAddresses();

class Server {
public:
    Server();
    ~Server();

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    // port 0 lets the system pick a free one, throws when binding fails
    void bind(uint16_t port);
    uint16_t port() const { return port_; }

    // runs until the process dies, each connection gets its own thread
    void run(const Handler& handler);

private:
    intptr_t handle_;
    uint16_t port_ = 0;
};

}
