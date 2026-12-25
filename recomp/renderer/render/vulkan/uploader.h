// Copies to the card outside a picture, each lot in a command buffer of its own.
#pragma once
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "render/card/uploader.h"
#include "render/vulkan/memory.h"

namespace render::vulkan {

class Copies final : public render::Copies {
public:
    explicit Copies(Memory &memory) : memory_(memory), device_(memory.device()) {}
    ~Copies() override;                 // waits for the card

    std::unique_ptr<render::Uploader> uploader() override;
    Answer send() override;             // any thread
    Answer wait() override;

    struct Lot {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkDeviceSize staged = 0;                        // bytes of the processor's memory it copies from
        std::vector<std::shared_ptr<const void>> kept;
    };
    core::Result<Lot> lot();            // commands to record into. Waits only when very much is under way: loading
    void give(Lot &&recorded);
    void drop(Lot &&unfinished);

private:
    bool much_under_way();
    void put_by(Lot &lot, std::vector<std::shared_ptr<const void>> &done);
    void destroy(Lot &lot);
    VkResult send_all();

    Memory &memory_;
    Device &device_;
    std::mutex sending_;                // taken before lock_, never after it
    std::mutex lock_;
    std::deque<Lot> given_, sent_;
    std::vector<Lot> idle_;
    VkDeviceSize staged_ = 0;           // of given_ and sent_
};

class Uploader final : public render::Uploader {
public:
    Uploader(Memory &memory, Copies &copies) : memory_(memory), copies_(copies) {}
    ~Uploader() override;

    void to_buffer(const std::shared_ptr<render::Buffer> &to, std::uint64_t at, std::span<const std::byte> bytes) override;
    void to_image(const std::shared_ptr<render::Image> &to, std::uint32_t level, std::span<const std::byte> bytes) override;
    void copy(const std::shared_ptr<render::Buffer> &from, std::uint64_t from_at, const std::shared_ptr<render::Buffer> &to, std::uint64_t to_at, std::uint64_t size) override;
    core::Result<bool> finish() override;

private:
    struct Staged {
        VkDeviceSize at = 0;
        std::span<std::byte> bytes;
    };
    Staged stage(VkDeviceSize size);    // room in the staging buffer; a new one if it is full
    void begin();
    void everything_before_this();
    void hand_over();
    void begin_image(const std::shared_ptr<render::Image> &image);
    void keep(const std::shared_ptr<render::Buffer> &buffer);

    Memory &memory_;
    Copies &copies_;
    Copies::Lot lot_;
    std::shared_ptr<render::Buffer> staging_;
    VkDeviceSize filled_ = 0;
    bool open_ = false, much_ = false;
    std::vector<std::shared_ptr<render::Image>> images_;
    std::vector<std::shared_ptr<render::Buffer>> kept_;
    std::string error_;
};

} // namespace render::vulkan
