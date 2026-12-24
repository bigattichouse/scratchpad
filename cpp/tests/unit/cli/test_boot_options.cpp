#include <gtest/gtest.h>
#include "boot_options.hpp"

#include <stdexcept>

using namespace scratchpad;
using namespace scratchpad::cli;

TEST(BootOptionsTest, MinimalDirectBootDefaults) {
    auto req = parse_boot_args({"--kernel", "/k"});
    const auto& config = req.config;
    EXPECT_EQ(config.boot_config().mode, BootMode::Direct);
    EXPECT_EQ(config.boot_config().kernel_path, "/k");
    EXPECT_TRUE(config.boot_config().direct_diskless);
    EXPECT_FALSE(config.ssh_enabled());
    EXPECT_EQ(config.network_mode(), NetworkMode::None) << "networking is off unless asked for";
    ASSERT_TRUE(config.serial_config().has_value());
    EXPECT_EQ(config.serial_config()->mode, SerialMode::MonStdio);
    EXPECT_FALSE(req.dry_run);
}

TEST(BootOptionsTest, FullCommandLine) {
    auto req = parse_boot_args({
        "--kernel", "/k", "--initrd", "/i", "--append", "console=ttyS0 quiet",
        "--disk", "/d.raw,format=raw,if=nvme,ro,serial=S1,id=data",
        "--memory", "1G", "--cpus", "3", "--machine", "q35", "--cpu", "max", "--no-accel",
        "--port-fwd", "8080:80", "--port-fwd", "udp:0.0.0.0:5353:53",
        "--serial", "tcp:4444", "--vsock", "9", "--virtio-serial", "lip:/run/l.sock,server,wait",
        "--rng", "--usb", "--extra-arg", "-no-reboot", "--dry-run"});
    const auto& c = req.config;

    EXPECT_EQ(c.boot_config().initrd_path, "/i");
    EXPECT_EQ(c.boot_config().kernel_cmdline, "console=ttyS0 quiet");
    ASSERT_EQ(c.disks().size(), 1u);
    EXPECT_EQ(c.disks()[0].format, DiskFormat::Raw);
    EXPECT_EQ(c.disks()[0].interface, DiskInterface::Nvme);
    EXPECT_TRUE(c.disks()[0].read_only);
    EXPECT_EQ(c.disks()[0].serial, "S1");
    EXPECT_EQ(c.disks()[0].id, "data");
    EXPECT_EQ(c.memory().to_string(), "1G");
    EXPECT_EQ(c.cpu_cores(), 3u);
    EXPECT_EQ(c.machine_config().machine_type, "q35");
    EXPECT_EQ(c.machine_config().cpu_model, "max");
    EXPECT_FALSE(c.acceleration_enabled());
    EXPECT_EQ(c.network_mode(), NetworkMode::UserRestricted) << "--port-fwd alone means restricted";
    ASSERT_EQ(c.network_config().port_forwards.size(), 2u);
    EXPECT_EQ(c.network_config().port_forwards[0].host_addr, "127.0.0.1");
    EXPECT_EQ(c.network_config().port_forwards[1].protocol, "udp");
    EXPECT_EQ(c.network_config().port_forwards[1].host_addr, "0.0.0.0");
    EXPECT_EQ(c.network_config().port_forwards[1].host_port, 5353);
    EXPECT_EQ(c.serial_config()->mode, SerialMode::TcpSocket);
    EXPECT_EQ(c.serial_config()->host_addr, "127.0.0.1");
    EXPECT_EQ(c.serial_config()->port, 4444);
    ASSERT_EQ(c.channels().size(), 2u);
    EXPECT_EQ(c.channels()[0].guest_cid, 9u);
    EXPECT_TRUE(c.channels()[1].is_server);
    EXPECT_TRUE(c.channels()[1].wait_for_client);
    EXPECT_TRUE(c.machine_config().enable_rng);
    EXPECT_TRUE(c.machine_config().enable_usb);
    EXPECT_EQ(req.extra_args, std::vector<std::string>{"-no-reboot"}) << "values may start with '-'";
    EXPECT_TRUE(req.dry_run);
}

TEST(BootOptionsTest, ExplicitNetOverridesImplicitRestricted) {
    auto req = parse_boot_args({"--kernel", "/k", "--net", "user", "--port-fwd", "2222:22"});
    EXPECT_EQ(req.config.network_mode(), NetworkMode::User);
}

TEST(BootOptionsTest, IsoBoot) {
    auto req = parse_boot_args({"--iso", "/live.iso"});
    EXPECT_EQ(req.config.boot_config().mode, BootMode::Iso);
    EXPECT_EQ(req.config.boot_config().iso_path, "/live.iso");
}

TEST(BootOptionsTest, Errors) {
    auto rejects = [](std::vector<std::string> args) {
        EXPECT_THROW(parse_boot_args(args), std::invalid_argument) << args.back();
    };
    rejects({"--append", "x"});                       // no kernel or iso
    rejects({"--kernel", "/k", "--iso", "/i"});       // both
    rejects({"--kernel"});                            // missing value
    rejects({"--kernel", "/k", "--bogus"});
    rejects({"--kernel", "/k", "positional"});
    rejects({"--kernel", "/k", "--net", "bridge"});
    rejects({"--kernel", "/k", "--port-fwd", "80"});
    rejects({"--kernel", "/k", "--port-fwd", "0:80"});
    rejects({"--kernel", "/k", "--port-fwd", "99999:80"});
    rejects({"--kernel", "/k", "--serial", "pty"});
    rejects({"--kernel", "/k", "--disk", "/d,if=scsi"});
    rejects({"--kernel", "/k", "--disk", "/d,bogus"});
    rejects({"--kernel", "/k", "--virtio-serial", "nocolon"});
    rejects({"--kernel", "/k", "--cpus", "two"});
    rejects({"--kernel", "/k", "--arch", "mips"});
}

TEST(BootOptionsTest, ShellQuoting) {
    EXPECT_EQ(shell_quote_command({"qemu", "-append", "console=ttyS0 quiet"}),
              "qemu -append 'console=ttyS0 quiet'");
    EXPECT_EQ(shell_quote_command({"a'b", ""}), "'a'\\''b' ''");
    EXPECT_EQ(shell_quote_command({"file=/x,,y,format=raw"}), "file=/x,,y,format=raw");
}
