#include <limine_requests.hpp>

#include <kernel/memory.hpp>
#include <kernel/module.hpp>
#include <kernel/module_manager.hpp>

#include <drivers/serial_api.hpp>

// #include <kernel/tty.h> // TODO

// #include <stdio.h>  // TODO



extern "C" const kyte::kernel::modules::ModuleEntry g_serial_module_entry;

namespace {

    // It should panic instead, but we don't have a panic function yet.
    
    void on_essential_fail(const char* mod_name, kyte::kernel::modules::ModuleStatus reason) {
        (void)mod_name;
        (void)reason;
        for (;;) {
            asm volatile("cli; hlt");
        }
    }

} // <unnamed>





extern "C" void kernel_main(void) {

    // This is x86_64 code that should reside in the arch/ dir instead;
    // but since this is a mainly x86 project, I'll deal with this later

    if (LIMINE_BASE_REVISION_SUPPORTED(limine_base_rev) == false) hcf();
    if (framebuffer_req.response == NULL 
        || framebuffer_req.response->framebuffer_count < 1) hcf();
    
    // ---
    

    using namespace kyte::kernel::modules;

    static ManagedServiceRegistry services;
    static ModuleContext ctx{ .services = &services };
    static KernelModuleManager mgr("x86_64", ctx);
    mgr.set_panic_hook(&on_essential_fail);

    mgr.register_entry(g_serial_module_entry);

    if (mgr.resolve_all() != ModuleStatus::Ok)
        on_essential_fail("resolve_all", ModuleStatus::DependencyMissing);

    if (mgr.init_all() != ModuleStatus::Ok)
        on_essential_fail("init_all", ModuleStatus::InitFailed);

    if (kyte::modules::SerialLease serial{ services, "kernel_main" }) 
        serial->write("[kyte] serial_uart online\n");


    // We're done, just hang...
    hcf();
}