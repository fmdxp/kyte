#pragma once

#include <stddef.h>
#include <stdint.h>


// We're making a namespace to separate kernel components

namespace kyte::kernel::modules {


    // AI Assisted code here; I'm sorry

    inline constexpr uint32_t kModuleAbiVersion = 1;

    enum class ModuleStatus : int32_t {

        Ok                  = 0,
        InvalidArg          = -1,
        NotFound            = -2,
        AlreadyExists       = -3,
        DependencyMissing   = -4,
        DependencyCycle     = -5,
        AbiMismatch         = -6,
        ArchMismatch        = -7,
        Busy                = -8,
        InitFailed          = -9,
        Unsupported         = -10,

    };

    enum class ModuleState : uint8_t {
        Unloaded = 0,
        Registered,
        Resolved,
        Initializing,
        Active,
        Stopping,
        Failed,
    };

    enum class ModuleFlags : uint32_t {
        None            = 0,
        BuiltIn         = 1u << 0,      // Linked directly into the kernel binary: no symbol loading
        Essential       = 1u << 1,      // The Kernel will panic if init fails or unloads
        HotUnloadable   = 1u << 2,      // Can be unloaded with shutdown();
        CoreService     = 1u << 3,      // Base Services that aren't essential to the kernel but are used or useful, eg: logging, serial
    };

    constexpr ModuleFlags operator|(ModuleFlags a, ModuleFlags b) {
        return static_cast<ModuleFlags>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
    }

    constexpr ModuleFlags operator&(ModuleFlags a, ModuleFlags b) {
        return static_cast<ModuleFlags>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
    }




    // Metadata


    struct ModuleVersion {
        uint16_t major = 0;
        uint16_t minor = 0;
        char    patch  = '\0';      // '\0' = none ("1.0"), 'a' .. 'z' = suffix ("1.0a"); Explained in the docs
        
        constexpr bool operator==(const ModuleVersion&) const = default;

        constexpr bool operator<(const ModuleVersion& other) const noexcept {
            if (major != other.major) return major < other.major;
            if (minor != other.minor) return minor < other.minor;
            return patch < other.patch;
        }

        constexpr bool operator>=(const ModuleVersion& other) const noexcept {
            return !(*this < other);
        }
   
    };


    enum class DependencyKind : uint8_t {
        Required = 0,
        Optional = 1,
    };

    struct ModuleDependency {
        const char* name = nullptr;
        ModuleVersion min_version {};
        DependencyKind kind = DependencyKind::Required;
    };

    struct ModuleDescriptor {
        uint32_t abi_version = kModuleAbiVersion;
        const char* name = nullptr;
        const char* arch = nullptr;     // "x86_64", "any", ...
        ModuleVersion version {};
        ModuleFlags flags = ModuleFlags::None;

        const ModuleDependency* deps = nullptr;
        size_t dep_count = 0;
    };


    // Interface / Service

    struct ServiceId {
        const char* name = nullptr;
        uint32_t version = 0;
    };

    class ServiceRegistry {
    public: 
        virtual ~ServiceRegistry() = default;

        virtual ModuleStatus publish(ServiceId id, void* iface, const char* owner_name) = 0;
        virtual ModuleStatus revoke(ServiceId id, const char* owner_name) = 0;
        virtual void* query(ServiceId id) const = 0;

    };


    // Kernel Context to Modules

    struct ModuleContext {
        ServiceRegistry* services = nullptr;
        void* platform_data = nullptr;
    };


    // Base Module Contract/Class

    class Module {
    public:
        virtual ~Module() = default;

        virtual const ModuleDescriptor& descriptor() const noexcept = 0;


        // An optional early hardware presence check before allocating resources.
        virtual ModuleStatus probe(const ModuleContext& ctx) {
            static_cast<void>(ctx);
            return ModuleStatus::Ok;
        }


        // Bring up subsystems, register IRQs and devices, publish services.
        virtual ModuleStatus init(const ModuleContext& ctx) = 0;

        // Tear down in reverse dependency order; return Busy is refs remain.
        virtual ModuleStatus shutdown(const ModuleContext& ctx) = 0;

        // An optional, direct, interface lookup (alternative to ServiceRegistry).
        virtual void* query_interface(ServiceId id) {
            static_cast<void>(id);
            return nullptr;
        }

        void* operator new(size_t, void* p) noexcept { return p; }
    };


    // Entry / Factory Hooks (Static &| Loadable Modules)

    // I'm really stupid... -dany
    using ModuleCreateFn  = Module* (*)(const ModuleContext& ctx);
    using ModuleDestroyFn = void (*)(Module* instance, const ModuleContext& ctx);


    struct ModuleEntry {
        const ModuleDescriptor* descriptor = nullptr;
        ModuleCreateFn create = nullptr;
        ModuleDestroyFn destroy = nullptr;
    };


    // Registry & Manager Contracts

    struct ModuleRecord {
        const ModuleEntry* entry = nullptr;
        Module* instance = nullptr;
        ModuleState state = ModuleState::Unloaded;
        ModuleStatus last_error = ModuleStatus::Ok;
        uint32_t ref_count = 0;
    };

    class ModuleManager {
    public:
        virtual ~ModuleManager() = default;
        
        virtual ModuleStatus register_entry(const ModuleEntry& entry) = 0;
        virtual ModuleStatus resolve_all() = 0;
        virtual ModuleStatus init_all() = 0;
        virtual ModuleStatus shutdown_all() = 0;

        virtual ModuleStatus start_module(const char* name) = 0;
        virtual ModuleStatus stop_module(const char* name) = 0;

        virtual const ModuleRecord* find(const char* name) const = 0;
    };

}   // kyte::kernel::modules