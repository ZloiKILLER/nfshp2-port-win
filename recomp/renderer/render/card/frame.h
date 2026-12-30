// What one picture being drawn holds until the card is done with it: commands, memory written for it, what its shaders see, and shares of
// everything it draws with. Two of these take turns.
#pragma once
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include "render/card/commands.h"

namespace render {

class Window;

struct Slice {                          // a piece of a buffer the processor writes
    std::shared_ptr<Buffer> buffer;
    std::uint64_t at = 0;
    std::span<std::byte> bytes;
    BufferPlace place() const { return {buffer.get(), at, bytes.size()}; }
};

// Buffers the processor writes and the card reads, used again and again.
class BufferPool : public std::enable_shared_from_this<BufferPool> {
public:
    explicit BufferPool(Memory &memory) : memory_(memory) {}
    std::shared_ptr<Buffer> take(std::uint64_t size);   // back to the pool when the last share goes; null: no memory
private:
    Memory &memory_;
    std::mutex lock_;
    std::vector<std::shared_ptr<Buffer>> free_;
};

// Written from the front to the end, let go of as a whole. What lies in a slice is written before anything draws with it.
class WrittenMemory {
public:
    explicit WrittenMemory(std::shared_ptr<BufferPool> pool) : pool_(std::move(pool)) {}
    Slice take(std::size_t size);       // 256-byte aligned; empty bytes: no memory
    template <class T>
    Slice put(std::span<const T> values)
    {
        const Slice s = take(values.size_bytes());
        if (!values.empty() && s.bytes.size() >= values.size_bytes()) std::memcpy(s.bytes.data(), values.data(), values.size_bytes());
        return s;
    }
    template <class T>
    Slice put_one(const T &value) { return put(std::span<const T>(&value, 1)); }
    void clear() { buffers_.clear(); filled_ = 0; }

private:
    std::shared_ptr<BufferPool> pool_;
    std::vector<std::shared_ptr<Buffer>> buffers_;
    std::uint64_t filled_ = 0;
};

enum class Filter : std::uint8_t { nearest, linear };                       // both keep to the picture's edge

struct Bound {                          // one entry of a set: `binding` is the shader's number for it
    enum class Kind : std::uint8_t { storage, uniform, sampled, stored };
    static constexpr std::uint64_t kAll = ~std::uint64_t{0};
    static constexpr std::uint32_t kWhole = ~std::uint32_t{0};
    std::uint32_t binding = 0;
    Kind kind = Kind::storage;
    Filter filter = Filter::nearest;
    const Buffer *buffer = nullptr;
    std::uint64_t at = 0, bytes = kAll;
    Image *image = nullptr;
    std::uint32_t level = kWhole, layer = 0;            // one level of one layer; kWhole: all there is of the picture

    static Bound storage(std::uint32_t binding, const Buffer &b, std::uint64_t at = 0, std::uint64_t bytes = kAll) { return {.binding = binding, .buffer = &b, .at = at, .bytes = bytes}; }
    static Bound storage(std::uint32_t binding, const Slice &s) { return {.binding = binding, .buffer = s.buffer.get(), .at = s.at, .bytes = s.bytes.size()}; }
    static Bound uniform(std::uint32_t binding, const Slice &s) { return {.binding = binding, .kind = Kind::uniform, .buffer = s.buffer.get(), .at = s.at, .bytes = s.bytes.size()}; }
    static Bound sampled(std::uint32_t binding, Image &i, Filter filter) { return {.binding = binding, .kind = Kind::sampled, .filter = filter, .image = &i}; }
    static Bound sampled(std::uint32_t binding, Image &i, Filter filter, std::uint32_t level, std::uint32_t layer)
    {
        return {.binding = binding, .kind = Kind::sampled, .filter = filter, .image = &i, .level = level, .layer = layer};
    }
    static Bound stored(std::uint32_t binding, Image &i, std::uint32_t level) { return {.binding = binding, .kind = Kind::stored, .image = &i, .level = level}; }
};

struct PassTime {
    std::string name;
    double ms = 0;
};

struct Told {                           // counted by the shaders that cull (cull_emit.comp), or by the processor in their place
    std::uint32_t draws = 0, triangles = 0;
};

enum class Answer : std::uint8_t {      // of the card. What went wrong is in the log already
    fine,
    failed,
    lost,                               // it is gone, and everything on it
};

class DrawnFrame {
public:
    virtual ~DrawnFrame() = default;
    DrawnFrame(const DrawnFrame &) = delete;
    DrawnFrame &operator=(const DrawnFrame &) = delete;

    virtual Answer wait() = 0;          // until the card has finished it; its times and what it told can be read then
    virtual Commands &begin() = 0;      // they are good until submit()
    virtual Answer submit(Window *shown_in) = 0;        // null: no window waits for it. Else the window's picture was acquired for this frame

    WrittenMemory memory;
    virtual Set set(SetKind kind, std::span<const Bound> entries) = 0;
    Set set(SetKind kind, std::initializer_list<Bound> entries) { return set(kind, std::span<const Bound>(entries.begin(), entries.size())); }
    void keep(std::shared_ptr<const void> thing) { kept_.push_back(std::move(thing)); }

    // The time since the mark before belongs to `name`. The first mark of a frame starts the clock.
    virtual void mark(const char *name) = 0;
    const std::vector<PassTime> &times() const { return times_; }
    double began_ms() const { return began_ms_; }       // the first mark and the last by the card's own clock; both 0: not known
    double ended_ms() const { return ended_ms_; }
    virtual const Buffer &counted() const = 0;          // where the shaders of this frame write what they tell; 0 when it begins
    Told told() const { return told_; }                 // after wait()
    // For the log when the card is lost: how far it had come with this picture. Empty: it does not have it, or cannot be asked.
    virtual std::string last_seen() const { return {}; }

protected:
    explicit DrawnFrame(std::shared_ptr<BufferPool> pool) : memory(std::move(pool)) {}
    void add_time(const char *name, double ms);         // marks of one name together

    std::vector<PassTime> times_;
    double began_ms_ = 0, ended_ms_ = 0;
    Told told_;
    std::vector<std::shared_ptr<const void>> kept_;
};

} // namespace render
