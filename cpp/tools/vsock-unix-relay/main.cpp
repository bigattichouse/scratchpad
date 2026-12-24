#include "relay.hpp"

#include <csignal>
#include <iostream>
#include <string>

namespace {
volatile bool g_stop = false;
void on_signal(int) { g_stop = true; }

void usage() {
    std::cerr << "Usage: vsock-unix-relay --listen <endpoint> --connect <endpoint> [--max-clients N]\n"
                 "  endpoint: unix:PATH | vsock:CID:PORT  (listener CID may be 'any')\n"
                 "Examples:\n"
                 "  guest -> host service:  --listen vsock:any:5000 --connect unix:/run/service.sock\n"
                 "  host tool -> guest:     --listen unix:/tmp/guest-ssh.sock --connect vsock:42:22\n"
                 "A listening Unix socket is created with mode 0600.\n";
}
} // namespace

int main(int argc, char* argv[]) {
    using namespace scratchpad::relay;
    std::string listen_spec, connect_spec;
    unsigned max_clients = 16;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "--listen" || arg == "--connect" || arg == "--max-clients") && i + 1 < argc) {
            std::string value = argv[++i];
            if (arg == "--listen") listen_spec = value;
            else if (arg == "--connect") connect_spec = value;
            else {
                try { max_clients = static_cast<unsigned>(std::stoul(value)); }
                catch (...) { usage(); return 2; }
            }
        } else {
            usage();
            return arg == "--help" ? 0 : 2;
        }
    }
    if (listen_spec.empty() || connect_spec.empty() || max_clients == 0) {
        usage();
        return 2;
    }

    std::string error;
    auto listen_ep = parse_endpoint(listen_spec, error);
    auto connect_ep = listen_ep ? parse_endpoint(connect_spec, error) : std::nullopt;
    if (!listen_ep || !connect_ep) {
        std::cerr << "vsock-unix-relay: " << error << "\n";
        return 2;
    }

    int fd = listen_on(*listen_ep, error);
    if (fd < 0) {
        std::cerr << "vsock-unix-relay: " << error << "\n";
        return 1;
    }
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::signal(SIGPIPE, SIG_IGN);
    std::cerr << "vsock-unix-relay: " << listen_ep->to_string() << " -> " << connect_ep->to_string() << "\n";
    serve(fd, *connect_ep, max_clients, &g_stop);
    return 0;
}
