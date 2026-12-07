#include "azri/hash.hpp"

#include <cstddef>

namespace azri {

std::uint64_t fnv1a64(std::string_view bytes) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const char byte : bytes) {
        hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(byte));
        hash *= 1099511628211ULL;
    }
    return hash;
}

std::string hash16(std::string_view bytes) {
    static constexpr char digits[] = "0123456789abcdef";
    std::uint64_t value = fnv1a64(bytes);
    std::string text(16, '0');
    for (std::size_t position = text.size(); position > 0; --position) {
        text[position - 1] = digits[value & 0xFU];
        value >>= 4;
    }
    return text;
}

}  // namespace azri
