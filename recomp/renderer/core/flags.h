// Bit sets out of an enum class: struct Flags<Kind>. FLAG_ENUM(Kind) lets two kinds be joined with |.
#pragma once
#include <type_traits>

namespace core {

template <class E>
struct Flags {
    using Bits = std::underlying_type_t<E>;
    Bits bits = 0;

    constexpr Flags() = default;
    constexpr Flags(E e) : bits(static_cast<Bits>(e)) {}
    constexpr bool has(E e) const { return (bits & static_cast<Bits>(e)) != 0; }
    constexpr Flags &set(E e, bool on = true)
    {
        bits = static_cast<Bits>(on ? bits | static_cast<Bits>(e) : bits & ~static_cast<Bits>(e));
        return *this;
    }
    friend constexpr Flags operator|(Flags a, Flags b)
    {
        Flags r;
        r.bits = static_cast<Bits>(a.bits | b.bits);
        return r;
    }
    friend constexpr bool operator==(Flags, Flags) = default;
};

} // namespace core

#define FLAG_ENUM(Kind) \
    constexpr ::core::Flags<Kind> operator|(Kind a, Kind b) { return ::core::Flags<Kind>(a) | ::core::Flags<Kind>(b); }
