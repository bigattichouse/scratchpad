#include <gtest/gtest.h>
#include "service_factory.hpp"
#include "infrastructure/qemu/qemu_adapter.hpp"
#include "utils/test_helpers.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>

using namespace scratchpad;
using namespace scratchpad::test;

// Boots a real kernel through VMManager with no SSH. Opt-in: set
// SCRATCHPAD_TEST_KERNEL (and optionally SCRATCHPAD_TEST_INITRD) to a
// bootable x86_64 kernel, e.g. Alpine's netboot vmlinuz-virt. Skipped
// otherwise, and when QEMU is not installed.

namespace {

std::string env_or_empty(const char* name) {
    const char* value = std::getenv(name);
    return value ? value : "";
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

class OsDevBootTest : public ::testing::Test {
protected:
    void SetUp() override {
        kernel_ = env_or_empty("SCRATCHPAD_TEST_KERNEL");
        initrd_ = env_or_empty("SCRATCHPAD_TEST_INITRD");
        if (kernel_.empty()) {
            GTEST_SKIP() << "SCRATCHPAD_TEST_KERNEL not set";
        }
        if (!infrastructure::QemuAdapter::is_qemu_available()) {
            GTEST_SKIP() << "QEMU not installed";
        }
        manager_ = ServiceFactory::create_vm_manager();
    }

    VMConfiguration direct_config() {
        auto config = VMConfiguration::create_direct_boot(VMId("boot-test"), kernel_, initrd_,
                                                          "console=ttyS0 panic=-1");
        config.set_memory(MemoryAmount::megabytes(256));
        config.set_cpu_cores(1);
        return config;
    }

    TempDirectory temp_;
    std::string kernel_;
    std::string initrd_;
    std::unique_ptr<VMManager> manager_;
};

TEST_F(OsDevBootTest, SshLessDirectBootReachesSerialReadyPatternAndStops) {
    auto serial_log = temp_.path() / "serial.log";
    auto config = direct_config();
    config.set_serial_configuration({.mode = SerialMode::File, .path = serial_log.string(),
                                     .ready_pattern = "Linux version [0-9]",
                                     .ready_timeout = std::chrono::seconds(60)});

    VMManager::CreateParams params;
    params.configuration = config;
    params.qemu_log_path = (temp_.path() / "qemu.log").string();

    VMId id = manager_->create_vm(params);
    EXPECT_TRUE(manager_->get_allocated_ports().empty()) << "an SSH-less VM needs no SSH port";

    ASSERT_NO_THROW(manager_->start_vm(id)) << read_file(temp_.path() / "qemu.log");
    EXPECT_EQ(manager_->get_vm_status(id), VMStatus::Running);
    EXPECT_NE(read_file(serial_log).find("Linux version"), std::string::npos);

    VMManager::ExecuteParams exec;
    exec.command = "true";
    EXPECT_THROW(manager_->execute_command(id, exec), ScratchpadError)
        << "execute needs SSH, which this VM does not have";

    ASSERT_NO_THROW(manager_->stop_vm(id));
    EXPECT_EQ(manager_->get_vm_status(id), VMStatus::Stopped);
    manager_->destroy_vm(id);
}

TEST_F(OsDevBootTest, BadQemuFlagFailsFastWithStartupError) {
    auto config = direct_config();
    // A virtio-serial client whose socket is missing is caught before launch.
    config.add_channel(VirtioChannel::virtio_serial("p", (temp_.path() / "absent.sock").string()));

    VMManager::CreateParams params;
    params.configuration = config;
    VMId id = manager_->create_vm(params);

    try {
        manager_->start_vm(id);
        FAIL() << "start_vm should have thrown";
    } catch (const ScratchpadError& e) {
        EXPECT_EQ(e.code(), ErrorCode::VMStartupFailed);
        EXPECT_NE(std::string(e.what()).find("does not exist"), std::string::npos);
    }
    EXPECT_EQ(manager_->get_vm_status(id), VMStatus::Error);
}
