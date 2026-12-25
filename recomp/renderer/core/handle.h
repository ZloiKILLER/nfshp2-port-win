// Typed index handles: a TextureId cannot be passed where a MeshId is wanted.
#pragma once
#include <cstdint>
#include <functional>

namespace core {

template <class Tag>
struct Handle {
    static constexpr std::uint32_t kNone = 0xffffffffu;
    std::uint32_t index = kNone;

    constexpr bool valid() const { return index != kNone; }
    friend constexpr bool operator==(Handle, Handle) = default;
    friend constexpr auto operator<=>(Handle, Handle) = default;
};

} // namespace core

template <class Tag>
struct std::hash<core::Handle<Tag>> {
    std::size_t operator()(core::Handle<Tag> h) const noexcept { return std::hash<std::uint32_t>{}(h.index); }
};
