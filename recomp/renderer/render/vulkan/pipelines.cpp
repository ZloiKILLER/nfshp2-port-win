#include "render/vulkan/pipelines.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <span>
#include <vector>

#include "core/files.h"
#include "core/log.h"
#include "render/diagnostics.h"
#include "render/shaders.h"
#include "render/vulkan/memory.h"
#include "render/vulkan/texture_table.h"

namespace render::vulkan {
namespace {

using Code = std::span<const std::uint32_t>;

struct Shaders {
    Code vertex, fragment;
};
Shaders code_of(Pipe pipe)
{
    using namespace shaders;
    switch (pipe) {
#define PIPE(id, name, vertex, fragment, ...) \
    case Pipe::id: return {vertex, fragment};
#define COMPUTE_PIPE(...)
#include "render/pipes.inc"
#undef PIPE
#undef COMPUTE_PIPE
    case Pipe::count: break;
    }
    return {};
}

Code code_of(ComputePipe pipe)
{
    using namespace shaders;
    switch (pipe) {
#define PIPE(...)
#define COMPUTE_PIPE(id, name, shader, sees) \
    case ComputePipe::id: return shader;
#include "render/pipes.inc"
#undef PIPE
#undef COMPUTE_PIPE
    case ComputePipe::count: break;
    }
    return {};
}

SetKind set_of(ComputePipe pipe)
{
    switch (pipe) {
#define PIPE(...)
#define COMPUTE_PIPE(id, name, shader, sees) \
    case ComputePipe::id: return SetKind::sees;
#include "render/pipes.inc"
#undef PIPE
#undef COMPUTE_PIPE
    case ComputePipe::count: break;
    }
    return SetKind::count;
}

VkFormat vk_format(VertexValue::Kind kind)
{
    switch (kind) {
    case VertexValue::Kind::f2: return VK_FORMAT_R32G32_SFLOAT;
    case VertexValue::Kind::f3: return VK_FORMAT_R32G32B32_SFLOAT;
    case VertexValue::Kind::f4: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case VertexValue::Kind::half4: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case VertexValue::Kind::short4: return VK_FORMAT_R16G16B16A16_UINT;
    case VertexValue::Kind::unsigned_10_10_10_2: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    case VertexValue::Kind::u1: return VK_FORMAT_R32_UINT;
    case VertexValue::Kind::u2: return VK_FORMAT_R32G32_UINT;
    case VertexValue::Kind::u4: return VK_FORMAT_R32G32B32A32_UINT;
    }
    return VK_FORMAT_UNDEFINED;
}

class ShaderModule {
public:
    ShaderModule(VkDevice device, Code code) : device_(device)
    {
        VkShaderModuleCreateInfo info{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = code.size_bytes();
        info.pCode = code.data();
        vkCreateShaderModule(device, &info, nullptr, &handle);
    }
    ~ShaderModule() { vkDestroyShaderModule(device_, handle, nullptr); }
    ShaderModule(const ShaderModule &) = delete;
    ShaderModule &operator=(const ShaderModule &) = delete;
    VkShaderModule handle = VK_NULL_HANDLE;

private:
    VkDevice device_;
};

VkDescriptorSetLayoutBinding entry(std::uint32_t binding, VkDescriptorType type, VkShaderStageFlags stages) { return {binding, type, 1, stages, nullptr}; }

VkDescriptorSetLayout set_layout(VkDevice device, std::span<const VkDescriptorSetLayoutBinding> entries)
{
    VkDescriptorSetLayoutCreateInfo info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = static_cast<std::uint32_t>(entries.size());
    info.pBindings = entries.data();
    VkDescriptorSetLayout out = VK_NULL_HANDLE;
    vkCreateDescriptorSetLayout(device, &info, nullptr, &out);
    return out;
}

VkPipelineLayout pipeline_layout(VkDevice device, std::initializer_list<VkDescriptorSetLayout> sets, VkShaderStageFlags stages, std::uint32_t bytes)
{
    const VkPushConstantRange push{stages, 0, bytes};
    VkPipelineLayoutCreateInfo info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.setLayoutCount = static_cast<std::uint32_t>(sets.size());
    info.pSetLayouts = sets.begin();
    info.pushConstantRangeCount = bytes > 0 ? 1 : 0;
    info.pPushConstantRanges = &push;
    VkPipelineLayout out = VK_NULL_HANDLE;
    vkCreatePipelineLayout(device, &info, nullptr, &out);
    return out;
}

} // namespace

core::Result<bool> Pipelines::make_layouts()
{
    const VkDescriptorSetLayout textures = table_.layout();
    const VkDevice d = device_.handle;
    constexpr VkShaderStageFlags kVertex = VK_SHADER_STAGE_VERTEX_BIT, kFragment = VK_SHADER_STAGE_FRAGMENT_BIT, kBoth = kVertex | kFragment, kCompute = VK_SHADER_STAGE_COMPUTE_BIT;
    constexpr VkDescriptorType kUniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kStorage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                               kSampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kStored = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    const VkDescriptorSetLayoutBinding view[] = {entry(0, kUniform, kBoth), entry(1, kStorage, kVertex), entry(2, kStorage, kVertex),
                                                 entry(3, kStorage, kVertex), entry(4, kSampled, kFragment), entry(5, kSampled, kBoth), entry(6, kSampled, kFragment),
                                                 entry(7, kSampled, kFragment), entry(8, kStorage, kVertex)};
    const VkDescriptorSetLayoutBinding pictures[] = {entry(0, kSampled, kFragment), entry(1, kSampled, kFragment), entry(2, kSampled, kFragment), entry(3, kSampled, kFragment)};
    std::vector<VkDescriptorSetLayoutBinding> culling;
    for (std::uint32_t i = 0; i < 15; ++i) culling.push_back(entry(i, i == 0 ? kUniform : i == 12 ? kSampled : kStorage, kCompute));
    const VkDescriptorSetLayoutBinding images[] = {entry(0, kSampled, kCompute), entry(2, kStored, kCompute)};
    const VkDescriptorSetLayoutBinding skinning[] = {entry(0, kStorage, kCompute), entry(1, kStorage, kCompute), entry(2, kStorage, kCompute), entry(3, kStorage, kCompute)};
    sets_[static_cast<std::size_t>(SetKind::view)] = set_layout(d, view);
    sets_[static_cast<std::size_t>(SetKind::screen)] = set_layout(d, pictures);
    sets_[static_cast<std::size_t>(SetKind::cull)] = set_layout(d, culling);
    sets_[static_cast<std::size_t>(SetKind::image)] = set_layout(d, images);
    sets_[static_cast<std::size_t>(SetKind::skin)] = set_layout(d, skinning);
    const VkDescriptorSetLayoutBinding lighting[] = {entry(0, kSampled, kFragment), entry(1, kSampled, kFragment), entry(2, kStorage, kFragment)};
    sets_[static_cast<std::size_t>(SetKind::lamps)] = set_layout(d, lighting);
    for (std::size_t i = 0; i < sets_.size(); ++i)
        if (!sets_[i] && i != static_cast<std::size_t>(SetKind::gather)) return core::Error{"the shaders' layouts cannot be made"};
    auto set = [&](SetKind kind) { return set_layout_of(kind); };
    surfaces_ = pipeline_layout(d, {textures, set(SetKind::view)}, 0, 0);
    quads_ = pipeline_layout(d, {textures}, kBoth, 16);
    cast_ = pipeline_layout(d, {textures}, kBoth, 80);
    screen_ = pipeline_layout(d, {set(SetKind::screen)}, kBoth, 128);
    lamps_ = pipeline_layout(d, {set(SetKind::lamps)}, 0, 0);
    cull_ = pipeline_layout(d, {set(SetKind::cull)}, kCompute, 16);
    image_ = pipeline_layout(d, {set(SetKind::image)}, kCompute, 32);
    skin_ = pipeline_layout(d, {set(SetKind::skin)}, kCompute, 32);

    VkSamplerCreateInfo sampler{.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    vkCreateSampler(d, &sampler, nullptr, &nearest_);
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    vkCreateSampler(d, &sampler, nullptr, &linear_);
    if (!(surfaces_ && quads_ && cast_ && screen_ && lamps_ && cull_ && image_ && skin_ && nearest_ && linear_)) return core::Error{"the shaders' layouts cannot be made"};
    return true;
}

VkPipelineLayout Pipelines::layout_of(Sees sees) const
{
    switch (sees) {
    case Sees::view: return surfaces_;
    case Sees::cast: return cast_;
    case Sees::quads: return quads_;
    case Sees::screen: return screen_;
    case Sees::lamps: return lamps_;
    }
    return VK_NULL_HANDLE;
}

VkPipelineLayout Pipelines::layout_of(SetKind kind) const
{
    switch (kind) {
    case SetKind::view: return surfaces_;
    case SetKind::screen: return screen_;
    case SetKind::lamps: return lamps_;
    case SetKind::cull: return cull_;
    case SetKind::image: return image_;
    case SetKind::skin: return skin_;
    case SetKind::gather:               // nothing is merged here: CardTraits::merges_draws
    case SetKind::count: break;
    }
    return VK_NULL_HANDLE;
}

VkPipelineLayout Pipelines::layout_of(ComputePipe pipe) const { return layout_of(set_of(pipe)); }

VkDescriptorSet Pipelines::textures() const { return table_.set(); }

VkResult Pipelines::make_graphics(Pipe pipe, const PictureFormats &formats, bool tell_costs)
{
    const Recipe &r = recipe(pipe);
    const Shaders code = code_of(pipe);
    const ShaderModule vertex(device_.handle, code.vertex), fragment(device_.handle, code.fragment);
    if (!vertex.handle || !fragment.handle) return VK_ERROR_INITIALIZATION_FAILED;

    const VkSpecializationMapEntry entries[] = {{0, 0, sizeof(VkBool32)}, {1, sizeof(VkBool32), sizeof(VkBool32)}};
    const VkBool32 values[] = {r.choices[0], r.choices[1]};
    const VkSpecializationInfo choices{2, entries, sizeof values, values};
    VkPipelineShaderStageCreateInfo stages[2] = {{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex.handle;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment.handle;
    stages[0].pName = stages[1].pName = "main";
    stages[1].pSpecializationInfo = &choices;

    const VertexLayout in = vertex_layout(r.vertices);
    std::vector<VkVertexInputBindingDescription> buffers;
    std::vector<VkVertexInputAttributeDescription> numbers;
    for (std::uint32_t i = 0; i < in.buffer_count; ++i)
        buffers.push_back({i, in.buffers[i].size, in.buffers[i].once_a_draw ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX});
    for (const VertexValue &v : std::span(in.values).first(in.value_count)) numbers.push_back({v.location, v.buffer, vk_format(v.kind), v.at});
    VkPipelineVertexInputStateCreateInfo input{.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    input.vertexBindingDescriptionCount = static_cast<std::uint32_t>(buffers.size());
    input.pVertexBindingDescriptions = buffers.data();
    input.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(numbers.size());
    input.pVertexAttributeDescriptions = numbers.data();
    VkPipelineInputAssemblyStateCreateInfo assembly{.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = r.shape == Shape::strip ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.cullMode = r.hides == Hides::front ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo samples{.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depth{.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = r.depth != DepthRule::none;
    depth.depthCompareOp = r.depth == DepthRule::behind ? VK_COMPARE_OP_LESS : VK_COMPARE_OP_GREATER_OR_EQUAL;
    depth.stencilTestEnable = r.stencil != StencilRule::none;
    VkStencilOpState &s = depth.front;
    s.failOp = s.depthFailOp = s.passOp = VK_STENCIL_OP_KEEP;
    s.compareMask = 255;
    switch (r.stencil) {
    case StencilRule::none: s.compareOp = VK_COMPARE_OP_ALWAYS; break;
    case StencilRule::write: s.compareOp = VK_COMPARE_OP_ALWAYS, s.passOp = VK_STENCIL_OP_REPLACE, s.writeMask = 255; break;
    case StencilRule::world_only: s.compareOp = VK_COMPARE_OP_EQUAL; break;
    case StencilRule::others_only: s.compareOp = VK_COMPARE_OP_NOT_EQUAL; break;
    }
    depth.back = depth.front;

    VkPipelineColorBlendAttachmentState mix{};
    mix.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    mix.blendEnable = r.mix != Mix::replace;
    mix.srcColorBlendFactor = mix.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    mix.dstColorBlendFactor = r.mix == Mix::air || r.mix == Mix::turn ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    mix.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    mix.colorBlendOp = mix.alphaBlendOp = r.mix == Mix::largest ? VK_BLEND_OP_MAX : r.mix == Mix::take ? VK_BLEND_OP_REVERSE_SUBTRACT : r.mix == Mix::turn ? VK_BLEND_OP_SUBTRACT : VK_BLEND_OP_ADD;
    VkPipelineColorBlendStateCreateInfo blend{.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &mix;

    std::vector<VkDynamicState> later{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    if (r.told_depth())
        later.insert(later.end(), {VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE});
    VkPipelineDynamicStateCreateInfo dynamic{.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = static_cast<std::uint32_t>(later.size());
    dynamic.pDynamicStates = later.data();

    const VkFormat color = vulkan::vk_format(format_of(r.target, formats));
    VkPipelineRenderingCreateInfo targets{.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    targets.colorAttachmentCount = 1;
    targets.pColorAttachmentFormats = &color;
    if (r.target == Target::scene) targets.depthAttachmentFormat = targets.stencilAttachmentFormat = vulkan::vk_format(formats.depth);

    VkGraphicsPipelineCreateInfo info{.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &targets;
    info.flags = tell_costs ? VkPipelineCreateFlags{VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR} : 0;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &samples;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = layout_of(r.sees);
    VkPipeline &out = pipes_[static_cast<std::size_t>(pipe)];
    const VkResult result = vkCreateGraphicsPipelines(device_.handle, cache_, 1, &info, nullptr, &out);
    if (result != VK_SUCCESS) core::log_error("the pipeline '{}' cannot be made: {}", r.name, result_text(result));
    else if (tell_costs) note_costs(r.name, out);
    return result;
}

VkResult Pipelines::make_compute(ComputePipe pipe, bool tell_costs)
{
    if (pipe == ComputePipe::gather) return VK_SUCCESS;                      // nothing is merged here
    const ShaderModule code(device_.handle, code_of(pipe));
    if (!code.handle) return VK_ERROR_INITIALIZATION_FAILED;
    VkComputePipelineCreateInfo info{.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.flags = tell_costs ? VkPipelineCreateFlags{VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR} : 0;
    info.stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = code.handle;
    info.stage.pName = "main";
    const VkSpecializationMapEntry entry{0, 0, sizeof(VkBool32)};
    const VkBool32 empties_rest = device_.empties_rest;
    const VkSpecializationInfo choice{1, &entry, sizeof empties_rest, &empties_rest};
    if (pipe == ComputePipe::cull_emit) info.stage.pSpecializationInfo = &choice;
    info.layout = layout_of(pipe);
    VkPipeline &out = computes_[static_cast<std::size_t>(pipe)];
    const VkResult result = vkCreateComputePipelines(device_.handle, cache_, 1, &info, nullptr, &out);
    if (result != VK_SUCCESS) core::log_error("the pipeline '{}' cannot be made: {}", name_of(pipe), result_text(result));
    else if (tell_costs) note_costs(name_of(pipe), out);
    return result;
}

void Pipelines::note_costs(const char *name, VkPipeline pipeline)
{
    VkPipelineInfoKHR what{.sType = VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR};
    what.pipeline = pipeline;
    std::uint32_t count = 0;
    vkGetPipelineExecutablePropertiesKHR(device_.handle, &what, &count, nullptr);
    std::vector<VkPipelineExecutablePropertiesKHR> parts(count, {.sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
    vkGetPipelineExecutablePropertiesKHR(device_.handle, &what, &count, parts.data());
    static std::mutex lock;
    for (std::uint32_t i = 0; i < count; ++i) {
        VkPipelineExecutableInfoKHR part{.sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR};
        part.pipeline = pipeline;
        part.executableIndex = i;
        std::uint32_t n = 0;
        vkGetPipelineExecutableStatisticsKHR(device_.handle, &part, &n, nullptr);
        std::vector<VkPipelineExecutableStatisticKHR> numbers(n, {.sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR});
        vkGetPipelineExecutableStatisticsKHR(device_.handle, &part, &n, numbers.data());
        ShaderCost cost{name, parts[i].description, 0, 0};
        for (const auto &v : numbers) {
            const std::string_view told = v.name;
            if (told == "Instruction Count" || told == "Instruction count") cost.instructions = v.value.u64;
            if (told == "Cycle Count" || told == "Cycles") cost.cycles = v.value.u64;
        }
        std::lock_guard hold(lock);
        shader_costs().push_back(cost);
    }
}

void Pipelines::open_cache(const std::filesystem::path &folder)
{
    core::Bytes old;
    if (!folder.empty()) {
        cache_file_ = folder / std::format("pipelines_{:04x}_{:04x}.bin", device_.info.vendor, device_.info.device);
        std::error_code none;
        if (std::filesystem::exists(cache_file_, none))
            if (auto read = core::read_file(cache_file_)) old = std::move(*read);
    }
    VkPipelineCacheCreateInfo info{.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    info.initialDataSize = old.size();                  // the driver itself throws away what another driver or card wrote
    info.pInitialData = old.data();
    if (vkCreatePipelineCache(device_.handle, &info, nullptr, &cache_) == VK_SUCCESS) return;
    info.initialDataSize = 0;
    vkCreatePipelineCache(device_.handle, &info, nullptr, &cache_);
}

void Pipelines::save_cache()
{
    if (cache_file_.empty() || !cache_) return;
    std::size_t size = 0;
    vkGetPipelineCacheData(device_.handle, cache_, &size, nullptr);
    core::Bytes data(size);
    if (vkGetPipelineCacheData(device_.handle, cache_, &size, data.data()) != VK_SUCCESS) return;
    data.resize(size);
    std::error_code none;
    std::filesystem::create_directories(cache_file_.parent_path(), none);
    if (!core::write_file(cache_file_, data)) core::log_warning("the finished shaders cannot be kept in {}", cache_file_.string());
}

core::Result<bool> Pipelines::make(const PictureFormats &formats, core::JobPool *jobs, bool tell_costs, const std::filesystem::path &cache_folder)
{
    const auto start = std::chrono::steady_clock::now();
    tell_costs = tell_costs && device_.can_tell_shader_costs;
    if (!tell_costs) open_cache(cache_folder);          // a pipeline out of the cache has nothing to tell
    std::atomic<int> failed = 0;
    constexpr std::size_t kGraphics = static_cast<std::size_t>(Pipe::count), kAll = kGraphics + static_cast<std::size_t>(ComputePipe::count);
    auto make = [&](std::size_t first, std::size_t last) {
        for (std::size_t i = first; i < last; ++i) {
            const VkResult r = i < kGraphics ? make_graphics(static_cast<Pipe>(i), formats, tell_costs) : make_compute(static_cast<ComputePipe>(i - kGraphics), tell_costs);
            if (r != VK_SUCCESS) ++failed;
        }
    };
    if (jobs) jobs->parallel_for(kAll, 1, make);
    else make(0, kAll);
    if (failed > 0) return core::Error{std::to_string(failed) + " pipelines cannot be made, see the log"};
    save_cache();
    core::log_info("{} pipelines made in {} ms", kAll, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
    return true;
}

bool Pipelines::change_window(const PictureFormats &formats)
{
    bool fine = true;
    for (std::size_t i = 0; i < pipes_.size(); ++i) {
        const Target target = recipe(static_cast<Pipe>(i)).target;
        if (target != Target::window && target != Target::screen && target != Target::scene && target != Target::scene_alone) continue;
        vkDestroyPipeline(device_.handle, pipes_[i], nullptr);
        pipes_[i] = VK_NULL_HANDLE;
        fine = make_graphics(static_cast<Pipe>(i), formats, false) == VK_SUCCESS && fine;
    }
    return fine;
}

Pipelines::~Pipelines()
{
    const VkDevice d = device_.handle;
    for (VkPipeline p : pipes_) vkDestroyPipeline(d, p, nullptr);
    for (VkPipeline p : computes_) vkDestroyPipeline(d, p, nullptr);
    for (VkPipelineLayout l : {surfaces_, quads_, cast_, screen_, lamps_, cull_, image_, skin_}) vkDestroyPipelineLayout(d, l, nullptr);
    for (VkDescriptorSetLayout l : sets_) vkDestroyDescriptorSetLayout(d, l, nullptr);
    vkDestroySampler(d, linear_, nullptr);
    vkDestroySampler(d, nearest_, nullptr);
    vkDestroyPipelineCache(d, cache_, nullptr);
}

} // namespace render::vulkan
