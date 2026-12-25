// Copies to the card outside a picture: new things.
#pragma once
#include <cstddef>
#include <memory>
#include <span>

#include "render/card/frame.h"
#include "render/card/memory.h"

namespace render {

// One lot of copies, made and used on one thread, which may be another than the drawing one. What was not finished is dropped.
class Uploader {
public:
    Uploader() = default;
    virtual ~Uploader() = default;
    Uploader(const Uploader &) = delete;
    Uploader &operator=(const Uploader &) = delete;

    virtual void to_buffer(const std::shared_ptr<Buffer> &to, std::uint64_t at, std::span<const std::byte> bytes) = 0;
    virtual void to_image(const std::shared_ptr<Image> &to, std::uint32_t level, std::span<const std::byte> bytes) = 0;       // all levels before finish()
    // From buffer to buffer on the card, in its turn: `from` with all that was told before, `to` before all that is told later. The to_
    // functions above wait for nothing among themselves: no two of them may write the same bytes before finish().
    virtual void copy(const std::shared_ptr<Buffer> &from, std::uint64_t from_at, const std::shared_ptr<Buffer> &to, std::uint64_t to_at, std::uint64_t size) = 0;

    // Hands over what is left. Whatever is sent to the card from now on finds all of it there, the pictures ready to be sampled.
    virtual core::Result<bool> finish() = 0;
};

// Copies on their way to the card. Nobody waits for them: they are left here, go to the card right before the next picture (send), and
// what they use is kept until the card is done with them. A picture that shows the new things is always sent after them.
class Copies {
public:
    Copies() = default;
    virtual ~Copies() = default;
    Copies(const Copies &) = delete;
    Copies &operator=(const Copies &) = delete;

    virtual std::unique_ptr<Uploader> uploader() = 0;   // any thread
    // On the drawing thread:
    virtual Answer send() = 0;          // all that was given so far, in that order
    virtual Answer wait() = 0;          // sends it and waits until all of it is on the card
};

} // namespace render
