#include "render/vulkan/device.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <span>

#include "core/log.h"
#include "render/vulkan/surface.h"

namespace render::vulkan {
namespace {

VKAPI_ATTR VkBool32 VKAPI_CALL complaint(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT,
                                         const VkDebugUtilsMessengerCallbackDataEXT *data, void *)
{
    if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0) core::log_error("Vulkan: {}", data->pMessage);
    else core::log_warning("Vulkan: {}", data->pMessage);
    return VK_FALSE;
}

core::Error failed(const char *what, VkResult result) { return {std::string(what) + ": " + result_text(result)}; }

bool has_layer(const char *name)
{
    std::uint32_t count = 0;
    vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> layers(count);
    vkEnumerateInstanceLayerProperties(&count, layers.data());
    return std::any_of(layers.begin(), layers.end(), [&](const VkLayerProperties &l) { return std::strcmp(l.layerName, name) == 0; });
}

bool has_extension(const char *name)
{
    std::uint32_t count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> all(count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, all.data());
    return std::any_of(all.begin(), all.end(), [&](const VkExtensionProperties &e) { return std::strcmp(e.extensionName, name) == 0; });
}

core::Result<VkInstance> make_instance(PFN_vkGetInstanceProcAddr get, bool with_surface, bool checks)
{
    if (!load_vulkan_start(get)) return core::Error{"the Vulkan on this machine is older than 1.1"};
    std::uint32_t version = 0;
    vkEnumerateInstanceVersion(&version);
    if (version < VK_API_VERSION_1_3) return core::Error{"the Vulkan on this machine is older than 1.3: a newer driver is needed"};

    VkApplicationInfo app{.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "speed2";
    app.apiVersion = VK_API_VERSION_1_3;
    std::vector<const char *> extensions, layers;
    if (with_surface) {
        extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
        extensions.push_back(surface_extension());
        if (has_extension(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME)) extensions.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);        // HDR
    }
    VkInstanceCreateInfo info{.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    const char *layer = "VK_LAYER_KHRONOS_validation";
    const VkBool32 on = VK_TRUE;
    const VkLayerSettingEXT setting{layer, "validate_sync", VK_LAYER_SETTING_TYPE_BOOL32_EXT, 1, &on};
    VkLayerSettingsCreateInfoEXT settings{.sType = VK_STRUCTURE_TYPE_LAYER_SETTINGS_CREATE_INFO_EXT};
    settings.settingCount = 1;
    settings.pSettings = &setting;
    if (checks) {
        if (has_layer(layer)) {
            layers.push_back(layer);
            extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            info.pNext = &settings;
        } else {
            core::log_warning("Vulkan's validation layer is asked for but not installed");
        }
    }
    info.pApplicationInfo = &app;
    info.enabledLayerCount = static_cast<std::uint32_t>(layers.size());
    info.ppEnabledLayerNames = layers.data();
    info.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    VkInstance instance = VK_NULL_HANDLE;
    const VkResult r = vkCreateInstance(&info, nullptr, &instance);
    if (r != VK_SUCCESS) return failed("Vulkan does not start", r);
    if (!load_vulkan_instance(get, instance)) return core::Error{"the Vulkan driver lacks functions of version 1.3"};
    return instance;
}

DeviceInfo describe(VkPhysicalDevice card)
{
    VkPhysicalDeviceProperties2 p{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    vkGetPhysicalDeviceProperties2(card, &p);
    VkPhysicalDeviceMemoryProperties memory;
    vkGetPhysicalDeviceMemoryProperties(card, &memory);
    DeviceInfo info;
    info.name = p.properties.deviceName;
    info.vendor = p.properties.vendorID;
    info.device = p.properties.deviceID;
    info.integrated = p.properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    for (const VkMemoryHeap &heap : std::span(memory.memoryHeaps, memory.memoryHeapCount))
        if ((heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0) info.memory_bytes += heap.size;
    return info;
}

std::vector<VkPhysicalDevice> cards_of(VkInstance instance)
{
    std::uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> cards(count);
    vkEnumeratePhysicalDevices(instance, &count, cards.data());
    cards.resize(count);
    return cards;
}

// The features the renderer stands on. `lacks` names the first one the card does not have.
struct Features {
    VkPhysicalDeviceFeatures2 base{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    VkPhysicalDeviceVulkan12Features v12{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan13Features v13{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR costs{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};

    void chain(bool with_costs)
    {
        base.pNext = &v12;
        v12.pNext = &v13;
        v13.pNext = with_costs ? &costs : nullptr;
    }
    // f(member of this, its name) for each feature needed
    template <class F>
    void each(F &&f)
    {
        f(base.features.multiDrawIndirect, "multiDrawIndirect");
        f(base.features.drawIndirectFirstInstance, "drawIndirectFirstInstance");
        f(base.features.samplerAnisotropy, "samplerAnisotropy");
        f(v12.drawIndirectCount, "drawIndirectCount");
        f(v12.descriptorIndexing, "descriptorIndexing");
        f(v12.runtimeDescriptorArray, "runtimeDescriptorArray");
        f(v12.descriptorBindingPartiallyBound, "descriptorBindingPartiallyBound");
        f(v12.descriptorBindingSampledImageUpdateAfterBind, "descriptorBindingSampledImageUpdateAfterBind");
        f(v12.descriptorBindingUpdateUnusedWhilePending, "descriptorBindingUpdateUnusedWhilePending");
        f(v12.shaderSampledImageArrayNonUniformIndexing, "shaderSampledImageArrayNonUniformIndexing");
        f(v13.dynamicRendering, "dynamicRendering");
        f(v13.synchronization2, "synchronization2");
    }
};

const char *what_lacks(VkPhysicalDevice card)
{
    VkPhysicalDeviceProperties2 p{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    vkGetPhysicalDeviceProperties2(card, &p);
    if (p.properties.apiVersion < VK_API_VERSION_1_3) return "Vulkan 1.3";
    Features has;
    has.chain(false);
    vkGetPhysicalDeviceFeatures2(card, &has.base);
    const char *lacks = nullptr;
    has.each([&](VkBool32 &on, const char *name) {
        if (!on && !lacks) lacks = name;
    });
    return lacks;
}

bool has_extension(VkPhysicalDevice card, const char *name)
{
    std::uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(card, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> all(count);
    vkEnumerateDeviceExtensionProperties(card, nullptr, &count, all.data());
    return std::any_of(all.begin(), all.end(), [&](const VkExtensionProperties &e) { return std::strcmp(e.extensionName, name) == 0; });
}

// The queue family that draws, computes and shows; -1: none.
int family_of(VkPhysicalDevice card, VkSurfaceKHR surface, std::uint32_t &time_bits)
{
    std::uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(card, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(card, &count, families.data());
    const VkQueueFlags wanted = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    for (std::uint32_t i = 0; i < count; ++i) {
        if ((families[i].queueFlags & wanted) != wanted) continue;
        VkBool32 shows = VK_TRUE;
        if (surface && vkGetPhysicalDeviceSurfaceSupportKHR(card, i, surface, &shows) != VK_SUCCESS) shows = VK_FALSE;
        if (!shows) continue;
        time_bits = families[i].timestampValidBits;
        return static_cast<int>(i);
    }
    return -1;
}

} // namespace

core::Result<std::unique_ptr<Device>> Device::create(const CardSetup &setup)
{
    const PFN_vkGetInstanceProcAddr get = open_vulkan_library();
    if (!get) return core::Error{"there is no Vulkan on this machine"};
    const bool with_surface = setup.window.system != core::WindowSystem::none;
    auto instance = make_instance(get, with_surface, setup.checks);
    if (!instance) return core::Error{instance.error()};

    std::unique_ptr<Device> d(new Device);
    d->instance = *instance;
    if (vkCreateDebugUtilsMessengerEXT && setup.checks) {
        VkDebugUtilsMessengerCreateInfoEXT info{.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        info.pfnUserCallback = complaint;
        vkCreateDebugUtilsMessengerEXT(d->instance, &info, nullptr, &d->messenger_);
    }
    if (with_surface) {
        const VkResult r = create_surface(get, d->instance, setup.window, d->surface);
        if (r != VK_SUCCESS) return failed("the window cannot be drawn to", r);
    }

    std::uint32_t time_bits = 0;
    std::string why = "there is no graphics card with Vulkan";
    for (const bool any : {false, true}) {                              // a card of its own first, then whatever there is
        for (VkPhysicalDevice card : cards_of(d->instance)) {
            const DeviceInfo info = describe(card);
            if (!called_like(info.name, setup.gpu)) {
                why = "no card is named like \"" + setup.gpu + "\"";
                continue;
            }
            if (!any && info.integrated && setup.gpu.empty()) continue;
            if (const char *lacks = what_lacks(card)) {
                why = info.name + " lacks " + lacks;
                continue;
            }
            if (with_surface && !has_extension(card, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
                why = info.name + " cannot show pictures in a window";
                continue;
            }
            const int family = family_of(card, d->surface, time_bits);
            if (family < 0) {
                why = info.name + " cannot draw to this window";
                continue;
            }
            d->physical = card;
            d->queue_family = static_cast<std::uint32_t>(family);
            d->info = info;
            break;
        }
        if (d->physical) break;
    }
    if (!d->physical) return core::Error{why};

    VkPhysicalDeviceProperties2 p{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    vkGetPhysicalDeviceProperties2(d->physical, &p);
    d->properties = p.properties;
    // Intel's driver loses the device within a few pictures of such draws (UHD 630, Windows driver 31.0.101.2145), and only of such.
    d->counts_draws = setup.counts_draws && d->info.vendor != 0x8086;
    // An RX 570 (driver with Vulkan 1.3.260) was lost in the middle of races. What it hung on is not known; a number misread here would do
    // it, as past the last draw lie the bytes of earlier pictures. Nothing is there to be drawn now.
    d->empties_rest = setup.empties_rest || (d->counts_draws && d->info.vendor == 0x1002);
    vkGetPhysicalDeviceMemoryProperties(d->physical, &d->memory);
    if (time_bits > 0) {
        d->timestamp_ns = static_cast<double>(d->properties.limits.timestampPeriod);
        d->timestamp_mask = time_bits >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << time_bits) - 1;
    }

    std::vector<const char *> extensions;
    if (with_surface) extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    d->can_tell_shader_costs = setup.shader_costs && has_extension(d->physical, VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME);
    if (d->can_tell_shader_costs) extensions.push_back(VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME);

    Features wanted;
    wanted.chain(d->can_tell_shader_costs);
    wanted.costs.pipelineExecutableInfo = VK_TRUE;
    wanted.each([](VkBool32 &on, const char *) { on = VK_TRUE; });
    const float priority = 1;
    VkDeviceQueueCreateInfo queue{.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueFamilyIndex = d->queue_family;
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;
    VkDeviceCreateInfo info{.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.pNext = &wanted.base;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queue;
    info.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    const VkResult r = vkCreateDevice(d->physical, &info, nullptr, &d->handle);
    if (r != VK_SUCCESS) return failed((d->info.name + " does not start").c_str(), r);
    vkGetDeviceQueue(d->handle, d->queue_family, 0, &d->queue_);
    core::log_info("card: {}, Vulkan {}.{}.{}, {}", d->info.name, VK_API_VERSION_MAJOR(d->properties.apiVersion), VK_API_VERSION_MINOR(d->properties.apiVersion),
                   VK_API_VERSION_PATCH(d->properties.apiVersion),
                   !d->counts_draws ? "does not count its draws" : d->empties_rest ? "counts its draws and empties the rest" : "counts its draws");
    return d;
}

Device::~Device()
{
    if (handle) {
        vkDeviceWaitIdle(handle);
        vkDestroyDevice(handle, nullptr);
    }
    if (surface) vkDestroySurfaceKHR(instance, surface, nullptr);
    if (messenger_) vkDestroyDebugUtilsMessengerEXT(instance, messenger_, nullptr);
    if (instance) vkDestroyInstance(instance, nullptr);
}

VkResult Device::submit(const VkSubmitInfo2 &submission, VkFence fence)
{
    std::lock_guard hold(queue_lock_);
    return vkQueueSubmit2(queue_, 1, &submission, fence);
}

VkResult Device::present(const VkPresentInfoKHR &presentation)
{
    std::lock_guard hold(queue_lock_);
    return vkQueuePresentKHR(queue_, &presentation);
}

void Device::wait_idle()
{
    std::lock_guard hold(queue_lock_);
    vkDeviceWaitIdle(handle);
}

Answer answer_of(VkResult result, const char *what)
{
    if (result == VK_SUCCESS) return Answer::fine;
    core::log_error("{}: {}", what, result_text(result));
    return result == VK_ERROR_DEVICE_LOST || result == VK_ERROR_SURFACE_LOST_KHR ? Answer::lost : Answer::failed;
}

core::Result<std::vector<DeviceInfo>> find_devices()
{
    const PFN_vkGetInstanceProcAddr get = open_vulkan_library();
    if (!get) return core::Error{"there is no Vulkan on this machine"};
    const auto instance = make_instance(get, false, false);
    if (!instance) return core::Error{instance.error()};
    std::vector<DeviceInfo> out;
    for (VkPhysicalDevice card : cards_of(*instance)) {
        out.push_back(describe(card));
        if (const char *lacks = what_lacks(card)) out.back().lacks = lacks;
    }
    vkDestroyInstance(*instance, nullptr);
    return out;
}

} // namespace render::vulkan
