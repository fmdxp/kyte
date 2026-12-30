#pragma once
#include <stddef.h>

// I'm note sure if I should rename this file to "string" since it's the libc name; -dany

extern "C" void *memcpy(void *__restrict dest, const void *__restrict src, size_t n);
extern "C" void *memset(void *s, int c, size_t n);
extern "C" void *memmove(void *dest, const void *src, size_t n);
extern "C" int   memcmp(const void *s1, const void *s2, size_t n);

// Halt and catch fire function.
[[noreturn]] inline void hcf(void) {
    for (;;) asm ("hlt");
}