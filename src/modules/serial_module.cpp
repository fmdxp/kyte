#include <kernel/module.hpp>
#include <cstddef>
#include <cstdint>

namespace kyte::modules {

using namespace kyte::kernel::modules;

struct SerialApi {
    uint16_t port = 0;
    bool initialized = false;
    void (*write)(const char* s) = nullptr;
    void (*write_n)(const char* s, size_t len) = nullptr;
    void (*write_byte)(uint8_t b) = nullptr;
    bool (*can_read)() = nullptr;
    uint8_t (*read_byte)() = nullptr;
};

namespace {

// x86_64 16550 UART register offsets and bitmasks.
inline constexpr uint16_t kCom1Port = 0x3F8;
inline constexpr uint16_t kCom2Port = 0x2F8;

inline constexpr uint16_t kRegData       = 0; // THR / RBR (DLAB=0)
inline constexpr uint16_t kRegIntEnable  = 1; // IER (DLAB=0)
inline constexpr uint16_t kRegFifoCtrl   = 2; // FCR
inline constexpr uint16_t kRegLineCtrl   = 3; // LCR
inline constexpr uint16_t kRegModemCtrl  = 4; // MCR
inline constexpr uint16_t kRegLineStatus = 5; // LSR

inline constexpr uint8_t kLcrDlab        = 1u << 7;
inline constexpr uint8_t kLcr8N1         = 0x03; // 8 data bits, no parity, 1 stop bit

inline constexpr uint8_t kFcrEnableFifo  = 1u << 0;
inline constexpr uint8_t kFcrClearRx     = 1u << 1;
inline constexpr uint8_t kFcrClearTx     = 1u << 2;
inline constexpr uint8_t kFcrTrig14      = 0xC0;

inline constexpr uint8_t kMcrDtr         = 1u << 0;
inline constexpr uint8_t kMcrRts         = 1u << 1;
inline constexpr uint8_t kMcrOut2        = 1u << 3;
inline constexpr uint8_t kMcrLoopback    = 1u << 4;

inline constexpr uint8_t kLsrDataReady   = 1u << 0;
inline constexpr uint8_t kLsrTxEmpty     = 1u << 5;

inline constexpr ServiceId kSerialServiceId{ "serial.uart", 1 };

inline void outb(uint16_t port, uint8_t val) noexcept {
    asm volatile("outb %0, %1" : : "a"(val), "Nd"(port) : "memory");
}

inline uint8_t inb(uint16_t port) noexcept {
    uint8_t ret;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port) : "memory");
    return ret;
}

inline void io_wait() noexcept {
    outb(0x80, 0);
}

constexpr ModuleDependency kDeps[] = {
    { "acpi_core", { 1, 0, '\0' }, DependencyKind::Optional },
};

constexpr ModuleDescriptor kDesc{
    .abi_version = kModuleAbiVersion,
    .name        = "serial_uart",
    .arch        = "x86_64",
    .version     = { 1, 0, '\0' },
    .flags       = ModuleFlags::BuiltIn | ModuleFlags::CoreService,
    .deps        = kDeps,
    .dep_count   = sizeof(kDeps) / sizeof(kDeps[0]),
};

class SerialModule final : public Module {
public:
    const ModuleDescriptor& descriptor() const noexcept override { return kDesc; }

    ModuleStatus probe(const ModuleContext& ctx) override {
        static_cast<void>(ctx);

        uint16_t candidates[] = { kCom1Port, kCom2Port };
        for (uint16_t base : candidates) {
            if (probe_port(base)) {
                port_ = base;
                return ModuleStatus::Ok;
            }
        }
        return ModuleStatus::NotFound;
    }

    ModuleStatus init(const ModuleContext& ctx) override {
        if (!ctx.services) return ModuleStatus::InvalidArg;
        if (port_ == 0) {
            ModuleStatus p = probe(ctx);
            if (p != ModuleStatus::Ok) return p;
        }

        // Disable interrupts during setup.
        outb(static_cast<uint16_t>(port_ + kRegIntEnable), 0x00);

        // Set 115200 baud (divisor = 1) via DLAB.
        outb(static_cast<uint16_t>(port_ + kRegLineCtrl), kLcrDlab);
        outb(static_cast<uint16_t>(port_ + kRegData), 0x01);       // Divisor low
        outb(static_cast<uint16_t>(port_ + kRegIntEnable), 0x00);  // Divisor high

        // 8N1, clear DLAB.
        outb(static_cast<uint16_t>(port_ + kRegLineCtrl), kLcr8N1);

        // Enable and clear FIFOs.
        outb(static_cast<uint16_t>(port_ + kRegFifoCtrl),
             kFcrEnableFifo | kFcrClearRx | kFcrClearTx | kFcrTrig14);

        // IRQs off for polled mode, DTR + RTS + OUT2 asserted.
        outb(static_cast<uint16_t>(port_ + kRegModemCtrl), kMcrDtr | kMcrRts | kMcrOut2);

        g_active_port = port_;
        api_ = SerialApi{
            .port        = port_,
            .initialized = true,
            .write       = &SerialModule::write_impl,
            .write_n     = &SerialModule::write_n_impl,
            .write_byte  = &SerialModule::write_byte_impl,
            .can_read    = &SerialModule::can_read_impl,
            .read_byte   = &SerialModule::read_byte_impl,
        };

        ModuleStatus st = ctx.services->publish(kSerialServiceId, &api_, kDesc.name);
        if (st != ModuleStatus::Ok) {
            api_.initialized = false;
            g_active_port = 0;
            return st;
        }
        return ModuleStatus::Ok;
    }

    ModuleStatus shutdown(const ModuleContext& ctx) override {
        ModuleStatus st = ModuleStatus::Ok;
        if (ctx.services) {
            st = ctx.services->revoke(kSerialServiceId, kDesc.name);
            if (st == ModuleStatus::Busy) return st;
        }

        if (port_ != 0) {
            outb(static_cast<uint16_t>(port_ + kRegIntEnable), 0x00);
            outb(static_cast<uint16_t>(port_ + kRegModemCtrl), 0x00);
            outb(static_cast<uint16_t>(port_ + kRegFifoCtrl), kFcrClearRx | kFcrClearTx);
        }

        api_.initialized = false;
        g_active_port = 0;
        return ModuleStatus::Ok;
    }

private:
    static bool probe_port(uint16_t base) noexcept {
        const uint8_t orig_mcr = inb(static_cast<uint16_t>(base + kRegModemCtrl));
        const uint8_t orig_ier = inb(static_cast<uint16_t>(base + kRegIntEnable));

        outb(static_cast<uint16_t>(base + kRegIntEnable), 0x00);
        // Loopback test byte (0xAE) to confirm a real UART responds.
        outb(static_cast<uint16_t>(base + kRegModemCtrl), kMcrLoopback | kMcrOut2 | kMcrRts);
        io_wait();
        outb(static_cast<uint16_t>(base + kRegData), 0xAE);
        io_wait();

        const uint8_t lsr = inb(static_cast<uint16_t>(base + kRegLineStatus));
        const uint8_t echo = (lsr & kLsrDataReady) ? inb(static_cast<uint16_t>(base + kRegData)) : 0;

        // Restore original state before full init.
        outb(static_cast<uint16_t>(base + kRegModemCtrl), orig_mcr);
        outb(static_cast<uint16_t>(base + kRegIntEnable), orig_ier);

        return (lsr != 0xFF) && (echo == 0xAE);
    }

    static bool tx_ready(uint16_t base) noexcept {
        return (inb(static_cast<uint16_t>(base + kRegLineStatus)) & kLsrTxEmpty) != 0;
    }

    static void write_byte_impl(uint8_t b) {
        const uint16_t base = g_active_port;
        if (base == 0) return;

        // Bounded spin so a hung UART can't deadlock forever.
        for (uint32_t spins = 0; spins < 100000; ++spins) {
            if (tx_ready(base)) {
                if (b == '\n') {
                    outb(static_cast<uint16_t>(base + kRegData), '\r');
                    for (uint32_t s2 = 0; s2 < 100000; ++s2) {
                        if (tx_ready(base)) break;
                    }
                }
                outb(static_cast<uint16_t>(base + kRegData), b);
                return;
            }
            asm volatile("pause");
        }
    }

    static void write_n_impl(const char* s, size_t len) {
        if (!s) return;
        for (size_t i = 0; i < len; ++i) {
            write_byte_impl(static_cast<uint8_t>(s[i]));
        }
    }

    static void write_impl(const char* s) {
        if (!s) return;
        for (const char* p = s; *p != '\0'; ++p) {
            write_byte_impl(static_cast<uint8_t>(*p));
        }
    }

    static bool can_read_impl() {
        const uint16_t base = g_active_port;
        if (base == 0) return false;
        return (inb(static_cast<uint16_t>(base + kRegLineStatus)) & kLsrDataReady) != 0;
    }

    static uint8_t read_byte_impl() {
        const uint16_t base = g_active_port;
        if (base == 0) return 0;
        if (!can_read_impl()) return 0;
        return inb(static_cast<uint16_t>(base + kRegData));
    }

    uint16_t port_ = 0;
    SerialApi api_{};
    static inline uint16_t g_active_port = 0;
};

// Static slot avoids heap allocation before MM is ready.
alignas(SerialModule) unsigned char g_storage[sizeof(SerialModule)];

Module* create_serial(const ModuleContext&) {
    return new (g_storage) SerialModule();
}

void destroy_serial(Module* instance, const ModuleContext&) {
    if (!instance) return;
    instance->~Module();
}

} // <unnamed>

extern "C" const ModuleEntry g_serial_module_entry{
    .descriptor = &kDesc,
    .create     = &create_serial,
    .destroy    = &destroy_serial,
};

} // kyte::modules