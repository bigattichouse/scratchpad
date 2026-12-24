#include <gtest/gtest.h>
#include "relay.hpp"
#include "utils/test_helpers.hpp"

#include <linux/vm_sockets.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <thread>

using namespace scratchpad::relay;

namespace {

std::string read_all(int fd) {
    std::string out;
    char buf[4096];
    ssize_t n;
    while ((n = ::read(fd, buf, sizeof(buf))) > 0) out.append(buf, static_cast<size_t>(n));
    return out;
}

} // namespace

TEST(VsockRelayTest, ParseEndpoints) {
    std::string error;
    auto unix_ep = parse_endpoint("unix:/run/x.sock", error);
    ASSERT_TRUE(unix_ep);
    EXPECT_EQ(unix_ep->kind, Endpoint::Kind::Unix);
    EXPECT_EQ(unix_ep->path, "/run/x.sock");

    auto vsock_ep = parse_endpoint("vsock:42:5000", error);
    ASSERT_TRUE(vsock_ep);
    EXPECT_EQ(vsock_ep->cid, 42u);
    EXPECT_EQ(vsock_ep->port, 5000u);

    auto any = parse_endpoint("vsock:any:22", error);
    ASSERT_TRUE(any);
    EXPECT_EQ(any->cid, static_cast<uint32_t>(VMADDR_CID_ANY));
    EXPECT_EQ(any->to_string(), "vsock:any:22");

    for (const char* bad : {"tcp:1.2.3.4:80", "unix:", "vsock:42", "vsock:x:1", "vsock:1:99999999999"}) {
        EXPECT_FALSE(parse_endpoint(bad, error)) << bad;
    }
}

TEST(VsockRelayTest, PumpCopiesBothWaysAndPropagatesHalfClose) {
    int left[2], right[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, left), 0);
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, right), 0);

    std::thread relay([&] { pump(left[1], right[0]); });

    ASSERT_EQ(::write(left[0], "ping", 4), 4);
    ::shutdown(left[0], SHUT_WR);
    EXPECT_EQ(read_all(right[1]), "ping") << "EOF from the client reaches the server";

    // The other direction keeps working after the half-close.
    ASSERT_EQ(::write(right[1], "pong", 4), 4);
    ::shutdown(right[1], SHUT_WR);
    EXPECT_EQ(read_all(left[0]), "pong");

    relay.join();
    for (int fd : {left[0], left[1], right[0], right[1]}) ::close(fd);
}

TEST(VsockRelayTest, UnixListenerIsOwnerOnlyAndRelaysToTarget) {
    scratchpad::test::TempDirectory temp;
    // Keep socket paths short: AF_UNIX allows 107 bytes.
    std::string dir = "/tmp/relay-test-" + std::to_string(::getpid());
    ::mkdir(dir.c_str(), 0700);
    Endpoint front{Endpoint::Kind::Unix, dir + "/front.sock"};
    Endpoint back{Endpoint::Kind::Unix, dir + "/back.sock"};

    std::string error;
    int back_fd = listen_on(back, error);
    ASSERT_GE(back_fd, 0) << error;
    int front_fd = listen_on(front, error);
    ASSERT_GE(front_fd, 0) << error;

    struct stat st{};
    ASSERT_EQ(::stat(front.path.c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0077, 0u) << "listening socket must not be reachable by group/other";

    volatile bool stop = false;
    std::thread server([&] { serve(front_fd, back, 4, &stop); });

    // Echo service on the back socket.
    std::thread echo([&] {
        int c = ::accept(back_fd, nullptr, nullptr);
        std::string got = read_all(c);
        ::send(c, got.data(), got.size(), MSG_NOSIGNAL);
        ::close(c);
    });

    int client = connect_to(front, error);
    ASSERT_GE(client, 0) << error;
    const std::string message = "hello through the relay";
    ASSERT_EQ(::write(client, message.data(), message.size()), static_cast<ssize_t>(message.size()));
    ::shutdown(client, SHUT_WR);
    EXPECT_EQ(read_all(client), message);
    ::close(client);

    echo.join();
    stop = true;
    server.join();
    ::close(front_fd);
    ::close(back_fd);
    ::unlink(front.path.c_str());
    ::unlink(back.path.c_str());
    ::rmdir(dir.c_str());
}

TEST(VsockRelayTest, RefusesToReplaceNonSocketFile) {
    scratchpad::test::TempDirectory temp;
    std::string dir = "/tmp/relay-test2-" + std::to_string(::getpid());
    ::mkdir(dir.c_str(), 0700);
    std::string path = dir + "/regular";
    FILE* f = std::fopen(path.c_str(), "w");
    ASSERT_NE(f, nullptr);
    std::fclose(f);

    std::string error;
    EXPECT_EQ(listen_on({Endpoint::Kind::Unix, path}, error), -1);
    EXPECT_NE(error.find("not a socket"), std::string::npos);
    ::unlink(path.c_str());
    ::rmdir(dir.c_str());
}
