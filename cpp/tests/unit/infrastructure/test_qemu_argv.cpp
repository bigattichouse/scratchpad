#include <gtest/gtest.h>
#include "infrastructure/qemu/qemu_adapter.hpp"
#include "utils/test_helpers.hpp"

#include <algorithm>
#include <fstream>

using namespace scratchpad;
using namespace scratchpad::infrastructure;
using namespace scratchpad::test;

// Argv generation for the OS-development features. These tests never start
// QEMU: QemuOptions::qemu_executable pins argv[0], so they also run on
// machines without QEMU installed.

namespace {

using Argv = std::vector<std::string>;

bool contains(const Argv& argv, const std::string& value) {
    return std::find(argv.begin(), argv.end(), value) != argv.end();
}

// The value that follows the first occurrence of flag, or "" if none.
std::string value_after(const Argv& argv, const std::string& flag) {
    auto it = std::find(argv.begin(), argv.end(), flag);
    return (it != argv.end() && it + 1 != argv.end()) ? *(it + 1) : std::string{};
}

size_t count_of(const Argv& argv, const std::string& value) {
    return static_cast<size_t>(std::count(argv.begin(), argv.end(), value));
}

bool any_contains(const Argv& argv, const std::string& needle) {
    return std::any_of(argv.begin(), argv.end(),
                       [&](const std::string& a) { return a.find(needle) != std::string::npos; });
}

} // namespace

class QemuArgvTest : public ::testing::Test {
protected:
    void SetUp() override {
        temp_.create_file("bzImage", "kernel");
        temp_.create_file("initrd.cpio", "initrd");
        kernel_ = (temp_.path() / "bzImage").string();
        initrd_ = (temp_.path() / "initrd.cpio").string();
        options_ = QemuOptions::create_default();
        options_.qemu_executable = "/usr/bin/qemu-system-x86_64";
    }

    Argv build(const VMConfiguration& config) { return adapter_.build_command_line(config, options_); }

    TempDirectory temp_;
    std::string kernel_;
    std::string initrd_;
    QemuOptions options_;
    QemuAdapter adapter_;
};

// ========== Compatibility ==========

TEST_F(QemuArgvTest, DefaultDiskBootKeepsHistoricalFlags) {
    VMConfiguration config(VMId("vm-compat"), ImageType::Ubuntu);
    options_.disk_image_path = "/images/base.qcow2";
    options_.ssh_port = 2222;

    Argv argv = build(config);

    EXPECT_EQ(argv[0], "/usr/bin/qemu-system-x86_64");
    EXPECT_EQ(value_after(argv, "-machine"), "pc");
    EXPECT_EQ(value_after(argv, "-drive"), "file=/images/base.qcow2,format=qcow2,if=virtio,snapshot=on");
    EXPECT_EQ(value_after(argv, "-boot"), "c");
    EXPECT_EQ(value_after(argv, "-serial"), "null");
    EXPECT_EQ(value_after(argv, "-device"), "virtio-net-pci,netdev=net0");
    EXPECT_FALSE(contains(argv, "-kernel"));
}

TEST_F(QemuArgvTest, SshForwardBindsLoopbackOnly) {
    VMConfiguration config(VMId("vm-ssh"), ImageType::Ubuntu);
    options_.ssh_port = 2222;

    EXPECT_EQ(value_after(build(config), "-netdev"), "user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22");
}

TEST_F(QemuArgvTest, CreateForVmPassesAllocatedSshPort) {
    VMConfiguration config(VMId("vm-port"), ImageType::Ubuntu);
    NetworkConfiguration net = config.network_config();
    net.ssh_port = 2345;
    config.set_network_configuration(net);
    config.set_acceleration_enabled(false);

    QemuOptions options = QemuOptions::create_for_vm(config);
    EXPECT_EQ(options.ssh_port, 2345);
    EXPECT_EQ(options.acceleration_type, AccelerationType::TCG);
}

// ========== Direct boot ==========

TEST_F(QemuArgvTest, DirectBootEmitsKernelInitrdAppendAsSingleArgs) {
    auto config = VMConfiguration::create_direct_boot(VMId("vm-direct"), kernel_, initrd_,
                                                      "console=ttyS0 quiet init=/sbin/init");
    Argv argv = build(config);

    EXPECT_EQ(value_after(argv, "-kernel"), kernel_);
    EXPECT_EQ(value_after(argv, "-initrd"), initrd_);
    EXPECT_EQ(value_after(argv, "-append"), "console=ttyS0 quiet init=/sbin/init");
    EXPECT_FALSE(contains(argv, "-boot"));
    EXPECT_FALSE(contains(argv, "-drive")) << "diskless direct boot attaches no drive";
    EXPECT_EQ(value_after(argv, "-nic"), "none");
    EXPECT_FALSE(contains(argv, "-netdev"));
}

TEST_F(QemuArgvTest, DirectBootWithPrimaryDisk) {
    auto config = VMConfiguration::create_direct_boot(VMId("vm-direct-disk"), kernel_);
    auto boot = config.boot_config();
    boot.direct_diskless = false;
    config.set_boot_configuration(boot);
    options_.disk_image_path = "/images/vault.qcow2";

    Argv argv = build(config);
    EXPECT_TRUE(any_contains(argv, "file=/images/vault.qcow2"));
    EXPECT_FALSE(contains(argv, "-initrd"));
    EXPECT_FALSE(contains(argv, "-append"));
}

TEST_F(QemuArgvTest, IsoBootAttachesReadOnlyCdrom) {
    VMConfiguration config(VMId("vm-iso"), ImageType::Ubuntu);
    BootConfiguration boot;
    boot.mode = BootMode::Iso;
    boot.iso_path = "/isos/live,1.iso";
    config.set_boot_configuration(boot);

    Argv argv = build(config);
    EXPECT_TRUE(contains(argv, "file=/isos/live,,1.iso,format=raw,media=cdrom,readonly=on,if=ide"));
    EXPECT_EQ(value_after(argv, "-boot"), "d");
}

TEST_F(QemuArgvTest, UefiPflashDrives) {
    VMConfiguration config(VMId("vm-uefi"), ImageType::Ubuntu);
    BootConfiguration boot;
    boot.ovmf_code_path = "/fw/OVMF_CODE.fd";
    boot.ovmf_vars_path = "/tmp/vars.fd";
    config.set_boot_configuration(boot);

    Argv argv = build(config);
    EXPECT_TRUE(contains(argv, "if=pflash,format=raw,unit=0,readonly=on,file=/fw/OVMF_CODE.fd"));
    EXPECT_TRUE(contains(argv, "if=pflash,format=raw,unit=1,file=/tmp/vars.fd"));
    EXPECT_FALSE(contains(argv, "-bios"));
}

// ========== Storage ==========

TEST_F(QemuArgvTest, ExtraDisksOnEachInterface) {
    auto config = VMConfiguration::create_direct_boot(VMId("vm-disks"), kernel_);
    config.add_disk({.path = "/d/data.qcow2"});
    config.add_disk({.path = "/d/fixture.raw", .format = DiskFormat::Raw,
                     .interface = DiskInterface::Nvme, .read_only = true});
    config.add_disk({.path = "/d/sata.qcow2", .interface = DiskInterface::Sata, .id = "sata0"});
    config.add_disk({.path = "/d/stick.raw", .format = DiskFormat::Raw,
                     .interface = DiskInterface::Usb, .serial = "USBSTICK1"});

    Argv argv = build(config);

    EXPECT_TRUE(contains(argv, "file=/d/data.qcow2,format=qcow2,if=virtio,id=disk1"));
    EXPECT_TRUE(contains(argv, "file=/d/fixture.raw,format=raw,readonly=on,if=none,id=disk2"));
    EXPECT_TRUE(contains(argv, "nvme,drive=disk2,serial=disk2"));
    EXPECT_TRUE(contains(argv, "ich9-ahci,id=ahci"));
    EXPECT_TRUE(contains(argv, "ide-hd,drive=sata0,bus=ahci.0"));
    EXPECT_TRUE(contains(argv, "qemu-xhci,id=xhci"));
    EXPECT_TRUE(contains(argv, "usb-storage,bus=xhci.0,drive=disk4,serial=USBSTICK1"));

    // Controllers come before the devices that sit on them.
    auto pos = [&](const std::string& v) { return std::find(argv.begin(), argv.end(), v) - argv.begin(); };
    EXPECT_LT(pos("qemu-xhci,id=xhci"), pos("usb-storage,bus=xhci.0,drive=disk4,serial=USBSTICK1"));
    EXPECT_LT(pos("ich9-ahci,id=ahci"), pos("ide-hd,drive=sata0,bus=ahci.0"));
}

TEST_F(QemuArgvTest, UsbControllerEmittedOnceWithUsbDiskAndUsbFlag) {
    auto config = VMConfiguration::create_direct_boot(VMId("vm-usb"), kernel_);
    MachineConfiguration machine;
    machine.enable_usb = true;
    config.set_machine_configuration(machine);
    config.add_disk({.path = "/d/stick.raw", .format = DiskFormat::Raw, .interface = DiskInterface::Usb});

    EXPECT_EQ(count_of(build(config), "qemu-xhci,id=xhci"), 1u);
}

TEST_F(QemuArgvTest, CommaInHostPathIsEscaped) {
    auto config = VMConfiguration::create_direct_boot(VMId("vm-comma"), kernel_);
    config.add_disk({.path = "/d/a,b with space.qcow2"});

    EXPECT_TRUE(contains(build(config), "file=/d/a,,b with space.qcow2,format=qcow2,if=virtio,id=disk1"));
}

// ========== Network ==========

TEST_F(QemuArgvTest, RestrictedNetworkWithWebAndSshForwards) {
    auto config = VMConfiguration::create_direct_boot(VMId("vm-web"), kernel_);
    config.set_networking_enabled(true);
    NetworkConfiguration net;
    net.mode = NetworkMode::UserRestricted;
    net.port_forwards.push_back({.host_port = 8080, .guest_port = 80});
    net.port_forwards.push_back({.host_port = 2222, .guest_port = 22});
    config.set_network_configuration(net);

    EXPECT_EQ(value_after(build(config), "-netdev"),
              "user,id=net0,restrict=on,hostfwd=tcp:127.0.0.1:8080-:80,hostfwd=tcp:127.0.0.1:2222-:22");
}

TEST_F(QemuArgvTest, NetworkingDisabledEmitsNicNone) {
    VMConfiguration config(VMId("vm-airgap"), ImageType::Ubuntu);
    config.set_networking_enabled(false);

    Argv argv = build(config);
    EXPECT_EQ(value_after(argv, "-nic"), "none");
    EXPECT_FALSE(contains(argv, "-netdev"));
}

// ========== Serial ==========

TEST_F(QemuArgvTest, SerialModes) {
    auto config = VMConfiguration::create_direct_boot(VMId("vm-serial"), kernel_);
    auto serial_of = [&](SerialConfig serial) {
        config.set_serial_configuration(serial);
        return value_after(build(config), "-serial");
    };

    EXPECT_EQ(serial_of({.mode = SerialMode::None}), "null");
    EXPECT_EQ(serial_of({.mode = SerialMode::Stdio}), "stdio");
    EXPECT_EQ(serial_of({.mode = SerialMode::MonStdio}), "mon:stdio");
    EXPECT_EQ(serial_of({.mode = SerialMode::File, .path = "/tmp/boot.log"}), "file:/tmp/boot.log");
    EXPECT_EQ(serial_of({.mode = SerialMode::UnixSocket, .path = "/run/s.sock"}),
              "unix:/run/s.sock,server=on,wait=off");
    EXPECT_EQ(serial_of({.mode = SerialMode::TcpSocket, .port = 4444}),
              "tcp:127.0.0.1:4444,server=on,wait=off");
}

// ========== Channels ==========

TEST_F(QemuArgvTest, VsockAndVirtioSerialChannels) {
    auto config = VMConfiguration::create_direct_boot(VMId("vm-chan"), kernel_);
    config.add_channel(VirtioChannel::vsock(42));
    config.add_channel(VirtioChannel::virtio_serial("org.example.rpc", "/run/guest/rpc.sock", true));
    config.add_channel(VirtioChannel::virtio_serial("org.example.log", "/run/guest/log.sock"));

    Argv argv = build(config);
    EXPECT_TRUE(contains(argv, "vhost-vsock-pci,guest-cid=42"));
    EXPECT_EQ(count_of(argv, "virtio-serial-pci,id=vser0"), 1u);
    EXPECT_TRUE(contains(argv, "socket,id=vserport0,path=/run/guest/rpc.sock,server=on,wait=off"));
    EXPECT_TRUE(contains(argv, "virtserialport,bus=vser0.0,chardev=vserport0,name=org.example.rpc"));
    EXPECT_TRUE(contains(argv, "socket,id=vserport1,path=/run/guest/log.sock"));
    EXPECT_TRUE(contains(argv, "virtserialport,bus=vser0.0,chardev=vserport1,name=org.example.log"));
}

TEST_F(QemuArgvTest, LaunchRequirementsReportMissingClientSocket) {
    auto config = VMConfiguration::create_direct_boot(VMId("vm-req"), kernel_);
    config.add_channel(VirtioChannel::virtio_serial("p", (temp_.path() / "absent.sock").string()));

    auto problems = adapter_.check_launch_requirements(config);
    ASSERT_EQ(problems.size(), 1u);
    EXPECT_NE(problems[0].find("does not exist"), std::string::npos);
}

// ========== Machine and devices ==========

TEST_F(QemuArgvTest, MachineCpuAndOptionalDevices) {
    auto config = VMConfiguration::create_direct_boot(VMId("vm-dev"), kernel_);
    MachineConfiguration machine;
    machine.machine_type = "q35";
    machine.cpu_model = "max";
    machine.enable_rng = machine.enable_watchdog = machine.enable_audio = machine.enable_gpu = true;
    config.set_machine_configuration(machine);

    Argv argv = build(config);
    EXPECT_EQ(value_after(argv, "-machine"), "q35");
    EXPECT_EQ(value_after(argv, "-cpu"), "max");
    EXPECT_TRUE(contains(argv, "virtio-rng-pci,rng=rng0"));
    EXPECT_TRUE(contains(argv, "i6300esb"));
    EXPECT_TRUE(contains(argv, "intel-hda"));
    EXPECT_TRUE(contains(argv, "hda-duplex,audiodev=snd0"));
    EXPECT_TRUE(contains(argv, "virtio-gpu-pci"));
}

TEST_F(QemuArgvTest, ExtraArgsAppendedLastVerbatim) {
    auto config = VMConfiguration::create_direct_boot(VMId("vm-extra"), kernel_);
    options_.extra_args = {"-device", "e1000,id=x"};

    Argv argv = build(config);
    ASSERT_GE(argv.size(), 2u);
    EXPECT_EQ(argv[argv.size() - 2], "-device");
    EXPECT_EQ(argv.back(), "e1000,id=x");
}

// ========== Process helpers ==========

TEST(QemuAdapterProcessTest, EscapeOptionValue) {
    EXPECT_EQ(QemuAdapter::escape_option_value("plain"), "plain");
    EXPECT_EQ(QemuAdapter::escape_option_value("a,b,,c"), "a,,b,,,,c");
    EXPECT_EQ(QemuAdapter::escape_option_value(""), "");
}

TEST(QemuAdapterProcessTest, RunProgramUsesArgvNotShell) {
    std::string output;
    // A shell would expand $HOME and run the second command.
    ASSERT_EQ(QemuAdapter::run_program({"echo", "$HOME; touch /tmp/should-not-exist"}, &output), 0);
    EXPECT_EQ(output, "$HOME; touch /tmp/should-not-exist\n");
}

TEST(QemuAdapterProcessTest, RunProgramReportsExitStatusAndMissingProgram) {
    EXPECT_EQ(QemuAdapter::run_program({"false"}), 1);
    EXPECT_EQ(QemuAdapter::run_program({"/nonexistent/program"}), -1);
    EXPECT_EQ(QemuAdapter::run_program({}), -1);
}

TEST(QemuAdapterProcessTest, LaunchAliveAndTerminate) {
    ProcessId pid = QemuAdapter::launch({"sleep", "30"});
    ASSERT_GT(pid, 0u);
    EXPECT_TRUE(QemuAdapter::is_process_alive(pid));

    EXPECT_FALSE(QemuAdapter::terminate(pid, std::chrono::milliseconds(2000)))
        << "sleep exits on SIGTERM, so SIGKILL should not be needed";
    EXPECT_FALSE(QemuAdapter::is_process_alive(pid));
}

TEST(QemuAdapterProcessTest, LaunchWritesLogFile) {
    TempDirectory temp;
    auto log = (temp.path() / "out.log").string();
    ProcessId pid = QemuAdapter::launch({"echo", "hello from child"}, log);

    int status = 0;
    for (int i = 0; i < 100 && QemuAdapter::is_process_alive(pid, &status); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    std::ifstream in(log);
    std::string line;
    std::getline(in, line);
    EXPECT_EQ(line, "hello from child");
    EXPECT_EQ(std::filesystem::status(log).permissions() & std::filesystem::perms::others_read,
              std::filesystem::perms::none);
}
