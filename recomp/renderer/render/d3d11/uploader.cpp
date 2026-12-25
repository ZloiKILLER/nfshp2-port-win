#include "render/d3d11/uploader.h"

#include <algorithm>
#include <iterator>

namespace render::d3d11 {
namespace {

constexpr std::size_t kSmall = std::size_t{4} << 20;

HRESULT staged_buffer(ID3D11Device &device, std::span<const std::byte> bytes, ComPtr<ID3D11Resource> &out)
{
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = static_cast<UINT>(bytes.size());
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    const D3D11_SUBRESOURCE_DATA data{bytes.data(), 0, 0};
    ComPtr<ID3D11Buffer> made;
    const HRESULT r = device.CreateBuffer(&desc, &data, &made);
    out = made;
    return r;
}

} // namespace

std::unique_ptr<render::Uploader> Copies::uploader() { return std::make_unique<Uploader>(memory_, *this); }

void Copies::give(std::vector<CopyOrder> &&lot)
{
    std::lock_guard hold(lock_);
    given_.insert(given_.end(), std::make_move_iterator(lot.begin()), std::make_move_iterator(lot.end()));
}

Answer Copies::send()
{
    std::vector<CopyOrder> now;
    {
        std::lock_guard hold(lock_);
        now.swap(given_);
    }
    if (now.empty()) return Answer::fine;
    ID3D11DeviceContext &context = *memory_.device().context.Get();
    for (const CopyOrder &o : now) {
        if (o.image) {
            const Image &to = own(*o.image);
            context.CopySubresourceRegion(to.handle(), to.part(o.level), 0, 0, 0, o.staged.Get(), o.level, nullptr);
            continue;
        }
        const D3D11_BOX box{static_cast<UINT>(o.from_at), 0, 0, static_cast<UINT>(o.from_at + o.bytes), 1, 1};
        ID3D11Resource *const from = o.staged ? o.staged.Get() : own(*o.from).handle();
        context.CopySubresourceRegion(own(*o.to).handle(), 0, static_cast<UINT>(o.to_at), 0, 0, from, 0, &box);
    }
    return memory_.device().still_there("loading to the card");
}

Answer Copies::wait()
{
    if (const Answer a = send(); a != Answer::fine) return a;
    Progress &progress = memory_.device().progress;
    return progress.wait(progress.mark());
}

void Uploader::lay_ready()
{
    if (small_orders_.empty()) return;
    ComPtr<ID3D11Resource> made;
    if (const HRESULT r = staged_buffer(*memory_.device().device.Get(), small_, made); FAILED(r)) error_ = "no memory for loading: " + result_text(r);
    for (const std::size_t i : small_orders_) orders_[i].staged = made;
    small_orders_.clear();
    small_.clear();
}

void Uploader::to_buffer(const std::shared_ptr<render::Buffer> &to, std::uint64_t at, std::span<const std::byte> bytes)
{
    if (bytes.empty()) return;
    CopyOrder o{.to = to, .to_at = at, .bytes = bytes.size()};
    if (bytes.size() >= kSmall / 4) {
        if (const HRESULT r = staged_buffer(*memory_.device().device.Get(), bytes, o.staged); FAILED(r)) error_ = "no memory for loading: " + result_text(r);
        orders_.push_back(std::move(o));
        return;
    }
    if (small_.size() + bytes.size() > kSmall) lay_ready();
    o.from_at = small_.size();
    small_.insert(small_.end(), bytes.begin(), bytes.end());
    small_.resize((small_.size() + 15) / 16 * 16);
    small_orders_.push_back(orders_.size());
    orders_.push_back(std::move(o));
}

void Uploader::to_image(const std::shared_ptr<render::Image> &to, std::uint32_t level, std::span<const std::byte> bytes)
{
    const std::uint32_t levels = to->info().levels;
    if (level >= levels) return;
    auto it = std::find_if(open_.begin(), open_.end(), [&](const Levels &l) { return l.image == to; });
    if (it == open_.end()) it = open_.insert(open_.end(), Levels{to, std::vector<std::vector<std::byte>>(levels), 0});
    if (it->bytes[level].empty()) ++it->count;
    it->bytes[level].assign(bytes.begin(), bytes.end());
    if (it->count < levels) return;
    stage(*it);
    open_.erase(it);
}

void Uploader::stage(Levels &l)
{
    const ImageInfo &info = l.image->info();
    std::vector<D3D11_SUBRESOURCE_DATA> data;
    for (std::uint32_t i = 0; i < info.levels; ++i) {
        const std::uint32_t row = std::max(info.width >> i, 1u) * pixel_bytes(info.format);
        if (l.bytes[i].size() < std::size_t{row} * std::max(info.height >> i, 1u)) {
            error_ = "a picture's level with too few bytes";
            return;
        }
        data.push_back({l.bytes[i].data(), row, 0});
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = info.width;
    desc.Height = info.height;
    desc.MipLevels = info.levels;
    desc.ArraySize = 1;
    desc.Format = dxgi_format(info.format);
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ComPtr<ID3D11Texture2D> made;
    if (const HRESULT r = memory_.device().device->CreateTexture2D(&desc, data.data(), &made); FAILED(r)) {
        error_ = "no memory for loading a picture: " + result_text(r);
        return;
    }
    for (std::uint32_t i = 0; i < info.levels; ++i) orders_.push_back({.staged = made, .image = l.image, .level = i});
}

void Uploader::copy(const std::shared_ptr<render::Buffer> &from, std::uint64_t from_at, const std::shared_ptr<render::Buffer> &to, std::uint64_t to_at, std::uint64_t size)
{
    if (size > 0) orders_.push_back({.from = from, .to = to, .from_at = from_at, .to_at = to_at, .bytes = size});
}

core::Result<bool> Uploader::finish()
{
    lay_ready();
    if (!open_.empty() && error_.empty()) error_ = "a picture without all its levels";
    if (!error_.empty()) return core::Error{error_};
    copies_.give(std::move(orders_));
    orders_.clear();
    return true;
}

} // namespace render::d3d11
