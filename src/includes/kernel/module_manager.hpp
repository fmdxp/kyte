#pragma once

#include <kernel/module.hpp>

namespace kyte::kernel::modules {


    inline constexpr size_t kMaxModules     = 256;
    inline constexpr size_t kMaxServices    = 256;
    inline constexpr size_t kMaxLeases      = 1024;
    inline constexpr size_t kMaxDepsPerMod  = 32;



    // Sync and Loader Hooks

    struct LockOps {
        uintptr_t (*acquire_irq_save)() noexcept = nullptr;
        void (*release_irq_restore)(uintptr_t irq_state) noexcept = nullptr;
    };

    struct SymbolLookup {
        void* user_data = nullptr;
        void* (*resolve)(void* user_data, const char* symbol_name) noexcept = nullptr;
    };

    struct ElfImageView {
        const void* data = nullptr;
        size_t size = 0;
        const char* source_name = nullptr;
    };

    struct LoadedElfModule {
        const ModuleEntry* entry = nullptr;
        void* image_handle = nullptr;
        void (*unload)(void* image_handle, const ModuleContext& ctx) noexcept = nullptr;
    };

    class ModuleLoader {
    public: 
        virtual ~ModuleLoader() = default;

        virtual ModuleStatus load_elf(
            const ElfImageView& image,
            const ModuleContext& ctx,
            const SymbolLookup& symbols,
            LoadedElfModule& out_loaded) = 0;
        
            virtual ModuleStatus unload_elf(LoadedElfModule& loaded, const ModuleContext& ctx) = 0;
    };


    // Leases & Service Registry; Who holds what

    using LeaseId = uint64_t;

    struct ServiceLeaseInfo {
        LeaseId id = 0;
        ServiceId service {};
        const char* consumer = nullptr;
        const char* provider = nullptr;
    };

    class ManagedServiceRegistry final : public ServiceRegistry {
    public:
        ModuleStatus publish(ServiceId id, void* iface, const char* owner_name) override;
        ModuleStatus revoke(ServiceId id, const char* owner_name) override;
        void* query(ServiceId id) const override;

        // Lease-aware acquisition & release for safe HotUnloadable teardown.
        ModuleStatus acquire_lease(ServiceId id, const char* consumer_name, void*& out_iface, LeaseId& out_lease);
        ModuleStatus release_lease(LeaseId lease_id, const char* consumer_name);

        size_t lease_count_for_provider(const char* provider_name) const noexcept;
        size_t lease_count_for_consumer(const char* consumer_name) const noexcept;
        void revoke_all_by_owner(const char* owner_name, bool force);

    private:
        struct ServiceEntry {
            ServiceId id{};
            void* iface = nullptr;
            const char* owner = nullptr;
            uint32_t active_leases = 0;
            bool in_use = false;
        };

        struct LeaseEntry {
            LeaseId id = 0;
            ServiceId service{};
            const char* consumer = nullptr;
            const char* provider = nullptr;
            bool in_use = false;
        };

        ServiceEntry services_[kMaxServices]{};
        LeaseEntry leases_[kMaxLeases]{};
        LeaseId next_lease_id_ = 1;

        int find_service(ServiceId id) const noexcept;
        static bool str_eq(const char* a, const char* b) noexcept;
   };


    // Diagnostics & Dependency

    struct ModuleDiagnostics {
        const char* name = nullptr;
        ModuleState state = ModuleState::Unloaded;
        ModuleStatus last_error = ModuleStatus::Ok;
        uint32_t dep_refs = 0;
        uint32_t service_leases = 0;
        bool resolved = false;
        bool loaded_via_elf = false;
    };




    // Actual ModuleManager


    class KernelModuleManager final : public ModuleManager {
    public:
        using PanicHook = void(*)(const char* module_name, ModuleStatus reason);
        using LogHook   = void(*)(int level, const char* module_name, const char* msg);

        KernelModuleManager(const char* target_arch, ModuleContext base_ctx, LockOps lock = {}) noexcept;

        void set_loader(ModuleLoader* loader, SymbolLookup symbols = {}) noexcept;
        void set_panic_hook(PanicHook hook) noexcept { panic_hook_ = hook; }
        void set_log_hook(LogHook hook) noexcept { log_hook_ = hook; }

        // Registration & ELF loading
        ModuleStatus register_entry(const ModuleEntry& entry) override;
        ModuleStatus load_and_register_elf(const ElfImageView& image, const char** out_name = nullptr);
        ModuleStatus unload_module(const char* name, bool force = false);

        // Graph resolution & lifecycle
        ModuleStatus resolve_all() override;
        ModuleStatus init_all() override;
        ModuleStatus shutdown_all() override;

        ModuleStatus start_module(const char* name) override;
        ModuleStatus stop_module(const char* name) override;
        ModuleStatus stop_module_forced(const char* name);

        // Inspection
        const ModuleRecord* find(const char* name) const override;
        ModuleStatus get_diagnostics(const char* name, ModuleDiagnostics& out) const noexcept;
        size_t count() const noexcept { return count_; }
        size_t topo_order(const char** out_names, size_t max_names) const noexcept;

    private:
        enum class Color : uint8_t { White = 0, Gray = 1, Black = 2 };

        struct Slot {
            ModuleRecord record{};
            LoadedElfModule elf{};
            bool used = false;
            bool has_elf = false;
            bool resolved = false;
            uint32_t dep_refs = 0;
            size_t started_deps[kMaxDepsPerMod]{};
            size_t started_dep_count = 0;
        };

        struct ScopedLock {
            const LockOps& ops;
            uintptr_t state = 0;
            bool locked = false;

            explicit ScopedLock(const LockOps& o) noexcept : ops(o) {
                if (ops.acquire_irq_save) {
                    state = ops.acquire_irq_save();
                    locked = true;
                }
            }
            ~ScopedLock() {
                if (locked && ops.release_irq_restore) {
                    ops.release_irq_restore(state);
                }
            }
            ScopedLock(const ScopedLock&) = delete;
            ScopedLock& operator=(const ScopedLock&) = delete;
        };

        const char* target_arch_ = nullptr;
        ModuleContext ctx_ {};
        ManagedServiceRegistry owned_services_ {};
        ModuleLoader* loader_ = nullptr;
        SymbolLookup symbols_{};
        LockOps lock_{};
        PanicHook panic_hook_ = nullptr;
        LogHook log_hook_ = nullptr;

        Slot slots_[kMaxModules]{};
        size_t count_ = 0;

        size_t topo_[kMaxModules]{};
        size_t topo_count_ = 0;

        int find_index_unlocked(const char* name) const noexcept;
        ModuleStatus validate_descriptor(const ModuleDescriptor& desc) const noexcept;
        ModuleStatus validate_entry(const ModuleEntry& entry) const noexcept;

        ModuleStatus dfs_resolve(size_t idx, Color* colors, size_t depth);
        ModuleStatus start_tx(size_t idx, Color* colors, size_t depth);
        void rollback_started_deps(Slot& slot);

        ModuleStatus stop_unlocked(size_t idx, bool allow_essential, bool force_leases);
        void release_dep_refs_unlocked(size_t idx);
        void trigger_panic(const char* name, ModuleStatus reason) const noexcept;
        void log(int level, const char* name, const char* msg) const noexcept;

        static bool version_satisfies(ModuleVersion actual, ModuleVersion required) noexcept;
        static bool arch_matches(const char* expected, const char* actual) noexcept;
        static bool has_flag(ModuleFlags flags, ModuleFlags bit) noexcept;
    };
    
}   // kyte::kernel::modules