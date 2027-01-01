// Huella rapida de un bloque de memoria (MurmurHash64A de a 8 bytes): las claves de
// las caches y saber si algo grande ha cambiado.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace cramion::core {

inline std::uint64_t hashBytes(const void* data, std::size_t size, std::uint64_t seed) {
    constexpr std::uint64_t m = 0xc6a4a7935bd1e995ULL;
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::uint64_t h = seed ^ (static_cast<std::uint64_t>(size) * m);
    for (; size >= 8; bytes += 8, size -= 8) {
        std::uint64_t k = 0;
        std::memcpy(&k, bytes, 8);
        k *= m;
        k ^= k >> 47;
        k *= m;
        h = (h ^ k) * m;
    }
    if (size > 0) {
        std::uint64_t k = 0;
        std::memcpy(&k, bytes, size);
        h = (h ^ k) * m;
    }
    h ^= h >> 47;
    h *= m;
    return h ^ (h >> 47);
}

}  // namespace cramion::core
