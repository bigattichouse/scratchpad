#pragma once

// vsock-unix-relay: a small, protocol-agnostic byte relay between AF_VSOCK
// and AF_UNIX stream sockets. Typical use: a guest connects to the host on
// vsock port P and the relay forwards each connection to a host service's
// Unix socket (or the reverse, for host tools reaching a guest service).

#include <cstdint>
#include <optional>
#include <string>

namespace scratchpad::relay {

struct Endpoint {
    enum class Kind { Unix, Vsock } kind = Kind::Unix;
    std::string path;   // Unix
    uint32_t cid = 0;   // Vsock; for a listener, VMADDR_CID_ANY is allowed
    uint32_t port = 0;  // Vsock

    std::string to_string() const;
};

/**
 * Parse "unix:PATH" or "vsock:CID:PORT" ("any" is accepted as the CID of a
 * listener). Returns nullopt and sets error on bad input.
 */
std::optional<Endpoint> parse_endpoint(const std::string& spec, std::string& error);

/**
 * Create a listening socket. A Unix socket file is created with mode 0600
 * (an existing socket file at the path is replaced; any other file is an
 * error). Returns the fd or -1 with error set.
 */
int listen_on(const Endpoint& endpoint, std::string& error);

/** Connect to an endpoint. Returns the fd or -1 with error set. */
int connect_to(const Endpoint& endpoint, std::string& error);

/**
 * Copy bytes both ways between a and b until both directions reach EOF or
 * an error. Half-closes are propagated with shutdown(SHUT_WR). Closes
 * neither fd. Returns the total number of bytes relayed.
 */
uint64_t pump(int a, int b);

/**
 * Accept on listen_fd forever (until stop becomes true); for each client,
 * connect to target and pump on a detached thread. At most max_clients
 * relays run at once; extra clients are closed immediately.
 */
void serve(int listen_fd, const Endpoint& target, unsigned max_clients, const volatile bool* stop);

} // namespace scratchpad::relay
