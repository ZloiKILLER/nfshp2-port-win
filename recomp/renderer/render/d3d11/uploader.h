// Copies to the card outside a picture. What is new is laid ready by the loading thread in buffers and pictures of the processor's
// memory; the drawing thread has the card copy them right before the next picture.
#pragma once
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "render/card/uploader.h"
#include "render/d3d11/memory.h"

namespace render::d3d11 {

struct CopyOrder {                      // buffer to buffer, or one level of a picture
    ComPtr<ID3D11Resource> staged;      // null: `from`
    std::shared_ptr<render::Buffer> from, to;
    std::shared_ptr<render::Image> image;
    std::uint32_t level = 0;
    std::uint64_t from_at = 0, to_at = 0, bytes = 0;
};

class Copies final : public render::Copies {
public:
    explicit Copies(Memory &memory) : memory_(memory) {}
    std::unique_ptr<render::Uploader> uploader() override;
    Answer send() override;
    Answer wait() override;
    void give(std::vector<CopyOrder> &&lot);

private:
    Memory &memory_;
    std::mutex lock_;
    std::vector<CopyOrder> given_;
};

class Uploader final : public render::Uploader {
public:
    Uploader(Memory &memory, Copies &copies) : memory_(memory), copies_(copies) {}

    void to_buffer(const std::shared_ptr<render::Buffer> &to, std::uint64_t at, std::span<const std::byte> bytes) override;
    void to_image(const std::shared_ptr<render::Image> &to, std::uint32_t level, std::span<const std::byte> bytes) override;
    void copy(const std::shared_ptr<render::Buffer> &from, std::uint64_t from_at, const std::shared_ptr<render::Buffer> &to, std::uint64_t to_at, std::uint64_t size) override;
    core::Result<bool> finish() override;

private:
    struct Levels {                     // of a picture that has not all of them yet
        std::shared_ptr<render::Image> image;
        std::vector<std::vector<std::byte>> bytes;
        std::uint32_t count = 0;
    };
    void lay_ready();                   // what small_ holds
    void stage(Levels &levels);

    Memory &memory_;
    Copies &copies_;
    std::vector<CopyOrder> orders_;
    std::vector<std::byte> small_;      // one buffer for many little things
    std::vector<std::size_t> small_orders_;
    std::vector<Levels> open_;
    std::string error_;
};

} // namespace render::d3d11
