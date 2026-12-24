#include "boot_options.hpp"

#include <algorithm>
#include <set>
#include <stdexcept>

namespace scratchpad::cli {

namespace {

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> parts;
    size_t begin = 0;
    while (true) {
        size_t end = s.find(sep, begin);
        parts.push_back(s.substr(begin, end - begin));
        if (end == std::string::npos) break;
        begin = end + 1;
    }
    return parts;
}

uint32_t parse_number(const std::string& flag, const std::string& value, uint32_t max) {
    if (value.empty() || !std::all_of(value.begin(), value.end(), ::isdigit) || value.size() > 10) {
        throw std::invalid_argument(flag + " expects a number, got '" + value + "'");
    }
    unsigned long n = std::stoul(value);
    if (n > max) {
        throw std::invalid_argument(flag + " value " + value + " is out of range");
    }
    return static_cast<uint32_t>(n);
}

PortNumber parse_port(const std::string& flag, const std::string& value) {
    uint32_t port = parse_number(flag, value, 65535);
    if (port == 0) throw std::invalid_argument(flag + " port cannot be 0");
    return static_cast<PortNumber>(port);
}

// path[,format=qcow2|raw|iso][,if=virtio|nvme|sata|ide|usb][,ro][,snapshot][,serial=S][,id=I]
DiskAttachment parse_disk(const std::string& spec) {
    auto parts = split(spec, ',');
    DiskAttachment disk;
    disk.path = parts[0];
    if (disk.path.empty()) throw std::invalid_argument("--disk needs a path");
    for (size_t i = 1; i < parts.size(); ++i) {
        const std::string& part = parts[i];
        auto eq = part.find('=');
        std::string key = part.substr(0, eq);
        std::string value = eq == std::string::npos ? "" : part.substr(eq + 1);
        if (key == "format") {
            if (value == "qcow2") disk.format = DiskFormat::Qcow2;
            else if (value == "raw") disk.format = DiskFormat::Raw;
            else if (value == "iso") disk.format = DiskFormat::Iso;
            else throw std::invalid_argument("--disk format must be qcow2, raw or iso");
        } else if (key == "if") {
            if (value == "virtio") disk.interface = DiskInterface::Virtio;
            else if (value == "nvme") disk.interface = DiskInterface::Nvme;
            else if (value == "sata") disk.interface = DiskInterface::Sata;
            else if (value == "ide") disk.interface = DiskInterface::Ide;
            else if (value == "usb") disk.interface = DiskInterface::Usb;
            else throw std::invalid_argument("--disk if must be virtio, nvme, sata, ide or usb");
        } else if (key == "ro" && eq == std::string::npos) {
            disk.read_only = true;
        } else if (key == "snapshot" && eq == std::string::npos) {
            disk.snapshot = true;
        } else if (key == "serial") {
            disk.serial = value;
        } else if (key == "id") {
            disk.id = value;
        } else {
            throw std::invalid_argument("--disk: unknown option '" + part +
                                        "' (a path containing ',' is not supported here)");
        }
    }
    return disk;
}

// [tcp|udp:][addr:]host:guest
PortForward parse_port_forward(const std::string& spec) {
    auto parts = split(spec, ':');
    PortForward fwd;
    if (!parts.empty() && (parts[0] == "tcp" || parts[0] == "udp")) {
        fwd.protocol = parts[0];
        parts.erase(parts.begin());
    }
    if (parts.size() == 3) {
        fwd.host_addr = parts[0];
        parts.erase(parts.begin());
    }
    if (parts.size() != 2) {
        throw std::invalid_argument("--port-fwd expects [tcp|udp:][addr:]host:guest, got '" + spec + "'");
    }
    fwd.host_port = parse_port("--port-fwd", parts[0]);
    fwd.guest_port = parse_port("--port-fwd", parts[1]);
    return fwd;
}

// stdio | mon:stdio | null | file:PATH | unix:PATH | tcp:[addr:]port
SerialConfig parse_serial(const std::string& spec) {
    SerialConfig serial;
    if (spec == "stdio") serial.mode = SerialMode::Stdio;
    else if (spec == "mon:stdio") serial.mode = SerialMode::MonStdio;
    else if (spec == "null" || spec == "none") serial.mode = SerialMode::None;
    else if (spec.starts_with("file:")) { serial.mode = SerialMode::File; serial.path = spec.substr(5); }
    else if (spec.starts_with("unix:")) { serial.mode = SerialMode::UnixSocket; serial.path = spec.substr(5); }
    else if (spec.starts_with("tcp:")) {
        serial.mode = SerialMode::TcpSocket;
        std::string rest = spec.substr(4);
        auto colon = rest.rfind(':');
        if (colon != std::string::npos) {
            serial.host_addr = rest.substr(0, colon);
            rest = rest.substr(colon + 1);
        }
        serial.port = parse_port("--serial", rest);
    } else {
        throw std::invalid_argument("--serial must be stdio, mon:stdio, null, file:PATH, unix:PATH or "
                                    "tcp:[ADDR:]PORT");
    }
    return serial;
}

// name:path[,server][,wait]
VirtioChannel parse_virtio_serial(const std::string& spec) {
    auto colon = spec.find(':');
    if (colon == std::string::npos) {
        throw std::invalid_argument("--virtio-serial expects NAME:SOCKET[,server][,wait]");
    }
    auto parts = split(spec.substr(colon + 1), ',');
    bool server = false;
    bool wait = false;
    for (size_t i = 1; i < parts.size(); ++i) {
        if (parts[i] == "server") server = true;
        else if (parts[i] == "wait") wait = true;
        else throw std::invalid_argument("--virtio-serial: unknown option '" + parts[i] + "'");
    }
    return VirtioChannel::virtio_serial(spec.substr(0, colon), parts[0], server, wait);
}

const std::set<std::string> value_flags = {
    "kernel", "initrd", "append", "iso", "disk", "memory", "cpus", "machine", "cpu", "arch",
    "net", "port-fwd", "serial", "vsock", "virtio-serial", "bios", "ovmf-code", "ovmf-vars",
    "extra-arg",
};

const std::set<std::string> bool_flags = {
    "rng", "watchdog", "audio", "gpu", "usb", "no-accel", "dry-run",
};

} // namespace

BootRequest parse_boot_args(const std::vector<std::string>& args) {
    BootRequest request;
    request.config = VMConfiguration::create_direct_boot(VMId::generate(), "");
    VMConfiguration& config = request.config;

    BootConfiguration boot;
    boot.direct_diskless = true;
    MachineConfiguration machine;
    NetworkConfiguration net;
    std::optional<NetworkMode> net_mode;
    std::optional<SerialConfig> serial;

    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (!arg.starts_with("--")) {
            throw std::invalid_argument("Unexpected argument: " + arg);
        }
        std::string flag = arg.substr(2);

        if (bool_flags.count(flag)) {
            if (flag == "rng") machine.enable_rng = true;
            else if (flag == "watchdog") machine.enable_watchdog = true;
            else if (flag == "audio") machine.enable_audio = true;
            else if (flag == "gpu") machine.enable_gpu = true;
            else if (flag == "usb") machine.enable_usb = true;
            else if (flag == "no-accel") config.set_acceleration_enabled(false);
            else if (flag == "dry-run") request.dry_run = true;
            continue;
        }
        if (!value_flags.count(flag)) {
            throw std::invalid_argument("Unknown option: " + arg);
        }
        if (i + 1 >= args.size()) {
            throw std::invalid_argument(arg + " needs a value");
        }
        const std::string& value = args[++i];

        if (flag == "kernel") boot.kernel_path = value;
        else if (flag == "initrd") boot.initrd_path = value;
        else if (flag == "append") boot.kernel_cmdline = value;
        else if (flag == "iso") boot.iso_path = value;
        else if (flag == "disk") config.add_disk(parse_disk(value));
        else if (flag == "memory") config.set_memory(MemoryAmount::from_string(value));
        else if (flag == "cpus") config.set_cpu_cores(parse_number(arg, value, 1024));
        else if (flag == "machine") machine.machine_type = value;
        else if (flag == "cpu") machine.cpu_model = value;
        else if (flag == "arch") {
            if (value == "x86_64") machine.arch = Architecture::X86_64;
            else if (value == "aarch64") machine.arch = Architecture::Aarch64;
            else if (value == "riscv64") machine.arch = Architecture::Riscv64;
            else throw std::invalid_argument("--arch must be x86_64, aarch64 or riscv64");
        } else if (flag == "net") {
            if (value == "none") net_mode = NetworkMode::None;
            else if (value == "user") net_mode = NetworkMode::User;
            else if (value == "restricted") net_mode = NetworkMode::UserRestricted;
            else throw std::invalid_argument("--net must be none, user or restricted");
        } else if (flag == "port-fwd") net.port_forwards.push_back(parse_port_forward(value));
        else if (flag == "serial") serial = parse_serial(value);
        else if (flag == "vsock") config.add_channel(VirtioChannel::vsock(parse_number(arg, value, UINT32_MAX)));
        else if (flag == "virtio-serial") config.add_channel(parse_virtio_serial(value));
        else if (flag == "bios") boot.bios_path = value;
        else if (flag == "ovmf-code") boot.ovmf_code_path = value;
        else if (flag == "ovmf-vars") boot.ovmf_vars_path = value;
        else if (flag == "extra-arg") request.extra_args.push_back(value);
    }

    if (!boot.kernel_path.empty() && !boot.iso_path.empty()) {
        throw std::invalid_argument("Use --kernel or --iso, not both");
    }
    if (boot.kernel_path.empty() && boot.iso_path.empty()) {
        throw std::invalid_argument("boot needs --kernel or --iso (for cloud images use create/start)");
    }
    boot.mode = boot.iso_path.empty() ? BootMode::Direct : BootMode::Iso;
    config.set_boot_configuration(boot);
    config.set_machine_configuration(machine);

    // Port forwards without --net imply restricted networking: reachable
    // from the host, no outbound access from the guest.
    if (!net_mode && !net.port_forwards.empty()) {
        net_mode = NetworkMode::UserRestricted;
    }
    NetworkMode mode = net_mode.value_or(NetworkMode::None);
    config.set_networking_enabled(mode != NetworkMode::None);
    net.mode = mode;
    config.set_network_configuration(net);

    // Foreground boot: the serial console is the terminal unless told otherwise.
    if (!serial) {
        serial.emplace();
        serial->mode = SerialMode::MonStdio;
    }
    config.set_serial_configuration(*serial);
    return request;
}

const std::vector<std::string>& boot_usage() {
    static const std::vector<std::string> usage = {
        "scratchpad boot (--kernel <bzImage> [--initrd <file>] [--append <cmdline>] | --iso <file>)",
        "  [--disk <path>[,format=qcow2|raw|iso][,if=virtio|nvme|sata|ide|usb][,ro][,snapshot][,serial=S][,id=I]]...",
        "  [--memory 512M] [--cpus N] [--machine pc|q35] [--cpu <model>] [--arch x86_64] [--no-accel]",
        "  [--net none|user|restricted] [--port-fwd [tcp|udp:][addr:]host:guest]...",
        "  [--serial mon:stdio|stdio|null|file:<path>|unix:<path>|tcp:[addr:]port]",
        "  [--vsock <cid>] [--virtio-serial <name>:<socket>[,server][,wait]]...",
        "  [--bios <file>] [--ovmf-code <file> [--ovmf-vars <file>]]",
        "  [--rng] [--watchdog] [--audio] [--gpu] [--usb] [--extra-arg <qemu-arg>]... [--dry-run]",
        "",
        "Runs QEMU in the foreground; the serial console defaults to this terminal (Ctrl-A x quits).",
        "Networking is off unless --net or --port-fwd is given; --port-fwd alone means 'restricted'",
        "(no outbound access). Host ports bind 127.0.0.1 unless an address is given.",
        "--dry-run prints the QEMU command line and exits.",
    };
    return usage;
}

std::string shell_quote_command(const std::vector<std::string>& argv) {
    static const std::string safe =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_./:=,+@%-";
    std::string line;
    for (const auto& arg : argv) {
        if (!line.empty()) line += ' ';
        if (!arg.empty() && arg.find_first_not_of(safe) == std::string::npos) {
            line += arg;
            continue;
        }
        line += '\'';
        for (char c : arg) {
            if (c == '\'') line += "'\\''";
            else line += c;
        }
        line += '\'';
    }
    return line;
}

} // namespace scratchpad::cli
