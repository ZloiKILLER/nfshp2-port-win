#include "render/d3d11/memory.h"

#include <algorithm>
#include <cstring>

#include "core/log.h"
#include "core/require.h"

namespace render::d3d11 {
namespace {

constexpr std::uint64_t kPageBytes = std::uint64_t{64} << 20;               // a pile is not larger, unless one picture is
constexpr std::size_t kViewsKept = 1024;                // of one buffer, before they are all made anew
constexpr std::uint32_t kPiled = ImageUse::sampled | ImageUse::shown | ImageUse::copied_to;

std::uint64_t bytes_of(const ImageInfo &info, std::uint32_t layers)
{
    std::uint64_t out = 0;
    const std::uint64_t pixel = info.format == Format::depth ? 8 : pixel_bytes(info.format);
    for (std::uint32_t level = 0; level < info.levels; ++level) out += std::uint64_t{std::max(info.width >> level, 1u)} * std::max(info.height >> level, 1u) * pixel;
    return out * layers;
}

void need(HRESULT result, const char *what)
{
    if (FAILED(result)) core::log_error("{}: {}", what, result_text(result));
}

} // namespace

HRESULT Buffer::make(std::uint32_t use)
{
    if (kind_ != MemoryKind::card) {
        own_.resize(static_cast<std::size_t>(size()));
        mapped_ = own_;
    }
    if (kind_ == MemoryKind::read_back) return S_OK;    // the card writes into a copy of its own: expect()
    const bool written = kind_ != MemoryKind::card, dynamic = written && memory_.device_.appends;
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = static_cast<UINT>((size() + 15) / 16 * 16);
    desc.Usage = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
    desc.CPUAccessFlags = dynamic ? D3D11_CPU_ACCESS_WRITE : 0u;
    if ((use & BufferUse::vertices) != 0) desc.BindFlags |= D3D11_BIND_VERTEX_BUFFER;
    if ((use & BufferUse::indices) != 0) desc.BindFlags |= D3D11_BIND_INDEX_BUFFER;
    if ((use & BufferUse::storage) != 0) {
        desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE | (written ? 0u : static_cast<UINT>(D3D11_BIND_UNORDERED_ACCESS));
        desc.MiscFlags |= D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    }
    if ((use & BufferUse::draw_commands) != 0 && !dynamic) desc.MiscFlags |= D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
    if (written) there_.assign(static_cast<std::size_t>((size() + kUnit - 1) / kUnit + 63) / 64, 0);
    return memory_.device_.device->CreateBuffer(&desc, nullptr, &handle_);
}

Buffer::~Buffer()
{
    if (kind_ == MemoryKind::read_back) std::erase(memory_.awaited_, this);
    std::lock_guard hold(memory_.lock_);
    memory_.used_ -= size();
}

void Buffer::write_anew() { std::ranges::fill(there_, 0); }

void Buffer::bring(std::uint64_t at, std::uint64_t bytes)
{
    if (there_.empty() || bytes == 0) return;
    ID3D11DeviceContext &context = *memory_.device_.context.Get();
    const std::uint64_t last = std::min((std::min(at + bytes, size()) + kUnit - 1) / kUnit, there_.size() * 64);
    for (std::uint64_t unit = at / kUnit; unit < last;) {
        if ((there_[static_cast<std::size_t>(unit / 64)] >> (unit % 64) & 1u) != 0) {
            ++unit;
            continue;
        }
        const std::uint64_t first = unit;
        for (; unit < last && (there_[static_cast<std::size_t>(unit / 64)] >> (unit % 64) & 1u) == 0; ++unit) there_[static_cast<std::size_t>(unit / 64)] |= std::uint64_t{1} << (unit % 64);
        const std::uint64_t from = first * kUnit, to = std::min(unit * kUnit, size());
        if (memory_.device_.appends) {
            D3D11_MAPPED_SUBRESOURCE open{};
            if (FAILED(context.Map(handle_.Get(), 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &open))) return;
            std::memcpy(static_cast<std::byte *>(open.pData) + from, own_.data() + from, static_cast<std::size_t>(to - from));
            context.Unmap(handle_.Get(), 0);
        } else {
            const D3D11_BOX box{static_cast<UINT>(from), 0, 0, static_cast<UINT>(to), 1, 1};
            context.UpdateSubresource(handle_.Get(), 0, &box, own_.data() + from, 0, 0);
        }
    }
}

ID3D11ShaderResourceView *Buffer::readable(std::uint64_t at)
{
    if (readable_.size() > kViewsKept) readable_.clear();
    ComPtr<ID3D11ShaderResourceView> &view = readable_[at];
    if (!view) {
        D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
        desc.Format = DXGI_FORMAT_R32_TYPELESS;
        desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        desc.BufferEx.FirstElement = static_cast<UINT>(at / 4);
        desc.BufferEx.NumElements = static_cast<UINT>((size() - at) / 4);
        desc.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        need(memory_.device_.device->CreateShaderResourceView(handle_.Get(), &desc, &view), "a buffer cannot be read by shaders");
    }
    return view.Get();
}

ID3D11UnorderedAccessView *Buffer::writable(std::uint64_t at)
{
    ComPtr<ID3D11UnorderedAccessView> &view = writable_[at];
    if (!view) {
        D3D11_UNORDERED_ACCESS_VIEW_DESC desc{};
        desc.Format = DXGI_FORMAT_R32_TYPELESS;
        desc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        desc.Buffer.FirstElement = static_cast<UINT>(at / 4);
        desc.Buffer.NumElements = static_cast<UINT>((size() - at) / 4);
        desc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        need(memory_.device_.device->CreateUnorderedAccessView(handle_.Get(), &desc, &view), "a buffer cannot be written by shaders");
    }
    return view.Get();
}

void Buffer::expect(ComPtr<ID3D11Texture2D> staging, std::uint32_t pixel_bytes, std::uint32_t pixel_step)
{
    if (!expected_) memory_.awaits(*this);
    expected_ = std::move(staging);
    pixel_bytes_ = pixel_bytes;
    pixel_step_ = pixel_step;
}

void Buffer::fetch()
{
    ID3D11DeviceContext &context = *memory_.device_.context.Get();
    D3D11_TEXTURE2D_DESC desc{};
    expected_->GetDesc(&desc);
    D3D11_MAPPED_SUBRESOURCE open{};
    if (const HRESULT r = context.Map(expected_.Get(), 0, D3D11_MAP_READ, 0, &open); SUCCEEDED(r)) {
        const std::size_t row = std::size_t{desc.Width} * pixel_bytes_;
        for (std::size_t y = 0; y < desc.Height && (y + 1) * row <= own_.size(); ++y) {
            const std::byte *const from = static_cast<const std::byte *>(open.pData) + y * open.RowPitch;
            if (pixel_step_ == pixel_bytes_) std::memcpy(own_.data() + y * row, from, row);
            else for (std::size_t x = 0; x < desc.Width; ++x) std::memcpy(own_.data() + y * row + x * pixel_bytes_, from + x * pixel_step_, pixel_bytes_);
        }
        context.Unmap(expected_.Get(), 0);
    } else {
        need(r, "a picture cannot be read back");
    }
    expected_.Reset();
}

Image::~Image()
{
    if (page_) memory_.give_back(info(), page_, layer_);
    std::lock_guard hold(memory_.lock_);
    if (!page_) memory_.used_ -= bytes_of(info(), info().layers);
}

ID3D11ShaderResourceView *Image::sampled()
{
    if (whole_) return whole_.Get();
    Device &d = memory_.device_;
    ID3D11Texture2D *from = texture_.Get();
    if (page_ && page_->layers > 1) {
        ImageInfo alone = info();
        alone.use = ImageUse::sampled;
        need(memory_.texture(alone, 1, alone_), "a picture out of a pile");
        if (!alone_) return nullptr;
        for (std::uint32_t level = 0; level < info().levels; ++level) d.context->CopySubresourceRegion(alone_.Get(), level, 0, 0, 0, texture_.Get(), part(level), nullptr);
        from = alone_.Get();
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
    desc.Format = info().format == Format::depth ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS : dxgi_format(info().format);
    if (info().cube) {
        desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
        desc.TextureCube.MipLevels = info().levels;
    } else {
        desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        desc.Texture2D.MipLevels = info().levels;
    }
    need(d.device->CreateShaderResourceView(from, &desc, &whole_), "a picture cannot be sampled");
    return whole_.Get();
}

ID3D11ShaderResourceView *Image::sampled(std::uint32_t level, std::uint32_t layer)
{
    ComPtr<ID3D11ShaderResourceView> &view = parts_[{level, layer}];
    if (!view) {
        D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
        desc.Format = dxgi_format(info().format);
        if (info().layers > 1 || (page_ && page_->layers > 1)) {            // a pile of one: the shader asks for its first
            desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
            desc.Texture2DArray = {level, 1, layer_ + layer, 1};
        } else {
            desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            desc.Texture2D = {level, 1};
        }
        need(memory_.device_.device->CreateShaderResourceView(texture_.Get(), &desc, &view), "a level of a picture cannot be sampled");
    }
    return view.Get();
}

ID3D11UnorderedAccessView *Image::stored(std::uint32_t level)
{
    ComPtr<ID3D11UnorderedAccessView> &view = stored_[level];
    if (!view) {
        D3D11_UNORDERED_ACCESS_VIEW_DESC desc{};
        desc.Format = dxgi_format(info().format);
        desc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
        desc.Texture2D.MipSlice = level;
        need(memory_.device_.device->CreateUnorderedAccessView(texture_.Get(), &desc, &view), "a picture cannot be written by shaders");
    }
    return view.Get();
}

ID3D11RenderTargetView *Image::target(std::uint32_t level, std::uint32_t layer)
{
    ComPtr<ID3D11RenderTargetView> &view = targets_[{level, layer}];
    if (!view) {
        D3D11_RENDER_TARGET_VIEW_DESC desc{};
        desc.Format = dxgi_format(info().format);
        if (info().layers > 1 || (page_ && page_->layers > 1)) {
            desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            desc.Texture2DArray = {level, layer_ + layer, 1};
        } else {
            desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            desc.Texture2D.MipSlice = level;
        }
        need(memory_.device_.device->CreateRenderTargetView(texture_.Get(), &desc, &view), "a picture cannot be drawn into");
    }
    return view.Get();
}

ID3D11DepthStencilView *Image::depth(bool read_only)
{
    ComPtr<ID3D11DepthStencilView> &view = read_only ? depth_read_ : depth_;
    if (!view) {
        D3D11_DEPTH_STENCIL_VIEW_DESC desc{};
        desc.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        desc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        desc.Flags = read_only ? static_cast<UINT>(D3D11_DSV_READ_ONLY_DEPTH | D3D11_DSV_READ_ONLY_STENCIL) : 0u;
        need(memory_.device_.device->CreateDepthStencilView(texture_.Get(), &desc, &view), "a depth cannot be drawn into");
    }
    return view.Get();
}

core::Result<std::shared_ptr<render::Buffer>> Memory::buffer(std::uint64_t size, std::uint32_t use, MemoryKind kind)
{
    size = std::max<std::uint64_t>((size + 15) / 16 * 16, 16);
    if (size > 0xfffffff0u) return core::Error{"a buffer of " + std::to_string(size >> 20) + " MB: too large for the card"};
    {
        std::lock_guard hold(lock_);
        used_ += size;                  // the buffer takes it off again, made or not
    }
    auto b = std::make_shared<Buffer>(*this, size, kind);
    if (const HRESULT r = b->make(use); FAILED(r)) return core::Error{"no memory for a buffer of " + std::to_string(size >> 10) + " KB: " + result_text(r)};
    return std::shared_ptr<render::Buffer>(std::move(b));
}

HRESULT Memory::texture(const ImageInfo &info, std::uint32_t layers, ComPtr<ID3D11Texture2D> &out) const
{
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = info.width;
    desc.Height = info.height;
    desc.MipLevels = info.levels;
    desc.ArraySize = layers;
    desc.Format = dxgi_format(info.format);
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    if ((info.use & ImageUse::drawn_into) != 0) desc.BindFlags |= info.format == Format::depth ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_RENDER_TARGET;
    if ((info.use & ImageUse::sampled) != 0) desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    if ((info.use & ImageUse::stored) != 0) desc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
    if (info.cube) desc.MiscFlags |= D3D11_RESOURCE_MISC_TEXTURECUBE;
    return device_.device->CreateTexture2D(&desc, nullptr, &out);
}

std::shared_ptr<Page> Memory::page(const ImageInfo &info, std::uint32_t layers, HRESULT &result)
{
    auto p = std::make_shared<Page>();
    result = texture(info, layers, p->texture);
    if (FAILED(result)) return nullptr;
    if (free_pages_.empty() && next_page_ == kPages) {
        result = E_OUTOFMEMORY;
        return nullptr;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
    desc.Format = dxgi_format(info.format);
    desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    desc.Texture2DArray = {0, info.levels, 0, layers};
    ComPtr<ID3D11ShaderResourceView> view;
    result = device_.device->CreateShaderResourceView(p->texture.Get(), &desc, &view);
    if (FAILED(result)) return nullptr;
    if (free_pages_.empty()) {
        p->id = next_page_++;
    } else {
        p->id = free_pages_.back();
        free_pages_.pop_back();
    }
    views_[p->id] = std::move(view);
    p->layers = layers;
    for (std::uint32_t i = layers; i > 0; --i) p->free.push_back(i - 1);
    used_ += bytes_of(info, layers);
    return p;
}

void Memory::forget_page(Page &page, const ImageInfo &info)
{
    used_ -= bytes_of(info, page.layers);
    views_[page.id].Reset();
    free_pages_.push_back(page.id);
}

void Memory::expect(std::span<const ImageInfo> pictures)
{
    std::map<Kind, std::pair<ImageInfo, std::uint32_t>> wanted;
    for (const ImageInfo &i : pictures) {
        if (i.use != kPiled || i.layers != 1) continue;
        auto &w = wanted[{i.format, i.width, i.height, i.levels}];
        w.first = i;
        ++w.second;
    }
    std::lock_guard hold(lock_);
    const std::thread::id loader = std::this_thread::get_id();
    for (auto it = piles_.begin(); it != piles_.end();) {                   // what this one expected before and never came
        Pile &pile = it->second;
        pile.expected.erase(loader);
        std::erase_if(pile.pages, [&](const std::shared_ptr<Page> &p) {
            if (!pile.expected.empty() || p->free.size() < p->layers) return false;
            forget_page(*p, {.format = it->first.format, .width = it->first.width, .height = it->first.height, .levels = it->first.levels});
            return true;
        });
        it = pile.pages.empty() ? piles_.erase(it) : std::next(it);
    }
    for (const auto &[kind, w] : wanted) {
        Pile &pile = piles_[kind];
        pile.expected[loader] = w.second;
        std::uint32_t all = 0;
        for (const auto &e : pile.expected) all += e.second;
        const std::uint32_t room = static_cast<std::uint32_t>(std::clamp<std::uint64_t>(kPageBytes / bytes_of(w.first, 1), 1, D3D11_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION));
        std::uint32_t free = 0;
        for (const auto &p : pile.pages) free += static_cast<std::uint32_t>(p->free.size());
        while (free < all) {
            const std::uint32_t more = std::min(all - free, room);
            HRESULT result = S_OK;
            auto made = page(w.first, more, result);
            if (!made) break;           // image() tries each by itself and says what is wrong
            pile.pages.push_back(std::move(made));
            free += more;
        }
    }
}

core::Result<std::shared_ptr<render::Image>> Memory::image(const ImageInfo &info)
{
    HRESULT result = S_OK;
    if ((info.use & ImageUse::shown) == 0) {
        ComPtr<ID3D11Texture2D> made;
        result = texture(info, info.layers, made);
        if (FAILED(result)) return core::Error{"no memory for a picture of " + std::to_string(info.width) + " x " + std::to_string(info.height) + ": " + result_text(result)};
        std::lock_guard hold(lock_);
        used_ += bytes_of(info, info.layers);
        return std::shared_ptr<render::Image>(std::make_shared<Image>(*this, info, std::move(made), nullptr, 0));
    }
    std::lock_guard hold(lock_);
    const auto pile = piles_.find({info.format, info.width, info.height, info.levels});
    const auto expected = pile != piles_.end() ? pile->second.expected.find(std::this_thread::get_id()) : std::map<std::thread::id, std::uint32_t>::iterator();
    if (info.use == kPiled && pile != piles_.end() && expected != pile->second.expected.end()) {
        if (--expected->second == 0) pile->second.expected.erase(expected);
        for (const auto &p : pile->second.pages) {
            if (p->free.empty()) continue;
            const std::uint32_t layer = p->free.back();
            p->free.pop_back();
            return std::shared_ptr<render::Image>(std::make_shared<Image>(*this, info, p->texture, p, layer));
        }
    }
    auto alone = page(info, 1, result);
    if (!alone) return core::Error{"no memory for a picture of " + std::to_string(info.width) + " x " + std::to_string(info.height) + ": " + result_text(result)};
    alone->free.clear();
    return std::shared_ptr<render::Image>(std::make_shared<Image>(*this, info, alone->texture, alone, 0));
}

void Memory::give_back(const ImageInfo &info, const std::shared_ptr<Page> &page, std::uint32_t layer)
{
    std::lock_guard hold(lock_);
    page->free.push_back(layer);
    if (page->free.size() < page->layers) return;
    if (const auto pile = piles_.find({info.format, info.width, info.height, info.levels}); pile != piles_.end()) {
        const auto it = std::find(pile->second.pages.begin(), pile->second.pages.end(), page);
        if (it != pile->second.pages.end()) {
            if (!pile->second.expected.empty()) return; // soon used again
            pile->second.pages.erase(it);
        }
    }
    forget_page(*page, info);
}

std::shared_ptr<render::Image> Memory::around(const ImageInfo &info, ComPtr<ID3D11Texture2D> texture)
{
    std::lock_guard hold(lock_);
    used_ += bytes_of(info, 1);         // the picture takes it off again
    return std::make_shared<Image>(*this, info, std::move(texture), nullptr, 0);
}

std::uint64_t Memory::used() const
{
    std::lock_guard hold(lock_);
    return used_;
}

void Memory::fetch()
{
    for (Buffer *b : awaited_) b->fetch();
    awaited_.clear();
}

} // namespace render::d3d11
