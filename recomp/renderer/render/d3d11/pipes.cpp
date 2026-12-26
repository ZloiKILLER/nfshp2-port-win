#include "render/d3d11/pipes.h"

#include <atomic>
#include <format>
#include <vector>

#include "core/log.h"
#include "render/direct3d_shaders.h"

namespace render::d3d11 {
namespace {

DXGI_FORMAT number_format(VertexValue::Kind kind)
{
    switch (kind) {
    case VertexValue::Kind::f2: return DXGI_FORMAT_R32G32_FLOAT;
    case VertexValue::Kind::f3: return DXGI_FORMAT_R32G32B32_FLOAT;
    case VertexValue::Kind::f4: return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case VertexValue::Kind::half4: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case VertexValue::Kind::short4: return DXGI_FORMAT_R16G16B16A16_UINT;
    case VertexValue::Kind::unsigned_10_10_10_2: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case VertexValue::Kind::u1: return DXGI_FORMAT_R32_UINT;
    case VertexValue::Kind::u2: return DXGI_FORMAT_R32G32_UINT;
    case VertexValue::Kind::u4: return DXGI_FORMAT_R32G32B32A32_UINT;
    }
    return DXGI_FORMAT_UNKNOWN;
}

bool is_mesh(Vertices v) { return v == Vertices::mesh || v == Vertices::mesh_lit || v == Vertices::mesh_place || v == Vertices::mesh_holes; }

} // namespace

HRESULT Pipes::make_states()
{
    ID3D11Device &d = *device_.device.Get();
    D3D11_SAMPLER_DESC sampler{};
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    sampler.MaxAnisotropy = 1;
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    HRESULT r = d.CreateSamplerState(&sampler, &nearest_);
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    if (SUCCEEDED(r)) r = d.CreateSamplerState(&sampler, &linear_);
    for (const Hides hides : {Hides::nothing, Hides::front}) {
        D3D11_RASTERIZER_DESC raster{};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = hides == Hides::front ? D3D11_CULL_FRONT : D3D11_CULL_NONE;
        raster.FrontCounterClockwise = TRUE;
        raster.DepthClipEnable = TRUE;
        raster.ScissorEnable = TRUE;
        if (SUCCEEDED(r)) r = d.CreateRasterizerState(&raster, &rasters_[hides]);
    }
    for (const Mix mix : {Mix::replace, Mix::over, Mix::air, Mix::largest, Mix::take, Mix::turn}) {
        D3D11_BLEND_DESC blend{};
        D3D11_RENDER_TARGET_BLEND_DESC &t = blend.RenderTarget[0];
        t.BlendEnable = mix != Mix::replace;
        t.SrcBlend = t.SrcBlendAlpha = D3D11_BLEND_ONE;
        t.DestBlend = mix == Mix::air || mix == Mix::turn ? D3D11_BLEND_SRC_ALPHA : D3D11_BLEND_INV_SRC_ALPHA;
        t.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        t.BlendOp = t.BlendOpAlpha = mix == Mix::largest ? D3D11_BLEND_OP_MAX : mix == Mix::take ? D3D11_BLEND_OP_REV_SUBTRACT : mix == Mix::turn ? D3D11_BLEND_OP_SUBTRACT : D3D11_BLEND_OP_ADD;
        t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (SUCCEEDED(r)) r = d.CreateBlendState(&blend, &mixes_[mix]);
    }
    return r;
}

HRESULT Pipes::make_graphics(Pipe pipe)
{
    ID3D11Device &d = *device_.device.Get();
    const Recipe &r = recipe(pipe);
    const shaders::Codes code = shaders::codes_of(pipe);
    GraphicsPipe &p = graphics_[static_cast<std::size_t>(pipe)];
    p.recipe = &r;
    p.mix = mixes_.at(r.mix);
    p.raster = rasters_.at(r.hides);
    p.shape = r.shape == Shape::strip ? D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    p.merged = is_mesh(r.vertices);
    p.asks_first_instance = code.asks_first_instance;
    p.vertex_slots = code.vertex_slots;
    p.fragment_slots = code.fragment_slots;
    if (const HRESULT made = d.CreateVertexShader(code.vertex.data(), code.vertex.size(), nullptr, &p.vertex); FAILED(made)) return made;
    if (const HRESULT made = d.CreatePixelShader(code.fragment.data(), code.fragment.size(), nullptr, &p.fragment); FAILED(made)) return made;
    if (p.merged || r.vertices == Vertices::none) return S_OK;
    const VertexLayout in = vertex_layout(r.vertices);
    std::vector<D3D11_INPUT_ELEMENT_DESC> numbers;
    for (const VertexValue &v : std::span(in.values).first(in.value_count)) {
        const bool once_a_draw = in.buffers[v.buffer].once_a_draw;
        numbers.push_back({"TEXCOORD", v.location, number_format(v.kind), v.buffer, v.at, once_a_draw ? D3D11_INPUT_PER_INSTANCE_DATA : D3D11_INPUT_PER_VERTEX_DATA, once_a_draw ? 1u : 0u});
    }
    p.buffers = in.buffer_count;
    for (std::uint32_t i = 0; i < in.buffer_count; ++i) p.strides[i] = in.buffers[i].size;
    return d.CreateInputLayout(numbers.data(), static_cast<UINT>(numbers.size()), code.vertex.data(), code.vertex.size(), &p.layout);
}

core::Result<bool> Pipes::make(core::JobPool *jobs)
{
    ID3D11Device &d = *device_.device.Get();
    if (const HRESULT r = make_states(); FAILED(r)) return core::Error{"the states to draw with cannot be made: " + result_text(r)};
    std::atomic<int> failed = 0;
    constexpr std::size_t kGraphics = static_cast<std::size_t>(Pipe::count), kAll = kGraphics + static_cast<std::size_t>(ComputePipe::count);
    auto make = [&](std::size_t first, std::size_t last) {
        for (std::size_t i = first; i < last; ++i) {
            HRESULT r = S_OK;
            const char *name = "";
            if (i < kGraphics) {
                name = recipe(static_cast<Pipe>(i)).name;
                r = make_graphics(static_cast<Pipe>(i));
            } else {
                const ComputePipe pipe = static_cast<ComputePipe>(i - kGraphics);
                const shaders::ComputeCodes code = shaders::code_of(pipe);
                ComputeCode &c = compute_[i - kGraphics];
                name = name_of(pipe);
                c.slots = code.slots;
                r = d.CreateComputeShader(code.code.data(), code.code.size(), nullptr, &c.shader);
            }
            if (SUCCEEDED(r)) continue;
            core::log_error("the shaders of '{}' cannot be made: {}", name, result_text(r));
            ++failed;
        }
    };
    // The first pipe alone. Intel's driver (UHD 630, 31.0.101.2145) makes the queue of its compilers with a device's first shader and lets
    // other threads see it before it is filled: a second new shader at that moment ends the program inside the driver.
    make(0, 1);
    if (jobs) jobs->parallel_for(kAll - 1, 1, [&](std::size_t first, std::size_t last) { make(first + 1, last + 1); });
    else make(1, kAll);
    const shaders::Codes code = shaders::smaller();
    smaller_.vertex = graphics_[static_cast<std::size_t>(Pipe::compose)].vertex;               // full_screen.vert
    smaller_.mix = mixes_.at(Mix::replace);
    smaller_.raster = rasters_.at(Hides::nothing);
    smaller_.fragment_slots = code.fragment_slots;
    if (FAILED(d.CreatePixelShader(code.fragment.data(), code.fragment.size(), nullptr, &smaller_.fragment))) ++failed;
    if (failed > 0) return core::Error{std::format("{} of the {} pipes cannot be made", failed.load(), kAll)};
    return true;
}

ID3D11DepthStencilState *Pipes::depth_state(const DepthState &state)
{
    ComPtr<ID3D11DepthStencilState> &made = depths_[state];
    if (made) return made.Get();
    D3D11_DEPTH_STENCIL_DESC desc{};
    desc.DepthEnable = state.depth != DepthRule::none;
    desc.DepthWriteMask = state.writes ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    desc.DepthFunc = state.depth == DepthRule::behind ? D3D11_COMPARISON_LESS : D3D11_COMPARISON_GREATER_EQUAL;
    desc.StencilEnable = state.stencil != StencilRule::none;
    desc.StencilReadMask = 255;
    desc.StencilWriteMask = state.stencil == StencilRule::write ? 255 : 0;
    D3D11_DEPTH_STENCILOP_DESC &face = desc.FrontFace;
    face.StencilFailOp = face.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    face.StencilPassOp = state.stencil == StencilRule::write ? D3D11_STENCIL_OP_REPLACE : D3D11_STENCIL_OP_KEEP;
    face.StencilFunc = state.stencil == StencilRule::world_only    ? D3D11_COMPARISON_EQUAL
                       : state.stencil == StencilRule::others_only ? D3D11_COMPARISON_NOT_EQUAL
                                                                   : D3D11_COMPARISON_ALWAYS;
    desc.BackFace = desc.FrontFace;
    if (const HRESULT r = device_.device->CreateDepthStencilState(&desc, &made); FAILED(r)) core::log_error("a depth state cannot be made: {}", result_text(r));
    return made.Get();
}

} // namespace render::d3d11
