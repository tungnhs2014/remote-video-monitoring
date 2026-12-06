#include <stdint.h>

_Static_assert(sizeof(uint32_t) == 4, "C11/C++17 linkage requires a 32-bit uint32_t");

uint32_t camstream_c11_linkage_probe(void)
{
    return UINT32_C(0xC11);
}
