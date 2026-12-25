// Plain values in and out of byte ranges, checked. Files and mapped GPU memory are read and written through these, never by casting a
// pointer into the middle of a block.
#pragma once
#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>

namespace core {

template <class T>
std::optional<T> read_at(std::span<const std::byte> from, std::size_t at)
{
    static_assert(std::is_trivially_copyable_v<T>);
    if (at > from.size() || sizeof(T) > from.size() - at) return std::nullopt;
    T value;
    std::memcpy(&value, from.data() + at, sizeof(T));
    return value;
}

template <class T>
bool write_at(std::span<std::byte> to, std::size_t at, const T &value)
{
    static_assert(std::is_trivially_copyable_v<T>);
    if (at > to.size() || sizeof(T) > to.size() - at) return false;
    std::memcpy(to.data() + at, &value, sizeof(T));
    return true;
}

template <class T>
bool write_all(std::span<std::byte> to, std::size_t at, std::span<const T> values)
{
    static_assert(std::is_trivially_copyable_v<T>);
    if (at > to.size() || values.size_bytes() > to.size() - at) return false;
    if (!values.empty()) std::memcpy(to.data() + at, values.data(), values.size_bytes());
    return true;
}

} // namespace core
