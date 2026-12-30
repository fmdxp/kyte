#pragma once

#include <stddef.h>
#include <stdint.h>
#include <kernel/module.hpp>
#include <kernel/module_manager.hpp>

namespace kyte::modules {

struct SerialApi {
    uint16_t port = 0;
    bool initialized = false;
    void (*write)(const char* s) = nullptr;
    void (*write_n)(const char* s, size_t len) = nullptr;
    void (*write_byte)(uint8_t b) = nullptr;
    bool (*can_read)() = nullptr;
    uint8_t (*read_byte)() = nullptr;
};

class SerialLease {
public:
    SerialLease() = default;

    SerialLease(kyte::kernel::modules::ManagedServiceRegistry& reg,
                const char* consumer) noexcept
        : reg_(&reg), consumer_(consumer) {
        void* iface = nullptr;
        if (reg_->acquire_lease({ "serial.uart", 1 }, consumer_, iface, lease_) ==
            kyte::kernel::modules::ModuleStatus::Ok) {
            api_ = static_cast<SerialApi*>(iface);
            if (!api_ || !api_->initialized || !api_->write) {
                reset();
            }
        }
    }

    ~SerialLease() { reset(); }

    SerialLease(const SerialLease&) = delete;
    SerialLease& operator=(const SerialLease&) = delete;

    SerialLease(SerialLease&& other) noexcept
        : reg_(other.reg_), api_(other.api_), lease_(other.lease_), consumer_(other.consumer_) {
        other.reg_ = nullptr;
        other.api_ = nullptr;
        other.lease_ = 0;
        other.consumer_ = nullptr;
    }

    SerialLease& operator=(SerialLease&& other) noexcept {
        if (this != &other) {
            reset();
            reg_ = other.reg_;
            api_ = other.api_;
            lease_ = other.lease_;
            consumer_ = other.consumer_;
            other.reg_ = nullptr;
            other.api_ = nullptr;
            other.lease_ = 0;
            other.consumer_ = nullptr;
        }
        return *this;
    }

    explicit operator bool() const noexcept { return api_ != nullptr; }
    SerialApi* operator->() const noexcept { return api_; }
    SerialApi& operator*() const noexcept { return *api_; }

private:
    void reset() noexcept {
        if (reg_ && lease_ != 0 && consumer_) {
            reg_->release_lease(lease_, consumer_);
        }
        reg_ = nullptr;
        api_ = nullptr;
        lease_ = 0;
        consumer_ = nullptr;
    }

    kyte::kernel::modules::ManagedServiceRegistry* reg_ = nullptr;
    SerialApi* api_ = nullptr;
    kyte::kernel::modules::LeaseId lease_ = 0;
    const char* consumer_ = nullptr;
};

} // kyte::modules