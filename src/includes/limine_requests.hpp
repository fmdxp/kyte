#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include <limine.h>


// --- Limine Requests ---
// Note: Make them volatile so the complier won't optimize 'em

// Set Limine's revision to 6 as it is recommended;

__attribute__((used, section(".limine_requests")))
static volatile uint64_t limine_base_rev[] = LIMINE_BASE_REVISION(6);


__attribute__((used, section(".limine_requests")))
static volatile struct limine_framebuffer_request
framebuffer_req = {
    .id = LIMINE_FRAMEBUFFER_REQUEST_ID,
    .revision = 0,
    .response = nullptr     // For C++ warning removal
};


// Start and End markers for the requests

__attribute__((used, section(".limine_requests_start")))
static volatile uint64_t limine_requests_start_marker[] = LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests_end")))
static volatile uint64_t limine_requests_end_marker[] = LIMINE_REQUESTS_END_MARKER;



