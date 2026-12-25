// The hash the game's data uses to name things (textures, models, markers): h = h * 33 + c, from all ones.
#pragma once
#include <cstdint>
#include <functional>
#include <string_view>

namespace core {

struct NameHash {
    std::uint32_t value = 0;            // 0: no name

    constexpr bool valid() const { return value != 0; }
    friend constexpr bool operator==(NameHash, NameHash) = default;
    friend constexpr auto operator<=>(NameHash, NameHash) = default;
};

// The data's names are upper case; the text is hashed as given.
constexpr NameHash name_hash(std::string_view text)
{
    std::uint32_t h = 0xffffffffu;
    for (char c : text) h = h * 33u + static_cast<unsigned char>(c);
    return {h};
}

} // namespace core

template <>
struct std::hash<core::NameHash> {
    std::size_t operator()(core::NameHash h) const noexcept { return h.value; }
};
