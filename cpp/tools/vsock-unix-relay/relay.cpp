#include "relay.hpp"

#include <atomic>
#include <memory>
#include <cerrno>
#include <cstring>
#include <thread>

#include <fcntl.h>
#include <linux/vm_sockets.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace scratchpad::relay {

namespace {

bool parse_u32(const std::string& s, uint32_t& out) {
    if (s.empty() || s.size() > 10 || s.find_first_not_of("0123456789") != std::string::npos) {
        return false;
    }
    unsigned long long v = std::stoull(s);
    if (v > UINT32_MAX) return false;
    out = static_cast<uint32_t>(v);
    return true;
}

std::string errno_text(const std::string& what) {
    return what + ": " + std::strerror(errno);
}

bool fill_unix_addr(const std::string& path, sockaddr_un& addr, std::string& error) {
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof(addr.sun_path)) {
        error = "Unix socket path must be 1-" + std::to_string(sizeof(addr.sun_path) - 1) + " bytes";
        return false;
    }
    std::memcpy(addr.sun_path, path.c_str(), path.size());
    return true;
}

sockaddr_vm vsock_addr(const Endpoint& endpoint) {
    sockaddr_vm addr{};
    addr.svm_family = AF_VSOCK;
    addr.svm_cid = endpoint.cid;
    addr.svm_port = endpoint.port;
    return addr;
}

} // namespace

std::string Endpoint::to_string() const {
    if (kind == Kind::Unix) return "unix:" + path;
    return "vsock:" + (cid == VMADDR_CID_ANY ? std::string("any") : std::to_string(cid)) + ":" +
           std::to_string(port);
}

std::optional<Endpoint> parse_endpoint(const std::string& spec, std::string& error) {
    Endpoint endpoint;
    if (spec.starts_with("unix:")) {
        endpoint.kind = Endpoint::Kind::Unix;
        endpoint.path = spec.substr(5);
        if (endpoint.path.empty()) {
            error = "unix: endpoint needs a path";
            return std::nullopt;
        }
        return endpoint;
    }
    if (spec.starts_with("vsock:")) {
        endpoint.kind = Endpoint::Kind::Vsock;
        std::string rest = spec.substr(6);
        auto colon = rest.find(':');
        if (colon == std::string::npos) {
            error = "vsock endpoint must be vsock:CID:PORT";
            return std::nullopt;
        }
        std::string cid = rest.substr(0, colon);
        if (cid == "any") {
            endpoint.cid = VMADDR_CID_ANY;
        } else if (!parse_u32(cid, endpoint.cid)) {
            error = "bad vsock CID: " + cid;
            return std::nullopt;
        }
        if (!parse_u32(rest.substr(colon + 1), endpoint.port)) {
            error = "bad vsock port: " + rest.substr(colon + 1);
            return std::nullopt;
        }
        return endpoint;
    }
    error = "endpoint must be unix:PATH or vsock:CID:PORT, got '" + spec + "'";
    return std::nullopt;
}

int listen_on(const Endpoint& endpoint, std::string& error) {
    if (endpoint.kind == Endpoint::Kind::Unix) {
        sockaddr_un addr;
        if (!fill_unix_addr(endpoint.path, addr, error)) return -1;

        struct stat st{};
        if (::lstat(endpoint.path.c_str(), &st) == 0) {
            if (!S_ISSOCK(st.st_mode)) {
                error = endpoint.path + " exists and is not a socket";
                return -1;
            }
            ::unlink(endpoint.path.c_str());  // Stale socket from an earlier run
        }

        int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) { error = errno_text("socket(AF_UNIX)"); return -1; }
        // Create the socket file owner-only; no window where others can connect.
        mode_t old_mask = ::umask(0077);
        int rc = ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        ::umask(old_mask);
        if (rc != 0 || ::listen(fd, 16) != 0) {
            error = errno_text("bind/listen " + endpoint.path);
            ::close(fd);
            return -1;
        }
        return fd;
    }

    int fd = ::socket(AF_VSOCK, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        error = errno_text("socket(AF_VSOCK) (is the vhost_vsock or vsock_loopback module loaded?)");
        return -1;
    }
    sockaddr_vm addr = vsock_addr(endpoint);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(fd, 16) != 0) {
        error = errno_text("bind/listen " + endpoint.to_string());
        ::close(fd);
        return -1;
    }
    return fd;
}

int connect_to(const Endpoint& endpoint, std::string& error) {
    if (endpoint.kind == Endpoint::Kind::Unix) {
        sockaddr_un addr;
        if (!fill_unix_addr(endpoint.path, addr, error)) return -1;
        int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) { error = errno_text("socket(AF_UNIX)"); return -1; }
        if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            error = errno_text("connect " + endpoint.path);
            ::close(fd);
            return -1;
        }
        return fd;
    }
    int fd = ::socket(AF_VSOCK, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) { error = errno_text("socket(AF_VSOCK)"); return -1; }
    sockaddr_vm addr = vsock_addr(endpoint);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        error = errno_text("connect " + endpoint.to_string());
        ::close(fd);
        return -1;
    }
    return fd;
}

uint64_t pump(int a, int b) {
    uint64_t total = 0;
    bool a_open = true;  // a -> b still flowing
    bool b_open = true;  // b -> a still flowing
    char buffer[16384];

    while (a_open || b_open) {
        pollfd fds[2] = {{a, static_cast<short>(a_open ? POLLIN : 0), 0},
                         {b, static_cast<short>(b_open ? POLLIN : 0), 0}};
        if (::poll(fds, 2, -1) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        for (int i = 0; i < 2; ++i) {
            bool& open = i == 0 ? a_open : b_open;
            if (!open || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            int from = i == 0 ? a : b;
            int to = i == 0 ? b : a;
            ssize_t n = ::read(from, buffer, sizeof(buffer));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                open = false;
                ::shutdown(to, SHUT_WR);  // Propagate EOF; the other direction may continue
                continue;
            }
            ssize_t off = 0;
            while (off < n) {
                // MSG_NOSIGNAL: a peer that closed early must not SIGPIPE the relay.
                ssize_t w = ::send(to, buffer + off, static_cast<size_t>(n - off), MSG_NOSIGNAL);
                if (w < 0 && errno == EINTR) continue;
                if (w <= 0) { a_open = b_open = false; break; }
                off += w;
            }
            total += static_cast<uint64_t>(off);
        }
    }
    return total;
}

void serve(int listen_fd, const Endpoint& target, unsigned max_clients, const volatile bool* stop) {
    auto active = std::make_shared<std::atomic<unsigned>>(0);
    while (!stop || !*stop) {
        pollfd pfd{listen_fd, POLLIN, 0};
        int ready = ::poll(&pfd, 1, 200);  // Wake periodically to notice stop
        if (ready <= 0) continue;

        int client = ::accept4(listen_fd, nullptr, nullptr, SOCK_CLOEXEC);
        if (client < 0) continue;
        if (active->load() >= max_clients) {
            ::close(client);
            continue;
        }
        std::string error;
        int upstream = connect_to(target, error);
        if (upstream < 0) {
            ::close(client);
            continue;
        }
        ++*active;
        std::thread([client, upstream, active] {
            pump(client, upstream);
            ::close(client);
            ::close(upstream);
            --*active;
        }).detach();
    }
}

} // namespace scratchpad::relay
