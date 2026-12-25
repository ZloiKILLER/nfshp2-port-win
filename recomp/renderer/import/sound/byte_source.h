// The bytes of one stream in the order they are played, wherever in a file they lie.
#pragma once
#include <cstddef>
#include <memory>
#include <span>

#include "core/files.h"

namespace disc {

class ByteSource {
public:
    virtual ~ByteSource() = default;
    virtual std::size_t read(std::span<std::byte> into) = 0;            // fewer than asked only at the end
    virtual void rewind() = 0;
};

// One stretch of a file.
std::unique_ptr<ByteSource> make_stretch(std::unique_ptr<core::FileReader> file, std::size_t from, std::size_t size);

} // namespace disc
