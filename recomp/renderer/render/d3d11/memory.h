// Buffers and pictures as Direct3D 11 has them.
//
// What the processor writes for the card lies in its own memory first and is brought over slice by slice, right before something is
// drawn with it (Buffer::bring). Pictures that surfaces show lie in pages, piles of pictures of one size and kind (Page): a shader sees
// few pages at a time but all pictures in them.
#pragma once
#include <compare>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "render/d3d11/device.h"

namespace render::d3d11 {

class Memory;

class Buffer final : public render::Buffer {
public:
    Buffer(Memory &memory, std::uint64_t size, MemoryKind kind) : render::Buffer(size), memory_(memory), kind_(kind) {}
    ~Buffer() override;
    HRESULT make(std::uint32_t use);
    void write_anew() override;

    ID3D11Buffer *handle() const { return handle_.Get(); }
    // On the drawing thread:
    void bring(std::uint64_t at, std::uint64_t bytes);                      // what the processor wrote there, to the card, if it is not there yet
    ID3D11ShaderResourceView *readable(std::uint64_t at);                   // from there to the end, as plain memory
    ID3D11UnorderedAccessView *writable(std::uint64_t at);

    void expect(ComPtr<ID3D11Texture2D> staging, std::uint32_t pixel_bytes, std::uint32_t pixel_step);
    void fetch();                       // what was expected, once the card is done

private:
    static constexpr std::uint64_t kUnit = 256;
    Memory &memory_;
    MemoryKind kind_;
    ComPtr<ID3D11Buffer> handle_;
    std::vector<std::byte> own_;
    std::vector<std::uint64_t> there_;  // a bit for each unit that is on the card
    std::map<std::uint64_t, ComPtr<ID3D11ShaderResourceView>> readable_;
    std::map<std::uint64_t, ComPtr<ID3D11UnorderedAccessView>> writable_;
    ComPtr<ID3D11Texture2D> expected_;
    std::uint32_t pixel_bytes_ = 0, pixel_step_ = 0;    // of the copy: how much of a pixel is wanted, how much it takes
};

struct Page {
    ComPtr<ID3D11Texture2D> texture;
    std::uint32_t id = 0;               // Memory::page_view
    std::uint32_t layers = 0;
    std::vector<std::uint32_t> free;
};

class Image final : public render::Image {
public:
    Image(Memory &memory, const ImageInfo &info, ComPtr<ID3D11Texture2D> texture, std::shared_ptr<Page> page, std::uint32_t layer)
        : render::Image(info), memory_(memory), texture_(std::move(texture)), page_(std::move(page)), layer_(layer) {}
    ~Image() override;

    ID3D11Texture2D *handle() const { return texture_.Get(); }
    UINT part(std::uint32_t level, std::uint32_t layer = 0) const { return level + (layer_ + layer) * info().levels; }          // a subresource
    const Page *page() const { return page_.get(); }
    std::uint32_t layer() const { return layer_; }      // in the page

    // On the drawing thread:
    ID3D11ShaderResourceView *sampled();
    ID3D11ShaderResourceView *sampled(std::uint32_t level, std::uint32_t layer);
    ID3D11UnorderedAccessView *stored(std::uint32_t level);
    ID3D11RenderTargetView *target(std::uint32_t level, std::uint32_t layer);
    ID3D11DepthStencilView *depth(bool read_only);

private:
    Memory &memory_;
    ComPtr<ID3D11Texture2D> texture_, alone_;           // alone_: a copy out of a pile, for shaders that want one picture
    std::shared_ptr<Page> page_;
    std::uint32_t layer_ = 0;
    ComPtr<ID3D11ShaderResourceView> whole_;
    std::map<std::pair<std::uint32_t, std::uint32_t>, ComPtr<ID3D11ShaderResourceView>> parts_;
    std::map<std::uint32_t, ComPtr<ID3D11UnorderedAccessView>> stored_;
    std::map<std::pair<std::uint32_t, std::uint32_t>, ComPtr<ID3D11RenderTargetView>> targets_;
    ComPtr<ID3D11DepthStencilView> depth_, depth_read_;
};

inline Image &own(render::Image &image) { return static_cast<Image &>(image); }
inline Buffer &own(render::Buffer &buffer) { return static_cast<Buffer &>(buffer); }
inline Buffer &own(const render::Buffer &buffer) { return const_cast<Buffer &>(static_cast<const Buffer &>(buffer)); }           // its views and what is on the card may change

class Memory final : public render::Memory {
public:
    static constexpr std::uint32_t kPages = 8192;       // at once

    explicit Memory(Device &device) : device_(device), views_(kPages) {}
    core::Result<std::shared_ptr<render::Buffer>> buffer(std::uint64_t size, std::uint32_t use, MemoryKind kind) override;
    core::Result<std::shared_ptr<render::Image>> image(const ImageInfo &info) override;
    std::shared_ptr<render::Image> around(const ImageInfo &info, ComPtr<ID3D11Texture2D> texture);         // the window's
    void expect(std::span<const ImageInfo> pictures) override;
    std::uint64_t used() const override;
    std::uint32_t largest_picture() const override { return D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION; }

    Device &device() const { return device_; }
    ID3D11ShaderResourceView *page_view(std::uint32_t id) const { return views_[id].Get(); }          // of a page that lives

    // On the drawing thread:
    void fetch();                       // everything read back that the card is done with
    void awaits(Buffer &buffer) { awaited_.push_back(&buffer); }

private:
    friend class Buffer;
    friend class Image;
    struct Kind {
        Format format = Format::rgba8;
        std::uint32_t width = 0, height = 0, levels = 0;
        auto operator<=>(const Kind &) const = default;
    };
    struct Pile {
        std::vector<std::shared_ptr<Page>> pages;
        std::map<std::thread::id, std::uint32_t> expected;                  // by who loads them: two may at once
    };
    HRESULT texture(const ImageInfo &info, std::uint32_t layers, ComPtr<ID3D11Texture2D> &out) const;
    std::shared_ptr<Page> page(const ImageInfo &info, std::uint32_t layers, HRESULT &result);          // under the lock
    void forget_page(Page &page, const ImageInfo &info);                    // likewise
    void give_back(const ImageInfo &info, const std::shared_ptr<Page> &page, std::uint32_t layer);

    Device &device_;
    mutable std::mutex lock_;
    std::uint64_t used_ = 0;
    std::map<Kind, Pile> piles_;
    std::vector<ComPtr<ID3D11ShaderResourceView>> views_;                   // by page; never moves
    std::uint32_t next_page_ = 0;
    std::vector<std::uint32_t> free_pages_;
    std::vector<Buffer *> awaited_;
};

} // namespace render::d3d11
