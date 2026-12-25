// render/pipes.inc as Direct3D 11 draws it, all made before the first picture: shaders, and the states they draw with.
#pragma once
#include <array>
#include <map>
#include <memory>

#include "core/jobs.h"
#include "render/card/frame.h"
#include "render/d3d11/device.h"
#include "render/d3d11/slots.h"
#include "render/pipes.h"

namespace render::d3d11 {

struct GraphicsPipe {
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> fragment;
    ComPtr<ID3D11InputLayout> layout;   // null: the shader fetches for itself
    ComPtr<ID3D11BlendState> mix;
    ComPtr<ID3D11RasterizerState> raster;
    D3D11_PRIMITIVE_TOPOLOGY shape = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    const Recipe *recipe = nullptr;
    std::array<UINT, 2> strides{};
    std::uint32_t buffers = 0;
    bool merged = false;                // a mesh: mesh_words.glsl
    bool asks_first_instance = false;
    ShaderSlots vertex_slots, fragment_slots;
};
struct ComputeCode {
    ComPtr<ID3D11ComputeShader> shader;
    ShaderSlots slots;
};

struct DepthState {
    DepthRule depth = DepthRule::none;
    StencilRule stencil = StencilRule::none;
    bool writes = false;
    auto operator<=>(const DepthState &) const = default;
};

class Pipes {
public:
    explicit Pipes(Device &device) : device_(device) {}
    core::Result<bool> make(core::JobPool *jobs);

    const GraphicsPipe &operator[](Pipe pipe) const { return graphics_[static_cast<std::size_t>(pipe)]; }
    const ComputeCode &operator[](ComputePipe pipe) const { return compute_[static_cast<std::size_t>(pipe)]; }
    const GraphicsPipe &smaller() const { return smaller_; }
    ID3D11SamplerState *sampler(Filter filter) const { return filter == Filter::linear ? linear_.Get() : nearest_.Get(); }
    ID3D11DepthStencilState *depth_state(const DepthState &state);          // on the drawing thread

private:
    HRESULT make_graphics(Pipe pipe);
    HRESULT make_states();

    Device &device_;
    std::array<GraphicsPipe, static_cast<std::size_t>(Pipe::count)> graphics_;
    std::array<ComputeCode, static_cast<std::size_t>(ComputePipe::count)> compute_;
    GraphicsPipe smaller_;              // smaller.frag
    ComPtr<ID3D11SamplerState> nearest_, linear_;
    std::map<Mix, ComPtr<ID3D11BlendState>> mixes_;
    std::map<Hides, ComPtr<ID3D11RasterizerState>> rasters_;
    std::map<DepthState, ComPtr<ID3D11DepthStencilState>> depths_;
};

} // namespace render::d3d11
