// Copyright (c) 2026 Greg
#include "net.hpp"
#include "qr.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

struct SharedFile {
    std::string path;
    std::string name;
    std::string token;
    uint64_t size = 0;
};

#ifdef _WIN32
std::string toUtf8(const wchar_t* text) {
    int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1) return "";
    std::string out(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, &out[0], length, nullptr, nullptr);
    out.resize(static_cast<size_t>(length - 1));
    return out;
}

// argv from the crt is in the ansi code page, the wide command line keeps every character
std::vector<std::string> collectArguments(int, char**) {
    std::vector<std::string> result;
    int count = 0;
    LPWSTR* items = CommandLineToArgvW(GetCommandLineW(), &count);
    if (items == nullptr) return result;
    for (int i = 0; i < count; i++) result.push_back(toUtf8(items[i]));
    LocalFree(items);
    return result;
}
#else
std::vector<std::string> collectArguments(int argc, char** argv) {
    return std::vector<std::string>(argv, argv + argc);
}
#endif

std::string trim(const std::string& text) {
    size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    size_t last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

std::string humanSize(uint64_t bytes) {
    static const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024 && unit < 4) {
        value /= 1024;
        unit++;
    }
    char text[32];
    if (unit == 0)
        std::snprintf(text, sizeof text, "%llu B", static_cast<unsigned long long>(bytes));
    else
        std::snprintf(text, sizeof text, "%.1f %s", value, units[unit]);
    return text;
}

struct Download {
    bool complete = false;
    int status = 0;
    uint64_t bytes = 0;
};

std::string deviceName(const std::string& agent) {
    std::string device;
    if (agent.find("iPhone") != std::string::npos) {
        device = "iPhone";
    } else if (agent.find("iPad") != std::string::npos) {
        device = "iPad";
    } else if (agent.find("Android") != std::string::npos) {
        device = "Android";
        size_t open = agent.find('(');
        size_t close = open == std::string::npos ? std::string::npos : agent.find(')', open);
        if (open != std::string::npos && close != std::string::npos) {
            std::string inside = agent.substr(open + 1, close - open - 1);
            size_t semicolon = inside.rfind(';');
            if (semicolon != std::string::npos) {
                std::string model = trim(inside.substr(semicolon + 1));
                size_t build = model.find(" Build/");
                if (build != std::string::npos) model = trim(model.substr(0, build));
                if (!model.empty()) device += " " + model;
            }
        }
    } else if (agent.find("Windows") != std::string::npos) {
        device = "Windows";
    } else if (agent.find("Macintosh") != std::string::npos) {
        device = "Mac";
    } else if (agent.find("Linux") != std::string::npos) {
        device = "Linux";
    }

    std::string browser;
    if (agent.find("Edg/") != std::string::npos) browser = "Edge";
    else if (agent.find("OPR/") != std::string::npos) browser = "Opera";
    else if (agent.find("Firefox/") != std::string::npos) browser = "Firefox";
    else if (agent.find("Chrome/") != std::string::npos) browser = "Chrome";
    else if (agent.find("Safari/") != std::string::npos) browser = "Safari";
    else if (agent.find("curl/") != std::string::npos) browser = "curl";
    else if (agent.find("Wget/") != std::string::npos) browser = "wget";

    if (device.empty()) return browser.empty() ? "unknown" : browser;
    if (browser.empty()) return device;
    return device + " / " + browser;
}

void logDownload(const net::Request& request, const SharedFile& file, const Download& download) {
    std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char clock[16];
    std::strftime(clock, sizeof clock, "%H:%M:%S", &local);

    std::string line = std::string(clock) + "  " + (request.remote.empty() ? "?" : request.remote) + "  " +
                       deviceName(request.header("user-agent")) + "  " + file.name;
    if (download.status == 206) line += "  (partial " + humanSize(download.bytes) + ")";
    if (!download.complete) line += "  interrupted";

    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    std::cout << line << std::endl;
}

std::string htmlEscape(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        switch (ch) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&#39;"; break;
        default: out += ch;
        }
    }
    return out;
}

std::string urlEncode(const std::string& text) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char ch : text) {
        if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            out += static_cast<char>(ch);
        } else {
            out += '%';
            out += hex[ch >> 4];
            out += hex[ch & 15];
        }
    }
    return out;
}

std::string asciiFallback(const std::string& name) {
    std::string out;
    for (unsigned char ch : name) out += (ch < 32 || ch > 126 || ch == '"' || ch == '\\') ? '_' : static_cast<char>(ch);
    return out.empty() ? "file" : out;
}

std::string randomToken() {
    static std::mt19937_64 generator(std::random_device{}());
    char text[17];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(generator()));
    return std::string(text, 10);
}

bool parseNumber(const std::string& text, uint64_t& out) {
    if (text.empty()) return false;
    uint64_t value = 0;
    for (char ch : text) {
        if (ch < '0' || ch > '9') return false;
        value = value * 10 + static_cast<uint64_t>(ch - '0');
        if (value > (1ull << 42)) return false;
    }
    out = value;
    return true;
}

std::string pathOf(const std::string& target) {
    size_t question = target.find('?');
    return question == std::string::npos ? target : target.substr(0, question);
}

std::vector<std::string> splitPaths(const std::string& line) {
    std::vector<std::string> paths;
    size_t start = 0;
    for (;;) {
        size_t end = line.find(';', start);
        std::string item = trim(line.substr(start, end == std::string::npos ? std::string::npos : end - start));
        if (item.size() >= 2 && item.front() == '"' && item.back() == '"') item = item.substr(1, item.size() - 2);
        if (!item.empty()) paths.push_back(item);

        if (end == std::string::npos) break;
        start = end + 1;
    }
    return paths;
}

bool collectFiles(const std::vector<std::string>& paths, std::vector<SharedFile>& files, std::string& failed) {
    files.clear();
    for (const std::string& path : paths) {
        std::filesystem::path native = std::filesystem::u8path(path);
        std::ifstream probe(native, std::ios::binary);
        if (!probe) {
            failed = path;
            return false;
        }
        probe.seekg(0, std::ios::end);
        std::streamoff size = probe.tellg();

        std::error_code error;
        std::filesystem::path full = std::filesystem::absolute(native, error);

        SharedFile file;
        file.path = (error ? native : full).u8string();
        file.name = native.filename().u8string();
        file.token = randomToken();
        file.size = size > 0 ? static_cast<uint64_t>(size) : 0;
        files.push_back(std::move(file));
    }
    return true;
}

bool askForFiles(std::vector<SharedFile>& files) {
    std::cout << "shareq: drop files here or type paths separated by ';'\n";
    for (;;) {
        std::cout << "files> " << std::flush;
        std::string line;
        if (!std::getline(std::cin, line)) {
            std::cout << '\n';
            return false;
        }
        std::vector<std::string> paths = splitPaths(line);
        if (paths.empty()) continue;

        std::string failed;
        if (!collectFiles(paths, files, failed)) {
            std::cerr << "cannot read " << failed << '\n';
            continue;
        }
        return true;
    }
}

void sendText(net::Client& client, const net::Request& request, int status, const char* reason,
              const std::string& body, const std::string& type) {
    std::ostringstream head;
    head << "HTTP/1.1 " << status << ' ' << reason << "\r\n"
         << "Content-Type: " << type << "\r\n"
         << "Content-Length: " << body.size() << "\r\n"
         << "Cache-Control: no-store\r\n"
         << "Connection: close\r\n\r\n";
    head << (request.method == "HEAD" ? "" : body);
    client.writeStr(head.str());
}

Download sendFile(net::Client& client, const net::Request& request, const SharedFile& file) {
    Download download;

    std::ifstream input(std::filesystem::u8path(file.path), std::ios::binary);
    if (!input) {
        sendText(client, request, 404, "Not Found", "file is gone", "text/plain; charset=utf-8");
        return download;
    }

    uint64_t first = 0;
    uint64_t last = file.size == 0 ? 0 : file.size - 1;
    bool partial = false;

    std::string range = request.header("range");
    if (!range.empty() && file.size > 0 && range.compare(0, 6, "bytes=") == 0) {
        std::string spec = range.substr(6);
        size_t dash = spec.find('-');
        uint64_t a = 0, b = 0;
        if (dash != std::string::npos) {
            std::string left = spec.substr(0, dash);
            std::string right = spec.substr(dash + 1);
            if (left.empty() && parseNumber(right, b) && b > 0) {
                first = b >= file.size ? 0 : file.size - b;
                partial = true;
            } else if (parseNumber(left, a) && a < file.size) {
                first = a;
                if (parseNumber(right, b)) last = std::min(b, file.size - 1);
                partial = true;
            } else {
                sendText(client, request, 416, "Range Not Satisfiable", "", "text/plain");
                return download;
            }
        }
    }

    uint64_t length = file.size == 0 ? 0 : last - first + 1;

    std::ostringstream head;
    head << "HTTP/1.1 " << (partial ? "206 Partial Content" : "200 OK") << "\r\n"
         << "Content-Type: application/octet-stream\r\n"
         << "Content-Disposition: attachment; filename=\"" << asciiFallback(file.name)
         << "\"; filename*=UTF-8''" << urlEncode(file.name) << "\r\n"
         << "Accept-Ranges: bytes\r\n"
         << "Content-Length: " << length << "\r\n";
    if (partial) head << "Content-Range: bytes " << first << '-' << last << '/' << file.size << "\r\n";
    head << "Cache-Control: no-store\r\n"
         << "Connection: close\r\n\r\n";

    if (!client.writeStr(head.str())) return download;
    if (request.method == "HEAD" || length == 0) {
        download.complete = true;
        download.status = partial ? 206 : 200;
        return download;
    }

    download.status = partial ? 206 : 200;
    download.bytes = length;

    input.seekg(static_cast<std::streamoff>(first));
    std::vector<char> buffer(64 * 1024);
    uint64_t left = length;
    while (left > 0) {
        size_t want = static_cast<size_t>(std::min<uint64_t>(left, buffer.size()));
        input.read(buffer.data(), static_cast<std::streamsize>(want));
        std::streamsize got = input.gcount();
        if (got <= 0) return download;
        if (!client.writeAll(buffer.data(), static_cast<size_t>(got))) return download;
        left -= static_cast<uint64_t>(got);
    }

    download.complete = true;
    return download;
}

std::string sharePage(const std::vector<SharedFile>& files) {
    std::ostringstream page;
    page << "<!DOCTYPE html>\n"
            "<html lang=\"en\">\n"
            "<head>\n"
            "<meta charset=\"utf-8\">\n"
            "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
            "<title>ShareQ</title>\n"
            "<style>\n"
            "body { font-family: monospace; font-size: 10pt; color: #000; background: #fff; margin: 0; }\n"
            "div.header { background: #eee; border-bottom: 1px solid #ccc; padding: 4px 8px; }\n"
            "div.content { padding: 8px; }\n"
            "a { color: #00e; }\n"
            "table { border-collapse: collapse; }\n"
            "th, td { text-align: left; padding: 1px 16px 1px 0; }\n"
            "th { border-bottom: 1px solid #999; }\n"
            "td.name { word-break: break-all; }\n"
            "</style>\n"
            "</head>\n"
            "<body>\n"
            "<div class=\"header\">index : shareq</div>\n"
            "<div class=\"content\">\n"
            "<table>\n"
            "<tr><th>name</th><th>size</th></tr>\n";
    for (const SharedFile& file : files) {
        page << "<tr><td class=\"name\"><a href=\"/f/" << file.token << "\">" << htmlEscape(file.name) << "</a></td>"
             << "<td>" << humanSize(file.size) << "</td></tr>\n";
    }
    page << "</table>\n"
            "</div>\n"
            "</body>\n"
            "</html>\n";
    return page.str();
}

void enableAnsi() {
#ifdef _WIN32
    HANDLE console = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(console, &mode)) SetConsoleMode(console, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
#endif
}

void printQr(const qr::Code& code, bool ascii) {
    const int quiet = 4;
    const int limit = code.size + quiet;

    auto isDark = [&](int x, int y) {
        return x >= 0 && y >= 0 && x < code.size && y < code.size && code.dark(x, y);
    };

    if (ascii) {
        for (int y = -quiet; y < limit; y++) {
            std::string line;
            for (int x = -quiet; x < limit; x++) line += isDark(x, y) ? "##" : "  ";
            std::cout << line << '\n';
        }
        return;
    }

    for (int y = -quiet; y < limit; y += 2) {
        std::string line = "\x1b[47m\x1b[30m";
        for (int x = -quiet; x < limit; x++) {
            bool top = isDark(x, y);
            bool bottom = isDark(x, y + 1);
            if (top && bottom) line += "\xE2\x96\x88";
            else if (top) line += "\xE2\x96\x80";
            else if (bottom) line += "\xE2\x96\x84";
            else line += ' ';
        }
        line += "\x1b[0m";
        std::cout << line << '\n';
    }
}

void printUsage() {
    std::cout << "usage: shareq [options] <file> [file...]\n"
                 "\n"
                 "serves the files over http and prints a qr code with the link.\n"
                 "without files it asks for paths separated by ';'.\n"
                 "\n"
                 "options:\n"
                 "  --port N    port to listen on (default 8080, 0 picks any free port)\n"
                 "  --host IP   address to put into the link\n"
                 "  --ascii     print the qr code without unicode blocks\n"
                 "  --no-qr     print only the link\n"
                 "  --help      this text\n";
}

}

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);
    enableAnsi();
#endif

    uint16_t port = 8080;
    std::string host;
    bool ascii = false;
    bool showQr = true;
    std::vector<std::string> paths;

    std::vector<std::string> arguments = collectArguments(argc, argv);

    for (size_t i = 1; i < arguments.size(); i++) {
        const std::string& arg = arguments[i];
        if (arg == "--help" || arg == "-h") {
            printUsage();
            return 0;
        } else if (arg == "--port" && i + 1 < arguments.size()) {
            uint64_t value = 0;
            std::string next = arguments[++i];
            if (!parseNumber(next, value) || value > 65535) {
                std::cerr << "bad port: " << next << '\n';
                return 1;
            }
            port = static_cast<uint16_t>(value);
        } else if (arg == "--host" && i + 1 < arguments.size()) {
            host = arguments[++i];
        } else if (arg == "--ascii") {
            ascii = true;
        } else if (arg == "--no-qr") {
            showQr = false;
        } else if (arg.size() > 1 && arg[0] == '-') {
            std::cerr << "unknown option: " << arg << '\n';
            return 1;
        } else {
            paths.push_back(arg);
        }
    }

    std::vector<SharedFile> files;
    if (paths.empty()) {
        if (!askForFiles(files)) return 1;
    } else {
        std::string failed;
        if (!collectFiles(paths, files, failed)) {
            std::cerr << "cannot read " << failed << '\n';
            return 1;
        }
    }

    net::init();

    net::Server server;
    try {
        server.bind(port);
    } catch (const std::exception&) {
        if (port == 0) throw;
        server.bind(0);
    }

    std::vector<std::string> addresses = net::localAddresses();
    if (!host.empty()) addresses.insert(addresses.begin(), host);
    if (addresses.empty()) {
        addresses.push_back("127.0.0.1");
        std::cerr << "no lan address found, the link only works on this machine\n";
    }

    std::string link = "http://" + addresses.front() + ':' + std::to_string(server.port()) + '/';

    std::cout << "sharing " << files.size() << (files.size() == 1 ? " file" : " files") << " on " << link << "\n\n";
    for (const SharedFile& file : files) std::cout << "  " << file.name << "  " << humanSize(file.size) << '\n';
    std::cout << '\n';

    if (addresses.size() > 1) {
        std::cout << "other addresses:";
        for (size_t i = 1; i < addresses.size(); i++) std::cout << ' ' << addresses[i];
        std::cout << "\nuse --host <ip> if the link does not open\n\n";
    }
    if (showQr) {
        try {
            printQr(qr::encode(link, qr::Medium), ascii);
            std::cout << '\n';
        } catch (const std::exception& error) {
            std::cerr << "cannot draw the qr code: " << error.what() << '\n';
        }
    }

    std::cout << "scan the code or open the link on the same network\n" << std::flush;

    auto handler = [&files](const net::Request& request, net::Client& client) {
        if (request.method != "GET" && request.method != "HEAD") {
            sendText(client, request, 405, "Method Not Allowed", "method not allowed", "text/plain");
            return;
        }

        std::string path = pathOf(request.target);
        if (path == "/" || path == "/index.html") {
            sendText(client, request, 200, "OK", sharePage(files), "text/html; charset=utf-8");
            return;
        }
        if (path == "/favicon.ico") {
            sendText(client, request, 204, "No Content", "", "text/plain");
            return;
        }

        const std::string prefix = "/f/";
        if (path.compare(0, prefix.size(), prefix) == 0) {
            std::string token = path.substr(prefix.size());
            for (const SharedFile& file : files) {
                if (file.token == token) {
                    Download download = sendFile(client, request, file);
                    if (request.method == "GET" && (download.status == 200 || download.status == 206))
                        logDownload(request, file, download);
                    return;
                }
            }
        }

        sendText(client, request, 404, "Not Found", "not found", "text/plain");
    };

    server.run(handler);
    return 0;
}
