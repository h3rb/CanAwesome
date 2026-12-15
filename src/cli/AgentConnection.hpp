// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#else
#include <netdb.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cstring>
#endif

namespace canawesome::cli {

// The command line as UTF-8. On Windows argv is in the ANSI code page, which loses anything outside it
// (an ellipsis or an accent in a callout's text), so the arguments are read again as UTF-16.
inline std::vector<std::string> utf8Args(int argc, char** argv)
{
#ifdef _WIN32
    int n = 0;
    LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &n);
    if (wide != nullptr && n == argc) {
        std::vector<std::string> out;
        for (int i = 0; i < n; ++i) {
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
            std::string s(static_cast<std::size_t>(bytes > 0 ? bytes - 1 : 0), '\0');
            if (bytes > 1) WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, s.data(), bytes, nullptr, nullptr);
            out.push_back(std::move(s));
        }
        LocalFree(wide);
        return out;
    }
    if (wide != nullptr) LocalFree(wide);
#endif
    return {argv, argv + argc};
}

// Where the app is: its local socket (the default), or its network socket (Preferences > Agents > Network
// Security) when a host is given, with the access token the app shows there.
// getenv without MSVC's C4996 deprecation warning. Empty when the variable is not set.
inline std::optional<std::string> envVar(const char* name)
{
#ifdef _WIN32
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) return std::nullopt;
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    if (value == nullptr) return std::nullopt;
    return std::string(value);
#endif
}

struct Endpoint {
    static constexpr int kDefaultPort = 47800;
    std::string socket = "canawesome-agent";
    std::string host;  // empty: the local socket
    int port = kDefaultPort;
    std::string token; // for the network socket; CANAWESOME_AGENT_TOKEN by default

    Endpoint()
    {
        if (auto t = envVar("CANAWESOME_AGENT_TOKEN")) token = *t;
        if (auto h = envVar("CANAWESOME_AGENT_HOST")) setHost(*h);
    }

    // Takes --socket NAME, --host HOST[:PORT], --port N or --token T at args[i] (moving i past the value);
    // false if args[i] is none of them.
    bool parse(const std::vector<std::string>& args, int& i)
    {
        const std::string_view a = args[static_cast<std::size_t>(i)];
        const bool more = static_cast<std::size_t>(i) + 1 < args.size();
        if (!more || (a != "--socket" && a != "--host" && a != "--port" && a != "--token")) return false;
        const std::string value = args[static_cast<std::size_t>(++i)];
        if (a == "--socket") {
            socket = value;
            host.clear();
        } else if (a == "--host") {
            setHost(value);
        } else if (a == "--port") {
            port = std::atoi(value.c_str());
        } else {
            token = value;
        }
        return true;
    }

    // HOST, HOST:PORT, [IPv6] or [IPv6]:PORT; a bare IPv6 address has no port.
    void setHost(std::string value)
    {
        const auto colon = value.rfind(':');
        if (colon != std::string::npos && (value.find(':') == colon || (value.front() == '[' && colon > 0 && value[colon - 1] == ']'))) {
            port = std::atoi(value.c_str() + colon + 1);
            value.resize(colon);
        }
        if (value.size() > 1 && value.front() == '[' && value.back() == ']') value = value.substr(1, value.size() - 2);
        host = value;
    }

    [[nodiscard]] std::string describe() const
    {
        return host.empty() ? socket : host + ":" + std::to_string(port);
    }

    static constexpr const char* kOptionsHelp =
        "  --socket NAME       the app's local socket (default canawesome-agent)\n"
        "  --host HOST[:PORT]  its network socket instead (Preferences > Agents > Network Security),\n"
        "                      port 47800 unless given; or set CANAWESOME_AGENT_HOST\n"
        "  --token TOKEN       the access token shown there; or set CANAWESOME_AGENT_TOKEN\n";
};

// A connection to the app: its QLocalServer (a named pipe on Windows, a Unix socket in the temp folder,
// QDir::tempPath, elsewhere), or its network socket, which speaks the same one-request-per-line JSON-RPC
// after an `auth` request with the token.
class Connection {
public:
    explicit Connection(const Endpoint& endpoint)
    {
        if (!endpoint.host.empty()) {
            connectTcp(endpoint);
            return;
        }
        const std::string& name = endpoint.socket;
#ifdef _WIN32
        const std::string path = R"(\\.\pipe\)" + name;
        for (int attempt = 0; attempt < 2 && handle_ == INVALID_HANDLE_VALUE; ++attempt) {
            handle_ = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (handle_ == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY) WaitNamedPipeA(path.c_str(), 2000);
        }
#else
        const char* tmp = std::getenv("TMPDIR");
        std::string dir = tmp != nullptr && *tmp != '\0' ? tmp : "/tmp";
        while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
        const std::string path = name.front() == '/' ? name : dir + "/" + name;
        fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        if (fd_ >= 0 && path.size() < sizeof(addr.sun_path)) {
            std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
            if (::connect(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
                ::close(fd_);
                fd_ = -1;
            }
        }
#endif
    }
    ~Connection()
    {
        close();
#ifdef _WIN32
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
        if (wsa_) WSACleanup();
#endif
    }
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    [[nodiscard]] bool ok() const
    {
#ifdef _WIN32
        return handle_ != INVALID_HANDLE_VALUE || sock_ != INVALID_SOCKET;
#else
        return fd_ >= 0;
#endif
    }
    // Why the network socket turned us away (no token, a wrong one, an address it does not allow).
    [[nodiscard]] const std::string& refused() const { return refused_; }

    bool send(const std::string& data)
    {
        std::size_t sent = 0;
        while (sent < data.size()) {
#ifdef _WIN32
            DWORD n = 0;
            if (sock_ != INVALID_SOCKET) {
                const int s = ::send(sock_, data.data() + sent, static_cast<int>(data.size() - sent), 0);
                if (s <= 0) return false;
                n = static_cast<DWORD>(s);
            } else if (!WriteFile(handle_, data.data() + sent, static_cast<DWORD>(data.size() - sent), &n, nullptr)) {
                return false;
            }
#else
            const auto n = ::write(fd_, data.data() + sent, data.size() - sent);
            if (n <= 0) return false;
#endif
            sent += static_cast<std::size_t>(n);
        }
        return true;
    }

    // One line, without its newline; nullopt if the connection closed first.
    std::optional<std::string> readLine()
    {
        std::string line;
        std::vector<char> buf(65536);
        for (;;) {
            const auto nl = pending_.find('\n', scanned_);
            if (nl != std::string::npos) {
                line = pending_.substr(0, nl);
                pending_.erase(0, nl + 1);
                scanned_ = 0;
                return line;
            }
            scanned_ = pending_.size();
#ifdef _WIN32
            DWORD n = 0;
            if (sock_ != INVALID_SOCKET) {
                const int r = ::recv(sock_, buf.data(), static_cast<int>(buf.size()), 0);
                if (r <= 0) return std::nullopt;
                n = static_cast<DWORD>(r);
            } else if (!ReadFile(handle_, buf.data(), static_cast<DWORD>(buf.size()), &n, nullptr) || n == 0) {
                return std::nullopt;
            }
#else
            const auto n = ::read(fd_, buf.data(), buf.size());
            if (n <= 0) return std::nullopt;
#endif
            pending_.append(buf.data(), static_cast<std::size_t>(n));
        }
    }

private:
    void connectTcp(const Endpoint& e)
    {
#ifdef _WIN32
        WSADATA data;
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return;
        wsa_ = true;
#endif
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* found = nullptr;
        if (getaddrinfo(e.host.c_str(), std::to_string(e.port).c_str(), &hints, &found) != 0) return;
        for (addrinfo* a = found; a != nullptr; a = a->ai_next) {
#ifdef _WIN32
            SOCKET s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (s == INVALID_SOCKET) continue;
            if (::connect(s, a->ai_addr, static_cast<int>(a->ai_addrlen)) == 0) {
                sock_ = s;
                break;
            }
            closesocket(s);
#else
            const int s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (s < 0) continue;
            if (::connect(s, a->ai_addr, a->ai_addrlen) == 0) {
                fd_ = s;
                break;
            }
            ::close(s);
#endif
        }
        freeaddrinfo(found);
        if (!ok()) return;
        // Say who we are, with the token if there is one; the app answers or closes the connection.
        nlohmann::json params = {{"client", "canawesome-cli"}};
        if (!e.token.empty()) params["token"] = e.token;
        const nlohmann::json auth = {{"jsonrpc", "2.0"}, {"id", 0}, {"method", "auth"}, {"params", params}};
        const auto reply = send(auth.dump() + "\n") ? readLine() : std::nullopt;
        bool accepted = false;
        if (reply) {
            try {
                const auto r = nlohmann::json::parse(*reply);
                accepted = !r.contains("error");
                if (!accepted) refused_ = r["error"].value("message", std::string("refused"));
            } catch (const nlohmann::json::exception&) {
                refused_ = "the app sent something that is not JSON";
            }
        } else {
            refused_ = "the app closed the connection: is this computer's address allowed in Preferences > Agents > "
                       "Network Security?";
        }
        if (!accepted) close();
    }

    void close()
    {
#ifdef _WIN32
        if (sock_ != INVALID_SOCKET) closesocket(sock_);
        sock_ = INVALID_SOCKET;
#else
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
#endif
    }

#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    SOCKET sock_ = INVALID_SOCKET;
    bool wsa_ = false;
#else
    int fd_ = -1;
#endif
    std::string pending_;
    std::size_t scanned_ = 0; // pending_ holds no newline before this
    std::string refused_;
};

} // namespace canawesome::cli
