#include <kernel/memory.hpp>
#include <stdint.h>

extern "C" void* memcpy(void* __restrict dest, const void* __restrict src, size_t n) {
    uint8_t* pdest = static_cast<uint8_t*>(dest);
    const uint8_t* psrc = static_cast<const uint8_t*>(src);

    for (size_t i = 0; i < n; i++) {
        pdest[i] = psrc[i];
    }

    return dest;
}

extern "C" void* memset(void* s, int c, size_t n) {
    uint8_t* p = static_cast<uint8_t*>(s);

    for (size_t i = 0; i < n; i++) {
        p[i] = (uint8_t)c;
    }

    return s;
}

extern "C" void* memmove(void* dest, const void* src, size_t n) {
    uint8_t *pdest = static_cast<uint8_t*>(dest);
    const uint8_t *psrc = static_cast<const uint8_t*>(src);

    if ((reinterpret_cast<uintptr_t>(src) > reinterpret_cast<uintptr_t>(dest))) {
        for (size_t i = 0; i < n; i++) {
            pdest[i] = psrc[i];
        }
    } else if ((uintptr_t)src < (uintptr_t)dest) {
        for (size_t i = n; i > 0; i--) {
            pdest[i-1] = psrc[i-1];
        }
    }

    return dest;
}


extern "C" int memcmp(const void* s1, const void* s2, size_t n) {
    const uint8_t* p1 = static_cast<const uint8_t*>(s1);
    const uint8_t* p2 = static_cast<const uint8_t*>(s2);

    for (size_t i = 0; i < n; i++) {
        if (p1[i] != p2[i]) {
            return p1[i] < p2[i] ? -1 : 1;
        }
    }

    return 0;

}