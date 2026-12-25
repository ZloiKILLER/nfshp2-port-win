#include "render/d3d11/frame.h"

#include <array>
#include <cstring>

namespace render::d3d11 {

core::Result<std::unique_ptr<render::DrawnFrame>> DrawnFrame::create(Memory &memory, Pipes &pipes, const TextureTable &textures, bool checks, std::shared_ptr<BufferPool> pool)
{
    std::unique_ptr<DrawnFrame> f(new DrawnFrame(memory, pipes, textures, checks, std::move(pool)));
    ID3D11Device &d = *memory.device().device.Get();
    auto counted = memory.buffer(256, BufferUse::storage, MemoryKind::card);
    if (!counted) return core::Error{counted.error()};
    f->counted_ = *counted;
    D3D11_BUFFER_DESC back{};
    back.ByteWidth = 256;
    back.Usage = D3D11_USAGE_STAGING;
    back.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    HRESULT r = d.CreateBuffer(&back, nullptr, &f->counted_back_);
    const D3D11_QUERY_DESC steady{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, now{D3D11_QUERY_TIMESTAMP, 0};
    if (SUCCEEDED(r)) r = d.CreateQuery(&steady, &f->steady_);
    f->clock_.resize(kMarks);
    for (auto &q : f->clock_)
        if (SUCCEEDED(r)) r = d.CreateQuery(&now, &q);
    if (FAILED(r)) return core::Error{"no commands for a picture: " + result_text(r)};
    return std::unique_ptr<render::DrawnFrame>(std::move(f));
}

void DrawnFrame::read_times()
{
    ID3D11DeviceContext &c = *device_.context.Get();
    auto ask = [&](ID3D11Query *query, auto &out) {     // the card is past it: the answer is here, or a moment away
        for (int i = 0; i < 1000; ++i) {
            const HRESULT r = c.GetData(query, &out, sizeof out, 0);
            if (r != S_FALSE) return r == S_OK;
            Sleep(0);
        }
        return false;
    };
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT steady{};
    if (marks_.size() < 2 || !ask(steady_.Get(), steady) || steady.Disjoint || steady.Frequency == 0) return;
    const double a_ms = static_cast<double>(steady.Frequency) / 1000;
    std::uint64_t first = 0, before = 0;
    for (std::size_t i = 0; i < marks_.size(); ++i) {
        std::uint64_t at = 0;
        if (!ask(clock_[i].Get(), at)) return;
        if (i > 0) add_time(marks_[i].c_str(), at > before ? static_cast<double>(at - before) / a_ms : 0);
        else first = at;
        before = at;
    }
    began_ms_ = static_cast<double>(first) / a_ms;
    ended_ms_ = static_cast<double>(before) / a_ms;
}

Answer DrawnFrame::wait()
{
    if (!pending_) return Answer::fine;
    if (const Answer a = device_.progress.wait(sent_); a != Answer::fine) {
        device_.still_there("waiting for the card");
        return a;
    }
    pending_ = false;
    kept_.clear();
    times_.clear();
    began_ms_ = ended_ms_ = 0;
    read_times();
    D3D11_MAPPED_SUBRESOURCE open{};
    if (SUCCEEDED(device_.context->Map(counted_back_.Get(), 0, D3D11_MAP_READ, 0, &open))) {
        std::memcpy(&told_, open.pData, sizeof told_);
        device_.context->Unmap(counted_back_.Get(), 0);
    }
    return Answer::fine;
}

render::Commands &DrawnFrame::begin()
{
    memory.clear();
    marks_.clear();
    recorded_.start();
    recorded_.fill(*counted_, 0, counted_->size(), 0);
    device_.context->Begin(steady_.Get());
    return recorded_;
}

Answer DrawnFrame::submit(Window *)
{
    device_.context->End(steady_.Get());
    device_.context->CopyResource(counted_back_.Get(), own(*counted_).handle());
    sent_ = device_.progress.mark();
    device_.tell_complaints();
    const Answer a = device_.still_there("sending a picture to the card");
    pending_ = a == Answer::fine;
    return a;
}

void DrawnFrame::mark(const char *name)
{
    if (marks_.size() >= kMarks) return;
    device_.context->End(clock_[marks_.size()].Get());
    marks_.push_back(name);
}

} // namespace render::d3d11
