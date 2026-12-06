#include <cstdint>
#include <type_traits>

extern "C" std::uint32_t camstream_c11_linkage_probe(void);

static_assert(std::is_same_v<decltype(camstream_c11_linkage_probe()), std::uint32_t>);

int main()
{
    return camstream_c11_linkage_probe() == UINT32_C(0xC11) ? 0 : 1;
}
