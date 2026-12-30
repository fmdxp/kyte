#include "kernel/module_manager.hpp"

namespace kyte::kernel::modules {

namespace {

    bool str_eq(const char* a, const char* b) noexcept {
        if (a == b) return true;
        if (!a || !b) return false;
        while (*a && (*a == *b)) {
            ++a;
            ++b;
        }
        return *a == *b;
    }

    bool same_service(ServiceId a, ServiceId b) noexcept {
        return a.version == b.version && str_eq(a.name, b.name);
    }

    } // <unnamed>



    // ManagedServiceRegistry

    int ManagedServiceRegistry::find_service(ServiceId id) const noexcept {
        if (!id.name) return -1;
        for (size_t i = 0; i < kMaxServices; ++i) {
            if (services_[i].in_use && same_service(services_[i].id, id)) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    bool ManagedServiceRegistry::str_eq(const char* a, const char* b) noexcept {
        return ::kyte::kernel::modules::str_eq(a, b);
    }

    ModuleStatus ManagedServiceRegistry::publish(ServiceId id, void* iface, const char* owner_name) {
        if (!id.name || !iface || !owner_name) return ModuleStatus::InvalidArg;
        if (find_service(id) >= 0) return ModuleStatus::AlreadyExists;

        for (size_t i = 0; i < kMaxServices; ++i) {
            if (!services_[i].in_use) {
                services_[i] = ServiceEntry{
                    .id = id,
                    .iface = iface,
                    .owner = owner_name,
                    .active_leases = 0,
                    .in_use = true,
                };
                return ModuleStatus::Ok;
            }
        }
        return ModuleStatus::Busy;
    }

    ModuleStatus ManagedServiceRegistry::revoke(ServiceId id, const char* owner_name) {
        if (!id.name || !owner_name) return ModuleStatus::InvalidArg;

        int idx = find_service(id);
        if (idx < 0) return ModuleStatus::NotFound;

        ServiceEntry& s = services_[idx];
        if (!str_eq(s.owner, owner_name)) return ModuleStatus::InvalidArg;
        if (s.active_leases > 0) return ModuleStatus::Busy;

        s = ServiceEntry{};
        return ModuleStatus::Ok;
    }

    void* ManagedServiceRegistry::query(ServiceId id) const {
        int idx = find_service(id);
        return (idx >= 0) ? services_[idx].iface : nullptr;
    }

    ModuleStatus ManagedServiceRegistry::acquire_lease(
        ServiceId id,
        const char* consumer_name,
        void*& out_iface,
        LeaseId& out_lease) {
        out_iface = nullptr;
        out_lease = 0;

        if (!id.name || !consumer_name) return ModuleStatus::InvalidArg;

        int s_idx = find_service(id);
        if (s_idx < 0) return ModuleStatus::NotFound;

        for (size_t i = 0; i < kMaxLeases; ++i) {
            if (!leases_[i].in_use) {
                LeaseId lid = next_lease_id_++;
                if (lid == 0) lid = next_lease_id_++;

                leases_[i] = LeaseEntry{
                    .id = lid,
                    .service = id,
                    .consumer = consumer_name,
                    .provider = services_[s_idx].owner,
                    .in_use = true,
                };
                services_[s_idx].active_leases += 1;
                out_iface = services_[s_idx].iface;
                out_lease = lid;
                return ModuleStatus::Ok;
            }
        }
        return ModuleStatus::Busy;
    }

    ModuleStatus ManagedServiceRegistry::release_lease(LeaseId lease_id, const char* consumer_name) {
        if (lease_id == 0 || !consumer_name) return ModuleStatus::InvalidArg;

        for (size_t i = 0; i < kMaxLeases; ++i) {
            LeaseEntry& l = leases_[i];
            if (!l.in_use || l.id != lease_id) continue;
            if (!str_eq(l.consumer, consumer_name)) return ModuleStatus::InvalidArg;

            int s_idx = find_service(l.service);
            if (s_idx >= 0 && services_[s_idx].active_leases > 0) {
                services_[s_idx].active_leases -= 1;
            }
            l = LeaseEntry{};
            return ModuleStatus::Ok;
        }
        return ModuleStatus::NotFound;
    }

    size_t ManagedServiceRegistry::lease_count_for_provider(const char* provider_name) const noexcept {
        if (!provider_name) return 0;
        size_t total = 0;
        for (size_t i = 0; i < kMaxLeases; ++i) {
            if (leases_[i].in_use && str_eq(leases_[i].provider, provider_name)) {
                ++total;
            }
        }
        return total;
    }

    size_t ManagedServiceRegistry::lease_count_for_consumer(const char* consumer_name) const noexcept {
        if (!consumer_name) return 0;
        size_t total = 0;
        for (size_t i = 0; i < kMaxLeases; ++i) {
            if (leases_[i].in_use && str_eq(leases_[i].consumer, consumer_name)) {
                ++total;
            }
        }
        return total;
    }

    void ManagedServiceRegistry::revoke_all_by_owner(const char* owner_name, bool force) {
        if (!owner_name) return;

        for (size_t i = 0; i < kMaxServices; ++i) {
            ServiceEntry& s = services_[i];
            if (!s.in_use || !str_eq(s.owner, owner_name)) continue;
            if (s.active_leases > 0 && !force) continue;

            if (force) {
                for (size_t j = 0; j < kMaxLeases; ++j) {
                    if (leases_[j].in_use && same_service(leases_[j].service, s.id)) {
                        leases_[j] = LeaseEntry{};
                    }
                }
            }
            s = ServiceEntry{};
        }
    }


    
    // KernelModuleManager

    KernelModuleManager::KernelModuleManager(
        const char* target_arch,
        ModuleContext base_ctx,
        LockOps lock) noexcept
        : target_arch_(target_arch), ctx_(base_ctx), lock_(lock) {
        if (!ctx_.services) {
            ctx_.services = &owned_services_;
        }
    }

    void KernelModuleManager::set_loader(ModuleLoader* loader, SymbolLookup symbols) noexcept {
        loader_ = loader;
        symbols_ = symbols;
    }

    bool KernelModuleManager::has_flag(ModuleFlags flags, ModuleFlags bit) noexcept {
        return (static_cast<uint32_t>(flags) & static_cast<uint32_t>(bit)) != 0;
    }

    bool KernelModuleManager::version_satisfies(ModuleVersion actual, ModuleVersion required) noexcept {
        if (actual.major != required.major) return actual.major > required.major;
        if (actual.minor != required.minor) return actual.minor > required.minor;
        return static_cast<unsigned char>(actual.patch) >= static_cast<unsigned char>(required.patch);
    }

    bool KernelModuleManager::arch_matches(const char* expected, const char* actual) noexcept {
        if (!actual || actual[0] == '\0' || str_eq(actual, "any")) return true;
        if (!expected) return false;
        return str_eq(expected, actual);
    }

    int KernelModuleManager::find_index_unlocked(const char* name) const noexcept {
        if (!name) return -1;
        for (size_t i = 0; i < count_; ++i) {
            const Slot& s = slots_[i];
            if (s.used && s.record.entry && s.record.entry->descriptor &&
                str_eq(s.record.entry->descriptor->name, name)) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    ModuleStatus KernelModuleManager::validate_descriptor(const ModuleDescriptor& desc) const noexcept {
        if (!desc.name || desc.name[0] == '\0') return ModuleStatus::InvalidArg;
        if (desc.abi_version != kModuleAbiVersion) return ModuleStatus::AbiMismatch;
        if (!arch_matches(target_arch_, desc.arch)) return ModuleStatus::ArchMismatch;
        if (desc.dep_count > kMaxDepsPerMod) return ModuleStatus::InvalidArg;
        if (desc.dep_count > 0 && !desc.deps) return ModuleStatus::InvalidArg;

        for (size_t i = 0; i < desc.dep_count; ++i) {
            if (!desc.deps[i].name || desc.deps[i].name[0] == '\0') {
                return ModuleStatus::InvalidArg;
            }
        }
        return ModuleStatus::Ok;
    }

    ModuleStatus KernelModuleManager::validate_entry(const ModuleEntry& entry) const noexcept {
        if (!entry.descriptor || !entry.create) return ModuleStatus::InvalidArg;
        return validate_descriptor(*entry.descriptor);
    }

    void KernelModuleManager::trigger_panic(const char* name, ModuleStatus reason) const noexcept {
        if (panic_hook_) panic_hook_(name, reason);
    }

    void KernelModuleManager::log(int level, const char* name, const char* msg) const noexcept {
        if (log_hook_) log_hook_(level, name, msg);
    }

    ModuleStatus KernelModuleManager::register_entry(const ModuleEntry& entry) {
        ScopedLock guard(lock_);

        ModuleStatus st = validate_entry(entry);
        if (st != ModuleStatus::Ok) return st;

        const char* name = entry.descriptor->name;
        if (find_index_unlocked(name) >= 0) return ModuleStatus::AlreadyExists;
        if (count_ >= kMaxModules) return ModuleStatus::Busy;

        Slot& slot = slots_[count_++];
        slot = Slot{};
        slot.used = true;
        slot.record = ModuleRecord{
            .entry = &entry,
            .instance = nullptr,
            .state = ModuleState::Registered,
            .last_error = ModuleStatus::Ok,
            .ref_count = 0,
        };
        log(1, name, "registered");
        return ModuleStatus::Ok;
    }

    ModuleStatus KernelModuleManager::load_and_register_elf(const ElfImageView& image, const char** out_name) {
        if (out_name) *out_name = nullptr;
        if (!loader_ || !image.data || image.size == 0) return ModuleStatus::InvalidArg;

        LoadedElfModule loaded{};
        ModuleStatus st = loader_->load_elf(image, ctx_, symbols_, loaded);
        if (st != ModuleStatus::Ok) return st;

        if (!loaded.entry) {
            if (loaded.unload) loaded.unload(loaded.image_handle, ctx_);
            return ModuleStatus::InvalidArg;
        }

        ScopedLock guard(lock_);
        st = validate_entry(*loaded.entry);
        if (st != ModuleStatus::Ok) {
            if (loaded.unload) loaded.unload(loaded.image_handle, ctx_);
            return st;
        }

        const char* name = loaded.entry->descriptor->name;
        if (find_index_unlocked(name) >= 0) {
            if (loaded.unload) loaded.unload(loaded.image_handle, ctx_);
            return ModuleStatus::AlreadyExists;
        }
        if (count_ >= kMaxModules) {
            if (loaded.unload) loaded.unload(loaded.image_handle, ctx_);
            return ModuleStatus::Busy;
        }

        Slot& slot = slots_[count_++];
        slot = Slot{};
        slot.used = true;
        slot.has_elf = true;
        slot.elf = loaded;
        slot.record = ModuleRecord{
            .entry = loaded.entry,
            .instance = nullptr,
            .state = ModuleState::Registered,
            .last_error = ModuleStatus::Ok,
            .ref_count = 0,
        };
        if (out_name) *out_name = name;
        log(1, name, "ELF loaded and registered");
        return ModuleStatus::Ok;
    }

    ModuleStatus KernelModuleManager::dfs_resolve(size_t idx, Color* colors, size_t depth) {
        if (depth > kMaxModules) return ModuleStatus::DependencyCycle;
        if (colors[idx] == Color::Gray)  return ModuleStatus::DependencyCycle;
        if (colors[idx] == Color::Black) return ModuleStatus::Ok;

        colors[idx] = Color::Gray;
        Slot& slot = slots_[idx];
        const ModuleDescriptor& desc = *slot.record.entry->descriptor;

        for (size_t i = 0; i < desc.dep_count; ++i) {
            const ModuleDependency& dep = desc.deps[i];
            int dep_idx = find_index_unlocked(dep.name);

            if (dep_idx < 0) {
                if (dep.kind == DependencyKind::Required) {
                    slot.resolved = false;
                    slot.record.state = ModuleState::Failed;
                    slot.record.last_error = ModuleStatus::DependencyMissing;
                    colors[idx] = Color::White;
                    return ModuleStatus::DependencyMissing;
                }
                continue;
            }

            const ModuleDescriptor& dep_desc = *slots_[dep_idx].record.entry->descriptor;
            if (!version_satisfies(dep_desc.version, dep.min_version)) {
                if (dep.kind == DependencyKind::Required) {
                    slot.resolved = false;
                    slot.record.state = ModuleState::Failed;
                    slot.record.last_error = ModuleStatus::AbiMismatch;
                    colors[idx] = Color::White;
                    return ModuleStatus::AbiMismatch;
                }
                continue;
            }

            ModuleStatus st = dfs_resolve(static_cast<size_t>(dep_idx), colors, depth + 1);
            if (st != ModuleStatus::Ok) {
                if (st == ModuleStatus::DependencyCycle || dep.kind == DependencyKind::Required) {
                    slot.resolved = false;
                    slot.record.state = ModuleState::Failed;
                    slot.record.last_error = st;
                    colors[idx] = Color::White;
                    return st;
                }
            }
        }

        colors[idx] = Color::Black;
        slot.resolved = true;
        if (slot.record.state == ModuleState::Registered) {
            slot.record.state = ModuleState::Resolved;
        }
        if (topo_count_ < kMaxModules) {
            topo_[topo_count_++] = idx;
        }
        return ModuleStatus::Ok;
    }

    ModuleStatus KernelModuleManager::resolve_all() {
        ScopedLock guard(lock_);

        Color colors[kMaxModules]{};
        topo_count_ = 0;
        for (size_t i = 0; i < count_; ++i) {
            slots_[i].resolved = false;
        }

        ModuleStatus first_err = ModuleStatus::Ok;
        for (size_t i = 0; i < count_; ++i) {
            if (!slots_[i].used || colors[i] != Color::White) continue;

            ModuleStatus st = dfs_resolve(i, colors, 0);
            if (st != ModuleStatus::Ok) {
                if (first_err == ModuleStatus::Ok) first_err = st;
                const ModuleDescriptor& desc = *slots_[i].record.entry->descriptor;
                if (has_flag(desc.flags, ModuleFlags::Essential)) {
                    trigger_panic(desc.name, st);
                    return st;
                }
            }
        }
        return first_err;
    }

    void KernelModuleManager::rollback_started_deps(Slot& slot) {
        for (size_t i = slot.started_dep_count; i > 0; --i) {
            size_t dep_idx = slot.started_deps[i - 1];
            Slot& dep_slot = slots_[dep_idx];
            if (dep_slot.dep_refs > 0) dep_slot.dep_refs -= 1;
            if (dep_slot.record.ref_count > 0) dep_slot.record.ref_count -= 1;

            const ModuleDescriptor& dep_desc = *dep_slot.record.entry->descriptor;
            if (dep_slot.dep_refs == 0 && dep_slot.record.ref_count == 0 &&
                !has_flag(dep_desc.flags, ModuleFlags::Essential)) {
                stop_unlocked(dep_idx, /*allow_essential=*/false, /*force_leases=*/false);
            }
        }
        slot.started_dep_count = 0;
    }

    ModuleStatus KernelModuleManager::start_tx(size_t idx, Color* colors, size_t depth) {
        if (depth > kMaxModules) return ModuleStatus::DependencyCycle;

        Slot& slot = slots_[idx];
        ModuleRecord& rec = slot.record;
        const ModuleEntry& entry = *rec.entry;
        const ModuleDescriptor& desc = *entry.descriptor;

        if (rec.state == ModuleState::Active) return ModuleStatus::Ok;
        if (colors[idx] == Color::Gray) return ModuleStatus::DependencyCycle;

        colors[idx] = Color::Gray;
        slot.started_dep_count = 0;

        for (size_t i = 0; i < desc.dep_count; ++i) {
            const ModuleDependency& dep = desc.deps[i];
            int dep_idx = find_index_unlocked(dep.name);

            if (dep_idx < 0) {
                if (dep.kind == DependencyKind::Required) {
                    rec.state = ModuleState::Failed;
                    rec.last_error = ModuleStatus::DependencyMissing;
                    colors[idx] = Color::White;
                    return ModuleStatus::DependencyMissing;
                }
                continue;
            }

            const ModuleDescriptor& dep_desc = *slots_[dep_idx].record.entry->descriptor;
            if (!version_satisfies(dep_desc.version, dep.min_version)) {
                if (dep.kind == DependencyKind::Required) {
                    rec.state = ModuleState::Failed;
                    rec.last_error = ModuleStatus::AbiMismatch;
                    colors[idx] = Color::White;
                    return ModuleStatus::AbiMismatch;
                }
                continue;
            }

            ModuleStatus dep_st = start_tx(static_cast<size_t>(dep_idx), colors, depth + 1);
            if (dep_st != ModuleStatus::Ok) {
                if (dep.kind == DependencyKind::Required || dep_st == ModuleStatus::DependencyCycle) {
                    rollback_started_deps(slot);
                    rec.state = ModuleState::Failed;
                    rec.last_error = dep_st;
                    colors[idx] = Color::White;
                    return dep_st;
                }
                continue;
            }

            slots_[dep_idx].dep_refs += 1;
            slots_[dep_idx].record.ref_count += 1;
            slot.started_deps[slot.started_dep_count++] = static_cast<size_t>(dep_idx);
        }

        rec.state = ModuleState::Initializing;
        if (!rec.instance) {
            rec.instance = entry.create(ctx_);
            if (!rec.instance) {
                rollback_started_deps(slot);
                rec.state = ModuleState::Failed;
                rec.last_error = ModuleStatus::InitFailed;
                colors[idx] = Color::White;
                return ModuleStatus::InitFailed;
            }
        }

        ModuleStatus st = rec.instance->probe(ctx_);
        if (st != ModuleStatus::Ok) {
            if (entry.destroy) entry.destroy(rec.instance, ctx_);
            rec.instance = nullptr;
            rollback_started_deps(slot);
            rec.state = ModuleState::Failed;
            rec.last_error = st;
            colors[idx] = Color::White;
            return st;
        }

        st = rec.instance->init(ctx_);
        if (st != ModuleStatus::Ok) {
            owned_services_.revoke_all_by_owner(desc.name, /*force=*/true);
            if (entry.destroy) entry.destroy(rec.instance, ctx_);
            rec.instance = nullptr;
            rollback_started_deps(slot);
            rec.state = ModuleState::Failed;
            rec.last_error = st;
            colors[idx] = Color::White;
            return st;
        }

        rec.state = ModuleState::Active;
        rec.last_error = ModuleStatus::Ok;
        colors[idx] = Color::Black;
        log(1, desc.name, "active");
        return ModuleStatus::Ok;
    }

    ModuleStatus KernelModuleManager::start_module(const char* name) {
        ScopedLock guard(lock_);

        int idx = find_index_unlocked(name);
        if (idx < 0) return ModuleStatus::NotFound;

        Color colors[kMaxModules]{};
        ModuleStatus st = start_tx(static_cast<size_t>(idx), colors, 0);
        if (st != ModuleStatus::Ok) {
            const ModuleDescriptor& desc = *slots_[idx].record.entry->descriptor;
            if (has_flag(desc.flags, ModuleFlags::Essential)) {
                trigger_panic(desc.name, st);
            }
        }
        return st;
    }

    ModuleStatus KernelModuleManager::init_all() {
        ModuleStatus res = resolve_all();
        if (res != ModuleStatus::Ok && topo_count_ == 0) return res;

        ModuleStatus first_err = res;
        for (size_t i = 0; i < topo_count_; ++i) {
            size_t idx = topo_[i];
            Slot& slot = slots_[idx];
            const ModuleDescriptor& desc = *slot.record.entry->descriptor;

            if (!slot.resolved || slot.record.state == ModuleState::Failed) continue;
            if (slot.record.state == ModuleState::Active) continue;

            ModuleStatus st = start_module(desc.name);
            if (st != ModuleStatus::Ok) {
                if (first_err == ModuleStatus::Ok) first_err = st;
                if (has_flag(desc.flags, ModuleFlags::Essential)) {
                    trigger_panic(desc.name, st);
                    return st;
                }
            }
        }
        return first_err;
    }

    void KernelModuleManager::release_dep_refs_unlocked(size_t idx) {
        Slot& slot = slots_[idx];
        for (size_t i = 0; i < slot.started_dep_count; ++i) {
            size_t dep_idx = slot.started_deps[i];
            if (slots_[dep_idx].dep_refs > 0) slots_[dep_idx].dep_refs -= 1;
            if (slots_[dep_idx].record.ref_count > 0) slots_[dep_idx].record.ref_count -= 1;
        }
        slot.started_dep_count = 0;
    }

    ModuleStatus KernelModuleManager::stop_unlocked(size_t idx, bool allow_essential, bool force_leases) {
        Slot& slot = slots_[idx];
        ModuleRecord& rec = slot.record;
        const ModuleEntry& entry = *rec.entry;
        const ModuleDescriptor& desc = *entry.descriptor;

        if (rec.state != ModuleState::Active) return ModuleStatus::Ok;

        if (!allow_essential && has_flag(desc.flags, ModuleFlags::Essential)) {
            trigger_panic(desc.name, ModuleStatus::Busy);
            return ModuleStatus::Busy;
        }

        if (!force_leases) {
            if (slot.dep_refs > 0 || rec.ref_count > 0) return ModuleStatus::Busy;
            if (owned_services_.lease_count_for_provider(desc.name) > 0) return ModuleStatus::Busy;
        }

        rec.state = ModuleState::Stopping;
        ModuleStatus st = rec.instance ? rec.instance->shutdown(ctx_) : ModuleStatus::Ok;
        if (st != ModuleStatus::Ok && !force_leases) {
            rec.state = ModuleState::Active;
            rec.last_error = st;
            return st;
        }

        owned_services_.revoke_all_by_owner(desc.name, /*force=*/force_leases);
        release_dep_refs_unlocked(idx);

        if (rec.instance && entry.destroy) {
            entry.destroy(rec.instance, ctx_);
        }
        rec.instance = nullptr;
        rec.state = ModuleState::Registered;
        rec.last_error = ModuleStatus::Ok;
        log(1, desc.name, "stopped");
        return ModuleStatus::Ok;
    }

    ModuleStatus KernelModuleManager::stop_module(const char* name) {
        ScopedLock guard(lock_);
        int idx = find_index_unlocked(name);
        if (idx < 0) return ModuleStatus::NotFound;

        const ModuleDescriptor& desc = *slots_[idx].record.entry->descriptor;
        if (!has_flag(desc.flags, ModuleFlags::HotUnloadable)) return ModuleStatus::Unsupported;
        return stop_unlocked(static_cast<size_t>(idx), /*allow_essential=*/false, /*force_leases=*/false);
    }

    ModuleStatus KernelModuleManager::stop_module_forced(const char* name) {
        ScopedLock guard(lock_);
        int idx = find_index_unlocked(name);
        if (idx < 0) return ModuleStatus::NotFound;
        return stop_unlocked(static_cast<size_t>(idx), /*allow_essential=*/true, /*force_leases=*/true);
    }

    ModuleStatus KernelModuleManager::unload_module(const char* name, bool force) {
        ScopedLock guard(lock_);
        int idx = find_index_unlocked(name);
        if (idx < 0) return ModuleStatus::NotFound;

        Slot& slot = slots_[idx];
        const ModuleDescriptor& desc = *slot.record.entry->descriptor;

        if (!force && !has_flag(desc.flags, ModuleFlags::HotUnloadable)) {
            return ModuleStatus::Unsupported;
        }
        if (slot.record.state == ModuleState::Active) {
            ModuleStatus st = stop_unlocked(static_cast<size_t>(idx), /*allow_essential=*/force, /*force_leases=*/force);
            if (st != ModuleStatus::Ok && !force) return st;
        }

        if (slot.has_elf && slot.elf.unload) {
            slot.elf.unload(slot.elf.image_handle, ctx_);
        }

        slot = Slot{};
        log(1, name, "unloaded");
        return ModuleStatus::Ok;
    }

    ModuleStatus KernelModuleManager::shutdown_all() {
        ScopedLock guard(lock_);
        ModuleStatus first_err = ModuleStatus::Ok;

        for (size_t i = topo_count_; i > 0; --i) {
            ModuleStatus st = stop_unlocked(topo_[i - 1], /*allow_essential=*/true, /*force_leases=*/true);
            if (st != ModuleStatus::Ok && first_err == ModuleStatus::Ok) first_err = st;
        }

        for (size_t i = 0; i < count_; ++i) {
            if (slots_[i].used && slots_[i].record.state == ModuleState::Active) {
                ModuleStatus st = stop_unlocked(i, /*allow_essential=*/true, /*force_leases=*/true);
                if (st != ModuleStatus::Ok && first_err == ModuleStatus::Ok) first_err = st;
            }
        }
        return first_err;
    }

    const ModuleRecord* KernelModuleManager::find(const char* name) const {
        ScopedLock guard(lock_);
        int idx = find_index_unlocked(name);
        return (idx >= 0) ? &slots_[idx].record : nullptr;
    }

    ModuleStatus KernelModuleManager::get_diagnostics(const char* name, ModuleDiagnostics& out) const noexcept {
        ScopedLock guard(lock_);
        int idx = find_index_unlocked(name);
        if (idx < 0) return ModuleStatus::NotFound;

        const Slot& s = slots_[idx];
        const ModuleDescriptor& d = *s.record.entry->descriptor;
        out = ModuleDiagnostics{
            .name = d.name,
            .state = s.record.state,
            .last_error = s.record.last_error,
            .dep_refs = s.dep_refs,
            .service_leases = static_cast<uint32_t>(owned_services_.lease_count_for_provider(d.name)),
            .resolved = s.resolved,
            .loaded_via_elf = s.has_elf,
        };
        return ModuleStatus::Ok;
    }

    size_t KernelModuleManager::topo_order(const char** out_names, size_t max_names) const noexcept {
        ScopedLock guard(lock_);
        size_t n = (topo_count_ < max_names) ? topo_count_ : max_names;
        for (size_t i = 0; i < n; ++i) {
            out_names[i] = slots_[topo_[i]].record.entry->descriptor->name;
        }
        return n;
    }

} // kyte::kernel::modules