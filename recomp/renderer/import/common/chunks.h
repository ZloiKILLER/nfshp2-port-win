// The disc's files are chunks: an id, a size, then either bytes or chunks inside (the id's top bit).
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>

#include "core/bytes.h"
#include "core/math.h"
#include "core/name.h"
#include "core/result.h"

namespace disc {

struct Chunk {
    std::uint32_t id = 0;
    std::span<const std::byte> body;
    std::size_t place = 0;              // of the body in the file

    bool has_chunks() const { return (id & 0x80000000u) != 0; }
    // The body from the next multiple of `to` counted from the file's start: some loaders skip filler up to there.
    std::span<const std::byte> aligned(std::size_t to) const
    {
        const std::size_t skip = (to - place % to) % to;
        return skip <= body.size() ? body.subspan(skip) : std::span<const std::byte>{};
    }
};

// f(chunk) for each chunk side by side, not for those inside. False if the sizes do not add up: the rest was not read.
bool each_chunk(std::span<const std::byte> bytes, std::size_t place, const std::function<void(const Chunk &)> &f);
inline bool each_chunk(std::span<const std::byte> file, const std::function<void(const Chunk &)> &f) { return each_chunk(file, 0, f); }
inline bool each_chunk(const Chunk &parent, const std::function<void(const Chunk &)> &f) { return each_chunk(parent.body, parent.place, f); }

// Numbers of a record; past its end they read as zero, and `good` turns false for all that follows.
class Record {
public:
    explicit Record(std::span<const std::byte> bytes) : bytes_(bytes) {}

    template <class T>
    T at(std::size_t offset)
    {
        const std::optional<T> v = core::read_at<T>(bytes_, offset);
        good_ = good_ && v.has_value();
        return v.value_or(T{});
    }
    std::uint8_t u8(std::size_t o) { return at<std::uint8_t>(o); }
    std::int8_t s8(std::size_t o) { return at<std::int8_t>(o); }
    std::uint16_t u16(std::size_t o) { return at<std::uint16_t>(o); }
    std::int16_t s16(std::size_t o) { return at<std::int16_t>(o); }
    std::uint32_t u32(std::size_t o) { return at<std::uint32_t>(o); }
    std::int32_t s32(std::size_t o) { return at<std::int32_t>(o); }
    float f32(std::size_t o) { return at<float>(o); }
    core::NameHash hash(std::size_t o) { return {u32(o)}; }
    core::Vec3 vec3(std::size_t o) { return {f32(o), f32(o + 4), f32(o + 8)}; }
    core::Affine matrix(std::size_t o) { return {vec3(o), vec3(o + 16), vec3(o + 32), vec3(o + 48)}; }         // four rows of four
    std::string text(std::size_t o, std::size_t most);  // up to a zero

    std::size_t size() const { return bytes_.size(); }
    bool good() const { return good_; }

private:
    std::span<const std::byte> bytes_;
    bool good_ = true;
};

} // namespace disc
