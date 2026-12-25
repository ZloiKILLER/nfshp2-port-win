// Objects kept by a key that goes stale when the object is removed: a late use of an old key finds nothing instead of a stranger.
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace core {

template <class Tag>
struct Key {
    std::uint32_t index = 0;
    std::uint32_t generation = 0;       // 0: no object

    constexpr bool valid() const { return generation != 0; }
    friend constexpr bool operator==(Key, Key) = default;
};

template <class T, class Tag>
class SlotMap {
public:
    using KeyType = Key<Tag>;

    KeyType insert(T value)
    {
        std::uint32_t index;
        if (free_.empty()) {
            index = static_cast<std::uint32_t>(slots_.size());
            slots_.push_back({});
        } else {
            index = free_.back();
            free_.pop_back();
        }
        Slot &slot = slots_[index];
        slot.value.emplace(std::move(value));
        ++count_;
        return {index, slot.generation};
    }

    bool remove(KeyType key)
    {
        if (!find(key)) return false;
        Slot &slot = slots_[key.index];
        slot.value.reset();
        if (++slot.generation == 0) slot.generation = 1;
        free_.push_back(key.index);
        --count_;
        return true;
    }

    void clear()                        // the old keys stay stale
    {
        for (std::uint32_t i = 0; i < slots_.size(); ++i)
            if (slots_[i].value) remove({i, slots_[i].generation});
    }

    T *find(KeyType key)
    {
        if (!key.valid() || key.index >= slots_.size()) return nullptr;
        Slot &slot = slots_[key.index];
        return slot.generation == key.generation && slot.value ? &*slot.value : nullptr;
    }
    const T *find(KeyType key) const { return const_cast<SlotMap *>(this)->find(key); }

    std::size_t size() const { return count_; }

    // f(key, object&) for each object alive. f must not insert or remove.
    template <class F>
    void each(F &&f)
    {
        for (std::uint32_t i = 0; i < slots_.size(); ++i)
            if (slots_[i].value) f(KeyType{i, slots_[i].generation}, *slots_[i].value);
    }
    template <class F>
    void each(F &&f) const
    {
        for (std::uint32_t i = 0; i < slots_.size(); ++i)
            if (slots_[i].value) f(KeyType{i, slots_[i].generation}, *slots_[i].value);
    }

private:
    struct Slot {
        std::uint32_t generation = 1;
        std::optional<T> value;
    };
    std::vector<Slot> slots_;
    std::vector<std::uint32_t> free_;
    std::size_t count_ = 0;
};

} // namespace core
