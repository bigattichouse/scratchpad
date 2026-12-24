#include <gtest/gtest.h>
#include "scratchpad/domain/vm/vm_configuration.hpp"
#include "utils/test_helpers.hpp"
#include "scratchpad/errors.hpp"

using namespace scratchpad;
using namespace scratchpad::test;

// Validation of the OS-development fields of VMConfiguration.

class OsDevConfigurationTest : public ::testing::Test {
protected:
    void SetUp() override {
        temp_.create_file("bzImage", "kernel");
        kernel_ = (temp_.path() / "bzImage").string();
    }

    VMConfiguration direct() { return VMConfiguration::create_direct_boot(VMId("os-dev"), kernel_); }

    // validate() result message, or "" when valid
    static std::string errors_of(const VMConfiguration& config) {
        try {
            config.validate();
            return "";
        } catch (const ScratchpadError& e) {
            return e.what();
        }
    }

    TempDirectory temp_;
    std::string kernel_;
};

TEST_F(OsDevConfigurationTest, DefaultsAreUnchanged) {
    VMConfiguration config(VMId("plain"), ImageType::Ubuntu);
    EXPECT_EQ(config.boot_config().mode, BootMode::Disk);
    EXPECT_TRUE(config.disks().empty());
    EXPECT_TRUE(config.channels().empty());
    EXPECT_FALSE(config.serial_config().has_value());
    EXPECT_EQ(config.machine_config().arch, Architecture::X86_64);
    EXPECT_EQ(config.network_mode(), NetworkMode::User);
    EXPECT_EQ(errors_of(config), "");
}

TEST_F(OsDevConfigurationTest, DirectBootFactory) {
    auto config = direct();
    EXPECT_EQ(config.boot_config().mode, BootMode::Direct);
    EXPECT_TRUE(config.boot_config().direct_diskless);
    EXPECT_FALSE(config.ssh_enabled());
    EXPECT_EQ(config.network_mode(), NetworkMode::None);
    EXPECT_EQ(errors_of(config), "");
}

TEST_F(OsDevConfigurationTest, DirectBootRequiresExistingKernelAndInitrd) {
    auto missing = VMConfiguration::create_direct_boot(VMId("x"), "/nonexistent/bzImage");
    EXPECT_NE(errors_of(missing).find("Kernel not found"), std::string::npos);

    auto empty = VMConfiguration::create_direct_boot(VMId("x"), "");
    EXPECT_NE(errors_of(empty).find("requires a kernel"), std::string::npos);

    auto bad_initrd = VMConfiguration::create_direct_boot(VMId("x"), kernel_, "/nonexistent/initrd");
    EXPECT_NE(errors_of(bad_initrd).find("Initrd not found"), std::string::npos);
}

TEST_F(OsDevConfigurationTest, CmdlineWithoutDirectBootRejected) {
    VMConfiguration config(VMId("x"), ImageType::Ubuntu);
    BootConfiguration boot;
    boot.kernel_cmdline = "console=ttyS0";
    config.set_boot_configuration(boot);
    EXPECT_NE(errors_of(config).find("needs direct boot"), std::string::npos);
}

TEST_F(OsDevConfigurationTest, FirmwareRules) {
    auto config = direct();
    auto boot = config.boot_config();
    boot.ovmf_vars_path = kernel_;
    config.set_boot_configuration(boot);
    EXPECT_NE(errors_of(config).find("UEFI vars need UEFI code"), std::string::npos);

    boot.ovmf_code_path = kernel_;
    boot.bios_path = kernel_;
    config.set_boot_configuration(boot);
    EXPECT_NE(errors_of(config).find("not both"), std::string::npos);
}

TEST_F(OsDevConfigurationTest, IsoBootRequiresIso) {
    VMConfiguration config(VMId("x"), ImageType::Ubuntu);
    BootConfiguration boot;
    boot.mode = BootMode::Iso;
    config.set_boot_configuration(boot);
    EXPECT_NE(errors_of(config).find("requires an ISO"), std::string::npos);
}

TEST_F(OsDevConfigurationTest, DiskRules) {
    auto config = direct();
    EXPECT_THROW(config.add_disk({.path = ""}), ScratchpadError);

    config.add_disk({.path = kernel_, .id = "same"});
    config.add_disk({.path = kernel_, .id = "same"});
    EXPECT_NE(errors_of(config).find("Duplicate disk id"), std::string::npos);

    auto missing = direct();
    missing.add_disk({.path = "/nonexistent.qcow2"});
    EXPECT_NE(errors_of(missing).find("Disk not found"), std::string::npos);

    auto iso_snapshot = direct();
    iso_snapshot.add_disk({.path = kernel_, .format = DiskFormat::Iso, .snapshot = true});
    EXPECT_NE(errors_of(iso_snapshot).find("snapshot"), std::string::npos);

    auto many_sata = direct();
    for (int i = 0; i < 7; ++i) {
        many_sata.add_disk({.path = kernel_, .interface = DiskInterface::Sata});
    }
    EXPECT_NE(errors_of(many_sata).find("At most 6 SATA"), std::string::npos);
}

TEST_F(OsDevConfigurationTest, VsockCidRules) {
    for (uint32_t reserved : {0u, 1u, 2u}) {
        auto config = direct();
        config.add_channel(VirtioChannel::vsock(reserved));
        EXPECT_NE(errors_of(config).find("CID must be 3 or more"), std::string::npos) << reserved;
    }

    auto ok = direct();
    ok.add_channel(VirtioChannel::vsock(3));
    EXPECT_EQ(errors_of(ok), "");

    ok.add_channel(VirtioChannel::vsock(4));
    EXPECT_NE(errors_of(ok).find("At most one vsock"), std::string::npos);
}

TEST_F(OsDevConfigurationTest, VirtioSerialRules) {
    auto bad_name = direct();
    bad_name.add_channel(VirtioChannel::virtio_serial("bad,name", "/tmp/s.sock"));
    EXPECT_NE(errors_of(bad_name).find("[A-Za-z0-9._-]"), std::string::npos);

    auto dup = direct();
    dup.add_channel(VirtioChannel::virtio_serial("p", "/tmp/a.sock"));
    dup.add_channel(VirtioChannel::virtio_serial("p", "/tmp/b.sock"));
    EXPECT_NE(errors_of(dup).find("Duplicate virtio-serial"), std::string::npos);

    auto no_socket = direct();
    no_socket.add_channel(VirtioChannel::virtio_serial("p", ""));
    EXPECT_NE(errors_of(no_socket).find("host socket path"), std::string::npos);

    auto long_path = direct();
    long_path.add_channel(VirtioChannel::virtio_serial("p", "/" + std::string(107, 's')));
    EXPECT_NE(errors_of(long_path).find("107 bytes"), std::string::npos);

    auto wait_client = direct();
    wait_client.add_channel(VirtioChannel::virtio_serial("p", "/tmp/a.sock", false, true));
    EXPECT_NE(errors_of(wait_client).find("wait_for_client needs is_server"), std::string::npos);
}

TEST_F(OsDevConfigurationTest, SerialRules) {
    auto config = direct();
    config.set_serial_configuration({.mode = SerialMode::UnixSocket, .path = "/tmp/a,b.sock"});
    EXPECT_NE(errors_of(config).find("cannot contain ','"), std::string::npos);

    config.set_serial_configuration({.mode = SerialMode::UnixSocket, .path = "/" + std::string(107, 's')});
    EXPECT_NE(errors_of(config).find("107 bytes"), std::string::npos);

    config.set_serial_configuration({.mode = SerialMode::TcpSocket});
    EXPECT_NE(errors_of(config).find("needs a port"), std::string::npos);

    config.set_serial_configuration({.mode = SerialMode::Stdio, .ready_pattern = "login:"});
    EXPECT_NE(errors_of(config).find("ready pattern needs serial File"), std::string::npos);

    config.set_serial_configuration({.mode = SerialMode::File, .path = "/tmp/boot.log",
                                     .ready_pattern = "login:"});
    EXPECT_EQ(errors_of(config), "");
}

TEST_F(OsDevConfigurationTest, PortForwardRules) {
    auto config = direct();
    NetworkConfiguration net;
    net.port_forwards.push_back({.host_port = 8080, .guest_port = 80});
    config.set_network_configuration(net);
    EXPECT_NE(errors_of(config).find("Port forwards need networking"), std::string::npos);

    config.set_networking_enabled(true);
    EXPECT_EQ(errors_of(config), "");

    net.port_forwards = {{.protocol = "sctp", .host_port = 1, .guest_port = 1}};
    config.set_network_configuration(net);
    EXPECT_NE(errors_of(config).find("tcp or udp"), std::string::npos);

    net.port_forwards = {{.host_addr = "0.0.0.0,restrict=off", .host_port = 1, .guest_port = 1}};
    config.set_network_configuration(net);
    EXPECT_NE(errors_of(config).find("IPv4 address"), std::string::npos)
        << "an address must not smuggle extra netdev options";
}

TEST_F(OsDevConfigurationTest, NetworkModeSelection) {
    auto config = direct();
    config.set_networking_enabled(true);
    EXPECT_EQ(config.network_mode(), NetworkMode::User);

    NetworkConfiguration net;
    net.mode = NetworkMode::UserRestricted;
    config.set_network_configuration(net);
    EXPECT_EQ(config.network_mode(), NetworkMode::UserRestricted);

    config.set_networking_enabled(false);
    EXPECT_EQ(config.network_mode(), NetworkMode::None);
}

TEST_F(OsDevConfigurationTest, OnlyX86_64Supported) {
    auto config = direct();
    MachineConfiguration machine;
    machine.arch = Architecture::Aarch64;
    config.set_machine_configuration(machine);
    EXPECT_NE(errors_of(config).find("x86_64"), std::string::npos);
}
