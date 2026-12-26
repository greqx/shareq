// Copyright (c) 2026 Greg
#include "net.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace net {
namespace {

#ifdef _WIN32
using socket_t = SOCKET;
using socklen_t_ = int;
constexpr socket_t kInvalidSocket = INVALID_SOCKET;

void closeSocket(socket_t s) { closesocket(s); }
#else
using socket_t = int;
using socklen_t_ = socklen_t;
constexpr socket_t kInvalidSocket = -1;

void closeSocket(socket_t s) { ::close(s); }
#endif

std::string lower(std::string text) {
    for (char& ch : text) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return text;
}

std::string trim(const std::string& text) {
    size_t begin = text.find_first_not_of(" \t");
    if (begin == std::string::npos) return "";
    size_t end = text.find_last_not_of(" \t\r");
    return text.substr(begin, end - begin + 1);
}

bool readRequest(Client& client, Request& request) {
    socket_t socket = static_cast<socket_t>(client.handle());

    std::string head;
    char chunk[4096];
    while (head.size() < 16384) {
        int got = ::recv(socket, chunk, sizeof chunk, 0);
        if (got <= 0) return false;
        head.append(chunk, static_cast<size_t>(got));
        if (head.find("\r\n\r\n") != std::string::npos) break;
    }

    size_t lineEnd = head.find("\r\n");
    if (lineEnd == std::string::npos) return false;

    std::string line = head.substr(0, lineEnd);
    size_t firstSpace = line.find(' ');
    if (firstSpace == std::string::npos) return false;
    size_t secondSpace = line.find(' ', firstSpace + 1);

    request.method = line.substr(0, firstSpace);
    request.target = secondSpace == std::string::npos
                         ? line.substr(firstSpace + 1)
                         : line.substr(firstSpace + 1, secondSpace - firstSpace - 1);

    size_t pos = lineEnd + 2;
    while (pos < head.size()) {
        size_t end = head.find("\r\n", pos);
        if (end == std::string::npos || end == pos) break;
        std::string field = head.substr(pos, end - pos);
        size_t colon = field.find(':');
        if (colon != std::string::npos)
            request.headers.emplace_back(lower(trim(field.substr(0, colon))), trim(field.substr(colon + 1)));
        pos = end + 2;
    }
    return true;
}

}

std::string Request::header(const std::string& name) const {
    for (const auto& entry : headers) {
        if (entry.first == name) return entry.second;
    }
    return "";
}

bool Client::writeAll(const void* data, size_t length) {
    const char* cursor = static_cast<const char*>(data);
    socket_t socket = static_cast<socket_t>(handle_);
    while (length > 0) {
        int chunk = static_cast<int>(std::min<size_t>(length, 1u << 20));
        int sent = ::send(socket, cursor, chunk, 0);
        if (sent <= 0) return false;
        cursor += sent;
        length -= static_cast<size_t>(sent);
    }
    return true;
}

void Client::close() {
    if (handle_ == -1) return;
    closeSocket(static_cast<socket_t>(handle_));
    handle_ = -1;
}

void init() {
#ifdef _WIN32
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) throw std::runtime_error("WSAStartup failed");
#else
    ::signal(SIGPIPE, SIG_IGN);
#endif
}

void shutdown() {
#ifdef _WIN32
    WSACleanup();
#endif
}

namespace {

std::string defaultRouteAddress() {
    socket_t socket = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (socket == kInvalidSocket) return "";

    sockaddr_in target{};
    target.sin_family = AF_INET;
    target.sin_port = htons(53);
    inet_pton(AF_INET, "8.8.8.8", &target.sin_addr);

    std::string result;
    if (::connect(socket, reinterpret_cast<sockaddr*>(&target), sizeof target) == 0) {
        sockaddr_in name{};
        socklen_t_ length = sizeof name;
        if (getsockname(socket, reinterpret_cast<sockaddr*>(&name), &length) == 0) {
            char text[INET_ADDRSTRLEN] = {};
            if (inet_ntop(AF_INET, &name.sin_addr, text, sizeof text) != nullptr) result = text;
        }
    }
    closeSocket(socket);
    return result;
}

int addressRank(const std::string& address) {
    if (address.rfind("127.", 0) == 0) return -1;
    if (address.rfind("169.254.", 0) == 0) return 0;
    if (address.rfind("192.168.", 0) == 0) return 4;
    if (address.rfind("10.", 0) == 0) return 3;
    if (address.rfind("172.", 0) == 0) {
        size_t dot = address.find('.', 4);
        int second = dot == std::string::npos ? 0 : std::atoi(address.substr(4, dot - 4).c_str());
        if (second >= 16 && second <= 31) return 2;
    }
    return 1;
}

}

std::vector<std::string> localAddresses() {
    std::vector<std::string> found;

    auto add = [&found](const std::string& address) {
        if (address.empty()) return;
        if (address.rfind("127.", 0) == 0) return;
        if (std::find(found.begin(), found.end(), address) == found.end()) found.push_back(address);
    };

    char hostname[256] = {};
    if (gethostname(hostname, sizeof hostname) == 0) {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* list = nullptr;
        if (getaddrinfo(hostname, nullptr, &hints, &list) == 0) {
            for (addrinfo* item = list; item != nullptr; item = item->ai_next) {
                char text[INET_ADDRSTRLEN] = {};
                auto* address = reinterpret_cast<sockaddr_in*>(item->ai_addr);
                if (inet_ntop(AF_INET, &address->sin_addr, text, sizeof text) != nullptr) add(text);
            }
            freeaddrinfo(list);
        }
    }

    add(defaultRouteAddress());

    std::stable_sort(found.begin(), found.end(), [](const std::string& a, const std::string& b) {
        return addressRank(a) > addressRank(b);
    });
    return found;
}

Server::Server() {
    socket_t socket = ::socket(AF_INET, SOCK_STREAM, 0);
    if (socket == kInvalidSocket) throw std::runtime_error("cannot create a socket");
    handle_ = static_cast<intptr_t>(socket);
}

Server::~Server() {
    if (handle_ != -1) closeSocket(static_cast<socket_t>(handle_));
}

void Server::bind(uint16_t port) {
    socket_t socket = static_cast<socket_t>(handle_);

#ifndef _WIN32
    // on windows SO_REUSEADDR lets two sockets share a port, so it is left out there
    int yes = 1;
    setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof yes);
#endif

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(port);
    if (::bind(socket, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0)
        throw std::runtime_error("cannot bind to port " + std::to_string(port));
    if (::listen(socket, 16) != 0) throw std::runtime_error("cannot listen on the socket");

    sockaddr_in actual{};
    socklen_t_ length = sizeof actual;
    if (getsockname(socket, reinterpret_cast<sockaddr*>(&actual), &length) == 0)
        port_ = ntohs(actual.sin_port);
}

void Server::run(const Handler& handler) {
    socket_t socket = static_cast<socket_t>(handle_);
    for (;;) {
        sockaddr_in peer{};
        socklen_t_ length = sizeof peer;
        socket_t connection = ::accept(socket, reinterpret_cast<sockaddr*>(&peer), &length);
        if (connection == kInvalidSocket) continue;

        char text[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &peer.sin_addr, text, sizeof text);
        std::string remote = text;

        std::thread([connection, &handler, remote] {
            Client client(static_cast<intptr_t>(connection));
            Request request;
            request.remote = remote;
            if (readRequest(client, request)) handler(request, client);
            client.close();
        }).detach();
    }
}

}
