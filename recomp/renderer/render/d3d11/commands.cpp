#include "render/d3d11/commands.h"

#include <algorithm>
#include <cstring>

#include "core/bytes.h"
#include "core/log.h"
#include "core/require.h"
#include "render/direct3d_shaders.h"
#include "render/records.h"

namespace render::d3d11 {
namespace {

ComPtr<ID3D11Buffer> constant_block(ID3D11Device &device, std::uint64_t size)
{
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = static_cast<UINT>((size + 15) / 16 * 16);
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ComPtr<ID3D11Buffer> out;
    if (const HRESULT r = device.CreateBuffer(&desc, nullptr, &out); FAILED(r)) core::log_error("a block of constants cannot be made: {}", result_text(r));
    return out;
}

void write_whole(ID3D11DeviceContext &context, ID3D11Buffer *block, std::span<const std::byte> bytes)
{
    D3D11_MAPPED_SUBRESOURCE open{};
    if (!block || FAILED(context.Map(block, 0, D3D11_MAP_WRITE_DISCARD, 0, &open))) return;
    std::memcpy(open.pData, bytes.data(), bytes.size());
    context.Unmap(block, 0);
}

std::uint32_t side(std::uint32_t whole, std::uint32_t level) { return std::max(whole >> level, 1u); }

} // namespace

Commands::Commands(Memory &memory, Pipes &pipes, const TextureTable *textures, bool checks)
    : device_(memory.device()), pipes_(pipes), textures_(textures), context_(*memory.device().context.Get()), checks_(checks),
      pushed_(constant_block(*memory.device().device.Get(), sizeof pushed_now_)), first_instance_(constant_block(*memory.device().device.Get(), 16))
{
}

void Commands::start()
{
    context_.ClearState();
    set_count_ = 0;
    seen_ = {};
    writes_ = {};
    write_count_ = 0;
    pipe_ = nullptr;
    code_ = nullptr;
    depth_stale_ = true;
    pushed_size_ = 0;
    uniforms_.clear();
    for (Block &b : blocks_) b.taken = false;
    ID3D11Buffer *const pushed = pushed_.Get(), *const first = first_instance_.Get();
    context_.VSSetConstantBuffers(kPushed, 1, &pushed);
    context_.PSSetConstantBuffers(kPushed, 1, &pushed);
    context_.CSSetConstantBuffers(kPushed, 1, &pushed);
    context_.VSSetConstantBuffers(kFirstInstance, 1, &first);
    first_instance_now_ = 0;
    write_whole(context_, first, std::as_bytes(std::span(&first_instance_now_, 1)));
}

// ---- what shaders see ----

void Commands::forget_reads()
{
    for (Seen &s : seen_) s.known = 0;
}

void Commands::read(Stage stage, std::uint32_t slot, ID3D11ShaderResourceView *view)
{
    Seen &s = seen_[stage];
    const std::uint64_t bit = std::uint64_t{1} << slot;
    if ((s.known & bit) != 0 && s.reads[slot] == view) return;
    s.known |= bit;
    s.reads[slot] = view;
    switch (stage) {
    case kVertex: context_.VSSetShaderResources(slot, 1, &view); break;
    case kFragment: context_.PSSetShaderResources(slot, 1, &view); break;
    case kCompute: context_.CSSetShaderResources(slot, 1, &view); break;
    case kStages: break;
    }
}

void Commands::sample(Stage stage, std::uint32_t slot, ID3D11SamplerState *sampler)
{
    if (seen_[stage].samplers[slot] == sampler) return;
    seen_[stage].samplers[slot] = sampler;
    switch (stage) {
    case kVertex: context_.VSSetSamplers(slot, 1, &sampler); break;
    case kFragment: context_.PSSetSamplers(slot, 1, &sampler); break;
    case kCompute: context_.CSSetSamplers(slot, 1, &sampler); break;
    case kStages: break;
    }
}

void Commands::uniform(Stage stage, ID3D11Buffer *block)
{
    if (seen_[stage].uniform == block) return;
    seen_[stage].uniform = block;
    switch (stage) {
    case kVertex: context_.VSSetConstantBuffers(kUniform, 1, &block); break;
    case kFragment: context_.PSSetConstantBuffers(kUniform, 1, &block); break;
    case kCompute: context_.CSSetConstantBuffers(kUniform, 1, &block); break;
    case kStages: break;
    }
}

// The processor wrote it once for this picture: so does the card's copy.
ID3D11Buffer *Commands::uniform_of(const Bound &bound)
{
    ID3D11Buffer *&known = uniforms_[{bound.buffer, bound.at}];
    if (known) return known;
    auto it = std::find_if(blocks_.begin(), blocks_.end(), [&](const Block &b) { return !b.taken && b.size == bound.bytes; });
    if (it == blocks_.end()) it = blocks_.insert(blocks_.end(), {constant_block(*device_.device.Get(), bound.bytes), bound.bytes, false});
    it->taken = true;
    write_whole(context_, it->buffer.Get(), bound.buffer->mapped().subspan(static_cast<std::size_t>(bound.at), static_cast<std::size_t>(bound.bytes)));
    known = it->buffer.Get();
    return known;
}

Set Commands::keep(SetKind kind, std::span<const Bound> entries)
{
    if (set_count_ == sets_.size()) sets_.emplace_back();
    sets_[set_count_].assign(entries.begin(), entries.end());
    return {kind, set_count_++};
}

void Commands::bind(const Set &set)
{
    if (set.kind == SetKind::count || set.value >= set_count_) return;
    const bool drawn_with = set.kind == SetKind::view || set.kind == SetKind::screen || set.kind == SetKind::lamps;
    if (!drawn_with) {
        writes_ = {};
        write_count_ = 0;
    }
    for (const Bound &b : sets_[static_cast<std::size_t>(set.value)]) {
        const std::uint32_t slot = kFirstOfSet + b.binding, samplers = kSetSamplers + b.binding % 4;
        const int written = shaders::written_slot(set.kind, b.binding);
        switch (b.kind) {
        case Bound::Kind::uniform: {
            ID3D11Buffer *const block = uniform_of(b);
            if (drawn_with) uniform(kVertex, block), uniform(kFragment, block);
            else uniform(kCompute, block);
            break;
        }
        case Bound::Kind::storage: {
            Buffer &buffer = own(*b.buffer);
            if (written >= 0) {         // what the processor writes stands in for something that is not there: nothing is read of it, and it takes nothing
                writes_[static_cast<std::size_t>(written)] = buffer.mapped().empty() ? buffer.writable(b.at) : nullptr;
                write_count_ = std::max(write_count_, static_cast<std::uint32_t>(written) + 1);
                break;
            }
            buffer.bring(b.at, b.bytes == Bound::kAll ? buffer.size() - b.at : b.bytes);
            read(!drawn_with ? kCompute : set.kind == SetKind::view ? kVertex : kFragment, slot, buffer.readable(b.at));
            break;
        }
        case Bound::Kind::sampled: {
            ID3D11ShaderResourceView *const view = b.level == Bound::kWhole ? own(*b.image).sampled() : own(*b.image).sampled(b.level, b.layer);
            const Stage stage = drawn_with ? kFragment : kCompute;
            read(stage, slot, view);
            sample(stage, samplers, pipes_.sampler(b.filter));
            if (set.kind == SetKind::view && b.binding == 5) read(kVertex, slot, view), sample(kVertex, samplers, pipes_.sampler(b.filter));              // the sun asks the depth
            break;
        }
        case Bound::Kind::stored:
            writes_[static_cast<std::size_t>(written)] = own(*b.image).stored(b.level);
            write_count_ = std::max(write_count_, static_cast<std::uint32_t>(written) + 1);
            break;
        }
    }
}

void Commands::bind(const TextureWindow &window)
{
    for (std::uint32_t i = 0; i < window.count; ++i) {
        read(kFragment, i, textures_->page(window.what[i]));
        sample(kFragment, i, textures_->sampler(window.what[i]));
    }
}

void Commands::constants(std::span<const std::byte> bytes)
{
    core::require(bytes.size() <= pushed_now_.size(), "more constants than there is room for");
    if (bytes.size() == pushed_size_ && std::memcmp(bytes.data(), pushed_now_.data(), bytes.size()) == 0) return;
    std::memcpy(pushed_now_.data(), bytes.data(), bytes.size());
    pushed_size_ = bytes.size();
    write_whole(context_, pushed_.Get(), std::span(pushed_now_).first(pushed_size_));
}

// ---- drawing ----

void Commands::begin_pass(const PassInfo &pass)
{
    std::array<ID3D11RenderTargetView *, 4> targets{};
    std::uint32_t count = 0;
    for (const ColorTarget &c : pass.colors) {
        ID3D11RenderTargetView *const target = own(*c.image).target(0, c.layer);
        targets[count++] = target;
        const float black[4] = {0, 0, 0, c.alpha};
        if (c.clear && target) context_.ClearRenderTargetView(target, black);
    }
    ID3D11DepthStencilView *depth = nullptr;
    if (pass.depth) {
        depth = own(*pass.depth).depth(!pass.writes_depth);
        if (pass.clear_depth && depth) context_.ClearDepthStencilView(depth, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0, 0);              // far away
    }
    context_.OMSetRenderTargets(count, targets.data(), depth);
    forget_reads();
    view(pass.extent);
    const PixelRect area = pass.area.size.width > 0 ? pass.area : PixelRect{0, 0, pass.extent};
    clip(area.x, area.y, area.size.width, area.size.height);
}

void Commands::end_pass() { context_.OMSetRenderTargets(0, nullptr, nullptr); }

void Commands::view(float x, float y, float width, float height, float near_depth, float far_depth)
{
    const D3D11_VIEWPORT v{x, y, width, height, near_depth, far_depth};
    context_.RSSetViewports(1, &v);
}

void Commands::clip(std::int32_t x, std::int32_t y, std::uint32_t width, std::uint32_t height)
{
    const D3D11_RECT r{x, y, x + static_cast<LONG>(width), y + static_cast<LONG>(height)};
    context_.RSSetScissorRects(1, &r);
}

void Commands::bind(Pipe pipe) { bind(pipes_[pipe]); }

void Commands::bind(const GraphicsPipe &pipe)
{
    if (pipe_ == &pipe) return;
    const GraphicsPipe *const before = pipe_;
    pipe_ = &pipe;
    if (!before || before->vertex != pipe.vertex) context_.VSSetShader(pipe.vertex.Get(), nullptr, 0);
    if (!before || before->fragment != pipe.fragment) context_.PSSetShader(pipe.fragment.Get(), nullptr, 0);
    if (!before || before->layout != pipe.layout) context_.IASetInputLayout(pipe.layout.Get());
    if (!before || before->shape != pipe.shape) context_.IASetPrimitiveTopology(pipe.shape);
    if (!before || before->mix != pipe.mix) context_.OMSetBlendState(pipe.mix.Get(), nullptr, 0xffffffffu);
    if (!before || before->raster != pipe.raster) context_.RSSetState(pipe.raster.Get());
    depth_stale_ = true;
}

void Commands::depth(bool tests, bool writes)
{
    tests_ = tests;
    writes_depth_ = writes;
    depth_stale_ = true;
}

void Commands::stencil(bool tests, std::uint8_t value)
{
    stencils_ = tests;
    stencil_ = value;
    depth_stale_ = true;
}

void Commands::set_depth_state()
{
    depth_stale_ = false;
    DepthState s;
    std::uint8_t value = 0;
    if (pipe_->recipe && pipe_->recipe->told_depth()) {
        if (tests_) s.depth = pipe_->recipe->depth == DepthRule::none ? DepthRule::at_least : pipe_->recipe->depth;
        if (stencils_) s.stencil = pipe_->recipe->stencil;
        s.writes = tests_ && writes_depth_;
        value = stencil_;
    }
    context_.OMSetDepthStencilState(pipes_.depth_state(s), value);
}

void Commands::vertices(std::span<const BufferPlace> buffers)
{
    for (const BufferPlace &b : buffers) own(*b.buffer).bring(b.at, b.bytes);
    if (pipe_->merged) {
        for (std::uint32_t i = 0; i < buffers.size(); ++i) read(kVertex, kMeshVertices + i, own(*buffers[i].buffer).readable(buffers[i].at));
        return;
    }
    std::array<ID3D11Buffer *, 2> handles{};
    std::array<UINT, 2> at{};
    const std::uint32_t count = static_cast<std::uint32_t>(std::min(buffers.size(), handles.size()));
    for (std::uint32_t i = 0; i < count; ++i) handles[i] = own(*buffers[i].buffer).handle(), at[i] = static_cast<UINT>(buffers[i].at);
    context_.IASetVertexBuffers(0, count, handles.data(), pipe_->strides.data(), at.data());
}

void Commands::indices(const BufferPlace &place, bool wide)
{
    Buffer &b = own(*place.buffer);
    b.bring(place.at, place.bytes);
    context_.IASetIndexBuffer(b.handle(), wide ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, static_cast<UINT>(place.at));
}

void Commands::ready_to_draw(std::uint32_t first_instance)
{
    if (depth_stale_) set_depth_state();
    if (pipe_->asks_first_instance && first_instance != first_instance_now_) {
        first_instance_now_ = first_instance;
        write_whole(context_, first_instance_.Get(), std::as_bytes(std::span(&first_instance_now_, 1)));
    }
    if (!checks_) return;
    const char *const name = pipe_->recipe ? pipe_->recipe->name : "smaller";
    check(name, kVertex, pipe_->vertex_slots);
    check(name, kFragment, pipe_->fragment_slots);
}

void Commands::draw(std::uint32_t vertices, std::uint32_t instances, std::uint32_t first_instance)
{
    ready_to_draw(first_instance);
    context_.DrawInstanced(vertices, instances, 0, first_instance);
}

void Commands::draw_indexed(std::uint32_t indices, std::uint32_t first_index, std::int32_t first_vertex, std::uint32_t first_instance)
{
    ready_to_draw(first_instance);
    context_.DrawIndexedInstanced(indices, 1, first_index, first_vertex, first_instance);
}

void Commands::draw_commands(const BufferPlace &commands, std::uint32_t count, const BufferPlace &)
{
    ready_to_draw(0);
    const Buffer &b = own(*commands.buffer);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint64_t at = commands.at + i * sizeof(DrawCommand);
        if (b.mapped().empty()) {
            context_.DrawIndexedInstancedIndirect(b.handle(), static_cast<UINT>(at));
            continue;
        }
        if (const auto c = core::read_at<DrawCommand>(b.mapped(), static_cast<std::size_t>(at))) context_.DrawIndexedInstanced(c->index_count, c->instance_count, c->first_index, c->first_vertex, c->first_instance);
    }
}

// ---- compute ----

void Commands::bind(ComputePipe pipe)
{
    code_ = &pipes_[pipe];
    code_name_ = name_of(pipe);
    context_.CSSetShader(code_->shader.Get(), nullptr, 0);
}

template <class Work>
void Commands::compute(const Work &work)
{
    context_.CSSetUnorderedAccessViews(0, write_count_, writes_.data(), nullptr);
    if (checks_) check(code_name_, kCompute, code_->slots);
    work();
    const std::array<ID3D11UnorderedAccessView *, kWrites> none{};
    context_.CSSetUnorderedAccessViews(0, write_count_, none.data(), nullptr);                 // so that it can be read from now on
    forget_reads();
}

void Commands::dispatch(std::uint32_t x, std::uint32_t y, std::uint32_t z)
{
    compute([&] { context_.Dispatch(x, y, z); });
}

void Commands::dispatch_told(const BufferPlace &groups)
{
    compute([&] { context_.DispatchIndirect(own(*groups.buffer).handle(), static_cast<UINT>(groups.at)); });
}

// ---- copies ----

void Commands::copy(const render::Buffer &from, std::uint64_t from_at, render::Buffer &to, std::uint64_t to_at, std::uint64_t size)
{
    if (size == 0) return;
    if (!from.mapped().empty()) {
        const D3D11_BOX box{static_cast<UINT>(to_at), 0, 0, static_cast<UINT>(to_at + size), 1, 1};
        context_.UpdateSubresource(own(to).handle(), 0, &box, from.mapped().data() + from_at, 0, 0);
        return;
    }
    const D3D11_BOX box{static_cast<UINT>(from_at), 0, 0, static_cast<UINT>(from_at + size), 1, 1};
    context_.CopySubresourceRegion(own(to).handle(), 0, static_cast<UINT>(to_at), 0, 0, own(from).handle(), 0, &box);
}

void Commands::copy(const render::Buffer &from, std::uint64_t from_at, render::Image &to)
{
    const Image &i = own(to);
    context_.UpdateSubresource(i.handle(), i.part(0), nullptr, from.mapped().data() + from_at, i.info().width * pixel_bytes(i.info().format), 0);
}

void Commands::copy(render::Image &from, render::Buffer &to)
{
    const Image &i = own(from);
    D3D11_TEXTURE2D_DESC desc{};
    i.handle()->GetDesc(&desc);
    desc.MipLevels = desc.ArraySize = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (const HRESULT r = device_.device->CreateTexture2D(&desc, nullptr, &staging); FAILED(r)) {
        core::log_error("no memory to read a picture back: {}", result_text(r));
        return;
    }
    context_.CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, i.handle(), i.part(0), nullptr);
    own(to).expect(std::move(staging), pixel_bytes(i.info().format), i.info().format == Format::depth ? 8 : pixel_bytes(i.info().format));
}

void Commands::copy(render::Image &from, render::Image &to)
{
    context_.CopySubresourceRegion(own(to).handle(), own(to).part(0), 0, 0, 0, own(from).handle(), own(from).part(0), nullptr);
}

void Commands::fill(render::Buffer &buffer, std::uint64_t at, std::uint64_t size, std::uint32_t value)
{
    if (at == 0 && size >= buffer.size()) {
        const UINT values[4] = {value, value, value, value};
        context_.ClearUnorderedAccessViewUint(own(buffer).writable(0), values);
        return;
    }
    const std::vector<std::uint32_t> values(static_cast<std::size_t>(size / 4), value);
    const D3D11_BOX box{static_cast<UINT>(at), 0, 0, static_cast<UINT>(at + size), 1, 1};
    context_.UpdateSubresource(own(buffer).handle(), 0, &box, values.data(), 0, 0);
}

void Commands::smaller_levels(render::Image &image, Extent used)
{
    Image &i = own(image);
    bind(pipes_.smaller());
    for (std::uint32_t level = 1; level < i.info().levels; ++level) {
        const Extent from{side(used.width, level - 1), side(used.height, level - 1)}, to{side(used.width, level), side(used.height, level)};
        ID3D11RenderTargetView *const target = i.target(level, 0);
        context_.OMSetRenderTargets(1, &target, nullptr);
        forget_reads();
        read(kFragment, kFirstOfSet, i.sampled(level - 1, 0));
        sample(kFragment, kSetSamplers, pipes_.sampler(Filter::linear));
        view(render::Extent{to});
        clip(0, 0, to.width, to.height);
        // the shader steps two pixels for each of its own: exactly that where a side halves without a rest
        const float step[2] = {static_cast<float>(from.width) / static_cast<float>(to.width) * 0.5f / static_cast<float>(side(i.info().width, level - 1)),
                               static_cast<float>(from.height) / static_cast<float>(to.height) * 0.5f / static_cast<float>(side(i.info().height, level - 1))};
        constants(step);
        draw(3, 1, 0);
    }
    end_pass();
}

// ---- checks ----

// Nothing on this machine may tell of a view the system took away because the same thing is written, or of one nobody bound.
void Commands::check(const char *name, Stage stage, const ShaderSlots &slots)
{
    constexpr std::array<char, kStages> kLetters{'v', 'f', 'c'};
    auto say = [&](char kind, std::uint32_t slot) { core::log_error("'{}', {} shader: nothing in {}{}", name, kLetters[stage], kind, slot); };
    std::array<ID3D11ShaderResourceView *, kReads> reads{};
    std::array<ID3D11SamplerState *, kSamplers> samplers{};
    std::array<ID3D11Buffer *, 3> blocks{};
    std::array<ID3D11UnorderedAccessView *, kWrites> writes{};
    switch (stage) {
    case kVertex: context_.VSGetShaderResources(0, kReads, reads.data()), context_.VSGetSamplers(0, kSamplers, samplers.data()), context_.VSGetConstantBuffers(0, 3, blocks.data()); break;
    case kFragment: context_.PSGetShaderResources(0, kReads, reads.data()), context_.PSGetSamplers(0, kSamplers, samplers.data()), context_.PSGetConstantBuffers(0, 3, blocks.data()); break;
    case kCompute:
        context_.CSGetShaderResources(0, kReads, reads.data()), context_.CSGetSamplers(0, kSamplers, samplers.data()), context_.CSGetConstantBuffers(0, 3, blocks.data());
        context_.CSGetUnorderedAccessViews(0, kWrites, writes.data());
        break;
    case kStages: break;
    }
    for (std::uint32_t i = kFirstOfSet; i < kReads; ++i)                    // the pages of a window are fewer than the shader names
        if ((slots.reads >> i & 1u) != 0 && !reads[i]) say('t', i);
    for (std::uint32_t i = kSetSamplers; i < kSamplers; ++i)
        if ((slots.samplers >> i & 1u) != 0 && !samplers[i]) say('s', i);
    for (std::uint32_t i = 0; i < blocks.size(); ++i)
        if ((slots.constants >> i & 1u) != 0 && !blocks[i]) say('b', i);
    for (std::uint32_t i = 0; i < kWrites; ++i)
        if ((slots.writes >> i & 1u) != 0 && !writes[i] && writes_[i]) say('u', i);
    auto release = [](auto &all) {
        for (auto *one : all)
            if (one) one->Release();
    };
    release(reads), release(samplers), release(blocks), release(writes);
}

} // namespace render::d3d11
