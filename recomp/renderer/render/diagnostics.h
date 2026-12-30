// Switches for tests and measurements, set by code before a renderer is made. The program leaves them alone.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace render {

enum class CullOn : std::uint8_t { chosen_for_the_card, card, processor };

struct ShaderCost {                     // what the driver says of one shader of a pipeline
    std::string pipeline;
    std::string stage;                  // with the width it runs at, as the driver names it: "SIMD16 Fragment Shader"
    std::uint64_t instructions = 0;
    std::uint64_t cycles = 0;
};

struct Diagnostics {
    CullOn cull_on = CullOn::chosen_for_the_card;
    bool occlusion = true;              // false: what is hidden is drawn too, to see that nothing visible gets lost
    bool small_smoke = true;            // false: all smoke is drawn at the picture's own size, to see what the smaller pictures change
    bool misread_counts = false;        // every command of a list is drawn, as by a driver that misreads their number; the rest of it is made empty (CardTraits::empties_rest)
    bool past_white_alone = false;      // RenderSettings::hdr is drawn without a window that can show it: for Renderer::read_light
    bool shader_costs = false;          // collect ShaderCost for every pipeline, if the driver tells
};

Diagnostics &diagnostics();
std::vector<ShaderCost> &shader_costs();                // filled by Renderer::create

} // namespace render
