// The renderer, the Vulkan side: a picture of its own, blitted to the window through a swapchain (native.h). The picture's size has
// nothing to do with the GS's: clip space is resolution-free.
#include "native.h"
#include "stall.h"
#include <mutex>
#include <condition_variable>
#include <deque>

#include "hw.h"
#include "pcconfig.h"
#include "pclang.h"
#include "cores.h"
#ifdef HP2_DEBUGCAM
#include "install.h"
#include "host.h"
#include <filesystem>
#endif

#include <functional>
#include <algorithm>
#include <array>
#include <chrono>
#include <atomic>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

extern FILE *g_hle_log;

#define VK_NO_PROTOTYPES
#ifdef _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dxgi1_6.h>
#include <d3d11_4.h>
#else
#define VK_USE_PLATFORM_ANDROID_KHR
#include <dlfcn.h>
#include <android/native_window.h>
#include <SDL3/SDL.h>
#include "win_compat.h"
#endif
#include <vulkan/vulkan.h>
#ifndef _WIN32
// What the renderer asks of Windows' window, answered on Android (work/android, Task 6): the window's area is the screen's (the app is
// fullscreen, landscape), none while the app is behind another (window_surface_lost): nothing is shown then, as a minimized window
static void GetClientRect(void *, RECT *r)
{
    int w = 0, h = 0;
    if (!window_surface_lost()) window_screen_size(w, h);
    *r = {0, 0, w, h};
}
#define VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME "VK_EXT_full_screen_exclusive"     // (never on Android's list: never asked)
typedef long long LONGLONG;
typedef struct { long long QuadPart; } LARGE_INTEGER;
static inline BOOL QueryPerformanceFrequency(LARGE_INTEGER *f) { f->QuadPart = 1000000000LL; return TRUE; }
static inline BOOL QueryPerformanceCounter(LARGE_INTEGER *t)
{
    t->QuadPart = (long long)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    return TRUE;
}
#endif
static uint32_t g_vk_instance_version = VK_API_VERSION_1_0, g_vk_device_version = VK_API_VERSION_1_0;     // (setup)

static const uint32_t kVert[] =
#include "native.vert.spv.h"
    ;
static const uint32_t kFrag[] =
#include "native.frag.spv.h"
    ;
static const uint32_t kVertClip[] =
#include "clip_native.vert.spv.h"
    ;
static const uint32_t kFragClip[] =
#include "clip_native.frag.spv.h"
    ;
static const uint32_t kFoldVert[] =
#include "native_fold.vert.spv.h"
    ;
static const uint32_t kFoldFrag[] =
#include "native_fold.frag.spv.h"
    ;
static const uint32_t kPostVert[] =
#include "native_post.vert.spv.h"
    ;
static const uint32_t kPostFrag[] =
#include "native_post.frag.spv.h"
    ;
static const uint32_t kRestoreFrag[] =
#include "native_restore.frag.spv.h"
    ;
static const uint32_t kGradeFrag[] =
#include "native_grade.frag.spv.h"
    ;
static const uint32_t kOpaqueFrag[] =
#include "native_opaque.frag.spv.h"
    ;
static const uint32_t kWindowFrag[] =
#include "native_window.frag.spv.h"
    ;
static const uint32_t kHdrFrag[] =
#include "native_hdr.frag.spv.h"
    ;
static const uint32_t kShadowFrag[] =
#include "native_shadow.frag.spv.h"
    ;
static const uint32_t kOccFrag[] =
#include "native_occ.frag.spv.h"
    ;
static const uint32_t kAoFrag[] =
#include "native_ao.frag.spv.h"
    ;
static const uint32_t kAoApplyFrag[] =
#include "native_ao_apply.frag.spv.h"
    ;
// Bloom as NFS ProStreet has it (the user, 2026-12-04): its passes and the picture made with it
static const uint32_t kBloomFrag[] =
#include "native_bloom.frag.spv.h"
    ;
static const uint32_t kShadowFragMs[] =
#include "ms_native_shadow.frag.spv.h"
    ;
static const uint32_t kFragSoft[] =
#include "soft_native.frag.spv.h"
    ;
// the working build's Optimized: the soft sprites at 1 / 4 of the picture, with and without the depth test; their mix
static const uint32_t kFragSoftLow4[] =
#include "soft4_native.frag.spv.h"
    ;
static const uint32_t kFragSoftLow4Z[] =
#include "soft4z_native.frag.spv.h"
    ;
static const uint32_t kSmokeMixFrag[] =
#include "native_smoke_mix.frag.spv.h"
    ;
// The scene's shaders with the textures in one array (BINDLESS: "the textures in one array" below)
static const uint32_t kVertBl[] =
#include "bl_native.vert.spv.h"
    ;
static const uint32_t kFragBl[] =
#include "bl_native.frag.spv.h"
    ;
static const uint32_t kVertClipBl[] =
#include "bl_clip_native.vert.spv.h"
    ;
static const uint32_t kFragClipBl[] =
#include "bl_clip_native.frag.spv.h"
    ;
// the cars' blended layers by the GS's whole-number depth test (native.frag's GS_TIE; native.cpp, kTieFlag): without and with
// CLIP_FAR, the plain ones, the textures in one array's and D3D11's window's (w_)
static const uint32_t kFragTieW[] =
#include "w_tie_native.frag.spv.h"
    ;
static const uint32_t kFragTieClipW[] =
#include "w_tie_clip_native.frag.spv.h"
    ;
static const uint32_t kFragTie[] =
#include "tie_native.frag.spv.h"
    ;
static const uint32_t kFragTieClip[] =
#include "tie_clip_native.frag.spv.h"
    ;
static const uint32_t kFragTieBl[] =
#include "bl_tie_native.frag.spv.h"
    ;
static const uint32_t kFragTieClipBl[] =
#include "bl_tie_clip_native.frag.spv.h"
    ;
// a run drawn as one draw of the GPU's (S2, "a run as one draw of the GPU's"): its vertex shaders, and the pass that writes its indices
static const uint32_t kVertPullBl[] =
#include "bl_pull_native.vert.spv.h"
    ;
static const uint32_t kVertPullClipBl[] =
#include "bl_pull_clip_native.vert.spv.h"
    ;
static const uint32_t kCompPull[] =
#include "native_pull.comp.spv.h"
    ;
static const uint32_t kCompAoPyr[] =
#include "native_aopyr.comp.spv.h"
    ;
static const uint32_t kCompObjects[] =
#include "native_objects.comp.spv.h"
    ;
// stage 7 of the plan (2026-12-11 23:45): the occluders' own depth and its pyramid
static const uint32_t kVertOccZ[] =
#include "native_occz.vert.spv.h"
    ;
static const uint32_t kCompOccPyr[] =
#include "native_occpyr.comp.spv.h"
    ;
static const uint32_t kAoPyrFrag[] =
#include "pyr_native_ao.frag.spv.h"
    ;
static const uint32_t kFragSoftBl[] =
#include "bl_soft_native.frag.spv.h"
    ;
static const uint32_t kFragSoftLow4Bl[] =
#include "bl_soft4_native.frag.spv.h"
    ;
static const uint32_t kFragSoftLow4ZBl[] =
#include "bl_soft4z_native.frag.spv.h"
    ;
// and with D3D11's window of 16 textures (TEXWIN: "the window of textures" below), the D3D11 renderer's alone
static const uint32_t kVertW[] =
#include "w_native.vert.spv.h"
    ;
static const uint32_t kFragW[] =
#include "w_native.frag.spv.h"
    ;
static const uint32_t kVertClipW[] =
#include "w_clip_native.vert.spv.h"
    ;
static const uint32_t kFragClipW[] =
#include "w_clip_native.frag.spv.h"
    ;
static const uint32_t kFragSoftW[] =
#include "w_soft_native.frag.spv.h"
    ;
static const uint32_t kFragSoftLow4W[] =
#include "w_soft4_native.frag.spv.h"
    ;
static const uint32_t kFragSoftLow4ZW[] =
#include "w_soft4z_native.frag.spv.h"
    ;
// SMAA: Jimenez and others' "Enhanced Subpixel Morphological Antialiasing" (shaders/smaa, MIT), its three passes and two tables
static const uint32_t kSmaaEdgeVert[] =
#include "native_smaa_edge.vert.spv.h"
    ;
static const uint32_t kSmaaWeightVert[] =
#include "native_smaa_weight.vert.spv.h"
    ;
static const uint32_t kSmaaBlendVert[] =
#include "native_smaa_blend.vert.spv.h"
    ;
static const uint32_t kSmaaEdgeFrag[] =
#include "native_smaa_edge.frag.spv.h"
    ;
static const uint32_t kSmaaWeightFrag[] =
#include "native_smaa_weight.frag.spv.h"
    ;
static const uint32_t kSmaaBlendFrag[] =
#include "native_smaa_blend.frag.spv.h"
    ;
#include "smaa/AreaTex.h"
#include "smaa/SearchTex.h"

#define NV_INSTANCE(X)                                                                                     \
    X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceFeatures) X(vkCreateDevice) X(vkGetDeviceProcAddr)     \
    X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)                              \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR) X(vkGetPhysicalDeviceSurfacePresentModesKHR)                           \
    X(vkEnumerateDeviceExtensionProperties) X(vkDestroySurfaceKHR)                                         \
    X(vkGetPhysicalDeviceFormatProperties) X(vkGetPhysicalDeviceImageFormatProperties)
#define NV_DEVICE(X)                                                                                        \
    X(vkGetDeviceQueue) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) \
    X(vkFreeMemory) X(vkBindBufferMemory) X(vkMapMemory) X(vkCreateImage) X(vkGetImageMemoryRequirements)        \
    X(vkBindImageMemory) X(vkCreateImageView) X(vkCreateRenderPass) X(vkCreateFramebuffer)                      \
    X(vkCreateShaderModule) X(vkCreatePipelineLayout) X(vkCreateGraphicsPipelines) X(vkCreateCommandPool)        \
    X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkResetCommandBuffer)            \
    X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdBindVertexBuffers)                 \
    X(vkCmdPushConstants) X(vkCmdDraw) X(vkCmdCopyImageToBuffer) X(vkCmdPipelineBarrier) X(vkCreateFence)        \
    X(vkWaitForFences) X(vkResetFences) X(vkQueueSubmit) X(vkCreateSampler) X(vkCreateDescriptorSetLayout)        \
    X(vkCreateDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkFreeDescriptorSets)        \
    X(vkCmdBindDescriptorSets) X(vkCmdCopyBufferToImage) X(vkCmdBlitImage) X(vkDestroyImage) X(vkDestroyImageView)  \
    X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdClearColorImage) X(vkCreateSemaphore) X(vkDeviceWaitIdle)         \
    X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR) X(vkGetSwapchainImagesKHR) X(vkAcquireNextImageKHR) X(vkQueuePresentKHR) \
    X(vkCreateQueryPool) X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp) X(vkGetQueryPoolResults) X(vkCmdCopyBuffer) X(vkCmdBindIndexBuffer) X(vkCmdDrawIndexed) X(vkCmdDrawIndirect) X(vkCmdDrawIndexedIndirect) \
    X(vkCmdCopyImage) X(vkCreatePipelineCache) X(vkGetPipelineCacheData) X(vkCmdBeginQuery) X(vkCmdEndQuery) X(vkCmdClearAttachments) \
    X(vkCmdExecuteCommands) X(vkResetCommandPool) X(vkDestroyPipeline) X(vkDestroyPipelineLayout) X(vkDestroyFramebuffer) X(vkDestroyRenderPass) \
    X(vkCreateComputePipelines) X(vkCmdDispatchIndirect) X(vkCmdUpdateBuffer) X(vkCmdDispatch)
#define NV_DECLARE(name) static PFN_##name name;
// the objects' draws by the card's count (VK_KHR_draw_indirect_count, obj_draw); null: not this device's
static PFN_vkCmdDrawIndexedIndirectCountKHR g_draw_count;
static PFN_vkGetInstanceProcAddr gipa;
// ---- The window by DXGI (2026-12-12, the user's «отдавать готовую картинку в такую же цепочку DXGI (так у NVIDIA устроен режим
// «Vulkan present method: layered on DXGI»)»): he saw the sun tear on the UHD 630 with VSync on, Vulkan's FIFO asked for and made
// (present mode 2 in the log). A guess the log cannot prove: Intel's Vulkan shows a borderless window by a copy of its own, not by
// a flip of the display's, while the D3D11 renderer, which shows by DXGI's flip model, does not tear. So Vulkan's picture is shown
// the D3D11 renderer's way: a D3D11 device on the same card (the adapter of the Vulkan device's LUID), a flip swapchain of DXGI's on
// the window (FLIP_DISCARD, three buffers, the frame latency's object, tearing allowed only for VSync off), and the window's images
// that Vulkan draws into made of D3D11 textures shared with it (VK_KHR_external_memory_win32, D3D11_TEXTURE). A thread of its own
// (dx_thread) shows each: it waits for that image's Vulkan fence (the picture drawn), for the swapchain's room (with VSync the
// screen's pace), copies the image into the swapchain's buffer, presents (VSync on: once a refresh), and gives the image back once
// D3D11's copy of it is done (ID3D11Fence, else a query). The renderer takes an image given back as it took Vulkan's, waiting up to
// two refreshes (the waited acquire of 00:36): a picture drawn is one shown. HDR by scRGB, as Vulkan's own. Where any part fails,
// Vulkan's own swapchain as before, said in the log. HP2_DXGIPRESENT=0: Vulkan's own swapchain. Not under the D3D11 renderer.
static const bool g_dx_want = !(getenv("HP2_DXGIPRESENT") && atoi(getenv("HP2_DXGIPRESENT")) == 0);
static const bool g_dx_always = getenv("HP2_DXGIPRESENT") && atoi(getenv("HP2_DXGIPRESENT")) == 1;
static bool g_dx_ext;                       // VK_KHR_external_memory_win32 asked of the device, the LUID known
static uint8_t g_dx_luid[8];
#ifdef _WIN32
static PFN_vkGetMemoryWin32HandlePropertiesKHR g_dx_handle_props;
enum { kDxImages = 3 };
struct DxJob {
    int k;
    UINT sync, flags;
};
struct DxWin {
    bool on = false, broken = false;        // on: the window's images are these; broken: given up for this run
    IDXGIFactory2 *factory = nullptr;
    ID3D11Device *dev = nullptr;
    ID3D11DeviceContext *ctx = nullptr;
    ID3D11DeviceContext4 *ctx4 = nullptr;
    ID3D11Fence *fence = nullptr;           // D3D11's copies done (D3D11.4), else query
    ID3D11Query *query = nullptr;
    HANDLE fence_ev = nullptr;
    uint64_t fence_n = 0;
    bool tearing = false;
    IDXGISwapChain1 *sc = nullptr;
    ID3D11Texture2D *back = nullptr;
    HANDLE wait = nullptr;
    UINT flags = 0;
    bool flip_discard = false;
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    ID3D11Texture2D *tex[kDxImages] = {};
    VkDeviceMemory mem[kDxImages] = {};
    VkFence done[kDxImages] = {};           // each image's: its picture drawn (made once, kept)
    int n = 0;
    std::mutex m;
    std::condition_variable cv, cv_free;
    std::deque<DxJob> todo;
    bool busy = false, free_img[kDxImages] = {};
    bool thread_on = false;
    HRESULT err = S_OK;                     // a present that failed (under m)
    // the 10 s line's (dx_line): the thread's waits, in microseconds
    std::atomic<uint64_t> w_pic{0}, w_screen{0}, w_present{0}, w_copy{0};
    std::atomic<uint32_t> shown{0}, late{0};
    std::atomic<uint64_t> c_gpu{0};         // (2026-12-16) the copy's own time on the card, D3D11's timestamps (us), and how many timed
    std::atomic<uint32_t> c_n{0};
};
static DxWin &g_dx = *new DxWin;            // (never destroyed: its thread may still be waiting on it as the process ends)
#else
enum { kDxImages = 3 };
struct DxWin {                              // no DXGI (Android): never on; what the frame's code and the 10 s line read of it
    bool on = false, broken = true;
    VkFence done[kDxImages] = {};
    std::atomic<uint64_t> w_pic{0}, w_screen{0}, w_present{0}, w_copy{0}, c_gpu{0};
    std::atomic<uint32_t> shown{0}, late{0}, c_n{0};
};
static DxWin g_dx;
#endif
// W1 (2026-12-17, the user's approved list): the window by DXGI only where the window's screen is on another card than the one that
// draws (dx_cross): there Windows carries each picture across, and DXGI's flip model does it in step with the screen (the sun's tearing
// of 2026-12-12 on the UHD 630 was such a case: his screens duplicated across the Intel and the NVIDIA card). With the screen on the
// card that draws, Vulkan's own swapchain: no D3D11 copy, no hand-over between the two APIs. Decided once, the first time the window is
// there; a window moved to another screen later keeps its way (both show it). HP2_DXGIPRESENT=1: DXGI whatever the screens, 0: never.
static bool dx_cross();
static bool dx_wanted() { return g_dx_ext && !g_dx.broken && dx_cross(); }
// The D3D11 renderer (hp2.ini renderer=d3d11, the user's choice of 2026-12-03, and by itself where Vulkan cannot start): this same
// renderer, its Vulkan answered by Direct3D 11 (vk_d3d11.cpp). Taken at the first setup, for the process's life.
#ifdef _WIN32
PFN_vkGetInstanceProcAddr vk_d3d11_gipa();
void vk_d3d11_cmd_window(VkCommandBuffer c, uint32_t first, const VkDescriptorSet *sets, uint32_t n);
static bool g_d3d11;
bool native_vk_d3d11() { return g_d3d11; }
// Does Vulkan start on this computer (Options > Graphics > Resolution > Renderer; the user, 2026-12-11: as with the graphics cards,
// one that does not work is not offered). While Vulkan draws, it does. While D3D11 draws, a speed.exe of its own is asked
// (--vulkan-check, native_vk_check_run), not this process: Vulkan's loader takes the overlays' layers into the process that loads it
// (why a Vulkan that half started is followed by a start over, draw_frame). That one does what setup does up to the device: the
// loader, an instance, a surface on a window of its own never shown, the card (hp2.ini's by name if it can show on it, else a
// discrete one before the others), the device; and answers by its exit code, 0 yes. Past the device (the swapchain, the renderer's
// things) is not tried: a Vulkan that fails there falls back to D3D11 as before, and that start says no (HP2_VKFAILED).
static std::atomic<int> g_vk_works{-1};    // -1 not known yet, 0 no, 1 yes
int native_vk_works() { return g_vk_works.load(); }
// the check itself, in the speed.exe started for it: 0 Vulkan starts, 1 it does not
static int vk_check(const std::string &gpu)
{
    HMODULE lib = LoadLibraryA("vulkan-1.dll");
    if (!lib) return 1;
    const auto get = (PFN_vkGetInstanceProcAddr)(void *)GetProcAddress(lib, "vkGetInstanceProcAddr");
    if (!get) return 1;
    const auto create = (PFN_vkCreateInstance)get(nullptr, "vkCreateInstance");
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_2;
    const char *const kInstanceExt[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    VkInstanceCreateInfo ci = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &app;
    ci.enabledExtensionCount = 2;
    ci.ppEnabledExtensionNames = kInstanceExt;
    VkInstance inst;
    if (!create || create(&ci, nullptr, &inst)) return 1;
    const auto make_surface = (PFN_vkCreateWin32SurfaceKHR)get(inst, "vkCreateWin32SurfaceKHR");
    const auto drop_surface = (PFN_vkDestroySurfaceKHR)get(inst, "vkDestroySurfaceKHR");
    const auto drop_instance = (PFN_vkDestroyInstance)get(inst, "vkDestroyInstance");
    const auto list = (PFN_vkEnumeratePhysicalDevices)get(inst, "vkEnumeratePhysicalDevices");
    const auto props = (PFN_vkGetPhysicalDeviceProperties)get(inst, "vkGetPhysicalDeviceProperties");
    const auto families = (PFN_vkGetPhysicalDeviceQueueFamilyProperties)get(inst, "vkGetPhysicalDeviceQueueFamilyProperties");
    const auto shows_on = (PFN_vkGetPhysicalDeviceSurfaceSupportKHR)get(inst, "vkGetPhysicalDeviceSurfaceSupportKHR");
    const auto make_device = (PFN_vkCreateDevice)get(inst, "vkCreateDevice");
    const auto device_proc = (PFN_vkGetDeviceProcAddr)get(inst, "vkGetDeviceProcAddr");
    HWND win = CreateWindowExA(0, "STATIC", "", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    VkWin32SurfaceCreateInfoKHR surf = {VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    surf.hinstance = GetModuleHandleA(nullptr);
    surf.hwnd = win;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    bool works = false;
    if (win && make_surface && list && props && families && shows_on && make_device && !make_surface(inst, &surf, nullptr, &surface)) {
        uint32_t n = 8;
        VkPhysicalDevice pd[8];
        list(inst, &n, pd);
        // the card setup takes: hp2.ini's by name, then the discrete ones, then the others; each by a queue that draws and shows
        VkPhysicalDevice phys = VK_NULL_HANDLE;
        uint32_t family = 0;
        for (int pass = 0; pass < 3 && !phys; pass++)
            for (uint32_t i = 0; i < n && !phys; i++) {
                VkPhysicalDeviceProperties p;
                props(pd[i], &p);
                if (pass == 0 && (gpu.empty() || gpu != p.deviceName)) continue;
                if (pass > 0 && (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) != (pass == 1)) continue;
                uint32_t qn = 16;
                VkQueueFamilyProperties qp[16];
                families(pd[i], &qn, qp);
                for (uint32_t q = 0; q < qn && !phys; q++) {
                    VkBool32 shows = VK_FALSE;
                    shows_on(pd[i], q, surface, &shows);
                    if ((qp[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) && shows) phys = pd[i], family = q;
                }
            }
        if (phys) {
            float prio = 1;
            VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
            qi.queueFamilyIndex = family;
            qi.queueCount = 1;
            qi.pQueuePriorities = &prio;
            const char *const kDeviceExt[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
            VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
            di.queueCreateInfoCount = 1;
            di.pQueueCreateInfos = &qi;
            di.enabledExtensionCount = 1;
            di.ppEnabledExtensionNames = kDeviceExt;
            VkDevice dev;
            if (!make_device(phys, &di, nullptr, &dev)) {
                works = true;
                if (device_proc)
                    if (const auto drop_device = (PFN_vkDestroyDevice)device_proc(dev, "vkDestroyDevice")) drop_device(dev, nullptr);
            }
        }
    }
    if (surface && drop_surface) drop_surface(inst, surface, nullptr);
    if (drop_instance) drop_instance(inst, nullptr);
    if (win) DestroyWindow(win);
    return works ? 0 : 1;
}
// main's first question: a start for the check (speed.exe --vulkan-check "<hp2.ini's card>") gives its answer, else -1
int native_vk_check_run()
{
    const char *line = GetCommandLineA();
    const char *at = strstr(line, " --vulkan-check");
    if (!at) return -1;
    std::string gpu;
    if (const char *q = strchr(at + 15, '"')) {
        const char *e = strchr(q + 1, '"');
        gpu.assign(q + 1, e ? e : q + 1 + strlen(q + 1));
    }
    return vk_check(gpu);
}
// asked once, at the first setup with D3D11: the answer comes on a thread of its own, the game does not wait for it
static void vk_check_start()
{
    if (getenv("HP2_VKFAILED")) {           // this start is the one after Vulkan failed (draw_frame): no, without asking
        SetEnvironmentVariableA("HP2_VKFAILED", nullptr);
        g_vk_works = 0;
        fprintf(g_hle_log, "native: Vulkan failed at the start before this one: not offered\n");
        return;
    }
    const std::string gpu = g_cfg.gpu;
    std::thread([gpu] {
        char path[MAX_PATH];
        GetModuleFileNameA(nullptr, path, MAX_PATH);
        std::string cmd = std::string("\"") + path + "\" --vulkan-check \"" + gpu + "\"";
        STARTUPINFOA si = {};
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES;  // no standard handles: this one's are the log's pipe (window_relaunch)
        PROCESS_INFORMATION pi = {};
        const DWORD t0 = GetTickCount();
        int works = 0;
        const char *why = "could not be started";
        if (CreateProcessA(path, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            why = "no answer in 20 s";
            if (WaitForSingleObject(pi.hProcess, 20000) == WAIT_OBJECT_0) {
                DWORD code = 1;
                GetExitCodeProcess(pi.hProcess, &code);
                works = code == 0;
                why = works ? "starts" : "does not start";
            } else {
                TerminateProcess(pi.hProcess, 1);
            }
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        g_vk_works = works;
        fprintf(g_hle_log, "native: the Vulkan check (%s): %s, %lu ms\n", gpu.empty() ? "the game's choice of card" : gpu.c_str(), why,
                (unsigned long)(GetTickCount() - t0));
    }).detach();
}
#else
static const bool g_d3d11 = false;
bool native_vk_d3d11() { return false; }
static void vk_d3d11_cmd_window(VkCommandBuffer, uint32_t, const VkDescriptorSet *, uint32_t) {}
int native_vk_works() { return 1; }
int native_vk_check_run() { return -1; }
#endif
// The window of textures (TEXWIN; 2026-12-03, the user's "Делай окно 16"): D3D11 at feature level 11_0 cannot take the textures
// in one array (BINDLESS) as Vulkan does, so there the scene's shaders are the w_ ones, which take a draw's texture from 16 places
// by a switch (native.frag), and the renderer gives the D3D11 layer the window's sets (vk_d3d11_cmd_window, vk_d3d11.cpp). A run
// of merged draws then has up to 16 textures (draw_target: run_win), each draw its place in DrawData::tex; a draw by itself, the
// road's and the sphere map's passes take a place in the window as it stands (win_place). Set when the pipelines are made;
// HP2_TEXWIN=0 off.
static bool g_texwin;
// and its places' textures by size (the user's "Делай все 3", 2026-12-03): textures of one size and number of levels are layers
// of one image (a page), so a place in the window is a page with a sampler, and a run spans any number of their textures; the
// draw's layer goes with its place (native.frag's TEXWIN). HP2_TEXARR=0: a texture an image of its own, as before.
static bool g_texarr;
static const uint32_t kWin = 16;
static PFN_vkCreateInstance vkCreateInstance;
NV_INSTANCE(NV_DECLARE)
NV_DEVICE(NV_DECLARE)
// P0 of work/android/mobile_render_research.md (2026-12-16): every pass's begin is seen, so its time goes to the part it began in
// (pass_began; the loader's assignments above are not calls, so the macro leaves them be)
static void pass_began(VkCommandBuffer cmd);
static inline void begin_pass_hook(VkCommandBuffer c, const VkRenderPassBeginInfo *b, VkSubpassContents s)
{
    (vkCmdBeginRenderPass)(c, b, s);
    pass_began(c);
}
#define vkCmdBeginRenderPass(c, b, s) begin_pass_hook(c, b, s)

// The picture's size: the resolution's (the window's; fullscreen, the size chosen for it, which blit_to_window stretches to the
// monitor), times Render Scale (20 to 200 %, 100 as it comes). The window shows a 4:3 box of 444 of the picture's 448 lines
// (blit_to_window), the race's wider one beside it, so the picture has as many lines as that box has pixels of height, times
// 448 / 444, and the width that goes with them: at 100 % in a window the picture reaches it pixel for pixel.
// HP2_NATIVESIZE=<w>x<h> sets the 4:3 picture's size whatever the window's.
static int W = 1024, H = 896;       // the race's picture
static int W43 = 1024;              // the 4:3 middle of it
static int g_lines;                 // the height of the window's 4:3 box the picture is to be made for (track_lines); 0: not known yet
// W43 and the picture's size for the game's thread (native_vk_width43, native_vk_picture): the menus' running line steps by whole
// pixels of the picture (pcmenu.cpp), in the pictures between two frames too (native.cpp, hud_between)
static std::atomic<int> g_w43_pub{0};
static std::atomic<uint32_t> g_pic_pub{0};  // W << 16 | H
int native_vk_width43() { return g_w43_pub.load(); }
void native_vk_picture(int &w, int &h)
{
    const uint32_t p = g_pic_pub.load();
    w = (int)(p >> 16), h = (int)(p & 0xffff);
}
// A frame's vertices when they are drawn from the host's copy (no cache), 32 bytes each: 32 million at most (4 million till
// 2026-11-17). The copy itself grows with what a frame needs (vertex_room).
static const VkDeviceSize kMaxBytes = (VkDeviceSize)1024 * 1024 * 1024, kFoldBytes = 1024 * 1024;
static const VkDeviceSize kFpsBytes = 256 * 1024;
// The buffers that grow (2026-11-17, the user: "let a buffer grow as it fills, all the buffers"). Each starts at the size it
// always had and is made anew, twice the size or more, when a frame needs more of it: at the frame's start, when the GPU is done
// with the last frame and nothing reads the old one (lights_room, merge_room, staging_room, depth_room, texture_set,
// vertices_grow). They are not among what rebuild() takes apart: they outlive a change of settings at the size they have
// grown to. HP2_SMALLBUFS=1 starts them all tiny, so that an ordinary race goes through every one's growing: a test of this
// code, not a setting.
static const bool g_small_bufs = getenv("HP2_SMALLBUFS") != nullptr;
static const VkDeviceSize kLightStart = g_small_bufs ? 64 * 1024 : 4 * 1024 * 1024, kLightMost = 64 * 1024 * 1024;
static const VkDeviceSize kStagingStart = g_small_bufs ? 1024 * 1024 : 64 * 1024 * 1024, kStagingMost = (VkDeviceSize)1024 * 1024 * 1024;
static const VkDeviceSize kDepthStart = g_small_bufs ? 4096 : 8 * 1024 * 1024, kDepthMost = 256 * 1024 * 1024;
static const uint32_t kTexSets = g_small_bufs ? 64 : 4096;      // a descriptor pool's textures; a full one is followed by another
// The cars' reflections: the six views round the car and the sphere map they are folded into. The PS2's sizes, or twice them with
// Graphics, Reflections at High (set where the renderer is made: that is part of settings_key).
static int ENV_SIZE = 64, SPHERE_SIZE = 256;

struct VkTex {
    VkImage image;
    VkImageView view;
    VkDeviceMemory mem;
    VkDescriptorSet set;
    VkDescriptorPool pool;                  // the one its set is from (texture_set)
    uint32_t used;
    uint32_t born;                          // the frame it was uploaded at
    NativeTexture *owner;
    int w, h;                               // the image's level 0 (native.frag's tex_size, from the push constants)
    // The same image with the GS's own filter (g.exact_sampler: no anisotropy, no Maximum detail's linear levels), for the GS's
    // sampling done by the card's sampler (native.frag's sample_card). Its own set only where the set's sampler is not that
    // already (g.smooth); else the set itself, and exact_pool null.
    VkDescriptorSet exact_set;
    VkDescriptorPool exact_pool;
    // D3D11's textures by size (g_texarr, "the pages"): its layer of a page's image, whose sets (one a sampler, the page's) are
    // set and exact_set; image and memory are the page's then. single: a copy of its own for what reads it as one 2D image
    // (the shadow map's casters, the shadow decals: plain_set), made the first time it is asked for.
    struct TexPage *page;
    uint32_t layer;
    VkSampler smp;                          // set's sampler
    VkImage single;
    VkImageView single_view;
    VkDeviceMemory single_mem;
    VkDescriptorSet single_set;
    VkDescriptorPool single_pool;
    uint64_t serial;                        // its own number, never another's (the scene's catalog tells a texture made anew by it)
    struct SharedImg *sh;                   // (build 49) image, view and memory are that one's (a larger picture that does not change)
};

// (build 49, the user's «в игре есть механизм постоянной подгрузки иконок и других 2д текстур ... оптимизируй») The game loads its
// menus' textures anew at each way into them, at new places, and the port's larger pictures of them (the fonts four times their
// size, the logos, the HUD's, a file of data\replace; the buttons' sheet and the replay bar by their paints) were uploaded again each
// time, a second image of the same pixels beside the first (up to 60 MB in a frame in the S23's log of 2026-12-17). Such a picture's
// levels come kept and unchanged (NativeTexUpload::shared, native_tex.cpp): one image of them on the GPU, taken by every texture
// they are, with sets of its own; let go by the last, it stays 900 frames more (a menu left and come back to: no upload), the
// longest idle first past 96 MB of them. D3D11's pages keep their own way.
struct SharedImg {
    std::shared_ptr<const std::vector<uint32_t>> px;    // (so that the key below is never another's while this is there)
    VkImage image;
    VkImageView view;
    VkDeviceMemory mem;
    int w, h;
    uint32_t levels;
    int refs;
    uint32_t idle_since;
    VkDeviceSize bytes;
};
static std::unordered_map<const void *, SharedImg> g_shared;
static uint64_t g_shared_made, g_shared_taken, g_shared_mb_saved;     // for the log

struct Push {
    float clip[16];
    float scroll[2];
    float alpha_test, blend_alpha, textured;
    int light, flags, pass, tfx;
    float lod_l;
    int bits16;                             // bit 0: the target is 16 bits (the envmap views); above it the texture's place (BINDLESS)
    int tex_mode;
    float snap[2];
    int merged;
    float between;                          // native.vert's particles: where this picture is between the last step and this one
};

// A merged draw's own (native.vert's DrawData), and how many of them and of their commands a picture's buffers have room for at
// first and at most (they grow with the frames: merge_room): past that the draws go out one by one as before
struct DrawData {
    float clip[16];
    int light;
    int flags;                              // the working build: the draw's own (native.vert reads the low 16 bits, vi07's, from here)
    // the textures in one array (BINDLESS): a run's draw's own texture, as native.frag takes it (Push::merged & 2)
    int tex;                                // its place in the array
    int tex_hi;                             // tex_mode's bits that are the texture's (kTexHi)
    float lod_l;
    float scroll_d[2];                      // NativeDraw::scroll_ds, scroll_dt: native.vert takes 1 - f of it off the scroll (0: none)
    // A piece's draw that moves (2026-12-11, the user's "давай попробуем": the camera apart from the draws): mid 1 has clip the
    // frame's matrix and clip_mid the halfway one, and native.vert makes the picture's of them (picture_mix) by picture_clip's sums,
    // which this thread made for each picture till now. 0: clip is the picture's, as before
    int mid;
    float clip_mid[16];
};
static_assert(sizeof(DrawData) == 160, "native.vert's DrawData");
// The working build (2026-12-02, the user's "Доведи склейку вызовов"): a run is no longer broken by the game's own bits of the
// flags (vi07: light, road, sphere map, gloss; only native.vert reads them, and from DrawData now), only by the port's above them.
// HP2_MERGEFLAGS=0: all the flags in the run's key, as before (the picture is the same either way)
// the shadow map's casters drawn in runs (draw_shadow_map): on D3D11 by default, where each call costs the driver; HP2_CASTMERGE=0
// off, =1 on also on Vulkan
static bool cast_merge()
{
    static const int v = getenv("HP2_CASTMERGE") ? atoi(getenv("HP2_CASTMERGE")) : -1;
    return v >= 0 ? v != 0 : native_vk_d3d11();
}
static const bool g_merge_flags = !(getenv("HP2_MERGEFLAGS") && atoi(getenv("HP2_MERGEFLAGS")) == 0);
// The working build (2026-12-02, the user's "Два кадра в полёте"; his log: the card idle ~2.5 ms a frame while this thread waited
// for the frame before and then wrote the next): two frames in flight. What the host writes for a frame, and what it reads back of
// one, is had twice, a set a frame by turns (Slot, slot_swap): the command buffers and fences, the vertices' and the lights' host
// copies, the textures' staging, the merged draws, the sphere fold's and the counter's buffers, the depth for the sun, the GPU's
// timestamps. A frame waits for its own set's last frame alone, so it is written while the card draws the one before. On the card
// the frames stay one after another (a barrier at each frame's start), so the images, the vertex cache and the rest are as before.
// HP2_TWOFRAMES=0: one frame in flight, as before. One too with the reads that look at a frame later (HP2_DRAWPROF, HP2_PIXAB,
// HP2_ENVLOG).
static bool g_two = !(getenv("HP2_TWOFRAMES") && atoi(getenv("HP2_TWOFRAMES")) == 0) && !getenv("HP2_DRAWPROF") && !getenv("HP2_PIXAB") &&
                    !getenv("HP2_ENVLOG");
static void slot_wait_other();              // the frame still in flight: done (before what it reads is destroyed)
static const uint32_t kMergeDrawsStart = g_small_bufs ? 256 : 1u << 16, kMergeCmdsStart = g_small_bufs ? 1024 : 1u << 18;
static const uint32_t kMergeDrawsMost = 1u << 20, kMergeCmdsMost = 1u << 22;

// ---- the frame's draws written once (2026-12-03, the user's "Давай сразу все шаги": the RTX 3090 past 500 pictures a second, the
// pictures between the game's steps staying pictures of their own, not repeats) -------------------------------------------------
// With more pictures a second than the game's 60 frames each picture was its frame written again whole, draw by draw (draw_frame
// for each picture, draw_target for each view), on this one thread: at 500 a second eight times a frame. What a picture between has
// of its own is little: where it is between the two steps (g_pic_f) and the matrices of the draws that move (picture_clip). So a
// view's draws are written once a frame into command buffers of their own (secondary ones), in pieces of kPieceDraws, by the
// workers at once (cores.h), and each picture runs them again. The picture's place is then D[0]'s first number (native.vert,
// picture_f) and a moving draw's matrix its DrawData's (drawn as a run of one), both written here for each picture by
// picture_clip as before: the same numbers in the same places, so the same pictures to the bit. Each frame-in-flight set (Slot,
// g_two) writes the frame's pieces for itself and is the only one to run them, after its own fence: nothing the card still has in
// hand is written over. What a picture draws its own way (the effects, the shadows laid on, the smoke's runs laid over, SMAA, the
// window) is written for each picture as before; a piece whose view is cut otherwise in a picture (the smoke's runs go by where its
// sprites are) is written when first asked for. HP2_REUSE=0: every picture written whole, as before. HP2_RECJOBS=0: the pieces
// written on this thread alone. At any rate (his "вариант А", the same night): with one picture a frame the pieces are written
// all the same, for the workers to write them at once; and the mirror's and the reflections' views go by pieces too (rvm_draws,
// draw_env_views), planned with the picture's and written in one go.
static const bool g_reuse_on = !(getenv("HP2_REUSE") && atoi(getenv("HP2_REUSE")) == 0);
static const bool g_rec_jobs = !(getenv("HP2_RECJOBS") && atoi(getenv("HP2_RECJOBS")) == 0);
static bool g_reuse;                        // this picture's views are drawn by the frame's pieces
static uint64_t g_frame_serial;             // counts the frames native_vk_draw is given
static uint64_t g_pic_serial;               // and the pictures
static const uint32_t kPieceDraws = 192;    // a piece's draws at most: a view of 2500 draws goes out to a dozen workers' pieces
// the room in the merged draws' buffers a piece has for its own (draw_target's runs, a moving draw's matrix)
// S2 ("a run as one draw of the GPU's"): commands [from, from + n) of the merged draws' buffer, a pulled run's, for a point's pass
struct PullReg {
    uint32_t from, n;
};
struct MergeCursor {
    uint32_t draws, draws_end, cmds, cmds_end;
    uint32_t out, out_end;                  // and in PullSlot::out, the pulled runs' indices (S2)
};
// what draw_target writes into while a piece is written (each thread its own); cmd null: g.cmd and g's counters, as before
struct RecThread {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    MergeCursor *mc = nullptr;
    std::vector<std::pair<uint32_t, uint32_t>> *mids = nullptr;    // (DrawData, draw) of the moving draws: written for each picture
    bool soft_now = false, soft_rvm = false, soft_live = false;
    int smoke_low = 0;
    bool bound = false;                     // a matrix of the picture's own went into it: it is not to be run again
    std::vector<PullReg> *pulls = nullptr;  // S2: the piece's pulled runs' commands, for the point of the picture that runs it
};
static thread_local RecThread t_rec;
// a piece: a view's draws [first, last) in a pass, and what decides how they are drawn there
struct SegKey {
    VkRenderPass pass;
    int target, vw, vh;
    uint32_t first, last;
    uint32_t state;                         // seg_state
};
struct Seg {
    SegKey key;
    VkCommandBuffer cb;
    uint64_t once;                          // not 0: written with the picture's own, for that picture (g_pic_serial) alone
    std::vector<PullReg> pulls;             // S2: its pulled runs' commands (pull_seg)
    uint64_t pull_pic = 0;                  // the picture (g_pic_serial) whose point has them
    uint64_t made = 0;                      // the picture (g_pic_serial) it was written for (the renderer's thread's line)
};
// what the pieces were written against: if any of it is another now, they are written again
struct RecStamp {
    VkBuffer draws, cmds, lights, vb;
    VkDescriptorSet light_set;
    VkDeviceSize idx_off;
    uint64_t textures;
    uint32_t dyn_first;
    VkBuffer pull_out;                      // S2: the set's buffer of the pulled runs' indices, and whether runs are pulled
    bool pull;
};
static bool rec_stamp_same(const RecStamp &a, const RecStamp &b)
{
    return a.draws == b.draws && a.cmds == b.cmds && a.lights == b.lights && a.vb == b.vb && a.light_set == b.light_set && a.idx_off == b.idx_off &&
           a.textures == b.textures && a.dyn_first == b.dyn_first && a.pull_out == b.pull_out && a.pull == b.pull;
}
struct RecCache {
    uint64_t serial = 0;                    // the frame (g_frame_serial) its pieces are of, 0 none
    RecStamp stamp = {};
    std::vector<Seg> segs;
    std::vector<std::pair<uint32_t, uint32_t>> mids;
    uint32_t merge_draws = 1, merge_cmds = 0;       // the merged draws' room the pieces have taken (DrawData 0: the picture's place)
    uint32_t pull_out = 0;                  // and of PullSlot::out (S2)
    std::vector<VkCommandPool> pools;       // one for each jobs slot (cores.h): the pieces
    std::vector<std::vector<VkCommandBuffer>> bufs;
    std::vector<uint32_t> used;
    VkCommandPool pic_pool = VK_NULL_HANDLE; // a picture's own few in the pieces' passes (in_pass), made again each picture
    std::vector<VkCommandBuffer> pic_bufs;
    uint32_t pic_used = 0;
    uint64_t lights_serial = 0;             // the frame whose lights this set's buffer has (HP2_FRAMEONCE)
    VkBuffer lights_of = VK_NULL_HANDLE;
    size_t lights_bytes = 0;
};
static RecCache g_rc_store[2];
static RecCache *g_rc = &g_rc_store[0];     // the frame's data g has (FrameSet): its pieces
static int g_set_i;                         // g's set of a picture's own (Slot), 0 or 1: its pool of a picture's own is g_rc_store[g_set_i]'s
// The frame's pieces shared by both sets' pictures (2026-12-11, the user's "давай попробуем"; his log of 14:16: a piece run in a
// picture had been written for an earlier picture one time in ten). The pieces were the set's: written against its own merged
// draws, lights and their set, and the two sets take turns picture by picture, so each set wrote a frame's pieces again, and this
// thread wrote the moving draws' matrices again for each picture. Now what the pieces are written against (FrameSet: the merged
// draws' buffers, the lights, their set, the pieces and their pools) goes with the game's frame, not with the picture: the
// pictures of a frame, of either set, run the same pieces, and a new frame takes the other frame's data, which no picture on the
// card has then (the one in flight, the other set's, is of g's frame, and this set's last is done). What differs picture by picture
// goes by the card: the picture's place (D[0]) and the wheels' matrices by vkCmdUpdateBuffer at the picture's start, the moving
// draws' matrices made in native.vert from the frame's and the halfway one (DrawData::mid). A picture's own draws have a quarter of
// the merged draws' buffers for each set (own_room). Vulkan, two frames in flight, written-once pieces. HP2_FRAMEPIECES=0: as before.
// HP2_GPUMIX=0: the matrices made by this thread for each picture, as before (and the pieces the set's: the frame's need them made there).
static bool gmix_on()
{
    static const bool off = getenv("HP2_GPUMIX") && atoi(getenv("HP2_GPUMIX")) == 0;
    return !off && g_reuse_on && !native_vk_d3d11();
}
static bool fs_on()
{
    static const bool off = getenv("HP2_FRAMEPIECES") && atoi(getenv("HP2_FRAMEPIECES")) == 0;
    return !off && gmix_on() && g_two && vkCmdUpdateBuffer;
}
static void fs_tell()
{
    static bool told;
    if (told) return;
    told = true;
    fprintf(g_hle_log, "native: the moving draws' matrices made on the card from the frame's and the halfway one (2026-12-11): %s\n",
            gmix_on() ? "on (HP2_GPUMIX=0 off)" : native_vk_d3d11() ? "off (D3D11)" : !g_reuse_on ? "off (no pieces: HP2_REUSE=0)" : "off (HP2_GPUMIX=0)");
    fprintf(g_hle_log, "native: the frame's pieces shared by both sets' pictures (2026-12-11): %s\n",
            fs_on() ? "on (HP2_FRAMEPIECES=0 off)" : !gmix_on() ? "off (no matrices made on the card)" : !g_two ? "off (one frame in flight)" : "off (HP2_FRAMEPIECES=0)");
}
// the other frame's data: what of g goes with the game's frame (fs_swap, below Slot)
struct FrameSet {
    VkBuffer lights = VK_NULL_HANDLE, lights_stage = VK_NULL_HANDLE;
    void *lights_map = nullptr;
    VkDeviceMemory lights_mem = VK_NULL_HANDLE, lights_stage_mem = VK_NULL_HANDLE;
    VkDeviceSize light_cap = 0;
    VkDescriptorSet light_set = VK_NULL_HANDLE;
    VkBuffer draws_buf = VK_NULL_HANDLE, cmds_buf = VK_NULL_HANDLE;
    void *draws_map = nullptr, *cmds_map = nullptr;
    uint32_t draws_cap = 0, cmds_cap = 0;
    VkDeviceMemory draws_mem = VK_NULL_HANDLE, cmds_mem = VK_NULL_HANDLE;
    RecCache *rc = &g_rc_store[1];
    uint64_t frame = 0;                     // the game's frame (g_frame_serial) it is of (FRAMEPIECES)
    VkDescriptorSet cat_set = VK_NULL_HANDLE;   // the scene's catalog: the set's own (g.cat_set)
    int cat_half = 1;
};
static FrameSet g_fs_other;
static uint64_t g_fs_frame;                 // g's
static bool g_fs_fresh;                     // no picture has run g's pieces since it was taken (a whole picture runs none)
static bool g_rec_ok;                       // the pools are there (rec_make)
static uint64_t g_tex_gen;                  // counts the textures put on the GPU or replaced (upload_texture)
// The work of a frame that is the same for all its pictures, done in its first picture alone (2026-12-03, the same word): the copy
// of its vertices into the GPU's buffer (which both sets share), each set's copy of its lights, and the shadow map (its casters'
// matrices are the frame's own, never a picture's: draw_shadow_map). HP2_FRAMEONCE=0: in every picture, as before.
static const bool g_frame_once = !(getenv("HP2_FRAMEONCE") && atoi(getenv("HP2_FRAMEONCE")) == 0);
static uint64_t g_vb_serial, g_shadow_serial;   // the frame whose vertices the GPU's buffer has, whose shadow map is there
static uint64_t g_shadow_gen;               // and the textures (g_tex_gen) its casters' alpha test was drawn with
static uint32_t g_merge_seen_d, g_merge_seen_c; // the merged draws' room a picture took (the limits' log)
// variant_of and the pipelines made when first bound, with the pieces written by the workers at once
static std::mutex g_pipe_mx;

struct FoldVertex { float s, t, u, v; };

struct PostPush {
    int mode, row;
    float size[2];
    float lod;
    float pad;
    float scale[2];
    float origin[2];
    float pad2[2];
    float rect[4];
#ifdef HP2_DEBUGCAM
    float photo[4];                         // Photo Mode (native_post.frag mode 5): its own effect (1 grain, 2 letterbox), a frame's number
#endif
};

// More pictures a second than the game makes frames (NativeFrame::doubled, pictures): a frame is drawn several times, each picture at
// its own place between the frame before and this one: g_pic_f, 1 is the frame itself. A draw's matrix there is on the line through
// its clip_mid (the place halfway) and its clip; so are the vertices of the draws that have a second copy (mid_verts), and the
// port's own particles are simply at that time (native.vert). g_between: the picture is not the frame itself. What a frame does
// once (the copy for the next frame's blend with the last picture, the depth the sun's flare reads, the pictures taken for the
// tests) is left to its last picture, g_pic_last.
// the graphics cards there are, by name, and the one that draws (setup; native_vk_gpus for the menu)
static std::mutex g_gpu_mutex;
static std::vector<std::string> g_gpu_names;
static std::string g_gpu_now;
static bool g_between;
static float g_pic_f = 1.0f;
// Particles: High, the soft sprites: this picture has its copy of the depth, and the port's sprites from here on are drawn as balls
static bool g_soft_now;
static bool g_soft_live;                    // one of this frame's copies of the depth for the soft sprites is not made: they read the depth
static bool g_soft_live_now;                // (draw_target) past that place: soft_live_set, not soft_set
static bool g_soft_rvm;                     // the mirror has its depth's copy this frame: its soft sprites go as balls (rvm_draws)
// the working build's Optimized: 4 while a run of the soft sprites is drawn into the smoke's image (draw_target), else 0
static int g_smoke_low;
int native_smoke_scale();                   // native.cpp: 1, 2 or 4 by the setting
static const uint32_t kParticleFlag = 0x10000;      // NativeDraw::flags: a draw of the port's own particles (native.cpp, kPartFlag)
static const uint32_t kSoft2dFlag = 0x40000;        // and of the port's sprites of the game's particles (native.cpp, kSoft2dFlag)
static const uint32_t kSoftKinds = kParticleFlag | kSoft2dFlag;     // what may be drawn as a ball of smoke
static const uint32_t kMidWFlag = 0x8000000;        // sprites whose halfway copy goes by the clip space's line (native.cpp, kMidWFlag)
static const uint32_t kSoftFlag = 0x20000;          // the constants' flags only: native.vert's SOFT_FRONT
// a car's blended layer drawn by the GS's whole-number depth test (native.cpp, kTieFlag and native_car_tie_on; native.frag's GS_TIE)
static const uint32_t kTieFlag = 0x20000000;
// (stage B, 2026-12-15) a bin of the card's objects whose strips have a seam (native.cpp, kSeamFlag: they keep the PS2's passes), and
// the constants' bit of a bin's first pass with its second texture in it (native.frag's ONEPASS; draw_passes)
static const uint32_t kSeamFlag = 0x4000000;
static const uint32_t kOnePassFlag = 0x40000000;
bool native_car_tie_on();
extern uint32_t g_native_tie_marked;
// Particles: Optimized (2026-12-04, first for 2Opt on the user's "Делай для 2Opt"; 2Opt removed 2026-12-10 on his word): the
// constants' flags only, native.vert's SOFT_DROP. A port's sprite of
// the game's particles drawn as a ball whose middle is no further than the nearest the view shows, with a radius of 0.61 m or more,
// comes out (0, 0, 0, 0) at every pixel (native.frag's soft_none): with the smoke's blends (ALPHA, ADD, SUB) the picture's colour
// stays as it is, and only the frame's alpha takes the 0. These sprites are what fills a frame with 45 screens of smoke when the
// camera is inside a cloud (his log of 2026-12-04). In the players' picture the frame's alpha is read after the smoke only by a
// draw that blends by it itself (NB_DEST, NB_LERP_DEST: a draw's own later passes write it first, the fog and the depth of field
// read the depth, the picture is cleared each frame, the next frame's DisplayBlendPrevious does not use its texture's alpha),
// so past the frame's last such draw (g_ad_last) native.vert drops those sprites whole. Not in the mirror: its quad reads its alpha.
// Optimized (2026-12-04, the user's "делай то же самое на Optimized" after his 2Opt run showed nothing wrong): its sprites at full
// size as above, and in the smoke's own image (smoke_low) always: there the alpha is what of the picture still shows, multiplied by
// (1 - A), and colour + 0, so a (0, 0, 0, 0) leaves the image exactly as it was; no draw reads anything else of it.
static const uint32_t kSoftDropFlag = 0x2000000;
static int64_t g_ad_last = -1;              // the players' picture: the frame's last draw that blends by the frame's alpha (-1: none)
static bool g_pic_last = true;
// The mirror and the reflections' views drawn once a frame (Reflections below High: not NativeFrame::mid_views) are the frame's own,
// at its place, whichever picture draws them (2026-12-10, the user's 144 Hz screen). They are drawn with the frame's last picture,
// which at 120, 180 or 240 is the frame itself, but at a rate that is not a multiple of 60 (144: 2.4 pictures a frame) is a picture
// between in four frames of five: the mirror was then drawn at 0.83, 0.67, 0.92 or 0.75 of the way and stood so over the next frame's
// pictures, each time at another place. Now it is the frame itself at every rate, as it always was at the multiples.
static bool g_env_own;
static bool env_own(int target) { return g_env_own && target >= 7 && target <= 13; }
// A texture that scrolls smoothly (TextureInfo's ScrollType 1) is where the frame has it only at the frame's own picture: the
// pictures between take back what of the frame's way is still to come, 1 - f of it (2026-12-11, the user's "все анимации"). A draw
// drawn alone has it in its push constants, worked out for each picture (pass); one of a run or a piece's own (u.merged) has the way
// in its DrawData and native.vert takes it off by the picture's f, as the pieces are written once a frame (the push constants are
// full: 128 bytes, the least Vulkan has). The views drawn once a frame (env_own) have the frame's.
static bool scroll_moves(const NativeDraw &d, int target) { return (d.scroll_ds != 0.0f || d.scroll_dt != 0.0f) && !env_own(target); }
// The game's blend with the last picture (DisplayBlendPrevious: the trail at a boost, the zone's and the replay's cameras) at more
// pictures a second than its 60 frames (2026-12-10, the user's 144 Hz screen; his "one rule everywhere"). On a PS2 each frame lays
// the one before it under itself: the trail is one frame behind. The port drew it from a copy of the frame's last picture, which at
// 120 is the frame itself, but at 144 a picture between at 0.83, 0.67, 0.92 or 0.75 of the way, so the trail jumped about by a
// quarter of a frame at a time. Now every picture keeps a copy of itself with its time in the ring (trail_end), and a picture lays
// under itself the picture exactly one frame before it (trail_begin): at 120, 180, 240 one of the ring's, at 144 the two nearest
// that time mixed by how near each is (0.6 of the one 2 pictures back, 0.4 of the one 3 back). The trail is then one frame behind
// in every picture at every rate, as on a PS2, and moves on with each picture.
static const int kTrailMax = 17;                // the ring's pictures at most: one frame back at 900 a second, and room (10, to
                                                // 480, till 2026-12-10: above it the old copy once a frame, the user's "Частицы и блюр").
                                                // Made as a rate needs them (trail_make): a picture's size each, 33.5 MB at 3840 x 2180
struct TrailPic {
    VkImage img = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;   // (make_resources: g.pool's, kept for the ring)
    double at = 0;                          // the picture's time in frames: the frame's number and the way to it (g_pic_at)
    bool ok = false;
};
static TrailPic g_trail[kTrailMax];
static int g_trail_made, g_trail_next;
static int g_trail_need;                    // this frame's: the ring's pictures its rate needs; 0: one picture a frame, as before
static double g_pic_at;                     // this picture's time in frames (draw_frame)
static VkRenderPass g_trail_pass;
static VkFramebuffer g_trail_fb;
static VkPipelineLayout g_trail_layout;
static std::vector<std::pair<int, VkPipeline>> g_trail_pipes;     // the mix's, by its weight in 256ths
static void trail_free();
// The sun's depth at the frame's own place (2026-12-10, the user's 144 Hz screen): the depth the game reads back round the sun
// (StuffSun: is the sun hidden, and how much) was the last picture's of a frame, and above 60 that is a picture between in most
// frames (at 144 four of five, 1 to 5 ms before the frame): the flare went out behind a post that early. Where the last picture is
// one between, the depth of the frame itself is drawn round the sun alone, into an image of its own (sun_depth_own), and the
// rects are read from that. Its pass and pipelines are made with the rest (setup_resources); the image at the first frame that wants
// it (8 MB at 1920 x 1080, 33 MB at 3840 x 2160; with multisampling as many again a sample), and gone at rebuild (sun_free).
// Exact (the user's "сделай солнце точно", the same day): the picture's own shaders, sets and push constants for each draw that
// writes depth, its depth test or none (ALWAYS, written over), its alpha test, the far plane's discard, the mirror's quad, the
// picture's samples with sample 0 resolved; in the game's order.
static VkRenderPass g_sun_pass;
static VkPipeline g_sun_pipe[2][2];                 // [the alpha test][the depth test]: the picture's pipes[..][1][..] with no colour
static VkPipeline g_sun_pull[2][2];                 // and their PULL twins (the world's objects as index lists)
static VkImage g_sun_img, g_sun_ms;
static VkImageView g_sun_view, g_sun_ms_view;
static VkDeviceMemory g_sun_mem, g_sun_ms_mem;
static VkFramebuffer g_sun_fb;
static void sun_free();

// A matrix from a picture's place to something's own space (a shadow's, a wheel's) for a picture between two frames. These are
// inverses: the frame has them at the half (to_mid) and at itself (to). The draws go on the line through their two forward matrices
// (picture_clip), and the inverse of a point on that line is not on the line through the two inverses: exact only at the half and at
// the frame itself, so at 120. At 144 the pictures are elsewhere on the way, and a shadow or the wheels' blur were off their car by
// millimetres on a bend and by up to 13 cm in a spin (2026-12-10). Now the two forward matrices are got back, taken on their line to
// the picture's place, and that inverted: what the draws do, undone exactly.
static bool invert4d_vk(const double *a, double *out)
{
    double inv[16];
    inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
    inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
    inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
    inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
    inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
    inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
    inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
    inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
    inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
    inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
    inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
    inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
    inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
    inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
    inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
    inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
    const double det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    if (det == 0) return false;
    for (int i = 0; i < 16; i++) out[i] = inv[i] / det;
    return true;
}
static void inverse_on_line(const float *to_mid, const float *to, float f, float *out)
{
    if (f == 0.5f) {
        memcpy(out, to_mid, 16 * sizeof(float));
        return;
    }
    const double t = 2.0 * (double)f - 1.0;
    double a[16], b[16], fa[16], fb[16], m[16], r[16];
    for (int i = 0; i < 16; i++) a[i] = to_mid[i], b[i] = to[i];
    if (invert4d_vk(a, fa) && invert4d_vk(b, fb)) {
        for (int i = 0; i < 16; i++) m[i] = fa[i] * (1.0 - t) + fb[i] * t;
        if (invert4d_vk(m, r)) {
            for (int i = 0; i < 16; i++) out[i] = (float)r[i];
            return;
        }
    }
    for (int i = 0; i < 16; i++) out[i] = (float)(a[i] * (1.0 - t) + b[i] * t);      // (singular: the old blend)
}

// a turn back on the car for this picture (a wheel: NativeDraw::spin's numbers, NativeSpin's): out times the turn by what is left of
// the frame's, 1 - f of it, about its line
static void spin_back(float *out, const float *a, float angle, const float *sc, const float *par)
{
    const float g = 1.0f - g_pic_f, ang = g * angle, co = cosf(ang), si = sinf(ang), k = 1.0f - co;
    float S[16] = {};
    for (int c = 0; c < 3; c++)
        for (int r = 0; r < 3; r++) S[c * 4 + r] = (r == c ? co : 0.0f) + k * a[r] * a[c];
    S[1] += si * a[2], S[2] -= si * a[1];          // R[1][0], R[2][0]
    S[4] -= si * a[2], S[6] += si * a[0];          // R[0][1], R[2][1]
    S[8] += si * a[1], S[9] -= si * a[0];          // R[0][2], R[1][2]
    for (int r = 0; r < 3; r++)
        S[12 + r] = sc[r] - (S[r] * sc[0] + S[4 + r] * sc[1] + S[8 + r] * sc[2]) + g * par[r];
    S[15] = 1.0f;
    float line[16];
    memcpy(line, out, sizeof line);
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
            out[c * 4 + r] = line[r] * S[c * 4] + line[4 + r] * S[c * 4 + 1] + line[8 + r] * S[c * 4 + 2] + line[12 + r] * S[c * 4 + 3];
}
// a draw's matrix for this picture: exactly clip_mid at the half and clip at 1, as when there were only those two
static void picture_clip(float *out, const NativeDraw &d)
{
    if (!g_between || !d.has_mid || env_own(d.target)) {
        memcpy(out, d.clip, sizeof d.clip);
    } else if (g_pic_f == 0.5f) {
        memcpy(out, d.clip_mid, sizeof d.clip);
    } else {
        const float t = 2.0f * g_pic_f - 1.0f;
        for (int i = 0; i < 16; i++) out[i] = d.clip_mid[i] * (1.0f - t) + d.clip[i] * t;
    }
    // a wheel (NativeDraw::spin): turned back on the car by what is left of the frame's turn, before the line takes it (the parked Hz
    // trial of 2026-12-02, brought in 2026-12-10: the wheels stood at the frame's angle while the car came on; at 144 by 2 or 3)
    if (g_between && d.has_mid && d.spin && g_pic_f < 1.0f && !env_own(d.target)) spin_back(out, d.spin_axis, d.spin_angle, d.spin_c, d.spin_par);
}
// (2026-12-15, stage A build 2) a car job's matrix for this picture when its part turns on the car (NativeObjJob::spin_at): the line
// between the halfway matrix and the frame's as picture_clip's, then turned back as a stream's wheel (spin_back): the same sums on the
// same numbers (the job's two are the stream's own, native.cpp's obj_marker). False: not such a job here (none, no halfway matrix,
// or a view drawn once a frame)
static bool job_spin_clip(float *out, const NativeFrame &frame, const NativeObjJob &x, int target)
{
    if (!x.spin_at || x.spin_at > frame.obj_spins.size() || !x.clip_at || x.clip_at > frame.locals.size() || !x.clip_mid_at ||
        x.clip_mid_at > frame.locals.size() || env_own(target))
        return false;
    const float *clip = frame.locals[x.clip_at - 1].m, *mid = frame.locals[x.clip_mid_at - 1].m;
    if (!g_between) {
        memcpy(out, clip, 16 * sizeof(float));
    } else if (g_pic_f == 0.5f) {
        memcpy(out, mid, 16 * sizeof(float));
    } else {
        const float t = 2.0f * g_pic_f - 1.0f;
        for (int i = 0; i < 16; i++) out[i] = mid[i] * (1.0f - t) + clip[i] * t;
    }
    const NativeSpin &s = frame.obj_spins[x.spin_at - 1];
    if (g_between && g_pic_f < 1.0f) spin_back(out, s.axis, s.angle, s.c, s.par);
    return true;
}

// The effects laid over the picture (NativeFrame::fx) are as many as the frame has. Those that read a palette (the fog, the depth of
// field, the grey: all but the shadows) have a row each of the palette image, and it has so many: one past them is left out. There
// were 8 rows and 8 effects of any kind at most (till 2026-11-17), the shadows, which read none, among them.
static const int kPaletteRows = 32;
// an effect's row of the palette image; -1: it reads none
static bool fx_palette(uint8_t kind)
{
    return kind != FX_SHADOW && kind != FX_AO && kind != FX_AO_WORLD && kind != FX_BLOOM && kind != FX_PREV;
}
static int fx_row(const NativeFrame &frame, size_t i)
{
    if (!fx_palette(frame.fx[i].kind)) return -1;
    int row = 0;
    for (size_t k = 0; k < i; k++) row += fx_palette(frame.fx[k].kind);
    return row;
}

// Shadows: the map of the cars as the sun sees them is so many cells across and down, a car each (native.cpp, kShadowCells). The
// image is twice as many down: the upper half has the cars' bodies, the lower, cell for cell, their glass (kShadowRows in all).
static const int kShadowAcross = 8, kShadowDown = 4, kShadowRows = kShadowDown * 2;
// At Very High two rows more below them for the tunnels' lamps (native.cpp, kLampCells): cells of half the side, so 16 across and 4 down
static const int kLampCellsAcross = kShadowAcross * 2, kLampRows = 2, kLampCellsAll = kLampCellsAcross * kLampRows * 2;

// native_shadow.frag's
struct ShadowPush {
    float to[16];
    float rect[4];
    float colour[4];
    float view[4];
    float mode, texel, low, high;
    float dbg[4];               // HP2_SHADOWDEBUG: the height above the car's lowest point from the shadow's own space (NativeShadow::dbg_row)
};
// HP2_SHADOWDEBUG=1: the shadows coloured, a colour a car and a pattern a kind (native.cpp, "the shadows' colours")
static const bool g_shadow_debug = getenv("HP2_SHADOWDEBUG") && atoi(getenv("HP2_SHADOWDEBUG")) != 0;

static struct {
    bool ready, failed;
    uint64_t key;                           // the settings this was all made for
    VkPhysicalDeviceProperties props;
    bool can_aniso;
    bool clip_far;                          // shaderClipDistance: the far plane by a clip distance, the scene's shaders without a discard but for the alpha test
    VkBool32 depth_clamp;
    uint32_t family;
    VkDevice dev;
    VkQueue queue;
    VkPhysicalDeviceMemoryProperties mem;
    // The vertices: the CPU writes the host's copy (vb_stage), the GPU copies it into its own memory (vb) at the start of the frame and draws
    // from there; read over the bus at every pass, the host's copy cost the scene most of its time. Both grow with what a frame needs.
    VkBuffer vb_dev, vb_stage, readback;   // vertex_room
    VkDeviceMemory vb_dev_mem, vb_stage_mem;
    VkDeviceSize vb_cap, dyn_off;
    VkDeviceSize vb_total, vb_side;         // the GPU's buffer, and the end of it that is a frame's own (vb_layout)
    uint32_t cache_verts;
    bool vb_in_vram;
    VkBuffer vb;                            // the frame's: what the draws read, vertices and indices
    VkDeviceSize draw_idx_off;
    uint32_t draw_dyn_first;
    void *vb_map, *rb_map;
    VkImage color, depth;
    VkSampleCountFlagBits samples;          // the picture's, the setting's if the GPU has it
    VkImage color_ms, depth_ms;
    VkPipeline pipeline_ms[2][2][NB_COUNT][2][2], alpha_only_ms[2][2][2], restore_pipeline;
    VkPipelineLayout restore_layout;
    VkDescriptorSet restore_set;
    // SMAA on the finished picture (the setting's): edges, then weights, then the picture blended, each a pass of its own
    bool smaa, smaa_tables;
    VkImage smaa_edges, smaa_weights, smaa_area, smaa_search;
    VkRenderPass smaa_pass;
    VkFramebuffer smaa_fb[2];
    VkPipeline smaa_pipeline[3];
    VkPipelineLayout smaa_layout[3];
    VkDescriptorSet smaa_scene_set, smaa_edges_set, smaa_weights_set, smaa_area_set, smaa_search_set;
    VkBuffer smaa_stage;
    // The draws merged: runs of draws alike but for the matrix and the light go out as one vkCmdDrawIndirect each. draws_buf has
    // each such draw's matrix and light (the vertex shader's D[]), cmds_buf the commands, a range of vertices each
    bool can_merge;
    bool multi_draw;                    // multiDrawIndirect: a run's commands in one call (else draw_cmds, one call a command)
    VkBuffer draws_buf, cmds_buf;
    void *draws_map, *cmds_map;
    uint32_t merge_draws, merge_cmds;       // used so far this frame
    uint32_t draws_cap, cmds_cap;           // what the two have room for (merge_room)
    VkDeviceMemory draws_mem, cmds_mem;
    // the scene's catalog: the light set's twin whose binding 1 is the frame's half of the catalog's records, and which half
    VkDescriptorSet cat_set;
    int cat_half;
    VkPipeline grade_pipeline;              // brightness, contrast, gamma
    VkPipelineLayout grade_layout;
    VkDescriptorSet grade_set;
    VkPipeline opaque_pipeline;             // the picture's alpha to 1, before the window
    VkPipelineLayout opaque_layout;
    int aniso;                              // the setting's anisotropy if the GPU has it, 0: none
    // The world's textures by the GPU's choice of level, linear between levels, whatever the settings (2026-12-08, the user's word:
    // the filter of the textures went with the anisotropic filter and with Level of Detail at Maximum, since 2026-11-27, issue 37 of
    // the release repo). The GS's own choice goes by the distance alone, by log2(1/Q) 2^L + K, as for the PS2's 640 x 448: most of
    // the world's textures take the nearest texel of a level, and at four times the PS2's pixels a texel of level 1 or 2 is a square
    // of several (a player's complaint of 2026-12-08: the trees in squares at middle distance), and the leaves of a tree changed all
    // at once as the car came near ("LOD pop-in"). The anisotropy is the filter's alone (aniso); HP2_NATIVEEXACT: the GS's sampling.
    bool smooth;
    VkRenderPass pass;
    VkFramebuffer fb;
    // by the shaders (0 the clip distance's, 1 the discard's), without and with the alpha test, the blend, without and with depth writes,
    // without and with the depth test
    VkPipeline pipeline[2][2][NB_COUNT][2][2];
    VkPipeline alpha_only[2][2][2];         // the frame's alpha alone, after a blend: by the shaders, the alpha test, without and with the depth test
    // Bloom's half-float picture (hdr): a subtracting draw's geometry again with the colour's MAX against 0, so it stops at black as on
    // the GS; by the shaders and the alpha test, the picture's set and the multisampled one
    VkPipeline sub_floor[2][2], sub_floor_ms[2][2];
    // S2 ("a run as one draw of the GPU's"): pipeline[v][at][b][i][t] and pipeline_ms's again with native.vert's PULL and no vertex
    // input, by the set (0 the single samples', 1 the picture's multisampled); null where there are none
    VkPipeline pull[2][2][2][NB_COUNT][2][2];
    VkPipeline pull_alpha[2][2][2][2];      // the alpha_only pipelines' PULL twins (the world's objects as index lists: their passes)
    // the GS's whole-number depth test (native.frag's GS_TIE, kTieFlag): pipeline[v][at][b][0][1]'s twins by the set, their PULL
    // twins, alpha_only[v][at][1]'s and theirs; null where there are none
    VkPipeline tie[2][2][2][NB_COUNT], tie_pull[2][2][2][NB_COUNT], tie_alpha[2][2][2], tie_pull_alpha[2][2][2];
    bool full_index;                        // fullDrawIndexUint32: indices of all 32 bits
    VkBuffer rvm_rb;
    void *rvm_rb_map;
    int rvm_w, rvm_h;                       // the mirror: the GS's 256 x 64 at the picture's scale
    VkImage rvm, rvm_depth;
    VkFramebuffer rvm_fb;
    VkDescriptorSet rvm_set;
    bool rvm_ready;
    VkImage scene, prev, palette;           // the picture so far with its levels, the last frame, the palettes by row
    int scene_levels;
    VkImage dof_img;                        // the depth of field at the picture's size (dof_full_now): the rows blurred across
    VkImageView dof_view;
    VkFramebuffer dof_fb;                   // (post_pass's, on dof_img)
    VkDescriptorSet dof_read_set, dof_set;  // the post set's three, the third the scene's copy / dof_img, by iso_sampler[4 | 8]
    // D1 (2026-12-17): which 8 x 8 tiles of the picture have a pixel the depth of field blurs (native_post.frag mode 8), and the
    // across pass's set with it in the depth's place (mode 6 reads no depth)
    VkImage dof_mask;
    VkImageView dof_mask_view;
    VkFramebuffer dof_mask_fb;
    VkDescriptorSet dof_mask_set;
    int dof_mw, dof_mh;
    // T1 (2026-12-17): the across pass reads the picture itself (it writes dof_img, not the picture), not a copy of it: the depth,
    // the palette, g.color (dof_mask_set has g.color too)
    VkDescriptorSet dof_color_set;
    VkRenderPass pass_load, post_pass;
    VkFramebuffer post_fb;
    // the picture's last passes without a copy (2026-12-03): the post pass writing the scene's first level, and the sets that read
    // the picture itself; post_swap: all of them made
    VkFramebuffer post_scene_fb;
    VkDescriptorSet grade_color_set, smaa_color_set;
    bool post_swap;
    VkDescriptorSet post_set, prev_set;
    VkDescriptorSetLayout post_set_layout;
    VkPipelineLayout post_layout;
    VkPipeline post_pipeline[3];            // over, darken, opaque
    // Shadows: High (native.cpp). The map: 8 x 4 cells of depth, a car each as the sun sees it, the furthest kept. shadow_cast draws a
    // car into its cell; shadow_pipeline lays a shadow over the picture (the post pass) or over the mirror (rvm_post_pass)
    VkImage shadow_map;
    bool shadow_fresh;                      // made and not yet in SHADER_READ_ONLY (draw_shadow_map's first pass takes it there)
    // the map's coarse sketch (native_occ.frag): 8 x 4 cells of 64 x 64 blocks, body and glass; made after the map (shadow_occ),
    // read by the car shadows (native_shadow.frag, set 3) when occ_ok
    VkImage occ;
    VkImageView occ_view;
    VkRenderPass occ_pass;
    VkFramebuffer occ_fb;
    VkPipeline occ_pipeline;
    VkDescriptorSet occ_set;
    bool occ_ok;
    VkImageView shadow_view, rvm_depth_view;
    VkRenderPass shadow_pass, rvm_post_pass;
    VkRenderPass env_pass_load;             // env_pass with what is there kept: the rest of the mirror after its shadows
    VkFramebuffer shadow_fb, rvm_post_fb;
    VkPipeline shadow_cast, shadow_pipeline;
    // A car's draw with the alpha test goes into the map with it too (native.frag, ALPHA_TEST): the brake discs are a picture of a
    // disc on a square, the square's corners see-through, and drawn whole the squares stood out behind the wheels, their edges
    // giving the shadow's test "behind the car" places it took for the car itself (the user's pictures, 2026-11-26)
    VkPipeline shadow_cast_test;
    VkPipelineLayout shadow_layout;
    VkDescriptorSet shadow_set, rvm_post_set;
    int palette_rows;                       // of the palette image: how many this frame's effects have (upload_palettes)
    int shadow_cell;                        // a cell's side in texels: 256, at Very High 512
    int shadow_h;                           // the map's height in texels: kShadowRows cells, and at Very High two rows more for the lamps
    bool lamp_row;                          // the map has the tunnel lamps' rows (Very High): 16 x 4 cells of half a cell each
    bool shadow_ready;                      // the map has been drawn at least once
    // Shadows with multisampling: laid over the samples themselves (ms_read_pass: the picture's samples, their depth read and not
    // written), each sample by its own depth. Null where the card cannot shade by the sample: over the resolved picture then, as before
    bool sample_shading;
    VkImageView depth_ms_view;
    VkRenderPass ms_read_pass;
    VkFramebuffer ms_read_fb;
    VkPipeline shadow_ms_pipeline;
    // The working build (2026-12-02, the user's "Тени: оба способа"): Shadows: Optimized lays the sun's shadows at half the picture
    // into the AO's image first (shadow_half_pipeline, ao_pass, each car its own pass as over the picture), then over the picture by
    // native_ao_apply.frag's depth-aware taps
    VkPipeline shadow_half_pipeline;
    VkDescriptorSet ms_post_set;
    // Ambient Occlusion (native.cpp, ao_end): made at every second pixel into an image of its own (ao_pass, native_ao.frag), then
    // laid over the picture from it (ao_apply_pipeline, native_ao_apply.frag, in the post pass, blended as the shadows are)
    VkImage ao;
    VkImageView ao_view;
    VkRenderPass ao_pass;
    VkFramebuffer ao_fb;
    VkPipeline ao_pipeline, ao_apply_pipeline;
    VkDescriptorSet ao_set;
    int ao_w, ao_h;
    // Bloom (Options > Graphics > Advanced; NFS ProStreet's, 1 to 1: native_bloom.frag, draw_bloom): an image of half the picture,
    // two of a quarter (half of the half, its A8R8G8B8 targets of FUN_004b4700), their pass, sets and frames
    VkImage bloom_img[3];
    VkImageView bloom_view[3];
    VkFramebuffer bloom_fb[3];
    VkDescriptorSet bloom_set[3];
    int bloom_w[3], bloom_h[3];
    VkRenderPass bloom_pass;
    VkPipelineLayout bloom_layout;
    VkPipeline bloom_pipeline, bloom_mix_pipeline;     // into its images; onto the picture (post_pass)
    bool bloom_ok, bloom_fresh;
    bool hdr;                               // the picture holds light past white (Bloom on): g_pic_format is half floats
    VkImage shot8;                          // then Photo Mode's and the shots' picture goes through this 8-bit one             // made; its images in the layout their sets say (draw_bloom, once)
    // and the depth with no car in it yet (FX_AO_WORLD, copy_depth_world): what the road and the walls are shaded by (ПОРА111)
    VkImage depth_world;
    VkImageView depth_world_view;
    VkDescriptorSet ao_world_set;
    bool world_ready;                   // it has been copied into since it was made: its layout is SHADER_READ_ONLY
    // Particles: High, the soft sprites (native.frag, SOFT): a copy of the picture's depth made before a picture's first such sprite
    // (copy_depth_soft), and the scene's pipelines again with that shader, by the samples (0 one, 1 the picture's), the blend, the depth test
    VkImage depth_copy;
    VkImageView depth_copy_view;
    VkDescriptorSet soft_set;
    // the soft sprites reading the depth itself, held read-only (2026-12-03): the set, and the picture's pass with its depth so
    VkDescriptorSet soft_live_set;
    VkRenderPass pass_ro;
    VkPipelineLayout soft_layout;
    VkPipeline soft_pipeline[2][NB_COUNT][2];
    bool soft_ok;
    // the working build's Optimized (work/smoke, 2026-12-02, the user's trial for the UHD 630): a run of the soft sprites drawn
    // into an image of its own at 1 / 2 or 1 / 4 of the picture each way (native.frag's SOFT_LOW), then laid over the picture.
    // The image: premultiplied colour and what of the picture behind still shows (cleared to 1); the pipelines by the scale (2, 4),
    // the blend (NB_ALPHA, NB_ADD) and the depth test, which the shader does against the copy of the depth.
    VkImage smoke;
    VkImageView smoke_view;
    VkRenderPass smoke_pass;
    VkFramebuffer smoke_fb;
    int smoke_w, smoke_h;                   // the image: half the picture each way, rounded down (a quarter uses its corner)
    VkShaderModule smoke_frag[2];           // [the depth test]
    VkPipeline smoke_pipeline[2][2];        // [NB_ADD][the depth test]
    VkPipeline smoke_mix_pipeline;
    VkPipelineLayout smoke_mix_layout;
    VkDescriptorSet smoke_set;
    bool smoke_ok;
    // and the mirror's (2026-12-02, the user's "шаг 1 и 2"): a copy of the mirror's depth for its soft sprites (rvm_draws)
    VkImage rvm_depth_copy;
    VkImageView rvm_depth_copy_view;
    VkDescriptorSet rvm_soft_set;
    VkShaderModule scene_frag[3];           // native.frag as the scene's pipelines have it (without and with CLIP_FAR, SOFT): what variant_of makes variants of
    VkShaderModule tie_frag[2];             // and with GS_TIE (without and with CLIP_FAR): variants of those too
    bool prev_ready;
    VkPipelineLayout layout;
    VkDescriptorSetLayout set_layout;
    VkDescriptorPool pool;
    // the textures in one array (BINDLESS): whether, how many places, and the array's set (the scene's set 3)
    bool bindless;
    uint32_t tex_slots;
    VkDescriptorSetLayout array_layout;
    VkDescriptorPool array_pool;
    VkDescriptorSet array_set;
    std::vector<VkDescriptorPool> tex_pools;    // more of them for the textures' sets, as the ones before filled up (texture_set)
    VkSampler sampler[32];                  // repeat s, repeat t, mag linear, min linear, mip linear
    VkSampler exact_sampler[32];            // the same as the GS has them: no anisotropy, nor Maximum detail's linear levels (VkTex::exact_set)
    VkSampler iso_sampler[32];              // the sampler without the anisotropy (the same one where it has none): the own AF's texs_iso
    VkBuffer staging;
    void *staging_map;
    VkDeviceMemory staging_mem;
    VkDeviceSize staging_cap;               // its size (staging_room)
    VkDeviceSize staging_want;              // a texture that did not fit it whole: so much before the next frame's uploads
    VkDeviceSize staging_refused;           // not 0: so much could not be had, a texture of that size or more stays as it is
    std::vector<VkTex *> textures;
    uint32_t frame;
    VkDescriptorSetLayout light_layout;
    VkDescriptorSet light_set;
    VkBuffer lights, lights_stage, fold_vb;  // the lights as the vertices: the host's copy, the GPU's (lights == lights_stage without one)
    void *lights_map, *fold_map;
    VkDeviceMemory lights_mem, lights_stage_mem;
    VkDeviceSize light_cap;                 // the lights' buffers in bytes (lights_room)
    VkImage env[6], sphere, env_depth;
    VkRenderPass env_pass, fold_pass;
    VkFramebuffer env_fb[6], sphere_fb;
    VkBuffer sphere_rb;
    void *sphere_rb_map;
    VkDescriptorSet env_set[6], sphere_set, sphere_prev_set;
    VkImage sphere_prev;
    VkPipeline fold_pipeline;
    VkPipelineLayout fold_layout;
    bool env_ready[6], env_drawn_now[6], sphere_ready;
    bool scene_ready;                       // the scene image has had a layout: copy_scene, or the fog's first frame
    VkCommandBuffer cmd;
    VkCommandBuffer cmd_b;                  // the frame's second part, after depth_send_early (the two change places each time)
    VkCommandBuffer cmd_c;                  // the working build: the frame's start, sent before the scene is written (kick_early)
    VkCommandBuffer cmd_d;                  // 2026-12-12: the window's part, written after the window's image is had (send_first)
    VkFence fence;
    VkFence depth_fence;                    // the first part's: the depth rects are copied (depth_send_early)
    bool depth_early;                       // the last frame's rects went on depth_fence
    bool waiting;
    // the window
    VkInstance instance;
    VkPhysicalDevice phys;
    VkSurfaceKHR surface;
    VkSwapchainKHR swapchain;
    std::vector<VkImage> swap_images;
    std::vector<VkImageView> swap_views;    // the same as targets of the window's one pass (blit_to_window), and their framebuffers
    std::vector<VkFramebuffer> swap_fbs;
    VkFormat swap_format;
    VkRenderPass win_pass;                  // that pass, made for win_format
    VkFormat win_format;
    VkPipeline win_pipeline;                // made for win_layout (again after a rebuild)
    VkPipeline hdr_pipeline;                // the same pass the HDR way (native_hdr.frag), on win_layout too
    VkPipelineLayout win_layout;
    int swap_hdr;                           // the window's images: 0 8 bits in sRGB, 1 scRGB (half floats), 2 HDR10 (PQ)
    bool swap_opaque;                       // the window's alpha is not read by whoever shows it (Vulkan's OPAQUE composite, DXGI's IGNORE)
    bool swap_want_hdr;                     // HDR was on, on an HDR display, when they were made
    int swap_bpp;                           // bytes a pixel of theirs (the counter's copies)
    uint64_t fps_white, fps_black;          // the counter's pixels in their format
    VkDescriptorSet win_color_set;          // g.color as it reads it (the scene's first level: grade_set)
    int swap_w, swap_h;                     // the swapchain's images
    int lines;                              // g_lines as the picture was made for it
    int swap_cw, swap_ch;                   // the window's client size it was made for
    bool swap_stale;                        // to be made again
    bool swap_check;                        // "suboptimal" was said: made again only if the surface's size is no longer the swapchain's
    VkSurfaceTransformFlagBitsKHR swap_transform;
    int swap_streak;                        // frames in a row that made it again
    uint32_t swap_made_frame;               // the last frame that made it
    uint32_t swap_rest_until;               // after a streak: not before this frame
    bool surface_lost;                      // the surface itself is to be made again first
    bool swap_vsync;                        // made with the setting's VSync on
    bool no_exclusive;                      // VK_EXT_full_screen_exclusive is there: the driver is told not to take the screen for itself
    VkSemaphore acquired, rendered;
    std::vector<VkSemaphore> present_sems;  // per swapchain image: what its present waits on (one for all may still be in use by the last)
    VkBuffer fps_buf;
    void *fps_map;
    int fps_shown, fps_frames, presented;
    int fps_can;                            // the pictures a second the renderer could make with no waits (fps_can_read), 0: not known yet
    uint64_t fps_t0;
    // eTransferZBufferRect's rects of the last frame
    VkBuffer depth_rb;
    void *depth_rb_map;
    VkDeviceMemory depth_rb_mem;
    VkDeviceSize depth_cap;                 // its size (depth_room)
    std::vector<NativeDepthRect> depth_rects;
    std::vector<VkDeviceSize> depth_places;
    float depth_ox, depth_sx;
    VkDeviceSize depth_bytes;               // how much of depth_rb the last frame's rects take
    bool depth_new;                         // copied by a frame and not kept yet (depth_keep)
} g;

// Everything that depends on the settings is made once more when they change (rebuild). What setup_resources makes is written down here as it
// is made, by standing in for the vkCreate functions, so taking it apart cannot miss anything.
static bool g_tracking;
static std::vector<std::function<void()>> g_undo;

#define NV_TRACK(Create, Info, Handle, Destroy)                                                                       \
    static PFN_##Create real_##Create;                                                                                \
    static VKAPI_ATTR VkResult VKAPI_CALL track_##Create(VkDevice d, const Info *i, const VkAllocationCallbacks *a, Handle *o) \
    {                                                                                                                 \
        VkResult r = real_##Create(d, i, a, o);                                                                       \
        if (r == VK_SUCCESS && g_tracking) {                                                                          \
            Handle h = *o;                                                                                            \
            g_undo.push_back([d, h] { ((PFN_##Destroy)vkGetDeviceProcAddr(d, #Destroy))(d, h, nullptr); });           \
        }                                                                                                             \
        return r;                                                                                                     \
    }
NV_TRACK(vkCreateBuffer, VkBufferCreateInfo, VkBuffer, vkDestroyBuffer)
NV_TRACK(vkAllocateMemory, VkMemoryAllocateInfo, VkDeviceMemory, vkFreeMemory)
NV_TRACK(vkCreateImage, VkImageCreateInfo, VkImage, vkDestroyImage)
NV_TRACK(vkCreateImageView, VkImageViewCreateInfo, VkImageView, vkDestroyImageView)
NV_TRACK(vkCreateRenderPass, VkRenderPassCreateInfo, VkRenderPass, vkDestroyRenderPass)
NV_TRACK(vkCreateRenderPass2, VkRenderPassCreateInfo2, VkRenderPass, vkDestroyRenderPass)
NV_TRACK(vkCreateFramebuffer, VkFramebufferCreateInfo, VkFramebuffer, vkDestroyFramebuffer)
NV_TRACK(vkCreateShaderModule, VkShaderModuleCreateInfo, VkShaderModule, vkDestroyShaderModule)
NV_TRACK(vkCreatePipelineLayout, VkPipelineLayoutCreateInfo, VkPipelineLayout, vkDestroyPipelineLayout)
NV_TRACK(vkCreateCommandPool, VkCommandPoolCreateInfo, VkCommandPool, vkDestroyCommandPool)
NV_TRACK(vkCreateFence, VkFenceCreateInfo, VkFence, vkDestroyFence)
NV_TRACK(vkCreateSemaphore, VkSemaphoreCreateInfo, VkSemaphore, vkDestroySemaphore)
NV_TRACK(vkCreateSampler, VkSamplerCreateInfo, VkSampler, vkDestroySampler)
NV_TRACK(vkCreateDescriptorSetLayout, VkDescriptorSetLayoutCreateInfo, VkDescriptorSetLayout, vkDestroyDescriptorSetLayout)
NV_TRACK(vkCreateDescriptorPool, VkDescriptorPoolCreateInfo, VkDescriptorPool, vkDestroyDescriptorPool)

// ---- the pipelines: kept, and made on the workers (2026-11-24) --------------------------------------------------------------------
// The user, on Intel's UHD 630: "switching the graphics settings the game sometimes froze: the choice was not taken and two seconds
// of the music went round". The log: the change to MSAA made the renderer again in 4.4 s (the other changes in 0.1 to 0.3 s), the
// game's thread waiting for the renderer's at the hand-over all that time, and the sound with it. setup_resources makes some 90
// pipelines, with multisampling 75 more, one after another on one thread and with no pipeline cache: every one compiled by the
// driver from nothing, each time anew.
// Now, at the one place all of them are made through (the stand-in below):
//   - a pipeline cache for the device's life, so what was compiled once in a session is not compiled again by a later change; and
//     kept in a file beside the exe (shaders_<vendor>_<device>.bin, the driver's own data behind Vulkan's header, which is looked at
//     before the file is given back to the driver), so the next start and the first change of the next session have it too;
//   - what setup_resources asks for is written down whole (a copy of everything the request points at: the code goes on to change
//     its structures for the next one) and made at its end by the workers and this thread together. A handle is there only then:
//     nothing in setup_resources reads one.
// The time is in the log's "native: pipelines" line. HP2_PIPEJOBS=0: each made where it is asked for, as before. HP2_PIPECACHE=0:
// no cache.
static PFN_vkCreateGraphicsPipelines real_vkCreateGraphicsPipelines;

struct PipeJob {
    VkGraphicsPipelineCreateInfo pi;
    VkPipelineShaderStageCreateInfo stages[2];
    VkSpecializationInfo spec[2];
    std::vector<VkSpecializationMapEntry> spec_map[2];
    std::vector<unsigned char> spec_data[2];
    VkPipelineVertexInputStateCreateInfo vin;
    std::vector<VkVertexInputBindingDescription> binds;
    std::vector<VkVertexInputAttributeDescription> attrs;
    VkPipelineInputAssemblyStateCreateInfo ia;
    VkPipelineViewportStateCreateInfo vs;
    std::vector<VkViewport> viewports;
    std::vector<VkRect2D> scissors;
    VkPipelineRasterizationStateCreateInfo ra;
    VkPipelineMultisampleStateCreateInfo ms;
    VkPipelineDepthStencilStateCreateInfo ds;
    VkPipelineColorBlendStateCreateInfo cb;
    std::vector<VkPipelineColorBlendAttachmentState> blends;
    VkPipelineDynamicStateCreateInfo dyn;
    std::vector<VkDynamicState> dyn_states;
    VkPipeline *out;
    VkResult result;
    std::atomic<int> state{0};              // 0 asked for, 1 being made, 2 made, 3 could not be made
    VkPipeline made = VK_NULL_HANDLE;       // (there with state 2)
    uint32_t index = 0;                     // its place in g_pipe_live (the variants' key)
    int scene = -1;                         // variant_of: -1 not looked at, 1 the scene's native.frag, 2 its SOFT, 0 another shader
    bool bound = false;                     // (under g_pipe_mx) bound once: in g_pipe_first
};
static std::vector<std::unique_ptr<PipeJob>> g_pipe_jobs;

static bool g_pipe_wait;                    // setup_resources is running: its pipelines are written down, not made
static VkPipelineCache g_pipe_cache;
static size_t g_pipe_saved;                 // the cache's size as the file has it
static double g_pipe_ms;                    // made where they were asked for: the time, and how many
static unsigned g_pipe_direct;

static double pipe_clock()
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ---- made when first bound, the rest behind the picture (2026-11-24) -----------------------------------------------------------
// The cache and the workers above left the first time a set of settings is seen as it was: the user on Intel's UHD 630, "MSAA
// freezes all the same": 161 pipelines in 2.1 s, 88 in 2.8 s for a change of the picture's format, the workers or no (that driver
// compiles one at a time, some 30 ms each), the game's thread waiting and the music going round. A picture needs a handful of
// them; so none is made by setup_resources at all. Where a pipeline was asked for, its variable gets a stand-in handle (the
// request's own address); the first vkCmdBindPipeline of it makes the pipeline there and then and puts the real handle in the
// variable; and a thread of its own goes through the rest meanwhile, so that by the time a race begins they are there (and in the
// cache's file: the next start has them at once). A change of settings is then a few pipelines' wait, once for each set of
// settings ever.
// Only the renderer's thread writes a variable or binds; the other thread makes a pipeline and says so in the request. Before the
// renderer's things are taken apart (rebuild) that thread is stopped and what was made is destroyed here: these are not in g_undo.
// HP2_PIPELAZY=0: all of them at the end of setup_resources, by the workers, as before.
static const bool g_pipe_lazy = !(getenv("HP2_PIPELAZY") && atoi(getenv("HP2_PIPELAZY")) == 0);
static std::vector<std::unique_ptr<PipeJob>> g_pipe_live;           // the requests the stand-in handles are of
static std::unordered_map<uint64_t, PipeJob *> g_pipe_tokens;       // by stand-in handle (the renderer's thread only)
static std::unordered_map<uint64_t, PipeJob *> g_pipe_reals;        // by the real handle, once a bind has made it (the same)
static std::atomic<bool> g_pipe_stop;
static std::atomic<int> g_pipe_running;    // the threads making them behind the picture, still there
static unsigned g_pipe_asked;               // made at a bind, since the last setup_resources: how many, and the time
static double g_pipe_asked_ms;
static PFN_vkCmdBindPipeline real_vkCmdBindPipeline;
static void pipe_cache_save();

// The order behind the picture (2026-12-16, the user's "Shadows, stripes, stalls"). His 01:57 run was the first of new shaders (the
// cache's file new: native.frag had changed): the threads behind the picture went through the 197 in setup_resources' order, 22 s on
// 6 threads, and the 9 the pictures wanted before the threads got to them were made where first bound, on the renderer's thread:
// 6548 ms of the menus' pictures, 4808 of them in their first 10 s. Which pipelines a session binds first does not change with the
// shaders; so a session's first binds are kept in a file beside the exe (shaders_order.txt: a line for each count of
// pipelines setup_resources asked for, the settings' set) and the next session's threads take those first, in that order, all of
// them at once, then the rest. An old or wrong line changes only the order: every pipeline is made all the same.
static std::vector<uint32_t> g_pipe_first;  // (under g_pipe_mx) this set's first binds, by their place in g_pipe_live
static std::vector<uint32_t> g_pipe_order;  // the threads behind the picture take g_pipe_live in this order (made before they begin)
static std::mutex g_order_mx;               // over the three below and the file
static std::unordered_map<size_t, std::vector<uint32_t>> g_pipe_orders;    // by the count: the file's, this session's over them
static bool g_pipe_orders_read, g_pipe_orders_new;
static void pipe_order_keep();
static void pipe_orders_write();

// by whichever thread comes first; the other waits for it
static bool pipe_make(PipeJob &j)
{
    int asked = 0;
    if (j.state.compare_exchange_strong(asked, 1)) {
        VkPipeline made = VK_NULL_HANDLE;
        const VkResult r = real_vkCreateGraphicsPipelines(g.dev, g_pipe_cache, 1, &j.pi, nullptr, &made);
        j.result = r;
        j.made = made;
        j.state.store(r == VK_SUCCESS ? 2 : 3);
    } else {
        while (j.state.load() == 1) std::this_thread::yield();
    }
    return j.state.load() == 2;
}

// Several threads (2026-12-16, the user's «исправь затупы с кешем»): his 0:09 run, the first after native.frag had changed, had all
// 197 to be compiled anew (Intel's compiler, igc64.dll) and the one thread behind the picture never got through them in the session;
// those the pictures needed first were made where bound, on the renderer's thread: pictures of 1.3 to 2.0 s at the car select and at
// the race's start. The driver compiles on several threads at once (the variants' thread went on at its 185 ms each while the
// renderer's compiled). Now the cores less two, 1 to 6, each taking the next not made; below the game's threads in Windows' order,
// so the frame's own work goes first. HP2_PIPETHREADS=n: n (1-16).
static int pipe_threads()
{
    static const int n = [] {
        if (const char *e = getenv("HP2_PIPETHREADS")) return std::max(1, std::min(16, atoi(e)));
        const int c = (int)std::thread::hardware_concurrency();
        return std::max(1, std::min(6, c - 2));
    }();
    return n;
}
static std::atomic<size_t> g_pipe_next;     // the next of g_pipe_live a thread takes
static std::atomic<unsigned> g_pipe_bg_made, g_pipe_bg_failed;
static std::atomic<int> g_pipe_done;        // the threads through
static int g_pipe_count;                    // the threads begun
static double g_pipe_bg_t0;
static void compile_thread_low()
{
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
}
static void pipe_background()
{
    cores_thread(CORE_BACKGROUND);
    compile_thread_low();
    for (;;) {
        if (g_pipe_stop.load()) break;
        const size_t i = g_pipe_next.fetch_add(1);
        if (i >= g_pipe_order.size()) break;
        PipeJob &j = *g_pipe_live[g_pipe_order[i]];
        if (j.state.load() != 0) continue;
        if (pipe_make(j)) g_pipe_bg_made++;
        else if (j.state.load() == 3) g_pipe_bg_failed++;
    }
    if (g_pipe_done.fetch_add(1) + 1 == g_pipe_count && !g_pipe_stop.load()) {     // the last one through
        pipe_order_keep();                  // (the first binds so far: the menus' at least, should the session not end well)
        pipe_orders_write();
        const size_t before = g_pipe_saved;
        pipe_cache_save();
        fprintf(g_hle_log, "native: pipelines: %u made behind the picture in %.0f ms on %d threads%s; the cache %zu KB%s\n", g_pipe_bg_made.load(),
                pipe_clock() - g_pipe_bg_t0, g_pipe_count, g_pipe_bg_failed.load() ? " (SOME COULD NOT BE MADE)" : "", g_pipe_saved >> 10,
                g_pipe_saved != before ? ", written to its file" : "");
    }
    g_pipe_running.fetch_sub(1);
}

// ---- the deep picture (2026-12-16 01:20, the user's «один раз добавь все что нужно в логгирование чтобы мы наконец-то ускорили
// рендер») ---------------------------------------------------------------------------------------------------------------------
// About once in 10 s one of the measured pictures (1 in g_part_every, part_mark) is measured deeper, and its numbers are kept out of
// the means of the lines "gpu by part" and "by kind" (its own measures cost the card time): the card's own counters
// (VK_KHR_performance_query) over each of the picture's command buffers; each run of the scene's draws of one kind (smoke_query)
// timed alone, and its pixels that passed the depth test counted (an occlusion query) beside its pixel shader runs; the scene's
// draws by the pipeline they were drawn with, a variant or the shader as it is (variant_of), every pipeline bound; and the shader
// statistics of the pipelines it used most, each made again apart by a thread of its own (VK_KHR_pipeline_executable_properties: what
// the card's compiler made of it, its registers, spills, SIMD width). Its lines begin "native: deep picture". The picture drawn is
// never another for any of it. HP2_DEEP=0: none of it (and the device without the two extensions).
// (2026-12-16, Android: off unless HP2_DEEP=1: the S23 Ultra's Adreno 740 took ~100 ms over every measured picture, its timed runs
// and the shaders made again for their statistics in the race; a phone's tiles are broken by timestamps inside the passes)
#ifdef __ANDROID__
static const bool g_deep_on = getenv("HP2_DEEP") && atoi(getenv("HP2_DEEP")) != 0;
#else
static const bool g_deep_on = !(getenv("HP2_DEEP") && atoi(getenv("HP2_DEEP")) == 0);
#endif
static std::atomic<bool> g_deep_now{false};    // this picture is the deep one (being recorded)
static bool g_deep_hw, g_deep_exec, g_deep_precise;   // the device takes: the counters, the shaders' statistics, exact pixel counts
static PFN_vkAcquireProfilingLockKHR p_acquire_lock;
static PFN_vkReleaseProfilingLockKHR p_release_lock;
static PFN_vkResetQueryPool p_reset_pool;
static PFN_vkEnumeratePhysicalDeviceQueueFamilyPerformanceQueryCountersKHR p_perf_enum;
static PFN_vkGetPhysicalDeviceQueueFamilyPerformanceQueryPassesKHR p_perf_passes;
static PFN_vkGetPipelineExecutablePropertiesKHR p_exec_props;
static PFN_vkGetPipelineExecutableStatisticsKHR p_exec_stats;
// the scene's draws by what variant_of gave them, on the deep picture: 0 not one of the pipelines made when bound, 1 another shader
// than native.frag, 2 constants no variant is made for, 3 its variant asked for now, 4 its variant being made, 5 its variant, 6 the
// variants off
static std::atomic<uint32_t> g_deep_var[7];
struct DeepUse {
    PipeJob *j = nullptr;
    bool variant = false;
    int32_t spec[9] = {};
    uint32_t n = 0;
};
static std::unordered_map<uint64_t, DeepUse> g_deep_use;      // (under g_pipe_mx) by variant_of's key, the base's with ~0 below
static std::mutex g_deep_bind_mx;
static std::unordered_map<uint64_t, uint32_t> g_deep_binds;   // (under g_deep_bind_mx) every pipeline bound on it, by handle

static VKAPI_ATTR void VKAPI_CALL lazy_vkCmdBindPipeline(VkCommandBuffer cb, VkPipelineBindPoint point, VkPipeline pipeline)
{
    if (!g_pipe_tokens.empty()) {
        const auto it = g_pipe_tokens.find((uint64_t)(uintptr_t)pipeline);
        if (it != g_pipe_tokens.end()) {
            PipeJob &j = *it->second;
            if (j.state.load() != 2) {
                const double t0 = pipe_clock();
                pipe_make(j);               // (by one thread; another that asks for it meanwhile waits for it there)
                std::lock_guard<std::mutex> hold(g_pipe_mx);
                g_pipe_asked_ms += pipe_clock() - t0;
                g_pipe_asked++;
            }
            if (j.state.load() != 2) {
                static int told;
                if (told++ < 5) fprintf(g_hle_log, "native: a pipeline could not be made (%d): the renderer stops\n", (int)j.result);
                g.failed = true;
                return;
            }
            pipeline = j.made;
            std::lock_guard<std::mutex> hold(g_pipe_mx);   // the workers' pieces bind at once ("written once")
            *j.out = pipeline;              // the variable has the real handle from here on
            g_pipe_reals[(uint64_t)(uintptr_t)pipeline] = &j;
            if (!j.bound) j.bound = true, g_pipe_first.push_back(j.index);     // (the order behind the picture, above)
        }
    }
    if (g_deep_now.load(std::memory_order_relaxed)) {      // (the deep picture: what it binds, above)
        std::lock_guard<std::mutex> hold(g_deep_bind_mx);
        g_deep_binds[(uint64_t)(uintptr_t)pipeline]++;
    }
    real_vkCmdBindPipeline(cb, point, pipeline);
}

// the variable a pipeline (its stand-in or its real handle) was asked for into; null: not known (made at once, HP2_PIPELAZY=0)
static VkPipeline *pipe_var(VkPipeline pl)
{
    if (!g_pipe_lazy || !pl) return nullptr;
    std::lock_guard<std::mutex> hold(g_pipe_mx);
    const uint64_t h = (uint64_t)(uintptr_t)pl;
    const auto it = g_pipe_tokens.find(h);
    if (it != g_pipe_tokens.end()) return it->second->out;
    const auto rt = g_pipe_reals.find(h);
    return rt != g_pipe_reals.end() ? rt->second->out : nullptr;
}

// ---- the scene's pipelines in variants (2026-12-02, the user's "step 1") ---------------------------------------------------------
// native.frag drew every way of the GS's with branches on the push constants at every pixel; its constants 1-8 (S_TEXTURED ...
// S_DEBUG) fix them, and the compiler leaves out what a draw does not do: on the UHD 630 a layer of the picture with the texels
// nearest 1.88 -> 1.01 ms, linear 3.88 -> 2.87 (work/gpubench/bench), the same bytes to the pixel (work/gpubench/verify: 317
// sets of push constants on the UHD 630, 162 on the RTX 3090, none a byte off). A draw whose variant is not there yet is drawn
// with the pipeline as it is, which gives the same picture, and the variant is made by a thread of its own and is there for the
// draws after: no wait, the picture never changes. Variants are the device's for the session and in the pipeline cache's file.
// Not for the mirror's glass (tex_mode 128): there a variant was a byte off now and then (texels that are no whole numbers,
// multiplied in another order). The soft sprites (SOFT) have them since 2026-12-02 (the user's word, the smoke's cost on the UHD
// 630): theirs is a byte off in the port's own soft edge, never in what the GS samples. The card's filter (32: anisotropy, upscaled textures; the port's, not the
// GS's) has them all the same, 0.93 -> 0.36 ms a layer: its variant is 1/255 off in a pixel or so of 100 thousand in some draws
// (verify, tex_mode 32: 7 of 80, 1-4 bytes of 262144, never more than 1). HP2_VARIANTS=0: none.
static const bool g_variants_on = !(getenv("HP2_VARIANTS") && atoi(getenv("HP2_VARIANTS")) == 0);
struct Variant {
    PipeJob *base;
    int32_t spec[9];
    int32_t vkind = -1;                     // C5: native.vert's V_KIND (constant 20), -1 none
    std::atomic<int> state{0};              // 0 asked for, 2 made, 3 could not be made
    VkPipeline made = VK_NULL_HANDLE;
};
static std::unordered_map<uint64_t, std::unique_ptr<Variant>> g_variants;  // by the base's request and the constants (the renderer's thread)
static std::deque<Variant *> g_var_queue;   // (under g_var_mx)
static std::mutex g_var_mx;
static std::condition_variable g_var_cv;
static bool g_var_stop;                     // (under g_var_mx)
static int g_var_running;                   // (under g_var_mx) the threads there (detached: none is left to join at the exit)
static int g_var_busy;                      // (under g_var_mx) of them, those making one now
static unsigned g_var_made, g_var_failed;   // (under g_var_mx)
static double g_var_ms;                     // (under g_var_mx) the time of the makings, added up over the threads
// How many threads make them (2026-12-03, the user's "do both"): on D3D11 a variant is fxc's (D3DCompile, thread-safe), up to 4 s
// for the texture window's; one thread made them one after another, and the draws had the heavier shader as it is till theirs came.
// D3D11: the cores less two (the game's and the renderer's), 1 to 6; Vulkan: one, as before. HP2_VARTHREADS=n: n (1-16).
// Vulkan (2026-12-16, «исправь затупы с кешем»): his 0:09 run made 81 in 20 s on its one thread after a change of native.frag, the
// draws on the heavier pipeline all that time; now half of the threads behind the picture (pipe_threads' cores less two), 1 to 3.
// Below the game's threads in Windows' order, as those.
static int var_threads()
{
    static const int n = [] {
        if (const char *e = getenv("HP2_VARTHREADS")) return std::max(1, std::min(16, atoi(e)));
        const int c = (int)std::thread::hardware_concurrency();
        if (!g_d3d11) return std::max(1, std::min(3, (c - 2) / 2));
        return std::max(1, std::min(6, c - 2));
    }();
    return n;
}

// Stage B's end (2026-12-15, his "Да, Б, потом Г"): one pass as a constant of the scene's variants (native.frag's S_ONEPASS, constant 9):
// a draw's variant without it has none of the second texture's code, one with it the second texture's way fixed (the road's or the
// sphere map's, the card's sampler or the GS's sampling, the mirror's alpha). His 20:41 log on the UHD 630 with the code in every variant
// as a branch on the push constants: the extra passes gone, the scene's pixels 20 % fewer, its time the same (0.62 -> 0.83 ms for each
// million pixels). HP2_ONEPASSVAR=0: the branch in every variant, as at 18:57.
static bool onepass_var_on()
{
    static const bool on = [] {
        const bool v = !(getenv("HP2_ONEPASSVAR") && atoi(getenv("HP2_ONEPASSVAR")) == 0);
        fprintf(g_hle_log, "native: stage B's end (2026-12-15): one pass a constant of the shader's variants: %s\n",
                v ? "on, a variant without it has none of the second texture's code (HP2_ONEPASSVAR=0 off)"
                  : "off, a branch in every variant as at 18:57 (HP2_ONEPASSVAR=0)");
        return v;
    }();
    return on;
}

// native.frag's constants 1-9 for a draw's push constants (work/gpubench/verify.cpp has 1-8). False: no variant for it.
static bool variant_spec(float textured, int pass, int tfx, int tex_mode, int bits16, float blend_alpha, float alpha_test, int flags, float lod_l,
                         int32_t out[9])
{
    const bool t = textured > 0.5f;
    if (t && (pass < 0 || pass > 3 || tfx < 0 || tfx > 3)) return false;
    if (t && (tex_mode & 128)) return false;
    out[0] = t ? 1 : 0;
    out[1] = t ? pass : 0;
    out[2] = t ? tfx : 0;
    out[3] = t ? (tex_mode & 0x120080ff) : 0;     // (0x10000000: the own AF, 2026-12-16; its most, bits 29-30, stays pushed: no variants for an AF change)
    out[4] = (bits16 & 1) != 0 ? 1 : 0;     // (above bit 0: the texture's place in the array, BINDLESS)
    out[5] = blend_alpha < -3.5f ? 0 : blend_alpha < -2.5f ? 1 : blend_alpha < -1.5f ? 2 : blend_alpha < 0.0f ? 3 : 4;
    out[6] = alpha_test > 0.5f ? 1 : 0;
    // HP2_SHADOWDEBUG's two kinds, and (C4b, 2026-12-17) bit 2: a draw of the port's sprites with another cell of the sheet a frame
    // before (native.cpp kSheetFlag): only those variants have native.frag's second texel read; every other has none of its code
    out[7] = ((flags >> 20) & 3) | (((uint32_t)flags & 0x10000000u) ? 4 : 0);
    // S_ONEPASS: 0 none; 1, with 2 the sphere map, 4 the card's sampler, 8 the mirror's alpha (u.lod_l's bits, draw_passes); -1 the branch
    if (!onepass_var_on()) out[8] = -1;
    else if (!((uint32_t)flags & kOnePassFlag)) out[8] = 0;
    else {
        int32_t w;
        memcpy(&w, &lod_l, sizeof w);
        out[8] = 1 | (w & 0x20000000 ? 2 : 0) | (w & 0x2000000 ? 4 : 0) | (w & 0x08000000 ? 8 : 0);
    }
    return true;
}

// A variant's fragment constants into map, data and out (variant_thread, cap_thread), from its base's stage `b`: native.frag's 0
// (ALPHA_TEST as the base has it) and 1-9
static void variant_frag_spec(const VkSpecializationInfo *b, const int32_t spec[9], VkSpecializationMapEntry map[10], int32_t data[10],
                              VkSpecializationInfo &out)
{
    for (uint32_t k = 0; k < 10; k++) map[k] = {k, k * 4, 4};
    if (b && b->mapEntryCount && b->pMapEntries[0].constantID == 0 && b->pMapEntries[0].size == 4)
        memcpy(&data[0], (const unsigned char *)b->pData + b->pMapEntries[0].offset, 4);
    else
        data[0] = VK_TRUE;
    memcpy(&data[1], spec, 9 * sizeof(int32_t));
    out = {10, map, 10 * sizeof(int32_t), data};
}

// C5 (2026-12-17, the user's «Да, всё вместе»): native.vert's constant 20 for the run's push constants: the switches the whole run
// has the same (native.vert's vk_on). HP2_VERTVAR=0: none, the vertex shader's branches as before. Vulkan only: the D3D11 layer
// builds the vertex shader once, with the default (-1, the branches).
static int32_t vert_kind(int flags, int pass, float lod_l)
{
    static const bool on = !(getenv("HP2_VERTVAR") && atoi(getenv("HP2_VERTVAR")) == 0);
    if (!on || g_d3d11) return -1;
    const uint32_t f = (uint32_t)flags;
    int32_t w;
    memcpy(&w, &lod_l, sizeof w);
    return (f & 0x10000 ? 1 : 0) | (f & 0x20000 ? 2 : 0) | (f & 0x40000 ? 4 : 0) | (f & 0x80000 ? 8 : 0) | (f & 0x2000000 ? 16 : 0) |
           (f & 0x8000000 ? 32 : 0) | (f & 0x10000000 ? 64 : 0) | (pass == 2 ? 128 : 0) | ((f & kOnePassFlag) && (w & 0x20000000) ? 256 : 0);
}

static void compile_thread_low();
static void variant_thread()
{
    cores_thread(CORE_BACKGROUND);
    compile_thread_low();
    for (;;) {
        Variant *v;
        {
            std::unique_lock<std::mutex> lock(g_var_mx);
            g_var_cv.wait(lock, [] { return g_var_stop || !g_var_queue.empty(); });
            if (g_var_stop) {
                g_var_running--;
                g_var_cv.notify_all();
                return;
            }
            v = g_var_queue.front();
            g_var_queue.pop_front();
            g_var_busy++;
        }
        const PipeJob &j = *v->base;
        VkGraphicsPipelineCreateInfo ci = j.pi;
        VkPipelineShaderStageCreateInfo st[2];
        VkSpecializationMapEntry map[10];
        int32_t data[10] = {};
        VkSpecializationInfo spec = {};
        const VkSpecializationMapEntry vmap = {20, 0, 4};
        const int32_t vdata = v->vkind;
        const VkSpecializationInfo vspec = {1, &vmap, 4, &vdata};
        for (uint32_t k = 0; k < ci.stageCount; k++) {
            st[k] = j.stages[k];
            if (st[k].stage == VK_SHADER_STAGE_FRAGMENT_BIT) {
                // ALPHA_TEST as the base has it (constant 0), then the nine (a module with no constant 9 leaves it: Vulkan's rule)
                variant_frag_spec(st[k].pSpecializationInfo, v->spec, map, data, spec);
                st[k].pSpecializationInfo = &spec;
            } else if (st[k].stage == VK_SHADER_STAGE_VERTEX_BIT && v->vkind >= 0 && !st[k].pSpecializationInfo)
                st[k].pSpecializationInfo = &vspec;     // (C5: the base's vertex stage has no constants of its own)
        }
        ci.pStages = st;
        const double t0 = pipe_clock();
        VkPipeline made = VK_NULL_HANDLE;
        const VkResult r = real_vkCreateGraphicsPipelines(g.dev, g_pipe_cache, 1, &ci, nullptr, &made);
        const double took = pipe_clock() - t0;
        v->made = made;
        v->state.store(r == VK_SUCCESS ? 2 : 3, std::memory_order_release);
        bool idle;
        unsigned made_n, failed_n;
        double ms;
        {
            std::lock_guard<std::mutex> lock(g_var_mx);
            g_var_ms += took;
            if (r == VK_SUCCESS) g_var_made++;
            else g_var_failed++;
            g_var_busy--;
            idle = g_var_queue.empty() && !g_var_busy;      // the last of the threads to finish, with none waiting
            made_n = g_var_made, failed_n = g_var_failed, ms = g_var_ms;
        }
        if (idle) {
            const size_t before = g_pipe_saved;
            pipe_cache_save();
            fprintf(g_hle_log, "native: shader variants: %u made in %.0f ms so far (%d threads)%s; the cache %zu KB%s\n", made_n, ms,
                    var_threads(), failed_n ? " (SOME COULD NOT BE MADE)" : "", g_pipe_saved >> 10, g_pipe_saved != before ? ", written to its file" : "");
        }
    }
}

// The pipeline to bind for a draw of the scene's pipeline `base` with these push constants: its variant if it is made, else base
template <typename P> static VkPipeline variant_of(VkPipeline base, const P &p)
{
    const bool deep = g_deep_now.load(std::memory_order_relaxed);     // (the deep picture: each draw counted by what it is drawn with)
    if (!g_variants_on || !base || !g_pipe_lazy) {
        if (deep) g_deep_var[6]++;
        return base;
    }
    std::lock_guard<std::mutex> hold(g_pipe_mx);       // the pieces are written by the workers at once ("written once")
    PipeJob *j = nullptr;
    const uint64_t h = (uint64_t)(uintptr_t)base;
    auto it = g_pipe_tokens.find(h);
    if (it != g_pipe_tokens.end()) j = it->second;
    else {
        auto rt = g_pipe_reals.find(h);
        if (rt != g_pipe_reals.end()) j = rt->second;
    }
    if (!j) {
        if (deep) g_deep_var[0]++;
        return base;
    }
    if (j->scene < 0) {                     // its fragment shader is the scene's native.frag (with SOFT too since 2026-12-02), not another
        j->scene = 0;
        for (uint32_t k = 0; k < j->pi.stageCount; k++)
            if (j->stages[k].stage == VK_SHADER_STAGE_FRAGMENT_BIT && j->stages[k].module &&
                (j->stages[k].module == g.scene_frag[0] || j->stages[k].module == g.scene_frag[1] || j->stages[k].module == g.scene_frag[2] ||
                 j->stages[k].module == g.tie_frag[0] || j->stages[k].module == g.tie_frag[1]))
                j->scene = j->stages[k].module == g.scene_frag[2] ? 2 : 1;
            else if (j->stages[k].stage == VK_SHADER_STAGE_FRAGMENT_BIT && j->stages[k].module && g.smoke_ok)
                for (int q = 0; q < 2; q++)
                    if (j->stages[k].module == g.smoke_frag[q]) j->scene = 2;     // the working build's Optimized: as SOFT
    }
    const uint64_t base_key = (uint64_t)j->index << 32 | 0xffffffffu;
    const auto use = [&](int k, bool variant, const int32_t *vs, uint64_t key) {
        if (!deep) return;
        g_deep_var[k]++;
        DeepUse &u = g_deep_use[key];
        if (!u.n) {
            u.j = j;
            u.variant = variant;
            if (vs) memcpy(u.spec, vs, sizeof u.spec);
        }
        u.n++;
    };
    if (!j->scene) {
        use(1, false, nullptr, base_key);
        return base;
    }
    int32_t spec[9] = {};
    uint32_t bits;
    {
        if (!variant_spec(p.textured, p.pass, p.tfx, p.tex_mode, p.bits16, p.blend_alpha, p.alpha_test, p.flags, p.lod_l, spec)) {
            use(2, false, nullptr, base_key);
            return base;
        }
        // SOFT: the kind of blend stays the push constants'. With it fixed too, the UHD 630's driver (30.0.100.9805) drew the smoke's own
        // blend (C = As, kind 3) a few pixels otherwise from one time to the next, by up to 254 (work/gpubench/verify -1: 8 of 1323; the
        // RTX 3090 none); without it the variant is the shader as made to the byte (1500 of 1500 with the card's sampler, bit 25).
        const bool soft_job = j->scene == 2;
        if (soft_job) spec[5] = -1;
        // the key: the request and the constants (textured 1, pass 2, tfx 2, the bits 9, 16 bits 1, the blend 3, the test 1, debug 2 bits)
        bits = (uint32_t)spec[0] | (uint32_t)spec[1] << 1 | (uint32_t)spec[2] << 3 | (uint32_t)(spec[3] & 0xff) << 5 |
               (uint32_t)((spec[3] >> 15) & 1) << 13 | (uint32_t)spec[4] << 14 | (uint32_t)(soft_job ? 7 : spec[5]) << 15 | (uint32_t)spec[6] << 18 |
               (uint32_t)(spec[7] & 3) << 19 | (uint32_t)((spec[3] >> 25) & 1) << 21 |     // and the card's sampler (bit 25)
               (spec[8] < 0 ? 1u << 26 : (uint32_t)(spec[8] & 15) << 22) |            // and one pass (stage B's end)
               (uint32_t)((spec[3] >> 28) & 1) << 27 |                                   // and the own AF (2026-12-16)
               (uint32_t)((spec[7] >> 2) & 1) << 28;                                     // and the sheet's second read (C4b)
    }
    // C5: the vertex kind in the key's top bits, above the base's index (none past 65535 bases)
    const int32_t vkind = j->index < 65536u ? vert_kind(p.flags, p.pass, p.lod_l) : -1;
    const uint64_t key = (vkind >= 0 ? (uint64_t)(vkind + 1) << 48 : 0) | (uint64_t)j->index << 32 | bits;
    std::unique_ptr<Variant> &v = g_variants[key];
    if (!v) {
        v = std::make_unique<Variant>();
        v->base = j;
        v->vkind = vkind;
        memcpy(v->spec, spec, sizeof spec);
        {
            std::lock_guard<std::mutex> lock(g_var_mx);
            g_var_queue.push_back(v.get());
            // one more thread while there are more waiting than threads free, up to var_threads()
            if (g_var_running < var_threads() && (int)g_var_queue.size() > g_var_running - g_var_busy) {
                g_var_stop = false;
                g_var_running++;
                std::thread(variant_thread).detach();
            }
        }
        g_var_cv.notify_one();
        use(3, false, nullptr, base_key);
        return base;
    }
    if (v->state.load(std::memory_order_acquire) == 2) {
        use(5, true, v->spec, key);
        return v->made;
    }
    use(4, false, nullptr, base_key);
    return base;
}

// The deep picture's shader statistics (2026-12-16): a pipeline it drew with made again by a thread of its own, without the cache and
// with VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR, its executables' statistics written down, and destroyed: what is drawn with is
// never this one. Up to 12 of the scene's and 8 others a deep picture, those not done yet, 64 in all after each setup.
struct CapJob {
    const PipeJob *j = nullptr;
    bool variant = false;
    int32_t spec[9] = {};
    uint32_t n = 0;
    std::string what;
};
static std::mutex g_cap_mx;
static std::condition_variable g_cap_cv;
static std::deque<CapJob> g_cap_queue;       // (under g_cap_mx)
static bool g_cap_stop;                      // (under g_cap_mx)
static int g_cap_running;                    // (under g_cap_mx)
static int g_cap_total;                      // (under g_cap_mx) asked for since the setup
static std::unordered_set<uint64_t> g_cap_done;  // (the renderer's thread) the keys asked for since the setup
// what a pipeline is, by the variable it was asked for into (PipeJob::out)
static const char *pipe_name(const VkPipeline *out)
{
#define PN(field, name) \
    if (out >= (const VkPipeline *)&g.field && out < (const VkPipeline *)(&g.field + 1)) return name;
    PN(pipeline, "the scene's draws") PN(pipeline_ms, "the scene's draws, multisampled") PN(alpha_only, "the frame's alpha only")
    PN(alpha_only_ms, "the frame's alpha only, multisampled") PN(pull, "the scene's runs as one draw") PN(pull_alpha, "the frame's alpha only, runs as one draw")
    PN(tie, "a car's blended layer") PN(tie_pull, "a car's blended layer, runs as one draw") PN(tie_alpha, "a car's layer's alpha only")
    PN(tie_pull_alpha, "a car's layer's alpha only, runs as one draw") PN(sub_floor, "the floor's subtraction") PN(sub_floor_ms, "the floor's subtraction, multisampled")
    PN(soft_pipeline, "the soft sprites") PN(smoke_pipeline, "the smoke at its own size") PN(smoke_mix_pipeline, "the smoke laid on")
    PN(post_pipeline, "the effects after the scene (native_post.frag)") PN(shadow_pipeline, "the car shadows at full size") PN(shadow_ms_pipeline, "the car shadows, multisampled")
    PN(shadow_half_pipeline, "the car shadows at half size") PN(shadow_cast, "the shadow map") PN(shadow_cast_test, "the shadow map, alpha-tested")
    PN(occ_pipeline, "the shadow map's sketch") PN(ao_pipeline, "ambient occlusion") PN(ao_apply_pipeline, "ambient occlusion and the half-size shadows laid on")
    PN(bloom_pipeline, "Bloom's steps") PN(bloom_mix_pipeline, "Bloom laid on") PN(smaa_pipeline, "SMAA") PN(grade_pipeline, "the picture's colours")
    PN(opaque_pipeline, "the picture's alpha to 1") PN(restore_pipeline, "the picture restored") PN(fold_pipeline, "the fold") PN(win_pipeline, "the window's pass")
    PN(hdr_pipeline, "the window's pass, HDR")
#undef PN
    return "another";
}
static void cap_thread()
{
    cores_thread(CORE_BACKGROUND);
    compile_thread_low();
    const auto destroy = (PFN_vkDestroyPipeline)vkGetDeviceProcAddr(g.dev, "vkDestroyPipeline");
    for (;;) {
        CapJob c;
        {
            std::lock_guard<std::mutex> lock(g_cap_mx);
            if (g_cap_stop || g_cap_queue.empty()) {
                g_cap_running--;
                g_cap_cv.notify_all();
                return;
            }
            c = std::move(g_cap_queue.front());
            g_cap_queue.pop_front();
        }
        const PipeJob &j = *c.j;
        VkGraphicsPipelineCreateInfo ci = j.pi;
        VkPipelineShaderStageCreateInfo st[2];
        VkSpecializationMapEntry map[10];
        int32_t data[10] = {};
        VkSpecializationInfo spec = {};
        if (c.variant && ci.stageCount <= 2) {      // (as variant_thread makes it)
            for (uint32_t k = 0; k < ci.stageCount; k++) {
                st[k] = j.stages[k];
                if (st[k].stage == VK_SHADER_STAGE_FRAGMENT_BIT) {
                    variant_frag_spec(st[k].pSpecializationInfo, c.spec, map, data, spec);
                    st[k].pSpecializationInfo = &spec;
                }
            }
            ci.pStages = st;
        }
        ci.flags = (ci.flags & ~(VkPipelineCreateFlags)VK_PIPELINE_CREATE_DERIVATIVE_BIT) | VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR;
        ci.basePipelineHandle = VK_NULL_HANDLE;
        ci.basePipelineIndex = -1;
        const double t0 = pipe_clock();
        VkPipeline made = VK_NULL_HANDLE;
        const VkResult r = real_vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &ci, nullptr, &made);
        const double took = pipe_clock() - t0;
        std::string line;
        char b[512];
        if (r != VK_SUCCESS || !made) {
            snprintf(b, sizeof b, "could not be made again (%d)", (int)r);
            line = b;
        } else {
            VkPipelineInfoKHR pinf = {VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR, nullptr, made};
            uint32_t ne = 0;
            p_exec_props(g.dev, &pinf, &ne, nullptr);
            std::vector<VkPipelineExecutablePropertiesKHR> ep(ne);
            for (auto &e : ep) e = {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR};
            if (ne) p_exec_props(g.dev, &pinf, &ne, ep.data());
            for (uint32_t i = 0; i < ne && i < ep.size(); i++) {
                snprintf(b, sizeof b, "%s[%s (stages 0x%x, subgroup %u):", i ? " " : "", ep[i].name, (unsigned)ep[i].stages, ep[i].subgroupSize);
                line += b;
                VkPipelineExecutableInfoKHR ei = {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR, nullptr, made, i};
                uint32_t ns = 0;
                p_exec_stats(g.dev, &ei, &ns, nullptr);
                std::vector<VkPipelineExecutableStatisticKHR> sv(ns);
                for (auto &s : sv) s = {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR};
                if (ns) p_exec_stats(g.dev, &ei, &ns, sv.data());
                for (uint32_t k = 0; k < ns && k < sv.size(); k++) {
                    const VkPipelineExecutableStatisticKHR &s = sv[k];
                    switch (s.format) {
                    case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR: snprintf(b, sizeof b, " %s=%s", s.name, s.value.b32 ? "yes" : "no"); break;
                    case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR: snprintf(b, sizeof b, " %s=%lld", s.name, (long long)s.value.i64); break;
                    case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR: snprintf(b, sizeof b, " %s=%llu", s.name, (unsigned long long)s.value.u64); break;
                    default: snprintf(b, sizeof b, " %s=%.4g", s.name, s.value.f64); break;
                    }
                    line += b;
                }
                line += "]";
            }
            if (!ne) line = "no executables said";
            if (destroy) destroy(g.dev, made, nullptr);
        }
        fprintf(g_hle_log, "native: deep picture, shader statistics: %s, %u draws or binds on its picture (made again in %.0f ms): %s\n", c.what.c_str(), c.n, took,
                line.c_str());
    }
}
// before the requests go (variants_retire): the thread stopped, what waits dropped
static void cap_stop()
{
    std::unique_lock<std::mutex> lock(g_cap_mx);
    g_cap_stop = true;
    g_cap_queue.clear();
    g_cap_cv.wait(lock, [] { return g_cap_running == 0; });
    g_cap_stop = false;
    g_cap_total = 0;
    g_cap_done.clear();
}

// before the requests the variants are of go: the thread stopped (what it is making it finishes), the variants destroyed
static void variants_retire()
{
    cap_stop();                             // (the deep picture's shader statistics: their requests are the ones going)
    g_deep_use.clear();                     // (nothing records meanwhile)
    {
        std::lock_guard<std::mutex> hold(g_deep_bind_mx);
        g_deep_binds.clear();
    }
    {
        std::unique_lock<std::mutex> lock(g_var_mx);
        g_var_stop = true;
        g_var_queue.clear();
        g_var_cv.notify_all();
        g_var_cv.wait(lock, [] { return g_var_running == 0; });
    }
    if (!g_variants.empty()) {
        const auto destroy = (PFN_vkDestroyPipeline)vkGetDeviceProcAddr(g.dev, "vkDestroyPipeline");
        for (auto &e : g_variants)
            if (e.second->state.load() == 2 && e.second->made && destroy) destroy(g.dev, e.second->made, nullptr);
        fprintf(g_hle_log, "native: shader variants: %zu asked for, %u made in %.0f ms\n", g_variants.size(), g_var_made, g_var_ms);
    }
    g_variants.clear();
    std::lock_guard<std::mutex> lock(g_var_mx);
    g_var_made = g_var_failed = 0;
    g_var_ms = 0;
}

// Before the renderer's things are taken apart, the device idle: the thread stopped, what was made destroyed, the requests gone.
static void variants_retire();
static void pipes_retire()
{
    variants_retire();                      // they are made of the requests below
    g_pipe_stop.store(true);
    while (g_pipe_running.load()) std::this_thread::yield();
    g_pipe_stop.store(false);
    if (!g_pipe_live.empty()) {
        const auto destroy = (PFN_vkDestroyPipeline)vkGetDeviceProcAddr(g.dev, "vkDestroyPipeline");
        for (auto &j : g_pipe_live)
            if (j->state.load() == 2 && j->made && destroy) destroy(g.dev, j->made, nullptr);
        if (g_pipe_asked)
            fprintf(g_hle_log, "native: pipelines: %u were made when first bound, %.0f ms in all\n", g_pipe_asked, g_pipe_asked_ms);
        pipe_order_keep();
        pipe_orders_write();
    }
    g_pipe_tokens.clear();
    g_pipe_reals.clear();
    g_pipe_live.clear();
    g_pipe_asked = 0;
    g_pipe_asked_ms = 0;
}

// a request the copy below takes whole: no chains, no more than two stages, nothing it has no place for
static bool pipe_can_wait(const VkGraphicsPipelineCreateInfo &i)
{
    if (i.pNext || !i.pStages || i.stageCount > 2 || i.pTessellationState) return false;
    for (uint32_t k = 0; k < i.stageCount; k++)
        if (i.pStages[k].pNext) return false;
    if ((i.pVertexInputState && i.pVertexInputState->pNext) || (i.pInputAssemblyState && i.pInputAssemblyState->pNext) ||
        (i.pViewportState && i.pViewportState->pNext) || (i.pRasterizationState && i.pRasterizationState->pNext) ||
        (i.pMultisampleState && (i.pMultisampleState->pNext || i.pMultisampleState->pSampleMask)) ||
        (i.pDepthStencilState && i.pDepthStencilState->pNext) || (i.pColorBlendState && i.pColorBlendState->pNext) ||
        (i.pDynamicState && i.pDynamicState->pNext))
        return false;
    return true;
}

static void pipe_keep(const VkGraphicsPipelineCreateInfo &i, VkPipeline *out)
{
    g_pipe_jobs.push_back(std::make_unique<PipeJob>());
    PipeJob &j = *g_pipe_jobs.back();       // (on the heap and never moved: it points into itself)
    j.pi = i;
    j.out = out;
    j.result = VK_SUCCESS;
    for (uint32_t k = 0; k < i.stageCount; k++) {
        j.stages[k] = i.pStages[k];
        if (const VkSpecializationInfo *sp = i.pStages[k].pSpecializationInfo) {
            j.spec[k] = *sp;
            if (sp->pMapEntries) j.spec_map[k].assign(sp->pMapEntries, sp->pMapEntries + sp->mapEntryCount);
            if (sp->pData) j.spec_data[k].assign((const unsigned char *)sp->pData, (const unsigned char *)sp->pData + sp->dataSize);
            j.spec[k].pMapEntries = j.spec_map[k].data();
            j.spec[k].pData = j.spec_data[k].data();
            j.stages[k].pSpecializationInfo = &j.spec[k];
        }
    }
    j.pi.pStages = j.stages;
    if (i.pVertexInputState) {
        j.vin = *i.pVertexInputState;
        if (j.vin.pVertexBindingDescriptions) j.binds.assign(j.vin.pVertexBindingDescriptions, j.vin.pVertexBindingDescriptions + j.vin.vertexBindingDescriptionCount);
        if (j.vin.pVertexAttributeDescriptions)
            j.attrs.assign(j.vin.pVertexAttributeDescriptions, j.vin.pVertexAttributeDescriptions + j.vin.vertexAttributeDescriptionCount);
        j.vin.pVertexBindingDescriptions = j.binds.data();
        j.vin.pVertexAttributeDescriptions = j.attrs.data();
        j.pi.pVertexInputState = &j.vin;
    }
    if (i.pInputAssemblyState) j.ia = *i.pInputAssemblyState, j.pi.pInputAssemblyState = &j.ia;
    if (i.pViewportState) {
        j.vs = *i.pViewportState;
        if (j.vs.pViewports) j.viewports.assign(j.vs.pViewports, j.vs.pViewports + j.vs.viewportCount), j.vs.pViewports = j.viewports.data();
        if (j.vs.pScissors) j.scissors.assign(j.vs.pScissors, j.vs.pScissors + j.vs.scissorCount), j.vs.pScissors = j.scissors.data();
        j.pi.pViewportState = &j.vs;
    }
    if (i.pRasterizationState) j.ra = *i.pRasterizationState, j.pi.pRasterizationState = &j.ra;
    if (i.pMultisampleState) j.ms = *i.pMultisampleState, j.pi.pMultisampleState = &j.ms;
    if (i.pDepthStencilState) j.ds = *i.pDepthStencilState, j.pi.pDepthStencilState = &j.ds;
    if (i.pColorBlendState) {
        j.cb = *i.pColorBlendState;
        if (j.cb.pAttachments) j.blends.assign(j.cb.pAttachments, j.cb.pAttachments + j.cb.attachmentCount), j.cb.pAttachments = j.blends.data();
        j.pi.pColorBlendState = &j.cb;
    }
    if (i.pDynamicState) {
        j.dyn = *i.pDynamicState;
        if (j.dyn.pDynamicStates) j.dyn_states.assign(j.dyn.pDynamicStates, j.dyn.pDynamicStates + j.dyn.dynamicStateCount), j.dyn.pDynamicStates = j.dyn_states.data();
        j.pi.pDynamicState = &j.dyn;
    }
}

static VKAPI_ATTR VkResult VKAPI_CALL track_vkCreateGraphicsPipelines(VkDevice d, VkPipelineCache c, uint32_t n, const VkGraphicsPipelineCreateInfo *i, const VkAllocationCallbacks *a, VkPipeline *o)
{
    if (!c) c = g_pipe_cache;
    if (g_pipe_wait && n == 1 && !a && pipe_can_wait(*i)) {
        *o = VK_NULL_HANDLE;
        pipe_keep(*i, o);
        return VK_SUCCESS;
    }
    const double t0 = pipe_clock();
    VkResult r = real_vkCreateGraphicsPipelines(d, c, n, i, a, o);
    g_pipe_ms += pipe_clock() - t0;
    g_pipe_direct += n;
    if (r == VK_SUCCESS && g_tracking)
        for (uint32_t k = 0; k < n; k++) {
            VkPipeline h = o[k];
            g_undo.push_back([d, h] { ((PFN_vkDestroyPipeline)vkGetDeviceProcAddr(d, "vkDestroyPipeline"))(d, h, nullptr); });
        }
    return r;
}

// Vulkan's file is the device's own: a machine with two cards keeps one for each. D3D11's is one for every card (2026-12-03, the
// user's "do both"): what it keeps is fxc's DXBC by the shader and its constants, the same bytes on any card and driver, so another
// card, or a laptop's two, or a new driver make nothing again.
// The shaders' stamp in the name (2026-12-16, the user's «исправь затупы с кешем», «подними родной лимит до 512 МБ»): a driver's
// cache keeps every pipeline it was ever given and drops none, so with each change of the shaders the file grew by what the new
// ones are, the old ones' all kept: shaders_8086_3e98.bin was past the 64 MB this code took (the port's own bound, not Vulkan's nor
// the driver's) on 2026-12-15 20:41, and from then nothing more went into it; his 0:09 run after a change of native.frag compiled
// all of them anew on that run and would have the next. Now the file is the shaders' own (FNV-1a over every SPIR-V the renderer is
// built with): a change of them begins a new file, which holds what this build compiles, and the files of other stamps of this
// card are removed (pipe_cache_open). The bound is 512 MB.
static uint32_t shaders_stamp()
{
    static const uint32_t stamp = [] {
        uint32_t h = 2166136261u;
        const auto add = [&h](const uint32_t *w, size_t bytes) {
            for (size_t i = 0; i < bytes / 4; i++) h = (h ^ w[i]) * 16777619u;
            h = (h ^ (uint32_t)bytes) * 16777619u;
        };
#define S(k) add(k, sizeof k);
        S(kVert) S(kFrag) S(kVertClip) S(kFragClip) S(kFoldVert) S(kFoldFrag) S(kPostVert) S(kPostFrag) S(kRestoreFrag) S(kGradeFrag)
        S(kOpaqueFrag) S(kWindowFrag) S(kHdrFrag) S(kShadowFrag) S(kOccFrag) S(kAoFrag) S(kAoApplyFrag) S(kBloomFrag) S(kShadowFragMs)
        S(kFragSoft) S(kFragSoftLow4) S(kFragSoftLow4Z) S(kSmokeMixFrag) S(kVertBl) S(kFragBl) S(kVertClipBl) S(kFragClipBl) S(kFragTieW)
        S(kFragTieClipW) S(kFragTie) S(kFragTieClip) S(kFragTieBl) S(kFragTieClipBl) S(kVertPullBl) S(kVertPullClipBl) S(kCompPull)
        S(kCompAoPyr) S(kCompObjects) S(kVertOccZ) S(kCompOccPyr) S(kAoPyrFrag) S(kFragSoftBl) S(kFragSoftLow4Bl) S(kFragSoftLow4ZBl)
        S(kVertW) S(kFragW) S(kVertClipW) S(kFragClipW) S(kFragSoftW) S(kFragSoftLow4W) S(kFragSoftLow4ZW) S(kSmaaEdgeVert)
        S(kSmaaWeightVert) S(kSmaaBlendVert) S(kSmaaEdgeFrag) S(kSmaaWeightFrag) S(kSmaaBlendFrag)
#undef S
        return h;
    }();
    return stamp;
}
static const size_t kPipeCacheMost = (size_t)512 << 20;
static std::string pipe_cache_dir()
{
#ifdef _WIN32
    char exe[MAX_PATH];
    if (GetModuleFileNameA(nullptr, exe, MAX_PATH)) {
        std::string p = exe;
        return p.substr(0, p.find_last_of("\\/") + 1);
    }
#else
    return host_exe_dir();                  // Android: the app's own folder (host_android.cpp)
#endif
    return std::string();
}
// the file's name without its stamp and ".bin"
static std::string pipe_cache_base()
{
    char name[64];
    if (g_d3d11) snprintf(name, sizeof name, "shaders_d3d11");
    else snprintf(name, sizeof name, "shaders_%04x_%04x", g.props.vendorID, g.props.deviceID);
    return name;
}
static std::string pipe_cache_path()
{
    char stamp[16];
    snprintf(stamp, sizeof stamp, "_%08x.bin", shaders_stamp());
    return pipe_cache_dir() + pipe_cache_base() + stamp;
}
// the files of this card (D3D11: of D3D11) by other shaders, and the one of the name before the stamps: removed; how many
static int pipe_cache_old_away()
{
    int gone = 0;
#ifdef _WIN32
    const std::string dir = pipe_cache_dir(), base = pipe_cache_base(), mine = pipe_cache_path();
    WIN32_FIND_DATAA fd;
    const HANDLE h = FindFirstFileA((dir + base + "*.bin").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const std::string name = fd.cFileName;
        // this card's only: the base itself, or the base and "_" with eight hex digits; D3D11's also its cards' names from before
        const bool ours = name == base + ".bin" || (name.size() == base.size() + 13 && name.compare(0, base.size() + 1, base + "_") == 0) ||
                          (g_d3d11 && name.size() == base.size() + 14 && name.compare(0, base.size() + 1, base + "_") == 0 && name[base.size() + 5] == '_');
        if (!ours || dir + name == mine) continue;
        if (DeleteFileA((dir + name).c_str())) gone++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    namespace fs = std::filesystem;
    const std::string dir = pipe_cache_dir(), base = pipe_cache_base(), mine = pipe_cache_path();
    std::error_code ec;
    std::vector<fs::path> away;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        const bool ours = name == base + ".bin" || (name.size() == base.size() + 13 && name.compare(0, base.size() + 1, base + "_") == 0 &&
                                                    name.compare(name.size() - 4, 4, ".bin") == 0);
        if (ours && dir + name != mine && it->is_regular_file(ec)) away.push_back(it->path());
    }
    for (const fs::path &p : away)
        if (fs::remove(p, ec)) gone++;
#endif
    return gone;
}

// The newest file of this card's by other shaders (Vulkan's only; none: empty). 2026-12-16 (the user's "Shadows, stripes, stalls"):
// a new stamp began an empty cache, so a change of one shader had every pipeline compiled again, 197 in 22 s on the UHD 630 and the
// menus' pictures waiting 6.5 s for those made where first bound (his 01:57 run, native.frag changed). The driver's cache is by each
// pipeline's own shaders and states: begun from the last file, it has every pipeline whose shaders did not change, and only the
// others are compiled. What no longer fits the shaders stays in it till the file passes kPipeSeedMost; past that a new one is begun
// empty, as before.
static const size_t kPipeSeedMost = (size_t)128 << 20;
static std::string pipe_cache_newest_other()
{
    std::string best;
#ifdef _WIN32
    if (g_d3d11) return best;               // (D3D11's file is the port's own: as before)
    const std::string dir = pipe_cache_dir(), base = pipe_cache_base(), mine = pipe_cache_path();
    WIN32_FIND_DATAA fd;
    const HANDLE h = FindFirstFileA((dir + base + "_*.bin").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return best;
    FILETIME at = {};
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const std::string name = fd.cFileName;
        if (name.size() != base.size() + 13 || name.compare(0, base.size() + 1, base + "_") != 0 || dir + name == mine) continue;
        if (fd.nFileSizeHigh || fd.nFileSizeLow > kPipeSeedMost) continue;
        if (best.empty() || CompareFileTime(&fd.ftLastWriteTime, &at) > 0) best = dir + name, at = fd.ftLastWriteTime;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    namespace fs = std::filesystem;
    const std::string dir = pipe_cache_dir(), base = pipe_cache_base(), mine = pipe_cache_path();
    std::error_code ec;
    fs::file_time_type at{};
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.size() != base.size() + 13 || name.compare(0, base.size() + 1, base + "_") != 0 || name.compare(name.size() - 4, 4, ".bin") != 0 ||
            dir + name == mine || !it->is_regular_file(ec))
            continue;
        if (it->file_size(ec) > kPipeSeedMost) continue;
        const fs::file_time_type t = it->last_write_time(ec);
        if (best.empty() || t > at) best = dir + name, at = t;
    }
#endif
    return best;
}

// Once, with the device there. The file is given to the driver only if Vulkan's header on it says this card and this driver's data
// (the drivers look too; this is so that no driver has to).
static void pipe_cache_open()
{
    static bool tried;
    if (tried) return;
    tried = true;
    static const bool off = getenv("HP2_PIPECACHE") && atoi(getenv("HP2_PIPECACHE")) == 0;
    if (off || !vkCreatePipelineCache || !vkGetPipelineCacheData) return;
    std::vector<unsigned char> data;
    std::string seed;                       // none of these shaders yet: the file it is begun from (pipe_cache_newest_other)
    FILE *f = fopen(pipe_cache_path().c_str(), "rb");
    if (!f) {
        seed = pipe_cache_newest_other();
        if (!seed.empty()) f = fopen(seed.c_str(), "rb");
        if (!f) seed.clear();
    }
    if (f) {
        fseek(f, 0, SEEK_END);
        const long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (size > 0 && (size_t)size <= kPipeCacheMost) {
            data.resize((size_t)size);
            if (fread(data.data(), 1, data.size(), f) != data.size()) data.clear();
        }
        fclose(f);
    }
    struct Head {
        uint32_t length, version, vendor, device;
        uint8_t uuid[VK_UUID_SIZE];
    } h;
    bool good = data.size() > sizeof h;
    if (good) {
        memcpy(&h, data.data(), sizeof h);
        good = h.length >= sizeof h && h.version == (uint32_t)VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
               (g_d3d11 || (h.vendor == g.props.vendorID && h.device == g.props.deviceID)) &&
               !memcmp(h.uuid, g.props.pipelineCacheUUID, VK_UUID_SIZE);     // (D3D11's: "HP2-D3D11-0001" on any card)
    }
    VkPipelineCacheCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    if (good) ci.initialDataSize = data.size(), ci.pInitialData = data.data();
    if (vkCreatePipelineCache(g.dev, &ci, nullptr, &g_pipe_cache)) {
        g_pipe_cache = VK_NULL_HANDLE;
        ci.initialDataSize = 0, ci.pInitialData = nullptr;
        good = false;
        if (vkCreatePipelineCache(g.dev, &ci, nullptr, &g_pipe_cache)) g_pipe_cache = VK_NULL_HANDLE;
    }
    g_pipe_saved = good && seed.empty() ? data.size() : 0;     // (begun from another's: this one's file is still to be written)
    const int gone = pipe_cache_old_away();                     // (after the seed is read: it is one of them)
    {
        const std::string path = pipe_cache_path();
        const char *what = !g_pipe_cache                     ? "none could be made"
                           : good && seed.empty()            ? "taken from its file"
                           : good                            ? "new for these shaders, begun from the last file of other shaders (what did not change is not compiled again)"
                           : data.empty() && seed.empty()    ? "new, no file yet for these shaders"
                           : seed.empty()                    ? "new, the file is another driver's"
                                                             : "new, no file yet for these shaders (the last of other shaders is another driver's)";
        fprintf(g_hle_log, "native: pipeline cache: %s, %s (%zu KB%s%s; the shaders' own file since 2026-12-16, up to 512 MB)%s\n", what,
                path.substr(path.find_last_of("\\/") + 1).c_str(), good ? data.size() >> 10 : (size_t)0, seed.empty() || !good ? "" : " from ",
                seed.empty() || !good ? "" : seed.substr(seed.find_last_of("\\/") + 1).c_str(),
                gone ? (gone == 1 ? "; 1 file of other shaders removed" : "; files of other shaders removed") : "");
    }
}

// to the file, when there is more in it than the file has: written beside and put in the file's place whole
// 2026-12-11 21:40 (the user's "Список + без записи кэша"): the cache is read from the driver only when the window closes. Read
// while the game ran (after the pipelines behind the picture, each round of shader variants), the UHD 630's driver
// (31.0.101.2145) fell inside vkGetPipelineCacheData in the menus (speed.exe.7576.dmp, 21:16:53). HP2_CACHESAVE=1: as before.
static bool pipe_cache_late()
{
    static const bool now = getenv("HP2_CACHESAVE") && atoi(getenv("HP2_CACHESAVE")) == 1;
    return !now;
}
static bool g_pipe_cache_exit;              // the window is closing: the one save
static void pipe_cache_save()
{
    static std::mutex mx;                   // the thread behind the picture and the variants' one may both get here
    std::lock_guard<std::mutex> lock(mx);
    if (!g_pipe_cache) return;
    if (pipe_cache_late() && !g_pipe_cache_exit) return;      // (kept for the window's close: native_vk_cache_exit)
    size_t size = 0;
    if (vkGetPipelineCacheData(g.dev, g_pipe_cache, &size, nullptr) || !size || size == g_pipe_saved || size > kPipeCacheMost) return;
    std::vector<unsigned char> data(size);
    if (vkGetPipelineCacheData(g.dev, g_pipe_cache, &size, data.data()) != VK_SUCCESS || !size) return;
    const std::string path = pipe_cache_path();
#ifdef _WIN32
    const std::string tmp = path + "." + std::to_string((unsigned)GetCurrentProcessId()) + ".tmp";
#else
    const std::string tmp = path + ".tmp";
#endif
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return;
    const bool written = fwrite(data.data(), 1, size, f) == size;
    fclose(f);
#ifdef _WIN32
    if (!written || !MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileA(tmp.c_str());
        return;
    }
#else
    if (!written || rename(tmp.c_str(), path.c_str())) {
        remove(tmp.c_str());
        return;
    }
#endif
    g_pipe_saved = size;
}

// the order behind the picture (above g_pipe_first): its file, read once. One for every card (the lines are by the requests' count,
// and the requests are the settings'), so a release can bring one along.
static std::string pipe_order_path()
{
    return pipe_cache_dir() + "shaders_order.txt";
}
static void pipe_orders_read_locked()
{
    if (g_pipe_orders_read) return;
    g_pipe_orders_read = true;
    FILE *f = fopen(pipe_order_path().c_str(), "r");
    if (!f) return;
    static char line[1 << 16];
    while (fgets(line, sizeof line, f)) {
        char *s = line, *e = nullptr;
        const unsigned long count = strtoul(s, &e, 10);
        if (e == s || !count || count > 65536) continue;
        std::vector<uint32_t> v;
        std::vector<char> in(count, 0);
        for (s = e;;) {
            const unsigned long i = strtoul(s, &e, 10);
            if (e == s) break;
            if (i < count && !in[i]) in[i] = 1, v.push_back((uint32_t)i);
            s = e;
        }
        if (!v.empty()) g_pipe_orders[(size_t)count] = std::move(v);
    }
    fclose(f);
}
// this set's first binds over its count's line: those first, then the line's others (another session's: other screens, a race)
static void pipe_order_keep()
{
    std::vector<uint32_t> first;
    {
        std::lock_guard<std::mutex> hold(g_pipe_mx);
        first = g_pipe_first;
    }
    const size_t count = g_pipe_live.size();
    if (!count || first.empty()) return;
    std::lock_guard<std::mutex> hold(g_order_mx);
    pipe_orders_read_locked();
    std::vector<uint32_t> &line = g_pipe_orders[count];
    std::vector<char> in(count, 0);
    std::vector<uint32_t> v;
    for (uint32_t i : first)
        if (i < count && !in[i]) in[i] = 1, v.push_back(i);
    for (uint32_t i : line)
        if (i < count && !in[i]) in[i] = 1, v.push_back(i);
    if (v != line) line = std::move(v), g_pipe_orders_new = true;
}
// to its file, when it has something new: written beside and put in the file's place whole
static void pipe_orders_write()
{
    std::lock_guard<std::mutex> hold(g_order_mx);
    if (!g_pipe_orders_new) return;
    const std::string path = pipe_order_path();
    const std::string tmp = path + ".tmp";
    FILE *f = fopen(tmp.c_str(), "w");
    if (!f) return;
    bool good = true;
    for (const auto &e : g_pipe_orders) {
        good &= fprintf(f, "%zu", e.first) > 0;
        for (uint32_t i : e.second) good &= fprintf(f, " %u", i) > 0;
        good &= fputc('\n', f) != EOF;
    }
    good &= fclose(f) == 0;
#ifdef _WIN32
    if (!good || !MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileA(tmp.c_str());
        return;
    }
#else
    if (!good || rename(tmp.c_str(), path.c_str())) {
        remove(tmp.c_str());
        return;
    }
#endif
    g_pipe_orders_new = false;
}

// the window's close (window.cpp, WM_DESTROY, before the process ends): the pipelines made behind the picture stop, then the
// cache is read once and written to its file
// (2026-12-16) the variants' threads stop too, and both are waited for up to 3 s: several threads now (pipe_threads, var_threads),
// and a pipeline of the scene's took the UHD 630 a second or so to compile the first time; the cache is read with none compiling
void native_vk_cache_exit()
{
    if (!g.dev) return;
    pipe_order_keep();                      // (the order behind the picture: this session's first binds, for the next)
    pipe_orders_write();
    if (!g_pipe_cache || !pipe_cache_late()) return;
    g_pipe_stop.store(true);
    {
        std::lock_guard<std::mutex> lock(g_var_mx);
        g_var_stop = true;
        g_var_queue.clear();
    }
    g_var_cv.notify_all();
    int waited = 0;
    for (; waited < 600; waited++) {
        int vars;
        {
            std::lock_guard<std::mutex> lock(g_var_mx);
            vars = g_var_running;
        }
        if (!g_pipe_running.load() && !vars) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (waited) fprintf(g_hle_log, "native: at the window's close the pipelines' threads stopped in %d ms%s\n", waited * 5, waited >= 600 ? " (NOT ALL)" : "");
    g_pipe_cache_exit = true;
    const size_t before = g_pipe_saved;
    pipe_cache_save();
    fprintf(g_hle_log, "native: the pipelines' cache at the window's close: %zu KB%s\n", g_pipe_saved >> 10,
            g_pipe_saved != before ? ", written to its file" : ", as its file has it");
}

static void pipes_begin()
{
    static const bool jobs_off = getenv("HP2_PIPEJOBS") && atoi(getenv("HP2_PIPEJOBS")) == 0;
    pipe_cache_open();
    pipes_retire();                         // (rebuild has done it already, before it took the rest apart)
    if (!real_vkCmdBindPipeline) real_vkCmdBindPipeline = vkCmdBindPipeline, vkCmdBindPipeline = lazy_vkCmdBindPipeline;
    g_pipe_jobs.clear();
    g_pipe_ms = 0;
    g_pipe_direct = 0;
    g_pipe_wait = !jobs_off;
}

// setup_resources is through (made: all of it went well): what it asked for is made, by the workers and this thread. The pool is
// the game's too: if the game's thread has it at this moment, the pieces are done here in order (cores.cpp), which is the old way.
static bool pipes_end(bool made)
{
    g_pipe_wait = false;
    if (g_pipe_lazy) {
        // none made here: each variable gets its stand-in, and the thread begins on them
        if (!made) {
            g_pipe_jobs.clear();
            return false;
        }
        g_pipe_live = std::move(g_pipe_jobs);
        g_pipe_jobs.clear();
        for (auto &j : g_pipe_live) {
            j->index = (uint32_t)(&j - g_pipe_live.data());
            const VkPipeline token = reinterpret_cast<VkPipeline>(j.get());
            *j->out = token;
            g_pipe_tokens[(uint64_t)(uintptr_t)token] = j.get();
        }
        fprintf(g_hle_log, "native: pipelines: %zu to be made when first bound and behind the picture, %u more in %.0f ms where asked for\n",
                g_pipe_live.size(), g_pipe_direct, g_pipe_ms);
        {   // the order behind the picture (above g_pipe_first): a session's first binds of this set first, then the rest
            {
                std::lock_guard<std::mutex> hold(g_pipe_mx);
                g_pipe_first.clear();
            }
            std::vector<char> in(g_pipe_live.size(), 0);
            g_pipe_order.clear();
            {
                std::lock_guard<std::mutex> hold(g_order_mx);
                pipe_orders_read_locked();
                const auto it = g_pipe_orders.find(g_pipe_live.size());
                if (it != g_pipe_orders.end())
                    for (uint32_t i : it->second)
                        if (i < in.size() && !in[i]) in[i] = 1, g_pipe_order.push_back(i);
            }
            const size_t known = g_pipe_order.size();
            for (uint32_t i = 0; i < (uint32_t)in.size(); i++)
                if (!in[i]) g_pipe_order.push_back(i);
            if (known)
                fprintf(g_hle_log, "native: pipelines: %zu of them first behind the picture, in the order an earlier session first bound them (%s)\n",
                        known, pipe_order_path().substr(pipe_order_path().find_last_of("\\/") + 1).c_str());
        }
        if (!g_pipe_live.empty()) {
            const int n = std::min(pipe_threads(), (int)g_pipe_live.size());
            g_pipe_next.store(0);
            g_pipe_bg_made.store(0);
            g_pipe_bg_failed.store(0);
            g_pipe_done.store(0);
            g_pipe_count = n;
            g_pipe_bg_t0 = pipe_clock();
            g_pipe_running.store(n);
            for (int k = 0; k < n; k++) std::thread(pipe_background).detach();
            fprintf(g_hle_log, "native: pipelines: %d threads behind the picture (HP2_PIPETHREADS=n)\n", n);
        }
        return true;
    }
    bool ok = true;
    const size_t count = made ? g_pipe_jobs.size() : 0;
    const double t0 = pipe_clock();
    if (count) {
        const VkDevice d = g.dev;
        jobs_each((int)count, [d](int k, int) {
            PipeJob &j = *g_pipe_jobs[(size_t)k];
            j.result = real_vkCreateGraphicsPipelines(d, g_pipe_cache, 1, &j.pi, nullptr, j.out);
        });
        for (size_t k = 0; k < count; k++) {
            PipeJob &j = *g_pipe_jobs[k];
            if (j.result != VK_SUCCESS) {
                ok = false;
                *j.out = VK_NULL_HANDLE;
                continue;
            }
            VkPipeline h = *j.out;
            g_undo.push_back([d, h] { ((PFN_vkDestroyPipeline)vkGetDeviceProcAddr(d, "vkDestroyPipeline"))(d, h, nullptr); });
        }
    }
    const double jobs_ms = pipe_clock() - t0;
    g_pipe_jobs.clear();
    if (made) {
        const size_t before = g_pipe_saved;
        pipe_cache_save();
        fprintf(g_hle_log, "native: pipelines: %zu in %.0f ms with %d workers, %u more in %.0f ms where asked for%s; the cache %zu KB%s\n", count, jobs_ms,
                cores_workers(), g_pipe_direct, g_pipe_ms, ok ? "" : " (SOME WERE NOT MADE)", g_pipe_saved >> 10,
                g_pipe_saved != before ? ", written to its file" : "");
    }
    return made && ok;
}

static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want)
{
    for (uint32_t i = 0; i < g.mem.memoryTypeCount; i++)
        if ((bits >> i & 1) && (g.mem.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

// A buffer in memory with need, prefer as well if there is such (HOST_CACHED for what the CPU writes whole: the copy is several times
// faster). map: mapped, else not. mem: the memory, for the buffers that are let go of by hand.
static bool make_buffer_in(VkBuffer &b, void **map, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags need,
                           VkMemoryPropertyFlags prefer = 0, VkDeviceMemory *mem = nullptr)
{
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    bi.usage = usage;
    b = VK_NULL_HANDLE;
    if (vkCreateBuffer(g.dev, &bi, nullptr, &b)) return false;
    VkMemoryRequirements r;
    vkGetBufferMemoryRequirements(g.dev, b, &r);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = r.size;
    VkDeviceMemory m = VK_NULL_HANDLE;
    ai.memoryTypeIndex = prefer ? mem_type(r.memoryTypeBits, need | prefer) : UINT32_MAX;
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g.dev, &ai, nullptr, &m)) {
        m = VK_NULL_HANDLE;
        ai.memoryTypeIndex = mem_type(r.memoryTypeBits, need);
        if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g.dev, &ai, nullptr, &m)) m = VK_NULL_HANDLE;
    }
    if (!m || vkBindBufferMemory(g.dev, b, m, 0) || (map && vkMapMemory(g.dev, m, 0, size, 0, map) != VK_SUCCESS)) {
        if (!g_tracking) {
            vkDestroyBuffer(g.dev, b, nullptr);
            if (m) vkFreeMemory(g.dev, m, nullptr);
        }
        b = VK_NULL_HANDLE;
        return false;
    }
    if (mem) *mem = m;
    return true;
}

static bool make_buffer(VkBuffer &b, void **map, VkDeviceSize size, VkBufferUsageFlags usage)
{
    return make_buffer_in(b, map, size, usage, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
}

// The vertices. The GPU's buffer, made once and kept through changes of settings: the strips' cache (native.cpp), then a frame's own vertices,
// then its indices, 256 MB or less where there is not the room. The host's copy (vb_stage) holds a frame's own vertices, the strips new to
// the cache and the indices, one after another, and grows when a frame needs more; the GPU copies what it holds at the frame's start.
// Without the GPU's buffer (HP2_HOSTBUFFERS, or no memory) the host's copy is drawn from, and there is no cache.
// The end of the buffer that is a frame's own (vb_side): its vertices, then its indices right after them (there are none but with
// HP2_INDEXED=1), 32 MB at first. Till 2026-11-17 it was 16 MB for the vertices and 16 MB for the indices, and a frame with more
// of either was not drawn at all. Now both the buffer and that end of it grow (vertices_grow).
static const VkDeviceSize kVbSideStart = g_small_bufs ? 1024 * 1024 : 32 * 1024 * 1024, kVbTotalMost = (VkDeviceSize)1024 * 1024 * 1024;

static uint32_t cache_verts_now() { return g.vb_in_vram ? g.cache_verts : 0; }
static void vb_layout(VkDeviceSize total, VkDeviceSize side)
{
    g.vb_total = total, g.vb_side = side;
    g.cache_verts = (uint32_t)((total - side) / sizeof(NativeVertex));
    g.dyn_off = (VkDeviceSize)g.cache_verts * sizeof(NativeVertex);
}
// what the game's thread reads of it: as it stood when the last frame was done
static std::atomic<uint32_t> g_cache_cap_pub{0};
uint32_t native_vk_cache_vertices() { return g_cache_cap_pub.load(); }
static std::atomic<bool> g_geo_ok_pub{false};
bool native_vk_geo_ok() { return g_geo_ok_pub.load(); }
// A merged draw's command: VkDrawIndirectCommand, or for the strips by indices VkDrawIndexedIndirectCommand, in cells of one size
struct MergeCmd {
    uint32_t count, instances, first, d, e;     // not indexed: d the instance; indexed: d the vertex offset (0), e the instance
};
// n commands of buf from at, drawn: in one call with multiDrawIndirect, else one call a command (2026-12-16, the phone: Mali-G77's
// maxDrawIndirectCount is 1). The run's pipeline, set and constants stay bound once for all of them either way
static void draw_cmds(VkCommandBuffer c, VkBuffer buf, VkDeviceSize at, uint32_t n, bool indexed)
{
    if (g.multi_draw || n <= 1) {
        if (indexed) vkCmdDrawIndexedIndirect(c, buf, at, n, sizeof(MergeCmd));
        else vkCmdDrawIndirect(c, buf, at, n, sizeof(MergeCmd));
        return;
    }
    for (uint32_t i = 0; i < n; i++, at += sizeof(MergeCmd))
        if (indexed) vkCmdDrawIndexedIndirect(c, buf, at, 1, sizeof(MergeCmd));
        else vkCmdDrawIndirect(c, buf, at, 1, sizeof(MergeCmd));
}

// S2 ("a run as one draw of the GPU's"): the vertex buffer is read by native.vert's PULL and native_pull.comp as well, on Vulkan
static VkBufferUsageFlags vb_read_usage() { return g_d3d11 ? 0u : (VkBufferUsageFlags)VK_BUFFER_USAGE_STORAGE_BUFFER_BIT; }
// A1 of work/android/mobile_render_research.md (2026-12-16): the vertex buffer no larger than a shader may read at once. The S23
// Ultra's Adreno 740 reads 128 MB (maxStorageBufferRange) and took 256, so S2 (runs pulled into one draw) and the objects' index
// lists were off there and every run's command was a draw of its own on the card: ~4.6 us each, 17000 a picture in places. The cache
// used 45 MB of the 256 (1.35 M of 7.34 M vertices). At the limit the cache is emptied when full, as at the largest size anywhere.
// HP2_VBREACH=0: as before (the largest buffer the card gives)
static VkDeviceSize vb_most()
{
    static const bool off = getenv("HP2_VBREACH") && atoi(getenv("HP2_VBREACH")) == 0;
    VkDeviceSize most = kVbTotalMost;
    if (off || g_d3d11) return most;
    const VkDeviceSize reach = g.props.limits.maxStorageBufferRange;
    while (most > ((VkDeviceSize)64 << 20) && most > reach) most /= 2;
    return most;
}

static void device_vertices()
{
    static bool tried;
    if (tried || getenv("HP2_HOSTBUFFERS")) return;
    tried = true;
    // A card of its own with 8 GB or more: 1 GB at once (2026-12-03, "no drops": the buffer's growth from 256 MB in a race stood the
    // picture still for two frames and emptied the cache). HP2_BIGBUFS=0: 256 MB at first, as before.
    static const bool big_off = getenv("HP2_BIGBUFS") && atoi(getenv("HP2_BIGBUFS")) == 0;
    VkDeviceSize local = 0;
    for (uint32_t h = 0; h < g.mem.memoryHeapCount; h++)
        if (g.mem.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) local = std::max(local, g.mem.memoryHeaps[h].size);
    const bool big = !big_off && !g_small_bufs && g.props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU && local >= ((VkDeviceSize)8 << 30);
    for (VkDeviceSize total : {(VkDeviceSize)1024 << 20, (VkDeviceSize)256 << 20, (VkDeviceSize)128 << 20, (VkDeviceSize)64 << 20}) {
        if (total > ((VkDeviceSize)256 << 20) && !big) continue;
        if (total > vb_most()) continue;    // (A1: within a shader's reach)
        if (g_small_bufs && total != (VkDeviceSize)64 << 20) continue;
        if (make_buffer_in(g.vb_dev, nullptr, total, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | vb_read_usage(),
                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &g.vb_dev_mem)) {
            g.vb_in_vram = true;
            vb_layout(total, kVbSideStart);
            fprintf(g_hle_log, "native: %llu MB of the GPU's memory for the vertices, %u of them cached\n", (unsigned long long)(total >> 20), g.cache_verts);
            return;
        }
    }
    fprintf(g_hle_log, "native: no room for the vertices in the GPU's memory: read from the host's\n");
}

static bool vertex_room(VkDeviceSize bytes)
{
    if (bytes <= g.vb_cap) return true;
    VkDeviceSize cap = 16 * 1024 * 1024;
    while (cap < bytes) cap *= 2;
    if (g.vb_cap) {
        vkDestroyBuffer(g.dev, g.vb_stage, nullptr);
        vkFreeMemory(g.dev, g.vb_stage_mem, nullptr);
        g.vb_stage = VK_NULL_HANDLE;
        g.vb_cap = 0;
    }
    if (!make_buffer_in(g.vb_stage, &g.vb_map, cap,
                        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, VK_MEMORY_PROPERTY_HOST_CACHED_BIT, &g.vb_stage_mem))
        return false;
    g.vb_cap = cap;
    return true;
}

// ---- the buffers that grow ------------------------------------------------------------------------------
NativeLimit g_native_limits[NL_COUNT];

// A buffer kept by hand: made, or made anew at another size in place of the one there (which is then destroyed: only with no
// frame of the GPU's in flight). Not written down for rebuild(). False: none could be made, and the old one stays.
static bool own_buffer(VkBuffer &b, VkDeviceMemory &mem, void **map, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags need,
                       VkMemoryPropertyFlags prefer = 0)
{
    const bool tracked = g_tracking;
    g_tracking = false;
    VkBuffer made = VK_NULL_HANDLE;
    VkDeviceMemory made_mem = VK_NULL_HANDLE;
    void *made_map = nullptr;
    const bool ok = make_buffer_in(made, map ? &made_map : nullptr, size, usage, need, prefer, &made_mem);
    g_tracking = tracked;
    if (!ok) return false;
    if (b) {
        vkDestroyBuffer(g.dev, b, nullptr);
        vkFreeMemory(g.dev, mem, nullptr);
    }
    b = made, mem = made_mem;
    if (map) *map = made_map;
    return true;
}

static void cat_bind(VkDescriptorSet set, VkBuffer lights, VkDeviceSize light_cap, int half);     // (the scene's catalog)
// the scene's second set: the lights, and the merged draws' matrices and lights. Written again when either buffer is another
static void bind_frame_buffers()
{
    if (!g.light_set || !g.lights || !g.draws_buf) return;
    VkDescriptorBufferInfo lbi = {g.lights, 0, g.light_cap};
    VkDescriptorBufferInfo dbi = {g.draws_buf, 0, (VkDeviceSize)g.draws_cap * sizeof(DrawData)};
    VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    for (uint32_t i = 0; i < 2; i++) {
        w[i].dstSet = g.light_set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    }
    w[0].pBufferInfo = &lbi;
    w[1].pBufferInfo = &dbi;
    vkUpdateDescriptorSets(g.dev, 2, w, 0, nullptr);
    cat_bind(g.cat_set, g.lights, g.light_cap, g.cat_half);     // (the scene's catalog: its set has the same lights)
}

// The frame's lights (NativeLight, 352 bytes each): the host's copy and the GPU's (the same buffer without one). 4 MB at first,
// 11915 lights: a frame with more had none of its lights copied, and its lit draws read the frame before's. Now twice the room
// and more when a frame has more, up to 64 MB. False: no room for so many, and none could be made.
static bool lights_room(VkDeviceSize bytes)
{
    if (bytes <= g.light_cap) return true;
    VkDeviceSize cap = g.light_cap ? g.light_cap : kLightStart;
    while (cap < bytes && cap < kLightMost) cap *= 2;
    if (cap < bytes) return false;
    if (fs_on() && g.lights_stage) slot_wait_other();      // (FRAMEPIECES: the other set's picture may read them)
    const VkBuffer old_dev = g.lights != g.lights_stage ? g.lights : (VkBuffer)VK_NULL_HANDLE;
    const VkDeviceMemory old_dev_mem = g.lights_mem;
    if (!own_buffer(g.lights_stage, g.lights_stage_mem, &g.lights_map, cap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, VK_MEMORY_PROPERTY_HOST_CACHED_BIT))
        return false;
    VkBuffer dev = VK_NULL_HANDLE;
    VkDeviceMemory dev_mem = VK_NULL_HANDLE;
    if (!getenv("HP2_HOSTBUFFERS"))
        own_buffer(dev, dev_mem, nullptr, cap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (old_dev) {
        vkDestroyBuffer(g.dev, old_dev, nullptr);
        vkFreeMemory(g.dev, old_dev_mem, nullptr);
    }
    g.lights = dev ? dev : g.lights_stage;
    g.lights_mem = dev_mem;
    if (g.light_cap)
        fprintf(g_hle_log, "native: a frame has %llu lights, the buffer of them grows from %llu to %llu KB\n", (unsigned long long)(bytes / sizeof(NativeLight)),
                (unsigned long long)(g.light_cap >> 10), (unsigned long long)(cap >> 10));
    g.light_cap = cap;
    bind_frame_buffers();
    return true;
}

// The merged draws' buffers: room for so many draws and so many of their commands (a range of vertices each). A picture that
// has more than there is room for sends the rest out one by one, which is only slower.
static bool merge_room(uint32_t draws, uint32_t cmds)
{
    if (draws <= g.draws_cap && cmds <= g.cmds_cap) return true;
    if (fs_on() && (g.draws_buf || g.cmds_buf)) slot_wait_other();     // (FRAMEPIECES: the other set's picture may read them)
    uint32_t dc = g.draws_cap ? g.draws_cap : kMergeDrawsStart, cc = g.cmds_cap ? g.cmds_cap : kMergeCmdsStart;
    while (dc < draws && dc < kMergeDrawsMost) dc *= 2;
    while (cc < cmds && cc < kMergeCmdsMost) cc *= 2;
    const uint32_t was_d = g.draws_cap, was_c = g.cmds_cap;
    if (dc != g.draws_cap && own_buffer(g.draws_buf, g.draws_mem, &g.draws_map, (VkDeviceSize)dc * sizeof(DrawData),
                                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
        g.draws_cap = dc;
    if (cc != g.cmds_cap && own_buffer(g.cmds_buf, g.cmds_mem, &g.cmds_map, (VkDeviceSize)cc * sizeof(MergeCmd), VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | vb_read_usage(),
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
        g.cmds_cap = cc;
    if ((was_d && g.draws_cap != was_d) || (was_c && g.cmds_cap != was_c))
        fprintf(g_hle_log, "native: a frame has %u draws in %u ranges, the merged draws' buffers grow from %u and %u to %u and %u\n", draws, cmds, was_d, was_c,
                g.draws_cap, g.cmds_cap);
    bind_frame_buffers();
    return g.draws_cap && g.cmds_cap;
}

// What the textures and the palettes go to the GPU through, 64 MB at first. A frame's textures that do not fit wait for the next
// frame; one that is larger than all of it (a replacement of 4096 x 4096 with its levels is 85 MB) was never uploaded. Now the
// buffer is made for it before the next frame's uploads (upload_texture sets staging_want), up to 1 GB.
static bool staging_room(VkDeviceSize bytes)
{
    if (bytes <= g.staging_cap) return true;
    VkDeviceSize cap = g.staging_cap ? g.staging_cap : kStagingStart;
    while (cap < bytes && cap < kStagingMost) cap *= 2;
    if (cap < bytes) return false;
    if (!own_buffer(g.staging, g.staging_mem, &g.staging_map, cap, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
        return false;
    if (g.staging_cap)
        fprintf(g_hle_log, "native: a texture of %llu KB: the buffer the textures are uploaded through grows from %llu to %llu MB\n",
                (unsigned long long)(bytes >> 10), (unsigned long long)(g.staging_cap >> 20), (unsigned long long)(cap >> 20));
    g.staging_cap = cap;
    return true;
}

// The rects of the depth the game reads back (the sun's flare), at the picture's own scale: 8 MB at first. The rects past its
// end were not read. A large picture (5120 x 2160 at a render scale of 200 %) can need more: made anew for what the frame asks.
static void active_region(const NativeFrame &frame, float &ox, float &sx, float &sy);
static VkDeviceSize depth_rects_bytes(const NativeFrame &frame)
{
    if (frame.depth_rects.empty()) return 0;
    float ox, sx, sy;
    active_region(frame, ox, sx, sy);
    VkDeviceSize bytes = 0;
    for (const NativeDepthRect &r : frame.depth_rects) {
        const int x0 = std::clamp((int)(ox + r.x * sx), 0, W - 1), y0 = std::clamp((int)(r.y * sy), 0, H - 1);
        const int w = std::clamp((int)std::ceil(r.w * sx), 1, W - x0), h = std::clamp((int)std::ceil(r.h * sy), 1, H - y0);
        bytes += (VkDeviceSize)w * h * 4;
    }
    return bytes;
}
static bool depth_room(VkDeviceSize bytes)
{
    if (bytes <= g.depth_cap) return true;
    VkDeviceSize cap = g.depth_cap ? g.depth_cap : kDepthStart;
    while (cap < bytes && cap < kDepthMost) cap *= 2;
    if (cap < bytes) return false;
    if (!own_buffer(g.depth_rb, g.depth_rb_mem, &g.depth_rb_map, cap, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
        return false;
    if (g.depth_cap) {
        fprintf(g_hle_log, "native: the depth read back for a frame is %llu KB, its buffer grows from %llu to %llu KB\n", (unsigned long long)(bytes >> 10),
                (unsigned long long)(g.depth_cap >> 10), (unsigned long long)(cap >> 10));
        g.depth_rects.clear();              // what the old buffer held of the last frame is gone with it
        g.depth_places.clear();
    }
    g.depth_cap = cap;
    return true;
}

// The GPU's buffer of vertices grows too. It is the strips' cache, then a frame's own vertices (vb_side). Looked at once a frame,
// with no frame in flight, by what the frame says of itself:
//  - its own vertices (and indices) take more than half of their end of the buffer: that end is made twice the size, and again,
//    until they take half of it or less. It was a fixed 16 MB, and a frame past it was not drawn: the picture stood still;
//  - the cache was emptied for want of room before this frame, or strips found no room in it this frame (cache_short): a buffer
//    twice the size, up to 1 GB, is asked for (if the card has no room for it, it is not asked again), so that a track with
//    more in it does not have the cache emptied over and over. Not sooner: the demos at Draw Distance 200 take the cache to
//    4.2 million vertices of the 7.3 at 256 MB without its ever being emptied, and growing costs what an emptying costs;
//  - a frame's own vertices that fit no end of the buffer the card can give: the host's copy is drawn from, with no cache
//    (as with HP2_HOSTBUFFERS), which is slower and draws everything.
// The cache's place and size are what the frames are made for (NativeFrame::dyn_base), so a change of either costs the frame in
// hand and the one being made (they are not drawn, the picture stands for two frames) and empties the cache: the game's thread
// hears of both by g_native_epoch and native_vk_cache_vertices, as when the renderer is made anew. True: so it is now.
static bool vertices_grow(const NativeFrame &frame, VkDeviceSize own)
{
    static bool refused;
    VkDeviceSize side = g.vb_side, total = g.vb_total;
    while (side < own * 2 && side < vb_most() / 2) side *= 2;
    bool short_now = frame.cache_short != 0;
    while (!refused && total < vb_most() && (side > total / 2 || short_now)) {
        total *= 2;
        short_now = false;
    }
    if (total > g.vb_total) {
        VkBuffer made = VK_NULL_HANDLE;
        VkDeviceMemory made_mem = VK_NULL_HANDLE;
        for (; total > g.vb_total; total /= 2)
            if (make_buffer_in(made, nullptr, total, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | vb_read_usage(),
                               VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &made_mem))
                break;
        if (total > g.vb_total) {
            slot_wait_other();
            vkDestroyBuffer(g.dev, g.vb_dev, nullptr);
            vkFreeMemory(g.dev, g.vb_dev_mem, nullptr);
            g.vb_dev = made, g.vb_dev_mem = made_mem;
        } else {
            refused = true;
            fprintf(g_hle_log, "native: the vertex cache has %u of %u vertices in use (%u found no room this frame), and the GPU has no room for a larger buffer\n",
                    frame.cache_top, g.cache_verts, frame.cache_short);
        }
    }
    while (side > total / 2 && side > g.vb_side) side /= 2;
    if (own > side) {
        fprintf(g_hle_log, "native: a frame's own vertices are %llu KB, more than the GPU's buffer can take (%llu MB of %llu): drawn from the host's memory from now on, "
                           "without the cache\n", (unsigned long long)(own >> 10), (unsigned long long)(side >> 20), (unsigned long long)(total >> 20));
        slot_wait_other();
        vkDestroyBuffer(g.dev, g.vb_dev, nullptr);
        vkFreeMemory(g.dev, g.vb_dev_mem, nullptr);
        g.vb_dev = VK_NULL_HANDLE;
        g.vb_in_vram = false;
        return true;
    }
    if (total == g.vb_total && side == g.vb_side) return false;
    const uint32_t was = g.cache_verts;
    const VkDeviceSize was_total = g.vb_total, was_side = g.vb_side;
    vb_layout(total, side);
    fprintf(g_hle_log, "native: the GPU's buffer of vertices grows: %llu MB with %llu MB a frame's own (it was %llu and %llu), %u vertices cached (%u); the frame had "
                       "%llu KB of its own, the cache %u in use, %u without room\n", (unsigned long long)(total >> 20), (unsigned long long)(side >> 20),
            (unsigned long long)(was_total >> 20), (unsigned long long)(was_side >> 20), g.cache_verts, was, (unsigned long long)(own >> 10), frame.cache_top,
            frame.cache_short);
    return true;
}

// A texture's descriptor set. The pool made with the rest (g.pool) has room for kTexSets of them (4096); it was the only one,
// and nothing looked whether a set was had. Now a pool that is full is followed by another (written down for rebuild(), which
// takes the textures apart with the rest). False: no set. A texture can have two (VkTex::set, exact_set).
static bool texture_set(VkDescriptorSet &set, VkDescriptorPool &from)
{
    VkDescriptorSetAllocateInfo da = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    da.descriptorSetCount = 1;
    da.pSetLayouts = &g.set_layout;
    for (size_t i = 0; i <= g.tex_pools.size(); i++) {
        da.descriptorPool = i ? g.tex_pools[i - 1] : g.pool;
        if (vkAllocateDescriptorSets(g.dev, &da, &set) == VK_SUCCESS) {
            from = da.descriptorPool;
            return true;
        }
    }
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kTexSets};
    VkDescriptorPoolCreateInfo dp = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dp.maxSets = kTexSets;
    dp.poolSizeCount = 1;
    dp.pPoolSizes = &size;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    const bool tracked = g_tracking;
    g_tracking = true;
    const VkResult made = vkCreateDescriptorPool(g.dev, &dp, nullptr, &pool);
    g_tracking = tracked;
    if (made != VK_SUCCESS) return false;
    g.tex_pools.push_back(pool);
    fprintf(g_hle_log, "native: %zu textures on the GPU, more than the pools of their sets take: pool %zu of %u more\n", g.textures.size(), g.tex_pools.size() + 1,
            kTexSets);
    da.descriptorPool = pool;
    if (vkAllocateDescriptorSets(g.dev, &da, &set) != VK_SUCCESS) return false;
    from = pool;
    return true;
}

// ---- the textures in one array (BINDLESS; 2026-12-03, the user's "Делай 2 3 4", his choice of three from the list after the other
// ports) ---------------------------------------------------------------------------------------------------------------------------
// A run of merged draws (draw_target) went out in one call only while its draws had one texture: the texture's set was bound for
// the call. His log of 2026-12-02 (20:51, 1939 draws in the picture): 420 runs, 112 of them begun by another texture, and more by
// tex_mode and L, which are the texture's too. Now every set of one texture (set_layout: one image and its sampler, what bind_view
// writes) has a place in one array as well, the scene's shaders (bl_*, BINDLESS) take the texture from the array by its place, and
// a run's draws each have their own place, tex_mode's texture bits and L in their DrawData: draws of other textures go out in one
// call. The same image with the same sampler, the same numbers: the same picture.
// The array is written while a frame before still draws with it (two frames in flight, the pieces drawn again): update after bind
// and partially bound. A place let go (free_texture) is given again only three frames later. Its map is the renderer's thread's:
// written at bind_view and free_texture, read while draws are written (by the workers too), never both at once.
// HP2_BINDLESS=0: off, as before. Off by itself on D3D11 and where the device has not these.
static const int kTexHi = 0x01ff7f00;      // tex_mode's bits that are the texture's: the last level (8-14), the size (16-24)
static const int kTexQOne = 0x4000000;     // tex_mode: the draw's Q is 1 at every vertex (NativeDraw::q_one), its level K alone (native.frag)
// tex_mode (the port's own anisotropic filter, 2026-12-16, the user's «давай тогда сделаем свой AF»): the card's filter (32) with the
// setting's anisotropy made by native.frag (card_tex), not by the card's sampler. With anisotropyEnable Intel's driver takes every
// texel by its own anisotropic filter, the texels made bigger too (Mesa's anv/iris: MAPFILTER_ANISOTROPIC for a linear mag, EWA): with
// AF on, the road by the car went soft on the UHD 630 (his 23:05 run had AF 2 and AF 0). AF near (2026-12-16 00:20) took the sampler
// without the anisotropy only where a texel was a pixel or more both ways; his 0:09 run, "nothing fixed": the road by the car and ahead
// of it is squeezed along by the perspective (more than a texel a pixel along, a texel over 4-7 pixels across) and went by the card's
// anisotropic filter all the same. Now in every pixel of such a draw: the texture's footprint by the screen's derivatives, its long
// side and its short, N = min(ceil(long / short), the setting's) bilinear reads of texs_iso (the same image, its sampler without the
// anisotropy: the game's mag filter, linear between the levels) along the long side, at the level log2(long / N), as Vulkan's own
// description of the anisotropic filter has it; where a texel is a pixel or more both ways, N is 1 at level 0: the game's own filter.
// The same picture on every card. Bits 29-30: the setting's most reads, 2 << n. Only with the textures in one array (BINDLESS); the
// textures' own sets and D3D11's window keep the card's anisotropic sampler. HP2_OWNAF=0: off, the card's anisotropy as before.
// 2026-12-16 01:20 (the user's «делай сразу 1-3», after his 00:52 run: the scene 2.7-3.6 ms a screen of pixels against 1.5-1.7, at AF 2
// and AF 16 alike): the N reads in every pixel are gone. native.frag's card_tex takes the card's anisotropic read where its level is
// above 0 (the footprint's short side over 1.5 texels, or its long side over 1.5 times the most), the game's mag filter where a texel
// is a pixel or more both ways, and 2 or 4 reads along the long side only where it is squeezed along and bigger across (the road by
// the car): there the 00:41 filter's picture. The most stays in tex_mode, out of the variants' constants (variant_spec): a change of
// AF makes no variants and no pictures on the base shader while they are made.
static const int kTexOwnAf = 0x10000000;
static bool own_af_on()
{
    static const bool off = getenv("HP2_OWNAF") && atoi(getenv("HP2_OWNAF")) == 0;
    return !off && g.aniso && g.bindless && g.array_set;
}
// the setting's most reads in tex_mode's bits 29-30: 2 << n (2, 4, 8, 16)
static int own_af_bits()
{
    int n = 0;
    while (n < 3 && (2 << n) < g.aniso) n++;
    return n << 29;
}
static std::unordered_map<VkDescriptorSet, uint32_t> g_slot_of;
static std::vector<uint32_t> g_slot_free;
static std::vector<std::pair<uint32_t, uint32_t>> g_slot_later;     // let go: the place and the frame
static uint32_t g_slot_top;
static bool g_slot_full;

static uint32_t slot_of(VkDescriptorSet set)
{
    auto it = g_slot_of.find(set);
    return it != g_slot_of.end() ? it->second : 0;      // (none: place 0, the first set ever written; see slot_put)
}

static void slot_put(VkDescriptorSet set, VkImageView view, VkSampler sampler)
{
    if (!g.bindless || !g.array_set) return;
    uint32_t s;
    auto it = g_slot_of.find(set);
    if (it != g_slot_of.end()) {
        s = it->second;
    } else {
        if (!g_slot_free.empty()) {
            s = g_slot_free.back();
            g_slot_free.pop_back();
        } else if (g_slot_top < g.tex_slots) {
            s = g_slot_top++;
        } else {
            if (!g_slot_full) fprintf(g_hle_log, "native: the textures' array is full (%u places): a texture past them is drawn wrong\n", g.tex_slots);
            g_slot_full = true;
            return;
        }
        g_slot_of[set] = s;
    }
    // binding 1: the same with the sampler's twin without the anisotropy (the own AF's reads; a sampler of none, the same sampler)
    VkSampler twin = sampler;
    for (int i = 0; i < 32; i++)
        if (g.sampler[i] == sampler) twin = g.iso_sampler[i];
    const VkDescriptorImageInfo di[2] = {{sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, {twin, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    for (int k = 0; k < 2; k++) {
        w[k].dstSet = g.array_set;
        w[k].dstBinding = (uint32_t)k;
        w[k].dstArrayElement = s;
        w[k].descriptorCount = 1;
        w[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[k].pImageInfo = &di[k];
    }
    vkUpdateDescriptorSets(g.dev, 2, w, 0, nullptr);
}

static void slot_drop(VkDescriptorSet set)
{
    auto it = g_slot_of.find(set);
    if (it == g_slot_of.end()) return;
    g_slot_later.push_back({it->second, g.frame});
    g_slot_of.erase(it);
}

// at a frame's start: the places let go three frames ago and more can be given again
static void slots_recycle()
{
    size_t k = 0;
    for (auto &l : g_slot_later)
        if (g.frame - l.second >= 3) g_slot_free.push_back(l.first);
        else g_slot_later[k++] = l;
    g_slot_later.resize(k);
}

static void bind_view(VkDescriptorSet set, VkImageView view, VkSampler sampler)
{
    VkDescriptorImageInfo di = {sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &di;
    vkUpdateDescriptorSets(g.dev, 1, &w, 0, nullptr);
    slot_put(set, view, sampler);
}

static void image_barrier(VkImage img, uint32_t base, uint32_t levels, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst,
                          VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage, uint32_t layer = 0, uint32_t layers = 1)
{
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src;
    b.dstAccessMask = dst;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, base, levels, layer, layers};
    vkCmdPipelineBarrier(g.cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

// a picture's passes, barriers made and left out, copies of the picture and of the depth (the log's line under "gpu by part")
static uint64_t g_graph_passes, g_graph_bar, g_graph_left, g_graph_copy, g_graph_depth;
// ---- Stage D (2026-12-15, the user's plan of the day, his "Да, в Д"): the effects after the scene -----------------------------------
// His UHD 630 at 1080p (his runs of 20:41 and 21:52): "other effects" 3.1-3.5 ms of a race frame of 18-24, the fog 1.0, a copy of the
// picture a frame. In a race those are the game's depth of field (eAttachDepthOfField, FX_DOF) in every frame and its fog (FX_FOG),
// one after the other at the same place of the frame. Three changes, each with its switch:
//  1. HP2_FXSKIP=0 off: the fog and the depth of field leave alone the pixels they would not change (native_post.frag, bit 16 of the
//     mode): a pixel in focus (its blur's weight 0) takes none of the blur's nine reads of the picture, a pixel with no fog is not
//     blended, and the darkening fog's (its blend dst * As) those at full alpha. The same values land: the blend of a weight 0
//     (src 0 + dst * (1 - 0)) or 1 (dst * 1) is the pixel as it was.
//  2. HP2_DOFLEVELS=0 off: the depth of field reads its copy of the picture at the level that is one GS pixel a texel (lod log2 of
//     the picture's height / 448: 1.27 at 1080p) and never its first level, nor those past the next one. Where that level is 1 or
//     more, the copy is made of those levels alone (copy_scene_low): the first of them straight from the picture by the same linear
//     blit that made it from the full-size copy (the same texels: that copy was the picture's own, by nearest), so no full-size copy
//     is written and read back. Not on Direct3D 11 (its blits), nor at a picture under 896 rows (it reads the first level there).
//  3. HP2_FXCHAIN=0 off: effects one after another at the same draw (the fog, then the depth of field; on a split screen each view's)
//     go in one stop of the scene's pass: it ends once, the depth is turned to be read once and back once, and no empty pass of the
//     scene is begun and ended between them. Not with multisampling (each effect goes back into the samples).
static bool fx_switch_on(const char *name)  // on unless NAME=0
{
    const char *e = getenv(name);
    return !(e && atoi(e) == 0);
}
static const bool g_fx_skip = fx_switch_on("HP2_FXSKIP"), g_dof_levels = fx_switch_on("HP2_DOFLEVELS"), g_fx_chain = fx_switch_on("HP2_FXCHAIN");
static uint64_t g_fxd_low, g_fxd_whole, g_fxd_skip, g_fxd_joined;      // a picture's: the 10 s line's (draw_fx, the cuts' loop)
static bool g_fxd_in, g_fxd_keep;           // draw_fx: the depth already turned to be read (3.); left so for the next effect
// between two passes: everything written so far is there for whatever comes next
static void all_barrier()
{
    g_graph_bar++;
    VkMemoryBarrier b = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                      VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
}

// The passes' own dependencies (kDeps, on every pass of the picture's, the mirror's, the reflections' and the effects': all but
// the window's and the trail's) make each pass wait for all that came before it, and all that comes after it wait for it, with
// everything written made seen. A barrier of all right after such a pass's end, or right before such a pass's beginning with
// only changes of layout between (they carry their own waits), waited for what that dependency waits for already: a second wait
// for the same, some 30 a picture. Left out since 2026-12-11 (the renderer plan's stage 1, the user's "давай все три сразу одной
// сборкой"); the changes of layout stay as they were. HP2_GRAPH=0, or HP2_NODEPS (passes with no dependencies): made as before.
static const bool g_graph = !(getenv("HP2_GRAPH") && atoi(getenv("HP2_GRAPH")) == 0) && !getenv("HP2_NODEPS");
static void pass_barrier()
{
    if (!g_graph) {
        all_barrier();
        return;
    }
    g_graph_left++;
}

static void depth_barrier(VkImageLayout from, VkImageLayout to)
{
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    // the copies of copy_depth_rects read it too
    b.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    b.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT |
                      VK_ACCESS_TRANSFER_READ_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = g.depth;
    b.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}

// Replaced textures, destroyed once the frame that could still name them is done: an upload records copies into its image, and a second
// upload of the same texture in that frame would otherwise destroy an image the frame's commands are about to write.
static std::vector<VkTex *> g_dead_textures;

static void page_give(TexPage *pg, uint32_t layer);
static void shared_destroy(SharedImg &s)
{
    vkDestroyImageView(g.dev, s.view, nullptr);
    vkDestroyImage(g.dev, s.image, nullptr);
    vkFreeMemory(g.dev, s.mem, nullptr);
}
static void free_texture(VkTex *t)
{
    if (t->single) {
        vkFreeDescriptorSets(g.dev, t->single_pool, 1, &t->single_set);
        vkDestroyImageView(g.dev, t->single_view, nullptr);
        vkDestroyImage(g.dev, t->single, nullptr);
        vkFreeMemory(g.dev, t->single_mem, nullptr);
    }
    if (t->page) {                          // the page's sets and image stay; its layer is given again later
        page_give(t->page, t->layer);
    } else {
        slot_drop(t->set);
        if (t->exact_pool) slot_drop(t->exact_set);
        vkFreeDescriptorSets(g.dev, t->pool, 1, &t->set);
        if (t->exact_pool) vkFreeDescriptorSets(g.dev, t->exact_pool, 1, &t->exact_set);
        if (t->sh) {                        // (build 49) the image is the shared one's: it stays, idle from now if this was the last
            if (--t->sh->refs <= 0) t->sh->refs = 0, t->sh->idle_since = g.frame;
        } else {
            vkDestroyImageView(g.dev, t->view, nullptr);
            vkDestroyImage(g.dev, t->image, nullptr);
            vkFreeMemory(g.dev, t->mem, nullptr);
        }
    }
    if (t->owner) {                         // let go: the game's thread decodes it again when it is next asked for
        std::lock_guard<std::mutex> hold(g_native_tex_mutex);
        t->owner->vk = nullptr;
        t->owner->loaded = false;
    }
    delete t;
}

// ---- the pages (g_texarr): D3D11's textures by size -------------------------------------------------------------------------------
// A page is one image of a size, a number of levels and as many layers as about 8 MB holds (2 to 64); a texture takes a free
// layer of a page of its own size and levels, or a new page. A layer let go is taken again three frames later (two frames in
// flight, as the textures in one array's places). A page's set for a sampler (its view of every layer) is made when first asked
// for, and the textures' set and exact_set are those. Pages stay until the renderer is taken apart (rebuild).
struct TexPage {
    VkImage image;
    VkDeviceMemory mem;
    VkImageView view;                       // every layer, as a 2D array
    int w, h;
    uint32_t levels, layers;
    std::vector<uint32_t> free;             // layers to take
    std::vector<std::pair<uint32_t, uint32_t>> later;    // let go: the layer and the frame
    std::vector<std::pair<VkSampler, std::pair<VkDescriptorSet, VkDescriptorPool>>> sets;
};
static std::vector<TexPage *> g_pages;

static void page_give(TexPage *pg, uint32_t layer) { pg->later.push_back({layer, g.frame}); }

static VkDescriptorSet page_set(TexPage *pg, VkSampler smp)
{
    for (auto &s : pg->sets)
        if (s.first == smp) return s.second.first;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (!texture_set(set, pool)) return VK_NULL_HANDLE;
    bind_view(set, pg->view, smp);
    pg->sets.push_back({smp, {set, pool}});
    return set;
}

// a free layer of a page of this size and levels (a new page if none has one); false: no page could be made
static bool page_take(int w, int h, uint32_t levels, TexPage *&out, uint32_t &layer)
{
    for (TexPage *pg : g_pages) {
        if (pg->w != w || pg->h != h || pg->levels != levels) continue;
        size_t k = 0;
        for (auto &l : pg->later)
            if (g.frame - l.second >= 3) pg->free.push_back(l.first);
            else pg->later[k++] = l;
        pg->later.resize(k);
        if (pg->free.empty()) continue;
        out = pg;
        layer = pg->free.back();
        pg->free.pop_back();
        return true;
    }
    VkDeviceSize bytes = 0;
    for (uint32_t l = 0; l < levels; l++) bytes += (VkDeviceSize)std::max(w >> l, 1) * std::max(h >> l, 1) * 4;
    const uint32_t layers = (uint32_t)std::min<VkDeviceSize>(64, std::max<VkDeviceSize>(2, (8u << 20) / std::max<VkDeviceSize>(bytes, 1)));
    TexPage *pg = new TexPage();
    pg->w = w, pg->h = h, pg->levels = levels, pg->layers = layers;
    VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R8G8B8A8_UNORM;
    ii.extent = {(uint32_t)w, (uint32_t)h, 1};
    ii.mipLevels = levels;
    ii.arrayLayers = layers;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (vkCreateImage(g.dev, &ii, nullptr, &pg->image)) {
        delete pg;
        return false;
    }
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(g.dev, pg->image, &r);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = r.size;
    ai.memoryTypeIndex = mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = pg->image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vi.format = VK_FORMAT_R8G8B8A8_UNORM;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers};
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g.dev, &ai, nullptr, &pg->mem) || vkBindImageMemory(g.dev, pg->image, pg->mem, 0) ||
        vkCreateImageView(g.dev, &vi, nullptr, &pg->view)) {
        if (pg->mem) vkFreeMemory(g.dev, pg->mem, nullptr);
        vkDestroyImage(g.dev, pg->image, nullptr);
        delete pg;
        return false;
    }
    // every layer readable from the start (the array's view reads them all, written or not)
    image_barrier(pg->image, 0, levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, VK_ACCESS_SHADER_READ_BIT,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, layers);
    for (uint32_t l = layers; l-- > 1;) pg->free.push_back(l);
    g_pages.push_back(pg);
    out = pg;
    layer = 0;
    return true;
}

// the renderer taken apart (rebuild): the textures are gone already
static void pages_free_all()
{
    for (TexPage *pg : g_pages) {
        for (auto &s : pg->sets) vkFreeDescriptorSets(g.dev, s.second.second, 1, &s.second.first);
        vkDestroyImageView(g.dev, pg->view, nullptr);
        vkDestroyImage(g.dev, pg->image, nullptr);
        vkFreeMemory(g.dev, pg->mem, nullptr);
        delete pg;
    }
    g_pages.clear();
}

// A texture's set for what reads it as one 2D image (the shadow map's casters, the shadow decals): its own; a page's texture,
// a copy of its layer into an image of its own, made now (D3D11 only, where the copy may be recorded inside a render pass: the
// layer plays it as a copy there). Null: none could be made.
static VkDescriptorSet plain_set(VkTex *t)
{
    if (!t->page) return t->set;
    if (t->single_set) return t->single_set;
    const uint32_t levels = t->page->levels;
    VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R8G8B8A8_UNORM;
    ii.extent = {(uint32_t)t->w, (uint32_t)t->h, 1};
    ii.mipLevels = levels;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (vkCreateImage(g.dev, &ii, nullptr, &t->single)) {
        t->single = VK_NULL_HANDLE;
        return VK_NULL_HANDLE;
    }
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(g.dev, t->single, &r);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = r.size;
    ai.memoryTypeIndex = mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = t->single;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = VK_FORMAT_R8G8B8A8_UNORM;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g.dev, &ai, nullptr, &t->single_mem) || vkBindImageMemory(g.dev, t->single, t->single_mem, 0) ||
        vkCreateImageView(g.dev, &vi, nullptr, &t->single_view) || !texture_set(t->single_set, t->single_pool)) {
        if (t->single_view) vkDestroyImageView(g.dev, t->single_view, nullptr);
        if (t->single_mem) vkFreeMemory(g.dev, t->single_mem, nullptr);
        vkDestroyImage(g.dev, t->single, nullptr);
        t->single = VK_NULL_HANDLE, t->single_view = VK_NULL_HANDLE, t->single_mem = VK_NULL_HANDLE, t->single_set = VK_NULL_HANDLE;
        return VK_NULL_HANDLE;
    }
    bind_view(t->single_set, t->single_view, t->smp);
    image_barrier(t->single, 0, levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    image_barrier(t->page->image, 0, levels, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
                  VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, t->layer, 1);
    for (uint32_t l = 0; l < levels; l++) {
        VkImageCopy c = {};
        c.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, t->layer, 1};
        c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
        c.extent = {(uint32_t)std::max(t->w >> l, 1), (uint32_t)std::max(t->h >> l, 1), 1};
        vkCmdCopyImage(g.cmd, t->page->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t->single, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    }
    image_barrier(t->page->image, 0, levels, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, t->layer, 1);
    image_barrier(t->single, 0, levels, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    return t->single_set;
}

// The levels the game does not have, down to one texel, for the setting's anisotropic filter. Most of the world's textures come with one
// level (the grass, the walls, the cars' skins) or a few: the GS takes them at level 0 however far they are. The GPU's filter needs every
// level, or it has nothing to filter with and the texture only shimmers the more for it. Each new level is the one above it halved.
// A cut-out (a fence, leaves: alpha either side of the alpha test's 0x30, little in between) keeps the share of its texels that pass the
// test, as the base has it, or its thin parts would average away with distance; its colours are averaged by alpha, so that what is cut out
// does not darken the edges.
static void more_levels(NativeTexUpload &tex)
{
    const int have = tex.levels;
    int full = 1;
    while ((std::max(tex.w, tex.h) >> full) > 0) full++;
    if (have >= full || tex.w <= 0 || tex.h <= 0) return;
    size_t texels = 0;
    for (int l = 0; l < have; l++) texels += (size_t)std::max(tex.w >> l, 1) * std::max(tex.h >> l, 1);
    size_t all = 0;
    for (int l = 0; l < full; l++) all += (size_t)std::max(tex.w >> l, 1) * std::max(tex.h >> l, 1);
    if (tex.px.size() == all) {             // made already, by an upload that found no room that frame
        tex.gpu_levels = full;
        return;
    }
    if (tex.px.size() != texels) return;    // not laid out as its levels say: left as it is
    const size_t base_n = (size_t)tex.w * tex.h;
    size_t low = 0, high = 0, pass = 0;
    for (size_t i = 0; i < base_n; i++) {
        const uint32_t a = tex.px[i] >> 24;
        low += a <= 48;
        high += a >= 96;
        pass += a > 48;
    }
    const bool cutout = low * 50 >= base_n && high * 50 >= base_n && (low + high) * 100 >= base_n * 85;
    const double coverage = (double)pass / (double)base_n;
    size_t from = texels - (size_t)std::max(tex.w >> (have - 1), 1) * std::max(tex.h >> (have - 1), 1);
    for (int l = have; l < full; l++) {
        const int sw = std::max(tex.w >> (l - 1), 1), sh = std::max(tex.h >> (l - 1), 1), dw = std::max(tex.w >> l, 1), dh = std::max(tex.h >> l, 1);
        const size_t to = tex.px.size();
        tex.px.resize(to + (size_t)dw * dh);
        const uint32_t *src = tex.px.data() + from;
        uint32_t *dst = tex.px.data() + to;
        for (int y = 0; y < dh; y++)
            for (int x = 0; x < dw; x++) {
                const int x0 = std::min(x * 2, sw - 1), x1 = std::min(x * 2 + 1, sw - 1), y0 = std::min(y * 2, sh - 1), y1 = std::min(y * 2 + 1, sh - 1);
                const uint32_t p[4] = {src[(size_t)y0 * sw + x0], src[(size_t)y0 * sw + x1], src[(size_t)y1 * sw + x0], src[(size_t)y1 * sw + x1]};
                uint32_t c[3] = {}, a = 0, plain[3] = {};
                for (uint32_t t : p) {
                    const uint32_t ta = t >> 24;
                    a += ta;
                    for (int k = 0; k < 3; k++) {
                        c[k] += (t >> (8 * k) & 255) * ta;
                        plain[k] += t >> (8 * k) & 255;
                    }
                }
                uint32_t out = ((a + 2) / 4) << 24;
                for (int k = 0; k < 3; k++) out |= (cutout && a ? (c[k] + a / 2) / a : (plain[k] + 2) / 4) << (8 * k);
                dst[(size_t)y * dw + x] = out;
            }
        if (cutout) {
            // the alpha's scale at which as many texels pass as in the base
            const size_t n = (size_t)dw * dh;
            double lo = 0.25, hi = 8.0;
            for (int step = 0; step < 12; step++) {
                const double s = (lo + hi) / 2;
                size_t ok = 0;
                for (size_t i = 0; i < n; i++) ok += (double)(dst[i] >> 24) * s > 48.0;
                if ((double)ok / (double)n > coverage) hi = s; else lo = s;
            }
            const double s = (lo + hi) / 2;
            for (size_t i = 0; i < n; i++) {
                const uint32_t a = (uint32_t)std::min((double)(dst[i] >> 24) * s + 0.5, 255.0);
                dst[i] = (dst[i] & 0xFFFFFFu) | a << 24;
            }
        }
        from = to;
    }
    tex.gpu_levels = full;
}

// a decoded texture into the GPU, with the game's own levels; with the setting's anisotropic filter, the rest of them made here (more_levels)
// False: no room in this frame's staging, the next frame's then.
static bool upload_texture(NativeTexUpload &tex, VkDeviceSize &at)
{
    // not for a texture that changes every few frames (a movie's, a screen's): it is 2D, and its levels would be made each time
    VkTex *const was = (VkTex *)tex.tex->vk;
    const bool often = was && g.frame - was->born < 120;
    tex.gpu_levels = tex.levels;
    if (g.smooth && !often && !tex.shared) more_levels(tex);
    // (build 49) a larger picture that does not change: its image on the GPU if there is one, else made and kept (SharedImg)
    SharedImg *sh = nullptr;
    if (tex.shared && !g_texarr) {
        auto it = g_shared.find(tex.shared.get());
        if (it != g_shared.end() && it->second.w == tex.w && it->second.h == tex.h && it->second.levels == (uint32_t)tex.gpu_levels) sh = &it->second;
    }
    const std::vector<uint32_t> &src = tex.shared ? *tex.shared : tex.px;
    VkDeviceSize bytes = sh ? 0 : (VkDeviceSize)src.size() * 4;
    if (bytes > g.staging_cap) {            // larger than all of the staging: that grows before the next frame's uploads (draw_frame)
        if (bytes > kStagingMost || (g.staging_refused && bytes >= g.staging_refused)) return true;     // never fits: it stays as it is
        if (bytes > g.staging_want) g.staging_want = bytes;
        return false;
    }
    if (at + bytes > g.staging_cap) return false;
    g_tex_gen++;                            // what the draws find of their textures changes: the frame's pieces are written again
    if (was) {
        g.textures.erase(std::find(g.textures.begin(), g.textures.end(), was));
        was->owner = nullptr;               // replaced, not let go: the game's thread goes on counting it as loaded
        g_dead_textures.push_back(was);     // destroyed when the last frame's and this frame's commands are done (free_dead_textures)
        tex.tex->vk = nullptr;
    }
    uint32_t levels = (uint32_t)tex.gpu_levels;
    VkTex *t = new VkTex();
    static uint64_t serials;
    t->serial = ++serials;
    const VkSampler smp = g.sampler[(tex.repeat_s ? 1 : 0) | (tex.repeat_t ? 2 : 0) | (tex.mag_linear ? 4 : 0) | (tex.min_linear || g.smooth ? 8 : 0) |
                                    (tex.mip_linear || g.smooth ? 16 : 0)];
    const VkSampler exact = g.exact_sampler[(tex.repeat_s ? 1 : 0) | (tex.repeat_t ? 2 : 0) | (tex.mag_linear ? 4 : 0) | (tex.min_linear ? 8 : 0) |
                                            (tex.mip_linear && tex.levels > 1 ? 16 : 0)];
    t->smp = smp;
    // D3D11's pages: a layer of the page of its size (the window's draws read the page's array; plain_set for the others)
    if (g_texarr && page_take(tex.w, tex.h, levels, t->page, t->layer)) {
        t->image = t->page->image;
        t->set = page_set(t->page, smp);
        t->exact_set = g.smooth ? page_set(t->page, exact) : t->set;
        if (!t->set) {
            page_give(t->page, t->layer);
            delete t;
            return true;
        }
    }
    if (!t->page) {
    if (sh) {                               // (build 49) the shared image: only its sets are this texture's own
        t->image = sh->image;
        t->view = sh->view;
        t->mem = VK_NULL_HANDLE;
    } else {
    VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R8G8B8A8_UNORM;
    ii.extent = {(uint32_t)tex.w, (uint32_t)tex.h, 1};
    ii.mipLevels = levels;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    vkCreateImage(g.dev, &ii, nullptr, &t->image);
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(g.dev, t->image, &r);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = r.size;
    ai.memoryTypeIndex = mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vkAllocateMemory(g.dev, &ai, nullptr, &t->mem);
    vkBindImageMemory(g.dev, t->image, t->mem, 0);
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = t->image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = VK_FORMAT_R8G8B8A8_UNORM;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    vkCreateImageView(g.dev, &vi, nullptr, &t->view);
    }
    if (!texture_set(t->set, t->pool)) {    // no set for it and no pool for another: left without a picture
        static int told;
        if (told++ < 5) fprintf(g_hle_log, "native: no descriptor set for a texture (%zu of them on the GPU)\n", g.textures.size());
        if (!sh) {
            vkDestroyImageView(g.dev, t->view, nullptr);
            vkDestroyImage(g.dev, t->image, nullptr);
            vkFreeMemory(g.dev, t->mem, nullptr);
        }
        delete t;
        return true;
    }
    // The sampler is the GPU's filter's (a draw with tex_mode's bit 32); the GS's own sampling fetches texels and does not ask it. With the
    // setting's anisotropic filter every texture is taken linear between texels and levels when small: "nearest, mip linear", which most of
    // the world's textures have, is the GS's way of saving time, and it is what kept the filter off them.
    bind_view(t->set, t->view, smp);
    // native.frag's sample_card: the GS's filter. With one level of the game's (the GS takes no other) none between levels: the
    // levels made here for Maximum detail are not to come into it
    t->exact_set = t->set;
    if (g.smooth) {
        t->exact_set = VK_NULL_HANDLE;
        if (texture_set(t->exact_set, t->exact_pool))
            bind_view(t->exact_set, t->view, exact);
        else
            t->exact_set = VK_NULL_HANDLE, t->exact_pool = VK_NULL_HANDLE;
    }
    }
    t->born = g.frame;
    t->w = tex.w, t->h = tex.h;

    if (sh) {                               // (build 49) its pixels are on the GPU already
        sh->refs++;
        t->sh = sh;
        g_shared_taken++;
        g_shared_mb_saved += sh->bytes;
        t->owner = tex.tex;
        t->used = g.frame;
        tex.tex->vk = t;
        g.textures.push_back(t);
        return true;
    }
    if (tex.shared && !t->page) {           // the first: kept as the shared one (its pixels with it, for the key)
        SharedImg &n = g_shared[tex.shared.get()];
        n = {tex.shared, t->image, t->view, t->mem, tex.w, tex.h, levels, 1, g.frame, bytes};
        t->sh = &n;
        g_shared_made++;
    }
    memcpy((char *)g.staging_map + at, src.data(), (size_t)bytes);
    // (a page's layer: its old contents go, the other layers stay readable)
    image_barrier(t->image, 0, levels, t->page ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  t->page ? VK_ACCESS_SHADER_READ_BIT : 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                  t->page ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, t->layer, 1);
    // the game's own levels: they are not a filter of the base
    VkDeviceSize place = at;
    for (uint32_t l = 0; l < levels; l++) {
        VkBufferImageCopy c = {};
        c.bufferOffset = place;
        c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, t->layer, 1};
        c.imageExtent = {(uint32_t)std::max(tex.w >> l, 1), (uint32_t)std::max(tex.h >> l, 1), 1};
        vkCmdCopyBufferToImage(g.cmd, g.staging, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        place += (VkDeviceSize)c.imageExtent.width * c.imageExtent.height * 4;
    }
    at += bytes;
    image_barrier(t->image, 0, levels, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, t->layer, 1);
    t->owner = tex.tex;
    t->used = g.frame;
    tex.tex->vk = t;
    g.textures.push_back(t);
    return true;
}

// with no frame of the GPU's in flight: after the wait for the last one, before this one's uploads
// With two frames in flight (g_two) a texture let go while the frame before was being made may be in that frame, still on the
// card: those go a frame later, once its fence is through. all: the device is idle (rebuild)
static std::vector<VkTex *> g_dead_older;
static void free_dead_textures(bool all = false)
{
    for (VkTex *t : g_dead_older) free_texture(t);
    g_dead_older.clear();
    if (g_two && !all) {
        g_dead_older.swap(g_dead_textures);
        return;
    }
    for (VkTex *t : g_dead_textures) free_texture(t);
    g_dead_textures.clear();
}

static bool make_image(VkImage &img, VkImageView &view, VkFormat fmt, VkImageUsageFlags usage, VkImageAspectFlags aspect, int iw = 0, int ih = 0, uint32_t levels = 1,
                       VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT)
{
    VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = fmt;
    ii.extent = {(uint32_t)(iw ? iw : W), (uint32_t)(ih ? ih : H), 1};
    ii.mipLevels = levels;
    ii.arrayLayers = 1;
    ii.samples = samples;
    ii.usage = usage;
    if (vkCreateImage(g.dev, &ii, nullptr, &img)) return false;
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(g.dev, img, &r);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = r.size;
    ai.memoryTypeIndex = mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkDeviceMemory m;
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g.dev, &ai, nullptr, &m) || vkBindImageMemory(g.dev, img, m, 0))
        return false;
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = fmt;
    vi.subresourceRange = {aspect, 0, levels, 0, 1};
    return vkCreateImageView(g.dev, &vi, nullptr, &view) == VK_SUCCESS;
}

static VkShaderModule shader(const uint32_t *code, size_t bytes)
{
    VkShaderModuleCreateInfo si = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    si.codeSize = bytes;
    si.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(g.dev, &si, nullptr, &m);
    return m;
}

static bool setup_resources();
static bool g_stats_query;                  // the device counts the fragment shader's runs (HP2_DRAWPROF)
static bool g_smoke_query;                  // and the smoke's, for the line (parts_frame)
static void end_pass(VkCommandBuffer cmd);  // vkCmdEndRenderPass, the smoke's open query ended first (smoke_query)

static bool slots_make();                  // the second frame's set (g_two)
static bool g_pull_on;                      // S2: made for it: the light set's binding 2, the twins (g.pull), the pass
static bool g_pull_twins_ok;                // the twins of the objects' passes' other pipelines (g.pull_alpha, g_sun_pull) were made
static void pull_decide();                  // what the device can do of it, before the light set's layout
static bool pull_make();                    // and its pass, after the textures' array
static void rec_make();                    // the pieces' pools ("written once")
static void cat_make();                    // the scene's catalog ("the scene's catalog")
static struct {
    VkDescriptorSet set;
    VkBuffer vb;
} g_obj_cat_vb[2];                          // the catalog's sets' binding 2 (PULL's vertices), as written
static void obj_make();                    // the world's objects by the card ("the world's objects by the card")

// setup_resources, and the pipelines it asked for (pipes_begin, pipes_end above)
static bool make_resources()
{
    const double t0 = pipe_clock();
    pipes_begin();
    const bool made = pipes_end(setup_resources() && slots_make());
    rec_make();                             // the pieces' pools ("written once")
    cat_make();                             // the scene's catalog: its sets (and its buffer, once)
    obj_make();                             // the world's objects by the card: its pass and set (and its buffers, once)
    fprintf(g_hle_log, "native: the renderer's own things made in %.0f ms\n", pipe_clock() - t0);
    return made;
}

#ifndef _WIN32
// The window's surface on Android: on the app's ANativeWindow (SDL's), which goes while the app is behind another and comes back as
// another one (window_surface_lost; make_swapchain makes the surface again then)
static bool make_android_surface()
{
    auto make = (PFN_vkCreateAndroidSurfaceKHR)gipa(g.instance, "vkCreateAndroidSurfaceKHR");
    VkAndroidSurfaceCreateInfoKHR ci = {VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    for (int tries = 0; tries < 200 && !(ci.window = (ANativeWindow *)window_handle()); tries++) Sleep(10);     // (2 s at most)
    if (!make || !ci.window || make(g.instance, &ci, nullptr, &g.surface)) {
        g.surface = VK_NULL_HANDLE;
        return false;
    }
    return true;
}
#endif

static bool setup()
{
#ifdef _WIN32
    if (g_d3d11) gipa = vk_d3d11_gipa();
    else {
        HMODULE lib = LoadLibraryA("vulkan-1.dll");
        if (!lib) return false;
        gipa = (PFN_vkGetInstanceProcAddr)(void *)GetProcAddress(lib, "vkGetInstanceProcAddr");
    }
#else
    void *lib = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!lib) lib = dlopen("libvulkan.so", RTLD_NOW);
    if (!lib) return false;
    gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
#endif
    if (!gipa) return false;
    vkCreateInstance = (PFN_vkCreateInstance)gipa(nullptr, "vkCreateInstance");
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    // 1.2 is what the depth's resolve needs; a GPU below it runs without multisampling. Asked as high as the loader goes (a loader of
    // 1.0 refuses an instance of more: Android's oldest), at most hp2.ini's vk_max (10, 11, 12), which the device's version is cut to
    // as well below: the renderer's paths for that Vulkan, on any card
    {
#ifdef _WIN32
        uint32_t loader = VK_API_VERSION_1_2;   // (as it always was: Windows' loaders have it, and the D3D11 renderer's table answers no query)
#else
        uint32_t loader = VK_API_VERSION_1_0;
        if (auto ver = (PFN_vkEnumerateInstanceVersion)gipa(nullptr, "vkEnumerateInstanceVersion")) ver(&loader);
#endif
        const uint32_t cap = g_cfg.vk_max >= 12 ? VK_API_VERSION_1_2 : g_cfg.vk_max == 11 ? VK_API_VERSION_1_1 : VK_API_VERSION_1_0;
        g_vk_instance_version = std::min(std::min(loader, cap), (uint32_t)VK_API_VERSION_1_2);
    }
    app.apiVersion = g_vk_instance_version;
    VkInstanceCreateInfo ci = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &app;
    // VK_KHR_get_surface_capabilities2 where the loader has it: what VK_EXT_full_screen_exclusive asks for (make_swapchain)
    bool caps2 = false, spaces = false;
    if (auto list = (PFN_vkEnumerateInstanceExtensionProperties)gipa(nullptr, "vkEnumerateInstanceExtensionProperties")) {
        uint32_t en = 0;
        list(nullptr, &en, nullptr);
        std::vector<VkExtensionProperties> ext(en);
        if (en) list(nullptr, &en, ext.data());
        for (uint32_t i = 0; i < en; i++) {
            if (!strcmp(ext[i].extensionName, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME)) caps2 = true;
            if (!strcmp(ext[i].extensionName, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME)) spaces = true;
        }
    }
    // and VK_EXT_swapchain_colorspace where it is there: the HDR colour spaces of the window (HDR, make_swapchain)
#ifdef _WIN32
    std::vector<const char *> instance_extensions = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
#else
    std::vector<const char *> instance_extensions = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
#endif
    if (caps2) instance_extensions.push_back(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
    if (spaces) instance_extensions.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
    ci.enabledExtensionCount = (uint32_t)instance_extensions.size();
    ci.ppEnabledExtensionNames = instance_extensions.data();
    VkInstance inst;
    if (!vkCreateInstance || vkCreateInstance(&ci, nullptr, &inst)) return false;
    g.instance = inst;
#define NV_LOAD_I(name) name = (PFN_##name)gipa(inst, #name);
    NV_INSTANCE(NV_LOAD_I)
#ifdef _WIN32
    auto make_surface = (PFN_vkCreateWin32SurfaceKHR)gipa(inst, "vkCreateWin32SurfaceKHR");
    VkWin32SurfaceCreateInfoKHR surf = {VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    surf.hinstance = GetModuleHandleA(nullptr);
    surf.hwnd = (HWND)window_handle();
    if (!surf.hwnd || !make_surface || make_surface(inst, &surf, nullptr, &g.surface)) return false;
#else
    if (!make_android_surface()) return false;
#endif
    // The GPU: the first that can show on the window, the discrete ones before the others. One that cannot (a second card with no screen of
    // its own, on some systems) is passed over, not taken and then given up on.
    uint32_t n = 8;
    VkPhysicalDevice pd[8], phys = VK_NULL_HANDLE;
    vkEnumeratePhysicalDevices(inst, &n, pd);
    uint32_t family = UINT32_MAX;
    // The player's own choice first (Options > Graphics > Resolution > Select GPU; hp2.ini's gpu, by name; the user, 2026-11-17), if it is
    // there and can show on the window. And the names of all of them, for that menu.
    {
        std::vector<std::string> names;
        for (uint32_t i = 0; i < n; i++) {
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(pd[i], &p);
            if (std::find(names.begin(), names.end(), std::string(p.deviceName)) == names.end()) names.push_back(p.deviceName);
            if (phys || !g_cfg.gpu[0] || strcmp(p.deviceName, g_cfg.gpu)) continue;
            uint32_t qn = 16;
            VkQueueFamilyProperties qp[16];
            vkGetPhysicalDeviceQueueFamilyProperties(pd[i], &qn, qp);
            for (uint32_t q = 0; q < qn && !phys; q++) {
                VkBool32 shows = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(pd[i], q, g.surface, &shows);
                if ((qp[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) && shows) phys = pd[i], family = q;
            }
            if (!phys) fprintf(g_hle_log, "native: %s, the card chosen, cannot show on the window: another is taken\n", p.deviceName);
        }
        if (g_cfg.gpu[0] && !phys) fprintf(g_hle_log, "native: the card chosen (%s) is not there or cannot be used: the game chooses\n", g_cfg.gpu);
        std::lock_guard<std::mutex> hold(g_gpu_mutex);
        g_gpu_names = names;
    }
    for (int want_discrete = 1; want_discrete >= 0 && !phys; want_discrete--)
        for (uint32_t i = 0; i < n && !phys; i++) {
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(pd[i], &p);
            if ((p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) != (want_discrete == 1)) continue;
            uint32_t qn = 16;
            VkQueueFamilyProperties qp[16];
            vkGetPhysicalDeviceQueueFamilyProperties(pd[i], &qn, qp);
            for (uint32_t q = 0; q < qn && !phys; q++) {
                VkBool32 shows = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(pd[i], q, g.surface, &shows);
                if ((qp[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) && shows) phys = pd[i], family = q;
            }
            if (!phys) fprintf(g_hle_log, "native: %s cannot show on the window, passed over\n", p.deviceName);
        }
    if (!phys) return false;
    g.phys = phys;
    {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(phys, &p);
        std::lock_guard<std::mutex> hold(g_gpu_mutex);
        g_gpu_now = p.deviceName;
    }
    vkGetPhysicalDeviceMemoryProperties(phys, &g.mem);
    bool exclusive_ext = false, count_ext = false, dx_ext = false, perf_ext = false, exec_ext = false, dix_ext = false;
    {
        uint32_t en = 0;
        vkEnumerateDeviceExtensionProperties(phys, nullptr, &en, nullptr);
        std::vector<VkExtensionProperties> ext(en);
        if (en) vkEnumerateDeviceExtensionProperties(phys, nullptr, &en, ext.data());
        for (uint32_t i = 0; i < en; i++) {
            if (!strcmp(ext[i].extensionName, VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME)) exclusive_ext = true;
            if (!strcmp(ext[i].extensionName, VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME)) count_ext = true;
            if (!strcmp(ext[i].extensionName, "VK_KHR_external_memory_win32")) dx_ext = true;
            if (!strcmp(ext[i].extensionName, VK_KHR_PERFORMANCE_QUERY_EXTENSION_NAME)) perf_ext = true;
            if (!strcmp(ext[i].extensionName, VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME)) exec_ext = true;
            if (!strcmp(ext[i].extensionName, VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME)) dix_ext = true;
        }
    }
    g.no_exclusive = caps2 && exclusive_ext && !getenv("HP2_EXCLUSIVE");    // HP2_EXCLUSIVE: the driver's own choice, as before, for comparing
    float prio = 1;
    VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = family;
    qi.queueCount = 1;
    qi.pQueuePriorities = &prio;
    VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.queueCreateInfoCount = 1;
    di.pQueueCreateInfos = &qi;
    VkPhysicalDeviceFeatures has = {}, want = {};
    vkGetPhysicalDeviceFeatures(phys, &has);
    want.depthClamp = has.depthClamp;       // the GS clamps Z; without it the nearest of the mirror's geometry is clipped
    want.samplerAnisotropy = has.samplerAnisotropy;
    want.shaderClipDistance = has.shaderClipDistance;
    want.sampleRateShading = has.sampleRateShading;     // the shadows over a multisampled picture, a sample at a time (gl_SampleID)
    g.sample_shading = has.sampleRateShading != VK_FALSE && !getenv("HP2_NOMSSHADOW");
    // the draws merged (draw_target): many draws in one call, each with an instance number of its own. HP2_NOMERGE=1: one by one
    want.multiDrawIndirect = has.multiDrawIndirect;
    // the strips' triangles by indices (native.cpp): an index is a vertex's place in the whole buffer, up to a gigabyte of it
    want.fullDrawIndexUint32 = has.fullDrawIndexUint32;
    g_geo_ok_pub = has.fullDrawIndexUint32 != VK_FALSE;
    g.full_index = has.fullDrawIndexUint32 != VK_FALSE;
    want.drawIndirectFirstInstance = has.drawIndirectFirstInstance;
    // HP2_DRAWPROF's count of the pixels shaded; asked of the device only for that
    // and the line's count of the smoke's pixels (parts_frame): asked always, it costs nothing till a query is begun
    want.pipelineStatisticsQuery = has.pipelineStatisticsQuery;
    want.occlusionQueryPrecise = has.occlusionQueryPrecise;     // (the deep picture's pixels passed, counted exactly)
    g_deep_precise = has.occlusionQueryPrecise != VK_FALSE;
    g_stats_query = getenv("HP2_DRAWPROF") && want.pipelineStatisticsQuery != VK_FALSE;
    g_smoke_query = want.pipelineStatisticsQuery != VK_FALSE && !getenv("HP2_NOSMOKECOUNT") && !getenv("HP2_DRAWPROF");     // one statistics query at a time
    // (2026-12-16, the phone: Mali-G77 has no multiDrawIndirect, its indirect calls draw one command each) the runs are made all the
    // same where the device has no multi-draw: a run's commands go as one call each (draw_cmds), S2 makes a run one draw of its own
    g.multi_draw = has.multiDrawIndirect != VK_FALSE;
    g.can_merge = has.drawIndirectFirstInstance && !getenv("HP2_NOMERGE");
    g.clip_far = has.shaderClipDistance && !getenv("HP2_NOCLIPFAR");
    g.can_aniso = has.samplerAnisotropy != VK_FALSE;
    g.depth_clamp = want.depthClamp;
    vkGetPhysicalDeviceProperties(phys, &g.props);
    // the device's Vulkan as far as the instance goes (its paths are chosen by g.props.apiVersion): a 1.1 instance gets nothing of 1.2
    g_vk_device_version = g.props.apiVersion;
    if (g_vk_instance_version < VK_API_VERSION_1_2 &&
        VK_VERSION_MAJOR(g.props.apiVersion) * 1000 + VK_VERSION_MINOR(g.props.apiVersion) >
        VK_VERSION_MAJOR(g_vk_instance_version) * 1000 + VK_VERSION_MINOR(g_vk_instance_version))
        g.props.apiVersion = g_vk_instance_version;
    di.pEnabledFeatures = &want;
    // the textures in one array (BINDLESS, "the textures in one array"): an array of them indexed by a number each draw has, written
    // while a frame drawn with it is still drawing (update after bind), with places that hold nothing (partially bound). Vulkan 1.2
    // has these as features; the places as many as the device takes in one stage, up to 65536, at least 16384. Vulkan 1.1 has them by
    // VK_EXT_descriptor_indexing (2026-12-16, the phone: Mali-G77's driver is 1.1.213 with the extension), the same structures
    VkPhysicalDeviceDescriptorIndexingFeatures dix = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES};
    g.bindless = false;
    bool dix_by_ext = false;
    g.tex_slots = 0;
    {
        static const bool off = getenv("HP2_BINDLESS") && atoi(getenv("HP2_BINDLESS")) == 0;
        auto features2 = (PFN_vkGetPhysicalDeviceFeatures2)gipa(g.instance, "vkGetPhysicalDeviceFeatures2");
        auto props2 = (PFN_vkGetPhysicalDeviceProperties2)gipa(g.instance, "vkGetPhysicalDeviceProperties2");
        const bool dix_core = g.props.apiVersion >= VK_API_VERSION_1_2;
        if (!g_d3d11 && !off && features2 && props2 && (dix_core || (dix_ext && g.props.apiVersion >= VK_API_VERSION_1_1)) &&
            has.shaderSampledImageArrayDynamicIndexing) {
            VkPhysicalDeviceDescriptorIndexingFeatures hx = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES};
            VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &hx};
            features2(phys, &f2);
            VkPhysicalDeviceDescriptorIndexingProperties px = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES};
            VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &px};
            props2(phys, &p2);
            uint32_t most = std::min({px.maxPerStageDescriptorUpdateAfterBindSampledImages, px.maxPerStageDescriptorUpdateAfterBindSamplers,
                                      px.maxDescriptorSetUpdateAfterBindSampledImages, px.maxDescriptorSetUpdateAfterBindSamplers,
                                      px.maxPerStageUpdateAfterBindResources});
            most = most > 64 ? most - 64 : 0;          // the stage's other sets
            // (2026-12-15) two arrays of these places: the textures with their samplers, and with them without the anisotropy (the own AF)
            const uint32_t slots = std::min(most / 2, 65536u);
            if (hx.runtimeDescriptorArray && hx.descriptorBindingPartiallyBound && hx.descriptorBindingSampledImageUpdateAfterBind && slots >= 16384) {
                dix.runtimeDescriptorArray = VK_TRUE;
                dix.descriptorBindingPartiallyBound = VK_TRUE;
                dix.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
                want.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
                di.pNext = &dix;
                g.bindless = true;
                g.tex_slots = slots;
                dix_by_ext = !dix_core;
            }
            fprintf(g_hle_log, "native: the textures in one array: %s (%u places; array %d, partly bound %d, written after bind %d%s)\n",
                    g.bindless ? "on" : "off", slots, (int)hx.runtimeDescriptorArray, (int)hx.descriptorBindingPartiallyBound,
                    (int)hx.descriptorBindingSampledImageUpdateAfterBind, dix_core ? "" : "; Vulkan 1.1 by VK_EXT_descriptor_indexing");
        }
    }
    // the deep picture's (above lazy_vkCmdBindPipeline): the card's counters and the shaders' statistics, where the device has them
    VkPhysicalDevicePerformanceQueryFeaturesKHR pqf = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PERFORMANCE_QUERY_FEATURES_KHR};
    VkPhysicalDeviceHostQueryResetFeatures hqr = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES};
    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR pef = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
    g_deep_hw = g_deep_exec = false;
    {
        auto features2 = (PFN_vkGetPhysicalDeviceFeatures2)gipa(g.instance, "vkGetPhysicalDeviceFeatures2");
        if (g_deep_on && !g_d3d11 && features2 && g.props.apiVersion >= VK_API_VERSION_1_2 && (perf_ext || exec_ext)) {
            VkPhysicalDevicePerformanceQueryFeaturesKHR hp = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PERFORMANCE_QUERY_FEATURES_KHR};
            VkPhysicalDeviceHostQueryResetFeatures hh = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES};
            VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR he = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
            if (perf_ext) hh.pNext = &hp;
            if (exec_ext) he.pNext = hh.pNext, hh.pNext = &he;
            VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &hh};
            features2(phys, &f2);
            const void *chain = di.pNext;
            if (perf_ext && hp.performanceCounterQueryPools && hh.hostQueryReset) {
                pqf.performanceCounterQueryPools = VK_TRUE;
                pqf.pNext = const_cast<void *>(chain);
                hqr.hostQueryReset = VK_TRUE;
                hqr.pNext = &pqf;
                chain = &hqr;
                g_deep_hw = true;
            }
            if (exec_ext && he.pipelineExecutableInfo) {
                pef.pipelineExecutableInfo = VK_TRUE;
                pef.pNext = const_cast<void *>(chain);
                chain = &pef;
                g_deep_exec = true;
            }
            di.pNext = chain;
        }
    }
    std::vector<const char *> device_extensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    if (dix_by_ext) device_extensions.push_back(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME);    // (its VK_KHR_maintenance3 is 1.1's own)
    if (g.no_exclusive) device_extensions.push_back(VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME);
    // the world's objects by the card (obj_draw): a bin's draws as many as the card wrote, its count in a buffer of the card's.
    // HP2_OBJCOUNT=0: every place of the bin drawn, the ones the card left empty with 0 indices
    static const bool count_off = getenv("HP2_OBJCOUNT") && atoi(getenv("HP2_OBJCOUNT")) == 0;
    const bool want_count = count_ext && !g_d3d11 && !count_off;
    if (want_count) device_extensions.push_back(VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME);
    // the window by DXGI (dx_make): D3D11's textures taken as Vulkan's images (Vulkan 1.1's external memory, dedicated allocations)
#ifdef _WIN32
    g_dx_ext = dx_ext && !g_d3d11 && g_dx_want && g.props.apiVersion >= VK_API_VERSION_1_1;
    if (g_dx_ext) device_extensions.push_back(VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME);
#endif
    if (g_deep_hw) device_extensions.push_back(VK_KHR_PERFORMANCE_QUERY_EXTENSION_NAME);
    if (g_deep_exec) device_extensions.push_back(VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME);
    di.enabledExtensionCount = (uint32_t)device_extensions.size();
    di.ppEnabledExtensionNames = device_extensions.data();
    if (vkCreateDevice(phys, &di, nullptr, &g.dev)) return false;
    // who draws, for a report of a picture that is wrong on one kind of card
    fprintf(g_hle_log, "native: %s, vendor %04x, driver %u.%u.%u (%08x), Vulkan %u.%u.%u; the screen %s\n", g.props.deviceName, g.props.vendorID,
            VK_VERSION_MAJOR(g.props.driverVersion), VK_VERSION_MINOR(g.props.driverVersion), VK_VERSION_PATCH(g.props.driverVersion), g.props.driverVersion,
            VK_VERSION_MAJOR(g_vk_device_version), VK_VERSION_MINOR(g_vk_device_version), VK_VERSION_PATCH(g_vk_device_version),
            g.no_exclusive ? "is never taken by the driver for itself (VK_EXT_full_screen_exclusive)" : "is the driver's to take: no VK_EXT_full_screen_exclusive");
#define NV_LOAD_D(name) name = (PFN_##name)vkGetDeviceProcAddr(g.dev, #name);
    NV_DEVICE(NV_LOAD_D)
    if (g_deep_hw) {
        p_acquire_lock = (PFN_vkAcquireProfilingLockKHR)vkGetDeviceProcAddr(g.dev, "vkAcquireProfilingLockKHR");
        p_release_lock = (PFN_vkReleaseProfilingLockKHR)vkGetDeviceProcAddr(g.dev, "vkReleaseProfilingLockKHR");
        p_reset_pool = (PFN_vkResetQueryPool)vkGetDeviceProcAddr(g.dev, "vkResetQueryPool");
        p_perf_enum = (PFN_vkEnumeratePhysicalDeviceQueueFamilyPerformanceQueryCountersKHR)gipa(g.instance, "vkEnumeratePhysicalDeviceQueueFamilyPerformanceQueryCountersKHR");
        p_perf_passes = (PFN_vkGetPhysicalDeviceQueueFamilyPerformanceQueryPassesKHR)gipa(g.instance, "vkGetPhysicalDeviceQueueFamilyPerformanceQueryPassesKHR");
        if (!p_acquire_lock || !p_release_lock || !p_reset_pool || !p_perf_enum || !p_perf_passes) g_deep_hw = false;
    }
    if (g_deep_exec) {
        p_exec_props = (PFN_vkGetPipelineExecutablePropertiesKHR)vkGetDeviceProcAddr(g.dev, "vkGetPipelineExecutablePropertiesKHR");
        p_exec_stats = (PFN_vkGetPipelineExecutableStatisticsKHR)vkGetDeviceProcAddr(g.dev, "vkGetPipelineExecutableStatisticsKHR");
        if (!p_exec_props || !p_exec_stats) g_deep_exec = false;
    }
    fprintf(g_hle_log, "native: deep picture (2026-12-16, about once in 10 s, HP2_DEEP=0 off): %s; the card's counters (VK_KHR_performance_query) %s; "
                       "the shaders' statistics (VK_KHR_pipeline_executable_properties) %s; the pixels that pass the depth test counted %s\n",
            g_deep_on && !g_d3d11 ? "on" : "off", g_deep_hw ? "on" : perf_ext ? "not usable" : "not on this card", g_deep_exec ? "on" : exec_ext ? "not usable" : "not on this card",
            g_deep_precise ? "exactly" : "as the card counts them");
    g_draw_count = want_count ? (PFN_vkCmdDrawIndexedIndirectCountKHR)vkGetDeviceProcAddr(g.dev, "vkCmdDrawIndexedIndirectCountKHR") : nullptr;
    fprintf(g_hle_log, "native: the objects' draws counted by the card (VK_KHR_draw_indirect_count): %s\n",
            g_draw_count ? "on (HP2_OBJCOUNT=0 off)" : count_off ? "off (HP2_OBJCOUNT=0)" : g_d3d11 ? "off (D3D11)"
            : !count_ext ? "off (not this driver's: a bin's empty places drawn with 0 indices)" : "off (no function)");
#ifdef _WIN32
    if (g_dx_ext) {
        g_dx_handle_props = (PFN_vkGetMemoryWin32HandlePropertiesKHR)vkGetDeviceProcAddr(g.dev, "vkGetMemoryWin32HandlePropertiesKHR");
        auto props2 = (PFN_vkGetPhysicalDeviceProperties2)gipa(g.instance, "vkGetPhysicalDeviceProperties2");
        VkPhysicalDeviceIDProperties idp = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &idp};
        if (props2) props2(phys, &p2);
        memcpy(g_dx_luid, idp.deviceLUID, 8);
        if (!g_dx_handle_props || !props2 || !idp.deviceLUIDValid) g_dx_ext = false;
    }
#endif
    fprintf(g_hle_log, "native: the window by DXGI (2026-12-12, as NVIDIA's \"Vulkan present method: layered on DXGI\"): %s\n",
            g_d3d11 ? "off (the D3D11 renderer is DXGI's already)" : !g_dx_want ? "off (HP2_DXGIPRESENT=0)" : g_dx_ext ? "wanted (HP2_DXGIPRESENT=0 off)"
            : !dx_ext ? "off (no VK_KHR_external_memory_win32)" : g.props.apiVersion < VK_API_VERSION_1_1 ? "off (Vulkan 1.0)" : "off (no LUID or no handle function)");
    vkGetDeviceQueue(g.dev, family, 0, &g.queue);
    g.family = family;
#define NV_STAND_IN(name) real_##name = name, name = track_##name;
    NV_STAND_IN(vkCreateBuffer) NV_STAND_IN(vkAllocateMemory) NV_STAND_IN(vkCreateImage) NV_STAND_IN(vkCreateImageView)
    NV_STAND_IN(vkCreateRenderPass) NV_STAND_IN(vkCreateFramebuffer) NV_STAND_IN(vkCreateShaderModule) NV_STAND_IN(vkCreatePipelineLayout)
    NV_STAND_IN(vkCreateCommandPool) NV_STAND_IN(vkCreateFence) NV_STAND_IN(vkCreateSemaphore) NV_STAND_IN(vkCreateSampler)
    NV_STAND_IN(vkCreateDescriptorSetLayout) NV_STAND_IN(vkCreateDescriptorPool) NV_STAND_IN(vkCreateGraphicsPipelines)
    g_tracking = true;
    const bool made = make_resources();
    g_tracking = false;
    return made;
}

// the picture's size, the multisampling, the filter: what the settings say
// The picture's format: B8G8R8A8, the GS's own 8 bits a channel, for everything the game draws into. Dithering (a 16-bit
// picture with noise laid on as it went to the window, 2026-11-18) was taken out 2026-11-27, the user: no visible effect;
// the kit to bring it back is in work/parked/dither.
static const VkFormat g_color_format = VK_FORMAT_B8G8R8A8_UNORM;
// The picture with Bloom on (NFS ProStreet's, 1 to 1; the user, 2026-12-04: "Да, пересвет"): ProStreet's scene keeps light past
// white, and its bloom takes the most from what is past it (native_bloom.frag, t). The GS clamped each blend's result to 255; here
// the picture, the scene's copy, the envmap views and the mirror are half floats then, so what the game's added draws (lamps, the
// sun, the headlights' glows) pile up stays. Each draw's own colour is still clamped as the GS has it (native.frag); the bloom's
// last pass brings the view back to 0..1 before the 2D. Left 8 bits: the sphere map and the last frame (the game reads those as
// textures, as bytes), and what goes to the window and to Photo Mode (a blit, which clamps). What differs from the GS with it on:
// a see-through draw over light past white shows it brighter (the window shows it clamped); a subtracting draw is stopped at black
// as the GS's (sub_floor, 2026-12-09). Off (the default) the picture is the GS's 8 bits as before.
static VkFormat g_pic_format = VK_FORMAT_B8G8R8A8_UNORM;
// Less than black is not kept since 2026-12-09: a subtracting draw stops at 0 as on the GS (sub_floor). HP2_SUBFLOOR=0: kept, as before.
static const bool g_sub_floor = !(getenv("HP2_SUBFLOOR") && atoi(getenv("HP2_SUBFLOOR")) == 0);
// HDR (Options > Graphics > Advanced, On / Off; the user, 2026-12-10, after the release repo's issue #57): on a display Windows shows in
// HDR, the race's 3D made HDR at the end of each view (native_bloom.frag, hdr_scene: Hookshot's Expanded held low) and the
// window shown as HDR (native_hdr.frag), with no settings of its own: SDR's white is the one Windows shows SDR at (Settings > Display >
// HDR, "SDR content brightness"), the peak the display's own (DXGI), as RenoDX's mods take them. HP2_HDR=1/0 overrides the setting;
// HP2_HDRFORCE=1 takes any display for one in HDR (a check of the HDR window's way on an SDR display: Windows clamps it there).
static std::atomic<bool> g_disp_hdr{false};
static std::atomic<int> g_disp_peak{0}, g_disp_white{0};
static bool hdr_on()
{
    static const char *env = getenv("HP2_HDR");
    return env ? atoi(env) != 0 : g_cfg.hdr != 0;
}
static bool hdr_active() { return hdr_on() && g_disp_hdr.load(); }
// HP2_HDRCOMPARE=1 (the user, 2026-12-10: "emulate an HDR display, I want to see what the feature does"; not in the menu): on any
// display, the window in SDR, its left half as SDR shows the race and its right half HDR's, made smaller so the peak is SDR's white
// (native_hdr.frag mode 2). The peak, on a display not in HDR: 1000 nits, or the variable's own number of nits (HP2_HDRCOMPARE=600);
// SDR's white there 203 (BT.2408's). The menu's HDR row is not needed for it.
static int hdr_compare()
{
    static const int n = [] {
        const char *e = getenv("HP2_HDRCOMPARE");
        const int v = e ? atoi(e) : 0;
        return v <= 0 ? 0 : v >= 300 ? std::min(v, 10000) : 1000;
    }();
    return n;
}
static bool hdr_scene_on() { return hdr_active() || hdr_compare(); }
bool native_hdr_scene() { return hdr_scene_on(); }      // native.cpp, bloom_end: the views' HDR pass
static bool hdr_wanted()
{
    static const char *env = getenv("HP2_BLOOM");
    static const bool no = getenv("HP2_NOHDR") != nullptr;
    return !no && ((env ? atoi(env) != 0 : g_cfg.bloom != 0) || hdr_scene_on());
}

#ifdef _WIN32
// The white Windows shows SDR at on a display, in nits (its SDR white level: a thousandth of 80 nits a step)
static int windows_sdr_white(HMONITOR mon)
{
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(mon, &mi)) return 0;
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS) return 0;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) != ERROR_SUCCESS) return 0;
    for (UINT32 i = 0; i < np; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME src = {};
        src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        src.header.size = sizeof src;
        src.header.adapterId = paths[i].sourceInfo.adapterId;
        src.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS || wcscmp(src.viewGdiDeviceName, mi.szDevice)) continue;
        DISPLAYCONFIG_SDR_WHITE_LEVEL white = {};
        white.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
        white.header.size = sizeof white;
        white.header.adapterId = paths[i].targetInfo.adapterId;
        white.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&white.header) != ERROR_SUCCESS) return 0;
        return (int)((double)white.SDRWhiteLevel * 80.0 / 1000.0 + 0.5);
    }
    return 0;
}
#endif

// Whether Windows shows the window's display in HDR, its peak (DXGI) and its SDR white (windows_sdr_white): looked at once a second
// at most from the frames, and read by the menu (native_hdr_display). A factory no longer current (a display or its HDR switched)
// is made again, as Microsoft's HDR sample does.
static void display_hdr_check()
{
#ifdef _WIN32
    static ULONGLONG last;
    const ULONGLONG t = GetTickCount64();
    if (last && t - last < 1000) return;
    last = t;
    static IDXGIFactory1 *f;
    if (f && !f->IsCurrent()) f->Release(), f = nullptr;
    if (!f && FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&f))) {
        f = nullptr;
        return;
    }
    const HMONITOR mon = MonitorFromWindow((HWND)window_handle(), MONITOR_DEFAULTTONEAREST);
    bool hdr = false, found = false;
    float peak = 0;
    IDXGIAdapter1 *a = nullptr;
    for (UINT i = 0; !found && f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
        IDXGIOutput *o = nullptr;
        for (UINT j = 0; !found && a->EnumOutputs(j, &o) != DXGI_ERROR_NOT_FOUND; j++) {
            IDXGIOutput6 *o6 = nullptr;
            if (SUCCEEDED(o->QueryInterface(__uuidof(IDXGIOutput6), (void **)&o6))) {
                DXGI_OUTPUT_DESC1 d = {};
                if (SUCCEEDED(o6->GetDesc1(&d)) && d.Monitor == mon) {
                    found = true;
                    hdr = d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                    peak = d.MaxLuminance;
                }
                o6->Release();
            }
            o->Release();
        }
        a->Release();
    }
    static const bool force = getenv("HP2_HDRFORCE") && atoi(getenv("HP2_HDRFORCE")) != 0;
    if (force) hdr = true;
    const int white = windows_sdr_white(mon);
    if (hdr != g_disp_hdr.load() || white != g_disp_white.load())
        fprintf(g_hle_log, "native: the window's display is %s HDR (peak %.0f nits, SDR white %d nits)\n", hdr ? "in" : "not in", peak, white);
    g_disp_hdr = hdr;
    g_disp_peak = (int)(peak + 0.5f);
    g_disp_white = white;
#else
    // Android: the display takes HDR where the window's surface offers an HDR format (HDR10, or scRGB); Android shows the window in
    // HDR when its swapchain is made in one. Its peak and SDR's white are not said: 1000 and 203 (hdr_peak, hdr_white)
    static ULONGLONG last;
    const ULONGLONG t = GetTickCount64();
    if (last && t - last < 1000) return;
    last = t;
    if (!g.surface || !g.phys) return;
    uint32_t n = 64;
    VkSurfaceFormatKHR formats[64];
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(g.phys, g.surface, &n, formats) < 0) return;
    bool hdr = false;
    for (uint32_t i = 0; i < n; i++)
        hdr |= formats[i].colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT || formats[i].colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
    if (hdr != g_disp_hdr.load()) fprintf(g_hle_log, "native: the display %s HDR (the window's formats)\n", hdr ? "takes" : "does not take");
    g_disp_hdr = hdr;
#endif
}
// the menu's HDR row: greyed while Windows does not show the display in HDR
bool native_hdr_display() { return g_disp_hdr.load(); }
// SDR's white in nits (Windows' own; 203, BT.2408's, where it does not say) and the display's peak (1000 where it does not say),
// never below that white
static float hdr_white()
{
    if (hdr_compare() && !g_disp_hdr.load()) return 203;
    const int w = g_disp_white.load();
    return (float)(w >= 80 ? std::min(w, 1000) : 203);
}
static float hdr_peak()
{
    if (hdr_compare() && !g_disp_hdr.load()) return (float)hdr_compare();
    const int own = g_disp_peak.load();
    return std::max((float)(own >= 100 ? own : 1000), hdr_white());
}
static float pq_of(float nits)          // PQ's code for a light, 0..1 (native_hdr.frag, pq)
{
    const float y = powf(std::clamp(nits / 10000.0f, 0.0f, 1.0f), 0.1593017578125f);
    return powf((0.8359375f + 18.8515625f * y) / (1.0f + 18.6875f * y), 78.84375f);
}
static uint16_t half_of(float v)        // a positive float as a half (the counter's white)
{
    uint32_t b;
    memcpy(&b, &v, 4);
    const int e = (int)((b >> 23) & 0xff) - 127 + 15;
    if (e <= 0) return 0;
    if (e >= 31) return 0x7bff;
    return (uint16_t)((e << 10) | ((b >> 13) & 0x3ff));
}

static uint64_t settings_key()
{
    const uint32_t rest = (uint32_t)(g_cfg.msaa() << 8 | g_cfg.aniso << 16 | (g_cfg.aa_mode == 2) << 24 | (g_cfg.reflections == 2) << 25 |
                                     (g_cfg.shadows == 2) << 26 | (uint32_t)hdr_wanted() << 30);   // (Level of Detail: no longer the textures' filter, 2026-12-08)
    return (uint64_t)(uint32_t)native_aspect() << 32 | rest;
}

// what the menu may offer: the most samples the picture can have, the most anisotropy
bool native_vk_limits(int &aa, int &aniso)
{
    if (!g.ready) return false;
    aa = 0;
    if (g.props.apiVersion >= VK_API_VERSION_1_2) {
        const VkSampleCountFlags can = g.props.limits.framebufferColorSampleCounts & g.props.limits.framebufferDepthSampleCounts;
        for (int s = 8; s >= 2 && !aa; s /= 2)
            if (can & (VkSampleCountFlags)s) aa = s;
    }
    aniso = 0;
    if (g.can_aniso)
        for (int s = 16; s >= 2 && !aniso; s /= 2)
            if ((float)s <= g.props.limits.maxSamplerAnisotropy) aniso = s;
    return true;
}

// the height of the 4:3 box the window has now: by the swapchain's images, before there are any by the window itself
static int lines_now()
{
    int w = g.swapchain || g_dx.on ? g.swap_w : 0, h = g.swapchain || g_dx.on ? g.swap_h : 0;
    if (w <= 0 || h <= 0) {
        RECT r = {};
        GetClientRect((HWND)window_handle(), &r);
        w = r.right, h = r.bottom;
    }
    if (w <= 0 || h <= 0) return 0;         // no area (minimized): what there was stays
    if (g_cfg.fullscreen && g_cfg.fs_w > 0 && g_cfg.fs_h > 0) w = std::min(w, g_cfg.fs_w), h = std::min(h, g_cfg.fs_h);
    const int lines = std::min(h, w * 3 / 4);
    return std::clamp((lines * std::clamp(g_cfg.render_scale, 20, 200) + 50) / 100, 224, 4320);
}

// Each frame: the window's size as the picture is to follow it. A size that stays a quarter of a second counts, so a window being dragged
// by its edge does not make the renderer again at every step (the picture is scaled to it meanwhile).
static void track_lines()
{
    static const bool fixed = getenv("HP2_NATIVESIZE") != nullptr;
    if (fixed) return;
    static int seen;
    static ULONGLONG since;
    const int now = lines_now();
    if (!now || now == g_lines) {
        seen = now;
        return;
    }
    const ULONGLONG t = GetTickCount64();
    if (now != seen) seen = now, since = t;
    else if (t - since >= 250) g_lines = now;
}

// ---- Ambient Occlusion by a depth pyramid (2026-12-11, the user's "AO по пирамиде") -------------------------------------------
// AO's sixteen taps a pixel (native_ao.frag) reach up to half the view's height over the picture's whole depth, so far apart that
// the card waits on its memory more than on the sums (his 18:48 log: AO 1.0-1.2 ms of the frame's 5.7-6.0, at 3840 x 2160). Before
// AO a compute pass (native_aopyr.comp) makes the depth (layer 0) and the world's before the cars (layer 1, FX_AO_WORLD) at a half,
// a quarter, ... of the picture each way, each texel one real depth of its block (the rotated grid of "Scalable Ambient Obscurance",
// McGuire, Mara and Luebke, 2012: no average, an edge stays an edge). A tap 16 or more pixels out reads the level whose blocks are an
// eighth of its distance across or less; the nearer taps, the pixel itself and its neighbours the whole depth as before. A tap's
// place is its own pixel's with its block's chosen depth: off by at most an eighth of its distance across the picture, inside the
// taps' own spread. A block not wholly in the view goes a level down (two players: the other half is another camera's depth).
// Vulkan only (D3D11: as before). HP2_AOPYR=0: as before.
static bool g_aopyr_on;
static const char *g_aopyr_why = "";
static uint32_t g_aopyr_levels;
static int g_aopyr_w, g_aopyr_h;
static VkImage g_aopyr_img;
static VkImageView g_aopyr_all;             // every level, both layers: AO's (set 3)
static VkImageView g_aopyr_level[8];        // each level alone: written as itself, read for the next
static VkDescriptorSetLayout g_aopyr_set_layout;
static VkPipelineLayout g_aopyr_layout;
static VkPipeline g_aopyr_pipe;             // the pass that makes it
static VkPipeline g_aopyr_ao;               // AO's pass reading it (native_ao.frag with PYRAMID)
static VkDescriptorSet g_aopyr_sets[8], g_aopyr_read;
static uint64_t g_aopyr_built;

// its image, sets and pass (setup_resources, with the renderer's things: rebuild destroys them with the rest); dv the depth's view
static void aopyr_make(VkImageView dv)
{
    static const bool off = getenv("HP2_AOPYR") && atoi(getenv("HP2_AOPYR")) == 0;
    g_aopyr_img = VK_NULL_HANDLE, g_aopyr_all = VK_NULL_HANDLE, g_aopyr_set_layout = VK_NULL_HANDLE, g_aopyr_layout = VK_NULL_HANDLE;
    g_aopyr_pipe = g_aopyr_ao = VK_NULL_HANDLE, g_aopyr_read = VK_NULL_HANDLE;
    memset(g_aopyr_level, 0, sizeof g_aopyr_level);
    memset(g_aopyr_sets, 0, sizeof g_aopyr_sets);
    g_aopyr_why = off ? "off (HP2_AOPYR=0)" : g_d3d11 ? "off: D3D11 makes AO as before" : !vkCreateComputePipelines || !vkCmdDispatch ? "off: no compute" : nullptr;
    g_aopyr_on = g_aopyr_why == nullptr;
    if (!g_aopyr_on) return;
    g_aopyr_w = std::max((W + 1) / 2, 1), g_aopyr_h = std::max((H + 1) / 2, 1);
    uint32_t levels = 1;
    while (levels < 7 && (g_aopyr_w >> levels) >= 1 && (g_aopyr_h >> levels) >= 1) levels++;
    g_aopyr_levels = levels;
    bool ok = true;
    VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R32_SFLOAT;
    ii.extent = {(uint32_t)g_aopyr_w, (uint32_t)g_aopyr_h, 1};
    ii.mipLevels = levels;
    ii.arrayLayers = 2;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ok = vkCreateImage(g.dev, &ii, nullptr, &g_aopyr_img) == VK_SUCCESS;
    if (ok) {
        VkMemoryRequirements r;
        vkGetImageMemoryRequirements(g.dev, g_aopyr_img, &r);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = r.size;
        ai.memoryTypeIndex = mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkDeviceMemory m;
        ok = ai.memoryTypeIndex != UINT32_MAX && vkAllocateMemory(g.dev, &ai, nullptr, &m) == VK_SUCCESS &&
             vkBindImageMemory(g.dev, g_aopyr_img, m, 0) == VK_SUCCESS;
    }
    for (uint32_t k = 0; ok && k <= levels; k++) {
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = g_aopyr_img;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        vi.format = VK_FORMAT_R32_SFLOAT;
        vi.subresourceRange = k == levels ? VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 2}
                                          : VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, k, 1, 0, 2};
        ok = vkCreateImageView(g.dev, &vi, nullptr, k == levels ? &g_aopyr_all : &g_aopyr_level[k]) == VK_SUCCESS;
    }
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (ok) {
        VkDescriptorSetLayoutBinding b[4];
        for (uint32_t i = 0; i < 3; i++) b[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        b[3] = {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo sl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        sl.bindingCount = 4;
        sl.pBindings = b;
        VkPushConstantRange pc = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
        VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount = 1;
        li.pSetLayouts = &g_aopyr_set_layout;
        li.pushConstantRangeCount = 1;
        li.pPushConstantRanges = &pc;
        VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 * levels + 1}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, levels}};
        VkDescriptorPoolCreateInfo dp = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dp.maxSets = levels + 1;
        dp.poolSizeCount = 2;
        dp.pPoolSizes = ps;
        ok = vkCreateDescriptorSetLayout(g.dev, &sl, nullptr, &g_aopyr_set_layout) == VK_SUCCESS &&
             vkCreatePipelineLayout(g.dev, &li, nullptr, &g_aopyr_layout) == VK_SUCCESS && vkCreateDescriptorPool(g.dev, &dp, nullptr, &pool) == VK_SUCCESS;
    }
    for (uint32_t k = 0; ok && k < levels; k++) {
        VkDescriptorSetAllocateInfo a = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        a.descriptorPool = pool;
        a.descriptorSetCount = 1;
        a.pSetLayouts = &g_aopyr_set_layout;
        ok = vkAllocateDescriptorSets(g.dev, &a, &g_aopyr_sets[k]) == VK_SUCCESS;
        if (!ok) break;
        VkDescriptorImageInfo im[4] = {{g.sampler[0], dv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {g.sampler[0], g.depth_world_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {g.sampler[0], g_aopyr_level[k ? k - 1 : 0], VK_IMAGE_LAYOUT_GENERAL},
                                       {VK_NULL_HANDLE, g_aopyr_level[k], VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet w[4] = {};
        for (uint32_t i = 0; i < 4; i++) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = g_aopyr_sets[k];
            w[i].dstBinding = i;
            w[i].descriptorCount = 1;
            w[i].descriptorType = i == 3 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w[i].pImageInfo = &im[i];
        }
        vkUpdateDescriptorSets(g.dev, 4, w, 0, nullptr);
    }
    if (ok) {                               // AO's: the whole pyramid at set 3 (the shadows' layout's fourth, a texture's)
        VkDescriptorSetAllocateInfo a = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        a.descriptorPool = pool;
        a.descriptorSetCount = 1;
        a.pSetLayouts = &g.set_layout;
        ok = vkAllocateDescriptorSets(g.dev, &a, &g_aopyr_read) == VK_SUCCESS;
        if (ok) {
            VkDescriptorImageInfo im = {g.sampler[0], g_aopyr_all, VK_IMAGE_LAYOUT_GENERAL};
            VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = g_aopyr_read;
            w.dstBinding = 0;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w.pImageInfo = &im;
            vkUpdateDescriptorSets(g.dev, 1, &w, 0, nullptr);
        }
    }
    if (ok) {
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = shader(kCompAoPyr, sizeof kCompAoPyr);
        ci.stage.pName = "main";
        ci.layout = g_aopyr_layout;
        ok = ci.stage.module && vkCreateComputePipelines(g.dev, g_pipe_cache, 1, &ci, nullptr, &g_aopyr_pipe) == VK_SUCCESS;
        if (ok && g_tracking) {
            const VkDevice d = g.dev;
            const VkPipeline h = g_aopyr_pipe;
            g_undo.push_back([d, h] { ((PFN_vkDestroyPipeline)vkGetDeviceProcAddr(d, "vkDestroyPipeline"))(d, h, nullptr); });
        }
    }
    if (!ok) g_aopyr_on = false, g_aopyr_why = "off: it could not be made", g_aopyr_pipe = VK_NULL_HANDLE;
}

// made before a view's AO (draw_fx, outside a pass; the depths are in SHADER_READ_ONLY by then, their barriers of all stages):
// world, the world's layer too
static void aopyr_build(bool world)
{
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;        // (made anew each time: what was in it goes)
    b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = g_aopyr_img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, g_aopyr_levels, 0, 2};
    vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &b);
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_aopyr_pipe);
    int sw = W, sh = H;
    for (uint32_t k = 0; k < g_aopyr_levels; k++) {
        const int dw = std::max(g_aopyr_w >> k, 1), dh = std::max(g_aopyr_h >> k, 1);
        const int32_t pc[4] = {(int32_t)k, sw, sh, 0};
        vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_aopyr_layout, 0, 1, &g_aopyr_sets[k], 0, nullptr);
        vkCmdPushConstants(g.cmd, g_aopyr_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        vkCmdDispatch(g.cmd, (uint32_t)(dw + 7) / 8, (uint32_t)(dh + 7) / 8, world ? 2 : 1);
        VkMemoryBarrier m = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        m.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        m.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        const bool last = k + 1 == g_aopyr_levels;
        vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, last ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 1, &m, 0, nullptr, 0, nullptr);
        sw = dw, sh = dh;
    }
    g_aopyr_built++;
}

static bool setup_resources()
{
    if (!g_lines) g_lines = lines_now();
    g.lines = g_lines;
    g.key = settings_key();
    const VkPhysicalDeviceProperties &props = g.props;
    const uint32_t family = g.family;
    static const bool exact = getenv("HP2_NATIVEEXACT") != nullptr;
    g.hdr = !exact && hdr_wanted();
    g_pic_format = g.hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : g_color_format;
    g.shot8 = VK_NULL_HANDLE;
    g.aniso = !exact && g.can_aniso ? std::min(g_cfg.aniso, (int)props.limits.maxSamplerAnisotropy) : 0;
    g.smooth = !exact;
    g.samples = VK_SAMPLE_COUNT_1_BIT;
    if (!exact && g_cfg.msaa() > 1 && props.apiVersion >= VK_API_VERSION_1_2) {
        VkSampleCountFlags can = props.limits.framebufferColorSampleCounts & props.limits.framebufferDepthSampleCounts;
        for (int s = g_cfg.msaa(); s >= 2 && g.samples == VK_SAMPLE_COUNT_1_BIT; s /= 2)
            if (can & (VkSampleCountFlags)s) g.samples = (VkSampleCountFlagBits)s;
    }

    ENV_SIZE = !exact && g_cfg.reflections == 2 ? 128 : 64;
    SPHERE_SIZE = ENV_SIZE * 4;
    {
        const int lines = g_lines ? g_lines : 720;
        H = (lines * 448 + 443) / 444;
        W43 = (lines * 4 / 3 + 1) & ~1;
    }
    if (const char *e = getenv("HP2_NATIVESIZE")) sscanf(e, "%dx%d", &W43, &H);
    g_w43_pub = W43;
    W = (int)(W43 / native_narrow() + 0.5f) & ~1;
    g_pic_pub = (uint32_t)W << 16 | (uint32_t)(H & 0xffff);
    // (the buffers that grow are made once and kept through rebuild(): depth_room and the like only look, the second time)
    if (!make_buffer(g.fps_buf, &g.fps_map, kFpsBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) || !depth_room(kDepthStart)) return false;
    VkSemaphoreCreateInfo semaphore = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    if (vkCreateSemaphore(g.dev, &semaphore, nullptr, &g.acquired) || vkCreateSemaphore(g.dev, &semaphore, nullptr, &g.rendered)) return false;
    g.light_set = VK_NULL_HANDLE;           // the one before went with its pool: none to write till it is made again below
    if (!staging_room(kStagingStart) || !lights_room(kLightStart) ||
        !make_buffer(g.fold_vb, &g.fold_map, kFoldBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
        // (read by the processor: cached memory where the card has it. The plain host-visible kind is uncached on NVIDIA, and Photo
        // Mode's 4K picture read from it a byte at a time held the renderer for 1.95 s, speed.log 2026-12-03 "long frame ... game 1964")
        !make_buffer_in(g.readback, &g.rb_map, (VkDeviceSize)W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, VK_MEMORY_PROPERTY_HOST_CACHED_BIT))
        return false;
    VkImageView cv, dv;
    if (!make_image(g.color, cv, g_pic_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                    (g_d3d11 ? 0u : (VkImageUsageFlags)VK_IMAGE_USAGE_SAMPLED_BIT), VK_IMAGE_ASPECT_COLOR_BIT) ||
        !make_image(g.depth, dv, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT))
        return false;
    g.ms_read_pass = VK_NULL_HANDLE;
    g.ms_read_fb = VK_NULL_HANDLE;
    g.shadow_ms_pipeline = VK_NULL_HANDLE;
    g.depth_ms_view = VK_NULL_HANDLE;
    g.soft_ok = false;
    g.depth_copy = VK_NULL_HANDLE;
    g.depth_copy_view = VK_NULL_HANDLE;
    if (!getenv("HP2_NOSOFT")) {            // the soft sprites' copy of the depth; a card that cannot have one keeps the sprites as they were
        VkImage copy = VK_NULL_HANDLE;
        VkImageView copy_view = VK_NULL_HANDLE;
        if (make_image(copy, copy_view, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT))
            g.depth_copy = copy, g.depth_copy_view = copy_view;
    }
    // the picture so far, down to the GS's half buffer and a level past it; the last frame; the palettes
    g.scene_levels = 2;
    for (int m = W; m > 256; m >>= 1) g.scene_levels++;
    VkImageView scene_view, prev_view, palette_view;
    if (!make_image(g.scene, scene_view, g_pic_format,
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                    (g_d3d11 ? 0u : (VkImageUsageFlags)VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT), VK_IMAGE_ASPECT_COLOR_BIT, W, H, g.scene_levels) ||
        !make_image(g.prev, prev_view, g_color_format, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT) ||       // (the colour: the trail's mix of two pictures, trail_mix)
        !make_image(g.palette, palette_view, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT, 256, kPaletteRows))
        return false;
    // the depth of field at the picture's size (dof_full_now): its rows blurred across, read by the pass down; Vulkan only
    g.dof_img = VK_NULL_HANDLE;
    g.dof_view = VK_NULL_HANDLE;
    // (TRANSFER_SRC: post_pass begins and leaves its picture in that layout)
    if (!g_d3d11 && !make_image(g.dof_img, g.dof_view, g_pic_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                VK_IMAGE_ASPECT_COLOR_BIT))
        g.dof_img = VK_NULL_HANDLE, g.dof_view = VK_NULL_HANDLE;
    // D1: the tiles' mask, the picture's format (post_pass's, so its pipelines draw it), an eighth each way
    g.dof_mask = VK_NULL_HANDLE, g.dof_mask_view = VK_NULL_HANDLE;
    g.dof_mw = (W + 7) / 8, g.dof_mh = (H + 7) / 8;
    if (g.dof_img && !make_image(g.dof_mask, g.dof_mask_view, g_pic_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                 VK_IMAGE_ASPECT_COLOR_BIT, g.dof_mw, g.dof_mh))
        g.dof_mask = VK_NULL_HANDLE, g.dof_mask_view = VK_NULL_HANDLE;
    if (g.hdr) {
        VkImageView shot_view;
        if (!make_image(g.shot8, shot_view, g_color_format, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                        VK_IMAGE_ASPECT_COLOR_BIT))
            return false;
    }

    // Every render pass waits for all that came before it, and all that comes after waits for it, the layout changes at its start and end
    // included. Without these the passes' own changes of layout raced the copies and the passes around them: NVIDIA's GPUs keep them in
    // order anyway, AMD's do not (blocks of black and old pictures in the menus, 2026-11-06; the validation layer's sync checks name them).
    static const VkAccessFlags kAll = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    static const VkSubpassDependency kDeps[2] = {
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT, kAll, 0},
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT, kAll, 0}};
    VkAttachmentDescription at[2] = {};
    at[0].format = g_pic_format;
    at[0].samples = VK_SAMPLE_COUNT_1_BIT;
    at[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    at[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    at[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    at[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    at[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    at[1] = at[0];
    at[1].format = VK_FORMAT_D32_SFLOAT;
    at[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference cr = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, dr = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &cr;
    sub.pDepthStencilAttachment = &dr;
    VkRenderPassCreateInfo rp = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = 2;
    rp.pAttachments = at;
    rp.subpassCount = 1;
    rp.pSubpasses = &sub;
    rp.dependencyCount = getenv("HP2_NODEPS") ? 0 : 2;
    rp.pDependencies = kDeps;
    if (vkCreateRenderPass(g.dev, &rp, nullptr, &g.pass)) return false;
    // the picture again after an effect
    at[0].loadOp = at[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    at[0].initialLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    at[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    if (vkCreateRenderPass(g.dev, &rp, nullptr, &g.pass_load)) return false;
    // the same with the depth held read-only through it, tested and not written (the soft sprites read it then): the pass itself
    // takes it there and back (compatible with pass_load: the layouts do not count)
    // (D3D11 too since 2026-12-04: vk_d3d11.cpp binds it by a read-only depth view, D3D11_DSV_READ_ONLY_DEPTH, with which the
    // depth's own view may be read at the same time)
    g.pass_ro = VK_NULL_HANDLE;
    {
        dr.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        if (vkCreateRenderPass(g.dev, &rp, nullptr, &g.pass_ro)) g.pass_ro = VK_NULL_HANDLE;
        dr.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    }
    at[0].loadOp = at[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    at[0].initialLayout = at[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageView views[2] = {cv, dv};
    VkFramebufferCreateInfo fb = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fb.renderPass = g.pass;
    fb.attachmentCount = 2;
    fb.pAttachments = views;
    fb.width = W;
    fb.height = H;
    fb.layers = 1;
    if (vkCreateFramebuffer(g.dev, &fb, nullptr, &g.fb)) return false;

    // the envmap views, in the picture's format (g_pic_format); the mirror's and the fold's passes below are made from this one too
    at[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    if (vkCreateRenderPass(g.dev, &rp, nullptr, &g.env_pass)) return false;
    // the same going on with what a pass before left (the mirror, after its shadows)
    at[0].loadOp = at[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    at[0].initialLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    at[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    if (vkCreateRenderPass(g.dev, &rp, nullptr, &g.env_pass_load)) return false;
    at[0].loadOp = at[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    at[0].initialLayout = at[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    g_sun_pass = VK_NULL_HANDLE;            // (made below: in samples with the picture's, else with the shadow map's pass)
    // Multisampling: the picture proper is in samples, and each pass ends by resolving it, colour and depth, into the images everything else reads
    if (g.samples != VK_SAMPLE_COUNT_1_BIT) {
        real_vkCreateRenderPass2 = (PFN_vkCreateRenderPass2)vkGetDeviceProcAddr(g.dev, "vkCreateRenderPass2");
        auto create2 = track_vkCreateRenderPass2;
        VkImageView msc, msd;
        if (!real_vkCreateRenderPass2 || !make_image(g.color_ms, msc, g_pic_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, g.samples) ||
            !make_image(g.depth_ms, msd, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1, g.samples))
            return false;
        VkAttachmentDescription2 a2[4] = {};
        for (int i = 0; i < 4; i++) {
            a2[i].sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
            a2[i].format = i & 1 ? VK_FORMAT_D32_SFLOAT : g_pic_format;
            a2[i].samples = i < 2 ? g.samples : VK_SAMPLE_COUNT_1_BIT;
            a2[i].loadOp = i < 2 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            a2[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            a2[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            a2[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            a2[i].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            a2[i].finalLayout = i & 1 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }
        a2[2].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        VkAttachmentReference2 r2[4] = {};
        for (uint32_t i = 0; i < 4; i++) {
            r2[i].sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2;
            r2[i].attachment = i;
            r2[i].layout = i & 1 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            r2[i].aspectMask = i & 1 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
        }
        VkSubpassDescriptionDepthStencilResolve resolve = {VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE};
        resolve.depthResolveMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
        resolve.stencilResolveMode = VK_RESOLVE_MODE_NONE;
        resolve.pDepthStencilResolveAttachment = &r2[3];
        VkSubpassDescription2 sub2 = {VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2};
        sub2.pNext = &resolve;
        sub2.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub2.colorAttachmentCount = 1;
        sub2.pColorAttachments = &r2[0];
        sub2.pResolveAttachments = &r2[2];
        sub2.pDepthStencilAttachment = &r2[1];
        VkRenderPassCreateInfo2 rp2 = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2};
        rp2.attachmentCount = 4;
        rp2.pAttachments = a2;
        rp2.subpassCount = 1;
        rp2.pSubpasses = &sub2;
        VkSubpassDependency2 deps2[2] = {};
        for (int i = 0; i < 2; i++) {
            deps2[i].sType = VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2;
            deps2[i].srcSubpass = kDeps[i].srcSubpass;
            deps2[i].dstSubpass = kDeps[i].dstSubpass;
            deps2[i].srcStageMask = kDeps[i].srcStageMask;
            deps2[i].dstStageMask = kDeps[i].dstStageMask;
            deps2[i].srcAccessMask = kDeps[i].srcAccessMask;
            deps2[i].dstAccessMask = kDeps[i].dstAccessMask;
        }
        rp2.dependencyCount = getenv("HP2_NODEPS") ? 0 : 2;
        rp2.pDependencies = deps2;
        if (create2(g.dev, &rp2, nullptr, &g.pass)) return false;
        a2[0].loadOp = a2[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        a2[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        a2[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        if (create2(g.dev, &rp2, nullptr, &g.pass_load)) return false;
        {   // the sun's own depth (sun_depth_own): in the picture's samples, cleared as its, sample 0 resolved as its, read by copies
            VkAttachmentDescription2 z2[2] = {a2[1], a2[3]};
            z2[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            z2[0].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            z2[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            z2[0].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            z2[1].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            z2[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            z2[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            z2[1].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            VkAttachmentReference2 zr[2] = {r2[1], r2[3]};
            zr[0].attachment = 0, zr[1].attachment = 1;
            VkSubpassDescriptionDepthStencilResolve zres = resolve;
            zres.pDepthStencilResolveAttachment = &zr[1];
            VkSubpassDescription2 zsub = {VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2};
            zsub.pNext = &zres;
            zsub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            zsub.pDepthStencilAttachment = &zr[0];
            VkRenderPassCreateInfo2 zrp = rp2;
            zrp.attachmentCount = 2;
            zrp.pAttachments = z2;
            zrp.pSubpasses = &zsub;
            if (create2(g.dev, &zrp, nullptr, &g_sun_pass)) g_sun_pass = VK_NULL_HANDLE;
        }
        VkImageView all4[4] = {msc, msd, cv, dv};
        VkFramebufferCreateInfo mf = fb;
        mf.renderPass = g.pass;
        mf.attachmentCount = 4;
        mf.pAttachments = all4;
        if (vkCreateFramebuffer(g.dev, &mf, nullptr, &g.fb)) return false;
        // Shadows: over the samples, their depth read by the shader and not written: no resolve, the picture's passes do that
        g.depth_ms_view = msd;
        if (g.sample_shading) {
            VkAttachmentDescription ra[2] = {};
            for (int i = 0; i < 2; i++) {
                ra[i].format = i ? VK_FORMAT_D32_SFLOAT : g_pic_format;
                ra[i].samples = g.samples;
                ra[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
                ra[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                ra[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                ra[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                ra[i].initialLayout = ra[i].finalLayout = i ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }
            VkAttachmentReference rcr = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, rdr = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
            VkSubpassDescription rsub = {};
            rsub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            rsub.colorAttachmentCount = 1;
            rsub.pColorAttachments = &rcr;
            rsub.pDepthStencilAttachment = &rdr;
            VkRenderPassCreateInfo rrp = rp;
            rrp.attachmentCount = 2;
            rrp.pAttachments = ra;
            rrp.pSubpasses = &rsub;
            if (vkCreateRenderPass(g.dev, &rrp, nullptr, &g.ms_read_pass)) return false;
            VkImageView two[2] = {msc, msd};
            VkFramebufferCreateInfo rf = fb;
            rf.renderPass = g.ms_read_pass;
            rf.attachmentCount = 2;
            rf.pAttachments = two;
            if (vkCreateFramebuffer(g.dev, &rf, nullptr, &g.ms_read_fb)) return false;
        }
    }
    VkImageView ed;
    if (!make_image(g.env_depth, ed, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, ENV_SIZE, ENV_SIZE)) return false;
    VkImageView env_view[6];
    for (int i = 0; i < 6; i++) {
        if (!make_image(g.env[i], env_view[i], g_pic_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                        VK_IMAGE_ASPECT_COLOR_BIT, ENV_SIZE, ENV_SIZE))
            return false;
        VkImageView v2[2] = {env_view[i], ed};
        VkFramebufferCreateInfo ef = fb;
        ef.renderPass = g.env_pass;
        ef.pAttachments = v2;
        ef.width = ef.height = ENV_SIZE;
        if (vkCreateFramebuffer(g.dev, &ef, nullptr, &g.env_fb[i])) return false;
    }
    // the mirror
    g.rvm_w = std::max(W43 / 2, 1);
    g.rvm_h = std::max(H / 7, 1);
    VkImageView rv, rd;
    if (!make_buffer(g.rvm_rb, &g.rvm_rb_map, (VkDeviceSize)g.rvm_w * g.rvm_h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT)) return false;
    if (!make_image(g.rvm, rv, g_pic_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, g.rvm_w, g.rvm_h) ||
        !make_image(g.rvm_depth, rd, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT, g.rvm_w, g.rvm_h))
        return false;
    g.rvm_depth_copy = VK_NULL_HANDLE;
    g.rvm_depth_copy_view = VK_NULL_HANDLE;
    if (g.depth_copy) {                     // the mirror's soft sprites' copy of its depth (rvm_draws); none: the mirror's are flat as before
        VkImage copy = VK_NULL_HANDLE;
        VkImageView copy_view = VK_NULL_HANDLE;
        if (make_image(copy, copy_view, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, g.rvm_w,
                       g.rvm_h))
            g.rvm_depth_copy = copy, g.rvm_depth_copy_view = copy_view;
    }
    {
        VkImageView rvv[2] = {rv, rd};
        VkFramebufferCreateInfo rf = fb;
        rf.renderPass = g.env_pass;
        rf.pAttachments = rvv;
        rf.width = g.rvm_w;
        rf.height = g.rvm_h;
        if (vkCreateFramebuffer(g.dev, &rf, nullptr, &g.rvm_fb)) return false;
    }
    // Shadows: High. The shadows over the mirror: its colour alone, its depth being read
    {
        g.rvm_depth_view = rd;
        VkAttachmentDescription ma = at[0];
        ma.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        ma.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        ma.initialLayout = ma.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference mcr = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription msub = {};
        msub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        msub.colorAttachmentCount = 1;
        msub.pColorAttachments = &mcr;
        VkRenderPassCreateInfo mrp = rp;
        mrp.attachmentCount = 1;
        mrp.pAttachments = &ma;
        mrp.pSubpasses = &msub;
        if (vkCreateRenderPass(g.dev, &mrp, nullptr, &g.rvm_post_pass)) return false;
        VkFramebufferCreateInfo mf = fb;
        mf.renderPass = g.rvm_post_pass;
        mf.attachmentCount = 1;
        mf.pAttachments = &rv;
        mf.width = g.rvm_w;
        mf.height = g.rvm_h;
        if (vkCreateFramebuffer(g.dev, &mf, nullptr, &g.rvm_post_fb)) return false;
    }
    // and the map of the cars as the sun sees them: depth alone
    {
        // (Ultra, cells of 1024 and a map of 8192 x 10240, 320 MB, removed 2026-12-04 on the user's word: no gain worth its cost)
        g.shadow_cell = g_cfg.shadows == 2 ? 512 : 256;     // (4, the working build's Optimized: High's)
        // Very High has two rows more below the glass, for the tunnels' lamps (native.cpp, "the tunnels' lamps")
        g.lamp_row = g_cfg.shadows == 2;     // 4096 x 5120, 80 MB
        int rows = kShadowRows + (g.lamp_row ? kLampRows : 0);
        if ((uint32_t)(g.shadow_cell * rows) > g.props.limits.maxImageDimension2D) g.shadow_cell = 512;
        g.shadow_h = g.shadow_cell * rows;
        g.shadow_ready = false;
        g.shadow_fresh = true;
        if (!make_image(g.shadow_map, g.shadow_view, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT, g.shadow_cell * kShadowAcross, g.shadow_h))
            return false;
        // LOAD: only the cells in use are cleared (draw_shadow_map), the rest is left as it was
        VkAttachmentDescription sa = at[1];
        sa.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        sa.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        sa.initialLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        sa.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference sdr = {0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription ssub = {};
        ssub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        ssub.pDepthStencilAttachment = &sdr;
        VkRenderPassCreateInfo srp = rp;
        srp.attachmentCount = 1;
        srp.pAttachments = &sa;
        srp.pSubpasses = &ssub;
        if (vkCreateRenderPass(g.dev, &srp, nullptr, &g.shadow_pass)) return false;
        VkFramebufferCreateInfo sf = fb;
        sf.renderPass = g.shadow_pass;
        sf.attachmentCount = 1;
        sf.pAttachments = &g.shadow_view;
        sf.width = g.shadow_cell * kShadowAcross;
        sf.height = g.shadow_h;
        if (vkCreateFramebuffer(g.dev, &sf, nullptr, &g.shadow_fb)) return false;
        // the sun's own depth (sun_depth_own) in single samples: cleared as the picture's is, read by copies after it
        if (g.samples == VK_SAMPLE_COUNT_1_BIT) {
            VkAttachmentDescription za = at[1];
            za.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            za.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            za.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            za.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            VkRenderPassCreateInfo zrp = srp;
            zrp.pAttachments = &za;
            if (vkCreateRenderPass(g.dev, &zrp, nullptr, &g_sun_pass)) g_sun_pass = VK_NULL_HANDLE;
        }
        // its coarse sketch: what is not made in a frame is never read in it (shadow_occ makes every cell a shadow reads)
        g.occ_ok = false;
        if (!make_image(g.occ, g.occ_view, VK_FORMAT_R8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                        64 * kShadowAcross, 64 * kShadowDown))
            return false;
        VkAttachmentDescription oa = at[0];
        oa.format = VK_FORMAT_R8_UNORM;
        oa.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        oa.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        oa.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        oa.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference ocr = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription osub = {};
        osub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        osub.colorAttachmentCount = 1;
        osub.pColorAttachments = &ocr;
        VkRenderPassCreateInfo orp = rp;
        orp.attachmentCount = 1;
        orp.pAttachments = &oa;
        orp.pSubpasses = &osub;
        if (vkCreateRenderPass(g.dev, &orp, nullptr, &g.occ_pass)) return false;
        VkFramebufferCreateInfo of = fb;
        of.renderPass = g.occ_pass;
        of.attachmentCount = 1;
        of.pAttachments = &g.occ_view;
        of.width = 64 * kShadowAcross;
        of.height = 64 * kShadowDown;
        if (vkCreateFramebuffer(g.dev, &of, nullptr, &g.occ_fb)) return false;
    }
    // Ambient Occlusion: its image, half the picture each way, and the pass that makes it
    {
        g.ao_w = (W + 1) / 2, g.ao_h = (H + 1) / 2;
        if (!make_image(g.depth_world, g.depth_world_view, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT))
            return false;
        g.world_ready = false;
        if (!make_image(g.ao, g.ao_view, VK_FORMAT_R8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT, g.ao_w,
                        g.ao_h))
            return false;
        VkAttachmentDescription aa = at[0];
        aa.format = VK_FORMAT_R8_UNORM;
        aa.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        aa.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        aa.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        aa.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference acr = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription asub = {};
        asub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        asub.colorAttachmentCount = 1;
        asub.pColorAttachments = &acr;
        VkRenderPassCreateInfo arp = rp;
        arp.attachmentCount = 1;
        arp.pAttachments = &aa;
        arp.pSubpasses = &asub;
        if (vkCreateRenderPass(g.dev, &arp, nullptr, &g.ao_pass)) return false;
        VkFramebufferCreateInfo af = fb;
        af.renderPass = g.ao_pass;
        af.attachmentCount = 1;
        af.pAttachments = &g.ao_view;
        af.width = g.ao_w;
        af.height = g.ao_h;
        if (vkCreateFramebuffer(g.dev, &af, nullptr, &g.ao_fb)) return false;
    }
    // the working build's Optimized (was Advanced 2; the half, Advanced 1, dropped on the user's word): the smoke's own image and pass
    g.smoke_ok = false;
    g.smoke = VK_NULL_HANDLE;
    if (g.depth_copy && g.samples == VK_SAMPLE_COUNT_1_BIT) {
        g.smoke_w = std::max(W / 4, 1), g.smoke_h = std::max(H / 4, 1);
        if (!make_image(g.smoke, g.smoke_view, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                        VK_IMAGE_ASPECT_COLOR_BIT, g.smoke_w, g.smoke_h))
            return false;
        VkAttachmentDescription ka = at[0];
        ka.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ka.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        ka.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        ka.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        ka.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference kcr = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription ksub = {};
        ksub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        ksub.colorAttachmentCount = 1;
        ksub.pColorAttachments = &kcr;
        VkRenderPassCreateInfo krp = rp;
        krp.attachmentCount = 1;
        krp.pAttachments = &ka;
        krp.pSubpasses = &ksub;
        if (vkCreateRenderPass(g.dev, &krp, nullptr, &g.smoke_pass)) return false;
        VkFramebufferCreateInfo kf = fb;
        kf.renderPass = g.smoke_pass;
        kf.attachmentCount = 1;
        kf.pAttachments = &g.smoke_view;
        kf.width = g.smoke_w;
        kf.height = g.smoke_h;
        if (vkCreateFramebuffer(g.dev, &kf, nullptr, &g.smoke_fb)) return false;
    }
    // Bloom (NFS ProStreet's): half the picture, then two of a quarter, RGBA8; each pass clears what it writes as its passes do
    g.bloom_ok = g.bloom_fresh = false;
    {
        g.bloom_w[0] = std::max(W / 2, 1), g.bloom_h[0] = std::max(H / 2, 1);
        g.bloom_w[1] = g.bloom_w[2] = std::max(W / 2 / 2, 1), g.bloom_h[1] = g.bloom_h[2] = std::max(H / 2 / 2, 1);
        VkAttachmentDescription la_ = at[0];
        la_.format = VK_FORMAT_R8G8B8A8_UNORM;
        la_.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        la_.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        la_.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        la_.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference lcr = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription lsub = {};
        lsub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        lsub.colorAttachmentCount = 1;
        lsub.pColorAttachments = &lcr;
        VkRenderPassCreateInfo lrp = rp;
        lrp.attachmentCount = 1;
        lrp.pAttachments = &la_;
        lrp.pSubpasses = &lsub;
        if (vkCreateRenderPass(g.dev, &lrp, nullptr, &g.bloom_pass)) return false;
        for (int i = 0; i < 3; i++) {
            if (!make_image(g.bloom_img[i], g.bloom_view[i], VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                            VK_IMAGE_ASPECT_COLOR_BIT, g.bloom_w[i], g.bloom_h[i]))
                return false;
            VkFramebufferCreateInfo lf = fb;
            lf.renderPass = g.bloom_pass;
            lf.attachmentCount = 1;
            lf.pAttachments = &g.bloom_view[i];
            lf.width = g.bloom_w[i];
            lf.height = g.bloom_h[i];
            if (vkCreateFramebuffer(g.dev, &lf, nullptr, &g.bloom_fb[i])) return false;
        }
        g.bloom_ok = true;
    }
    // the sphere map: kept from frame to frame
    VkImageView sv;
    if (!make_buffer(g.sphere_rb, &g.sphere_rb_map, SPHERE_SIZE * SPHERE_SIZE * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT)) return false;
    if (!make_image(g.sphere, sv, g_color_format,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT, SPHERE_SIZE, SPHERE_SIZE))
        return false;
    VkAttachmentDescription fa = at[0];
    fa.format = g_color_format;             // the sphere map stays 8 bits (the game reads it as a texture)
    fa.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    fa.initialLayout = fa.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkAttachmentReference fr = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription fs = {};
    fs.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    fs.colorAttachmentCount = 1;
    fs.pColorAttachments = &fr;
    VkRenderPassCreateInfo frp = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    frp.attachmentCount = 1;
    frp.pAttachments = &fa;
    frp.subpassCount = 1;
    frp.pSubpasses = &fs;
    frp.dependencyCount = getenv("HP2_NODEPS") ? 0 : 2;
    frp.pDependencies = kDeps;
    if (vkCreateRenderPass(g.dev, &frp, nullptr, &g.fold_pass)) return false;
    VkFramebufferCreateInfo sfb = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    sfb.renderPass = g.fold_pass;
    sfb.attachmentCount = 1;
    sfb.pAttachments = &sv;
    sfb.width = sfb.height = SPHERE_SIZE;
    sfb.layers = 1;
    if (vkCreateFramebuffer(g.dev, &sfb, nullptr, &g.sphere_fb)) return false;
    // an effect on the picture: colour only, the depth is being read
    VkAttachmentDescription pa = at[0];
    pa.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    pa.initialLayout = pa.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    frp.pAttachments = &pa;
    if (vkCreateRenderPass(g.dev, &frp, nullptr, &g.post_pass)) return false;
    frp.pAttachments = &fa;
    VkFramebufferCreateInfo pfb = sfb;
    pfb.renderPass = g.post_pass;
    pfb.pAttachments = &cv;
    pfb.width = W;
    pfb.height = H;
    if (vkCreateFramebuffer(g.dev, &pfb, nullptr, &g.post_fb)) return false;
    g.dof_fb = VK_NULL_HANDLE;              // the same pass on the depth of field's own image (dof_across)
    if (g.dof_view) {
        VkFramebufferCreateInfo dfb = pfb;
        dfb.pAttachments = &g.dof_view;
        if (vkCreateFramebuffer(g.dev, &dfb, nullptr, &g.dof_fb)) g.dof_fb = VK_NULL_HANDLE;
    }
    g.dof_mask_fb = VK_NULL_HANDLE;         // (D1: the same pass on the tiles' mask)
    if (g.dof_fb && g.dof_mask_view) {
        VkFramebufferCreateInfo mfb = pfb;
        mfb.pAttachments = &g.dof_mask_view;
        mfb.width = (uint32_t)g.dof_mw, mfb.height = (uint32_t)g.dof_mh;
        if (vkCreateFramebuffer(g.dev, &mfb, nullptr, &g.dof_mask_fb)) g.dof_mask_fb = VK_NULL_HANDLE;
    }
    // the same pass on the scene's first level (post_begin); HP2_POSTSWAP=0: the copies as before
    g.post_swap = false;
    g.post_scene_fb = VK_NULL_HANDLE;
    g.grade_color_set = g.smaa_color_set = VK_NULL_HANDLE;
    if (!g_d3d11 && !(getenv("HP2_POSTSWAP") && atoi(getenv("HP2_POSTSWAP")) == 0)) {
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = g.scene;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = g_pic_format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView first = VK_NULL_HANDLE;
        VkFramebufferCreateInfo sfb0 = pfb;
        sfb0.pAttachments = &first;
        if (vkCreateImageView(g.dev, &vi, nullptr, &first) == VK_SUCCESS && vkCreateFramebuffer(g.dev, &sfb0, nullptr, &g.post_scene_fb) == VK_SUCCESS)
            g.post_swap = true;
    }

    VkDescriptorSetLayoutBinding sb = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo sl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    sl.bindingCount = 1;
    sl.pBindings = &sb;
    if (vkCreateDescriptorSetLayout(g.dev, &sl, nullptr, &g.set_layout)) return false;
    // the lights, and the merged draws' matrices and lights
    // the lights are read by the shadows' fragment shader too: the tunnel lamps' blocks (native.cpp, lamps_pick)
    // and S2's (a run as one draw of the GPU's): the vertex buffer, for native.vert's PULL (pull_begin writes it)
    pull_decide();
    VkDescriptorSetLayoutBinding lb[3] = {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                          {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
                                          {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo ll = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    ll.bindingCount = g_pull_on ? 3 : 2;
    ll.pBindings = lb;
    if (!merge_room(kMergeDrawsStart, kMergeCmdsStart)) return false;
    if (vkCreateDescriptorSetLayout(g.dev, &ll, nullptr, &g.light_layout)) return false;
    VkDescriptorSetLayoutBinding pb[3] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                          {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                          {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo psl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    psl.bindingCount = 3;
    psl.pBindings = pb;
    if (vkCreateDescriptorSetLayout(g.dev, &psl, nullptr, &g.post_set_layout)) return false;
    // the renderer's own sets and kTexSets of the textures'; the textures past those have pools of their own (texture_set)
    VkDescriptorPoolSize dps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kTexSets + 101 + kTrailMax}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3}};
    VkDescriptorPoolCreateInfo dp = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dp.maxSets = kTexSets + 53 + kTrailMax;     // (+ 4 for Bloom's three, 2026-12-04; + 1 for the window's one pass; + 3 for ProStreet's smoke; + 1 the mirror's world;
                                                // + the trail's ring, 2026-12-10; + 2 the depth of field's at the picture's size, 2026-12-16;
                                                // + 2 its across pass's on the picture itself, D1 + T1 2026-12-17)
    dp.poolSizeCount = 2;
    dp.pPoolSizes = dps;
    if (vkCreateDescriptorPool(g.dev, &dp, nullptr, &g.pool)) return false;
    // the textures in one array (BINDLESS): its set, before any bind_view, so that every set of one texture has its place in it
    g_slot_of.clear();
    g_slot_free.clear();
    g_slot_later.clear();
    g_slot_top = 0;
    g_slot_full = false;
    g.array_layout = VK_NULL_HANDLE;
    g.array_pool = VK_NULL_HANDLE;
    g.array_set = VK_NULL_HANDLE;
    if (g.bindless) {
        // binding 1 (2026-12-15): every place again, the same image with its sampler's twin without the anisotropy (the own AF, slot_put)
        const VkDescriptorSetLayoutBinding ab[2] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, g.tex_slots, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                                    {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, g.tex_slots, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
        const VkDescriptorBindingFlags abf[2] = {VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT,
                                                 VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT};
        VkDescriptorSetLayoutBindingFlagsCreateInfo bfi = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
        bfi.bindingCount = 2;
        bfi.pBindingFlags = abf;
        VkDescriptorSetLayoutCreateInfo al = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, &bfi};
        al.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
        al.bindingCount = 2;
        al.pBindings = ab;
        VkDescriptorPoolSize aps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, g.tex_slots * 2};
        VkDescriptorPoolCreateInfo ap = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        ap.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
        ap.maxSets = 1;
        ap.poolSizeCount = 1;
        ap.pPoolSizes = &aps;
        VkDescriptorSetAllocateInfo aa = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        aa.descriptorSetCount = 1;
        if (vkCreateDescriptorSetLayout(g.dev, &al, nullptr, &g.array_layout) || vkCreateDescriptorPool(g.dev, &ap, nullptr, &g.array_pool) ||
            (aa.descriptorPool = g.array_pool, aa.pSetLayouts = &g.array_layout, vkAllocateDescriptorSets(g.dev, &aa, &g.array_set))) {
            fprintf(g_hle_log, "native: the textures' array could not be made: one set a texture, as before\n");
            g.bindless = false;
            g.array_set = VK_NULL_HANDLE;
        }
    }
    pull_make();                            // S2's pass (its vertex shaders are the textures' array's: after it)
    for (int i = 0; i < 32; i++) {
        VkSamplerCreateInfo sa = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sa.addressModeU = i & 1 ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sa.addressModeV = i & 2 ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sa.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sa.magFilter = i & 4 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        sa.minFilter = i & 8 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        sa.mipmapMode = i & 16 || g.smooth ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sa.maxLod = VK_LOD_CLAMP_NONE;
        if (g.aniso && (i & 8)) {
            sa.anisotropyEnable = VK_TRUE;
            sa.maxAnisotropy = (float)g.aniso;
        }
        if (vkCreateSampler(g.dev, &sa, nullptr, &g.sampler[i])) return false;
        g.iso_sampler[i] = g.sampler[i];
        if (sa.anisotropyEnable) {
            sa.anisotropyEnable = VK_FALSE;
            sa.maxAnisotropy = 1.0f;
            if (vkCreateSampler(g.dev, &sa, nullptr, &g.iso_sampler[i])) return false;
        }
        sa.mipmapMode = i & 16 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sa.anisotropyEnable = VK_FALSE;
        sa.maxAnisotropy = 1.0f;
        if (vkCreateSampler(g.dev, &sa, nullptr, &g.exact_sampler[i])) return false;
    }
    fprintf(g_hle_log, "native: the own anisotropic filter (2026-12-16 01:20): the card's anisotropy where the texture is minified both ways, "
                       "the game's filter where a texel is a pixel or more both ways, 2 or 4 reads along (the most %d) where it is squeezed "
                       "along and bigger across: %s\n",
            own_af_on() ? 2 << (own_af_bits() >> 29) : 0,
            own_af_on()                                    ? "on (HP2_OWNAF=0 off)"
            : !g.aniso                                     ? "not needed (no anisotropy)"
            : getenv("HP2_OWNAF") && !atoi(getenv("HP2_OWNAF")) ? "off (HP2_OWNAF=0), the card's anisotropy"
                                                           : "off (no textures' array: the textures' own sets, D3D11), the card's anisotropy");

    VkDescriptorSetAllocateInfo la = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    la.descriptorPool = g.pool;
    la.descriptorSetCount = 1;
    la.pSetLayouts = &g.light_layout;
    if (vkAllocateDescriptorSets(g.dev, &la, &g.light_set)) return false;
    bind_frame_buffers();
    la.pSetLayouts = &g.set_layout;
    for (int i = 0; i < 6; i++) {
        if (vkAllocateDescriptorSets(g.dev, &la, &g.env_set[i])) return false;
        bind_view(g.env_set[i], env_view[i], g.sampler[4 | 8]);
    }
    if (vkAllocateDescriptorSets(g.dev, &la, &g.sphere_set)) return false;
    bind_view(g.sphere_set, sv, g.sampler[4 | 8]);
    VkImageView spv;
    if (!make_image(g.sphere_prev, spv, g_color_format, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, SPHERE_SIZE, SPHERE_SIZE))
        return false;
    if (vkAllocateDescriptorSets(g.dev, &la, &g.sphere_prev_set)) return false;
    bind_view(g.sphere_prev_set, spv, g.sampler[0]);
    if (vkAllocateDescriptorSets(g.dev, &la, &g.rvm_set)) return false;
    bind_view(g.rvm_set, rv, g.sampler[4 | 8]);
    if (vkAllocateDescriptorSets(g.dev, &la, &g.prev_set)) return false;
    bind_view(g.prev_set, prev_view, g.sampler[4 | 8]);
    // the trail's ring (g_trail): a set each, bound as its picture is made (trail_make); the pass that mixes two of them into g.prev
    // over the first copied there (trail_mix), its frame buffer and layout. Its pipelines are made at a frame, by the mix's weight.
    {
        const auto destroy = (PFN_vkDestroyPipeline)vkGetDeviceProcAddr(g.dev, "vkDestroyPipeline");
        for (auto &tp : g_trail_pipes)
            if (tp.second && destroy) destroy(g.dev, tp.second, nullptr);
        g_trail_pipes.clear();
        g_trail_made = g_trail_next = 0;
        g_trail_pass = VK_NULL_HANDLE, g_trail_fb = VK_NULL_HANDLE, g_trail_layout = VK_NULL_HANDLE;
        bool sets = true;
        for (TrailPic &t : g_trail) {
            t = TrailPic();
            if (sets && vkAllocateDescriptorSets(g.dev, &la, &t.set)) t.set = VK_NULL_HANDLE, sets = false;
        }
        VkAttachmentDescription a = {};
        a.format = g_color_format;
        a.samples = VK_SAMPLE_COUNT_1_BIT;
        a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        a.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference r = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sd = {};
        sd.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sd.colorAttachmentCount = 1;
        sd.pColorAttachments = &r;
        const VkSubpassDependency deps[2] = {
            {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
             VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
            {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
             VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 0}};
        VkRenderPassCreateInfo rp = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount = 1;
        rp.pAttachments = &a;
        rp.subpassCount = 1;
        rp.pSubpasses = &sd;
        rp.dependencyCount = 2;
        rp.pDependencies = deps;
        VkPipelineLayoutCreateInfo tl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        tl.setLayoutCount = 1;
        tl.pSetLayouts = &g.set_layout;
        if (vkCreateRenderPass(g.dev, &rp, nullptr, &g_trail_pass)) g_trail_pass = VK_NULL_HANDLE;
        if (g_trail_pass) {
            VkFramebufferCreateInfo tf = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            tf.renderPass = g_trail_pass;
            tf.attachmentCount = 1;
            tf.pAttachments = &prev_view;
            tf.width = W;
            tf.height = H;
            tf.layers = 1;
            if (vkCreateFramebuffer(g.dev, &tf, nullptr, &g_trail_fb)) g_trail_fb = VK_NULL_HANDLE;
        }
        if (vkCreatePipelineLayout(g.dev, &tl, nullptr, &g_trail_layout)) g_trail_layout = VK_NULL_HANDLE;
    }
    la.pSetLayouts = &g.post_set_layout;
    if (vkAllocateDescriptorSets(g.dev, &la, &g.post_set)) return false;
    {
        VkDescriptorImageInfo pi[3] = {{g.sampler[0], dv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {g.sampler[0], palette_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {g.sampler[4 | 8], scene_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        VkWriteDescriptorSet pw[3] = {};
        for (uint32_t i = 0; i < 3; i++) {
            pw[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            pw[i].dstSet = g.post_set;
            pw[i].dstBinding = i;
            pw[i].descriptorCount = 1;
            pw[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            pw[i].pImageInfo = &pi[i];
        }
        vkUpdateDescriptorSets(g.dev, 3, pw, 0, nullptr);
    }
    // the depth of field at the picture's size (dof_across): the post set's three, the third the scene's copy (across) or its own image
    // (down), both by the linear sampler without the anisotropy
    g.dof_read_set = g.dof_set = VK_NULL_HANDLE;
    if (g.dof_fb) {
        const VkImageView third[2] = {scene_view, g.dof_view};
        VkDescriptorSet made[2] = {};
        bool ok = true;
        for (int k = 0; k < 2 && ok; k++) {
            ok = vkAllocateDescriptorSets(g.dev, &la, &made[k]) == VK_SUCCESS;
            if (!ok) break;
            VkDescriptorImageInfo pi[3] = {{g.sampler[0], dv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                           {g.sampler[0], palette_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                           {g.iso_sampler[4 | 8], third[k], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
            VkWriteDescriptorSet pw[3] = {};
            for (uint32_t i = 0; i < 3; i++) {
                pw[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                pw[i].dstSet = made[k];
                pw[i].dstBinding = i;
                pw[i].descriptorCount = 1;
                pw[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                pw[i].pImageInfo = &pi[i];
            }
            vkUpdateDescriptorSets(g.dev, 3, pw, 0, nullptr);
        }
        if (ok) g.dof_read_set = made[0], g.dof_set = made[1];
    }
    // (T1: the across pass's on the picture itself, g.color: dof_color_set the depth first, D1's dof_mask_set the mask)
    g.dof_mask_set = g.dof_color_set = VK_NULL_HANDLE;
    for (int k = 0; k < 2 && g.dof_read_set; k++) {
        if (k == 0 && !g.dof_mask_fb) continue;
        VkDescriptorSet &set = k == 0 ? g.dof_mask_set : g.dof_color_set;
        if (vkAllocateDescriptorSets(g.dev, &la, &set) != VK_SUCCESS) {
            set = VK_NULL_HANDLE;
            continue;
        }
        VkDescriptorImageInfo pi[3] = {{g.sampler[0], k == 0 ? g.dof_mask_view : dv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {g.sampler[0], palette_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {g.iso_sampler[4 | 8], cv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        VkWriteDescriptorSet pw[3] = {};
        for (uint32_t i = 0; i < 3; i++) {
            pw[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            pw[i].dstSet = set;
            pw[i].dstBinding = i;
            pw[i].descriptorCount = 1;
            pw[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            pw[i].pImageInfo = &pi[i];
        }
        vkUpdateDescriptorSets(g.dev, 3, pw, 0, nullptr);
    }
    fprintf(g_hle_log, "native: the depth of field at the picture's size (2026-12-16, with Detail at Maximum): %s\n",
            g.dof_set ? "ready (HP2_DOFFULL=0 never)" : g_d3d11 ? "not on Direct3D 11 (the one from the picture's level of a GS pixel)" : "COULD NOT BE MADE (the one from the picture's level of a GS pixel)");
    // the same for the shadows over the mirror: the mirror's depth
    if (vkAllocateDescriptorSets(g.dev, &la, &g.rvm_post_set)) return false;
    {
        VkDescriptorImageInfo pi[3] = {{g.sampler[0], g.rvm_depth_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {g.sampler[0], palette_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {g.sampler[4 | 8], scene_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        VkWriteDescriptorSet pw[3] = {};
        for (uint32_t i = 0; i < 3; i++) {
            pw[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            pw[i].dstSet = g.rvm_post_set;
            pw[i].dstBinding = i;
            pw[i].descriptorCount = 1;
            pw[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            pw[i].pImageInfo = &pi[i];
        }
        vkUpdateDescriptorSets(g.dev, 3, pw, 0, nullptr);
    }
    la.pSetLayouts = &g.set_layout;
    if (vkAllocateDescriptorSets(g.dev, &la, &g.shadow_set)) return false;
    bind_view(g.shadow_set, g.shadow_view, g.sampler[0]);
    if (vkAllocateDescriptorSets(g.dev, &la, &g.occ_set)) return false;
    bind_view(g.occ_set, g.occ_view, g.sampler[0]);
    if (vkAllocateDescriptorSets(g.dev, &la, &g.ao_set)) return false;
    bind_view(g.ao_set, g.ao_view, g.sampler[0]);
    if (vkAllocateDescriptorSets(g.dev, &la, &g.ao_world_set)) return false;
    bind_view(g.ao_world_set, g.depth_world_view, g.sampler[0]);
    aopyr_make(dv);                         // AO's depth pyramid (2026-12-11)
    for (int i = 0; i < 3 && g.bloom_ok; i++) {    // Bloom's images, read through the linear filter, clamped (its samplers')
        if (vkAllocateDescriptorSets(g.dev, &la, &g.bloom_set[i])) return false;
        bind_view(g.bloom_set[i], g.bloom_view[i], g.sampler[4 | 8]);
    }
    if (g.depth_copy) {
        if (vkAllocateDescriptorSets(g.dev, &la, &g.soft_set)) return false;
        bind_view(g.soft_set, g.depth_copy_view, g.sampler[0]);
    }
    // the depth itself for the soft sprites, read-only (pass_ro); one sample only, HP2_SOFTLIVE=0: the copy always
    g.soft_live_set = VK_NULL_HANDLE;
    if (g.depth_copy && g.pass_ro && g.samples == VK_SAMPLE_COUNT_1_BIT && !(getenv("HP2_SOFTLIVE") && atoi(getenv("HP2_SOFTLIVE")) == 0) &&
        vkAllocateDescriptorSets(g.dev, &la, &g.soft_live_set) == VK_SUCCESS) {
        VkDescriptorImageInfo ii = {g.sampler[0], dv, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = g.soft_live_set;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &ii;
        vkUpdateDescriptorSets(g.dev, 1, &w, 0, nullptr);
    }
    g.rvm_soft_set = VK_NULL_HANDLE;
    if (g.rvm_depth_copy) {
        if (vkAllocateDescriptorSets(g.dev, &la, &g.rvm_soft_set)) return false;
        bind_view(g.rvm_soft_set, g.rvm_depth_copy_view, g.sampler[0]);
    }
    if (g.smoke) {                          // the smoke's image, read through the linear filter when it is laid over the picture
        if (vkAllocateDescriptorSets(g.dev, &la, &g.smoke_set)) return false;
        bind_view(g.smoke_set, g.smoke_view, g.sampler[4 | 8]);
    }
    if (g.ms_read_pass) {                   // the post set's three, the first the samples' depth as the pass over them has it
        la.pSetLayouts = &g.post_set_layout;
        if (vkAllocateDescriptorSets(g.dev, &la, &g.ms_post_set)) return false;
        VkDescriptorImageInfo pi[3] = {{g.sampler[0], g.depth_ms_view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
                                       {g.sampler[0], palette_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {g.sampler[4 | 8], scene_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        VkWriteDescriptorSet pw[3] = {};
        for (uint32_t i = 0; i < 3; i++) {
            pw[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            pw[i].dstSet = g.ms_post_set;
            pw[i].dstBinding = i;
            pw[i].descriptorCount = 1;
            pw[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            pw[i].pImageInfo = &pi[i];
        }
        vkUpdateDescriptorSets(g.dev, 3, pw, 0, nullptr);
        la.pSetLayouts = &g.set_layout;
    }

    // with the textures in one array, the array is set 3 (set 2: the soft sprites' copy of the depth, in soft_layout; here only so that
    // the two layouts are one and the same, and what is bound for one stays bound for the other)
    VkDescriptorSetLayout both[4] = {g.set_layout, g.light_layout, g.set_layout, g.array_layout};
    VkPushConstantRange pc = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount = g.bindless ? 4 : 2;
    li.pSetLayouts = both;
    li.pushConstantRangeCount = 1;
    li.pPushConstantRanges = &pc;
    if (vkCreatePipelineLayout(g.dev, &li, nullptr, &g.layout)) return false;
    VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].pName = "main";
    // the scene's (with the textures in one array: bl_*); the shadow map's casters keep the plain ones (draw_shadow_map binds sets)
    const bool bl = g.bindless;
    // (the window of textures: the w_ ones, D3D11's)
    g_texwin = g_d3d11 && !bl && !(getenv("HP2_TEXWIN") && atoi(getenv("HP2_TEXWIN")) == 0);
    const bool tw = g_texwin;
    g_texarr = tw && !(getenv("HP2_TEXARR") && atoi(getenv("HP2_TEXARR")) == 0);
    const VkShaderModule vert_old = bl ? shader(kVertBl, sizeof kVertBl) : tw ? shader(kVertW, sizeof kVertW) : shader(kVert, sizeof kVert),
                         frag_old = bl ? shader(kFragBl, sizeof kFragBl) : tw ? shader(kFragW, sizeof kFragW) : shader(kFrag, sizeof kFrag);
    const VkShaderModule vert_clip = g.clip_far ? bl ? shader(kVertClipBl, sizeof kVertClipBl) : tw ? shader(kVertClipW, sizeof kVertClipW)
                                                                                                 : shader(kVertClip, sizeof kVertClip) : VK_NULL_HANDLE;
    const VkShaderModule frag_clip = g.clip_far ? bl ? shader(kFragClipBl, sizeof kFragClipBl) : tw ? shader(kFragClipW, sizeof kFragClipW)
                                                                                                 : shader(kFragClip, sizeof kFragClip) : VK_NULL_HANDLE;
    const VkShaderModule vert_plain = bl || tw ? shader(kVert, sizeof kVert) : vert_old, frag_plain = bl || tw ? shader(kFrag, sizeof kFrag) : frag_old;
    const VkShaderModule vert_clip_plain = (bl || tw) && g.clip_far ? shader(kVertClip, sizeof kVertClip) : vert_clip;
    const VkShaderModule frag_clip_plain = (bl || tw) && g.clip_far ? shader(kFragClip, sizeof kFragClip) : frag_clip;
    g.scene_frag[0] = frag_old, g.scene_frag[1] = frag_clip, g.scene_frag[2] = VK_NULL_HANDLE;
    // the cars' blended layers by the GS's whole-number depth test (native.cpp, kTieFlag): native.frag with GS_TIE, as the scene's
    // own are made (on D3D11 too since 2026-12-15, the user's «Да, добавь»: its table has the plain and the window's ones)
    const bool tie_on = native_car_tie_on();
    const VkShaderModule tie_old = !tie_on ? VK_NULL_HANDLE : bl ? shader(kFragTieBl, sizeof kFragTieBl) : tw ? shader(kFragTieW, sizeof kFragTieW)
                                                                                                         : shader(kFragTie, sizeof kFragTie);
    const VkShaderModule tie_clip = !tie_on || !g.clip_far ? VK_NULL_HANDLE
                                    : bl ? shader(kFragTieClipBl, sizeof kFragTieClipBl) : tw ? shader(kFragTieClipW, sizeof kFragTieClipW)
                                                                                              : shader(kFragTieClip, sizeof kFragTieClip);
    g.tie_frag[0] = tie_old, g.tie_frag[1] = tie_clip;
    memset(g.tie, 0, sizeof g.tie), memset(g.tie_pull, 0, sizeof g.tie_pull);
    memset(g.tie_alpha, 0, sizeof g.tie_alpha), memset(g.tie_pull_alpha, 0, sizeof g.tie_pull_alpha);
    // S2 ("a run as one draw of the GPU's"): the scene's pipelines again with native.vert's PULL, which reads its vertices itself
    const VkShaderModule vert_pull = g_pull_on ? shader(kVertPullBl, sizeof kVertPullBl) : VK_NULL_HANDLE;
    const VkShaderModule vert_pull_clip = g_pull_on && g.clip_far ? shader(kVertPullClipBl, sizeof kVertPullClipBl) : VK_NULL_HANDLE;
    g_pull_twins_ok = vert_pull != VK_NULL_HANDLE;
    VkPipelineVertexInputStateCreateInfo vin_none = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    // the old shaders as well only for HP2_PERFAB's comparison, or where there is no clip distance
    const bool old_too = getenv("HP2_PERFAB") != nullptr || getenv("HP2_PIXAB") != nullptr;
    // the shader's constant: ALPHA_TEST
    VkBool32 spec_alpha_test = VK_TRUE;
    VkSpecializationMapEntry spec_entry = {0, 0, sizeof(VkBool32)};
    VkSpecializationInfo spec = {1, &spec_entry, sizeof spec_alpha_test, &spec_alpha_test};
    // the second binding is the same buffer again, for the place of a vertex in the picture halfway (a_pos_mid): from further on
    // in the buffer for a draw with a second copy of its vertices (NativeDraw::mid_verts), else the vertex itself
    VkVertexInputBindingDescription bind[2] = {{0, sizeof(NativeVertex), VK_VERTEX_INPUT_RATE_VERTEX}, {1, sizeof(NativeVertex), VK_VERTEX_INPUT_RATE_VERTEX}};
    // (and its w, a_mid_r: what native.vert's MID_W draws carry there, the sprite's distance now over the halfway one; and its
    // colour, a_col_mid: the sprite's halfway; and its s and t, a_st_mid: SHEET's, the particle's cell of the sheet a frame before)
    VkVertexInputAttributeDescription attr[9] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
                                                 {1, 0, VK_FORMAT_R8G8B8A8_UNORM, 12},
                                                 {2, 0, VK_FORMAT_R32G32_SFLOAT, 16},
                                                 {3, 0, VK_FORMAT_R8G8B8A8_SNORM, 24},
                                                 {4, 0, VK_FORMAT_R32_SFLOAT, 28},
                                                 {5, 1, VK_FORMAT_R32G32B32_SFLOAT, 0},
                                                 {6, 1, VK_FORMAT_R32_SFLOAT, 28},
                                                 {7, 1, VK_FORMAT_R8G8B8A8_UNORM, 12},
                                                 {8, 1, VK_FORMAT_R32G32_SFLOAT, 16}};
    VkPipelineVertexInputStateCreateInfo vin = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vin.vertexBindingDescriptionCount = 2;
    vin.pVertexBindingDescriptions = bind;
    vin.vertexAttributeDescriptionCount = 9;
    vin.pVertexAttributeDescriptions = attr;
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkViewport vp = {0, 0, (float)W, (float)H, 0, 1};
    VkRect2D sc = {{0, 0}, {(uint32_t)W, (uint32_t)H}};
    VkPipelineViewportStateCreateInfo vs = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vs.viewportCount = vs.scissorCount = 1;
    vs.pViewports = &vp;
    vs.pScissors = &sc;
    VkPipelineRasterizationStateCreateInfo ra = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    ra.polygonMode = VK_POLYGON_MODE_FILL;
    ra.depthClampEnable = g.depth_clamp;
    ra.cullMode = VK_CULL_MODE_NONE;        // the GS has none
    ra.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = VK_TRUE;
    ds.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;   // Z24 on the GS: larger is nearer
    VkPipelineColorBlendAttachmentState ba = {};
    ba.colorWriteMask = 0xf;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dsi = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dsi.dynamicStateCount = 2;
    dsi.pDynamicStates = dyn;
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &ba;
    VkGraphicsPipelineCreateInfo pi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.stageCount = 2;
    pi.pStages = st;
    pi.pVertexInputState = &vin;
    pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vs;
    pi.pRasterizationState = &ra;
    pi.pMultisampleState = &ms;
    pi.pDepthStencilState = &ds;
    pi.pColorBlendState = &cb;
    pi.layout = g.layout;
    pi.pDynamicState = &dsi;
    // a pipeline as pi has it now again with native.frag's GS_TIE (frag), and its PULL twin (pv); null where one is not made
    auto tie_twins = [&](VkShaderModule frag, VkShaderModule pv, VkPipeline &out, VkPipeline &out_pull) {
        out = out_pull = VK_NULL_HANDLE;
        if (!frag) return;
        VkGraphicsPipelineCreateInfo tp = pi;
        VkPipelineShaderStageCreateInfo tst[2] = {st[0], st[1]};
        tst[1].module = frag;
        tp.pStages = tst;
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &tp, nullptr, &out)) out = VK_NULL_HANDLE;
        if (!pv) return;
        tst[0].module = pv;
        tp.pVertexInputState = &vin_none;
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &tp, nullptr, &out_pull)) out_pull = VK_NULL_HANDLE;
    };
    // the shader has already multiplied the colour by the factor
    // the mirror and the envmap views are drawn with the first set, single samples; with multisampling the picture has its own
    for (int set = 0; set < (g.samples != VK_SAMPLE_COUNT_1_BIT ? 2 : 1); set++) {
    pi.renderPass = set ? g.pass : g.env_pass;
    ms.rasterizationSamples = set ? g.samples : VK_SAMPLE_COUNT_1_BIT;
    for (int v = 0; v < 2; v++) {
    if (v == 0 ? !g.clip_far : g.clip_far && !old_too) continue;
    st[0].module = v ? vert_old : vert_clip;
    st[1].module = v ? frag_old : frag_clip;
    st[1].pSpecializationInfo = &spec;
    for (int at = 0; at < 2; at++) {
    spec_alpha_test = v == 1 || at == 1;    // the old shaders kept the test whatever the draw
    auto &pipes = (set ? g.pipeline_ms : g.pipeline)[v][at];
    auto &pull_pipes = g.pull[set][v][at];
    auto &alpha_pipes = (set ? g.alpha_only_ms : g.alpha_only)[v][at];
    ds.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
    ba.colorWriteMask = 0xf;
    for (int b = 0; b < NB_COUNT; b++)
        for (int i = 0; i < 2; i++) {
            ds.depthWriteEnable = i ? VK_TRUE : VK_FALSE;
            ba.blendEnable = b != NB_OPAQUE;
            bool by_dest = b == NB_DEST || b == NB_LERP_DEST;
            ba.srcColorBlendFactor = by_dest ? VK_BLEND_FACTOR_DST_ALPHA : b == NB_KEEP ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE;
            ba.dstColorBlendFactor = b == NB_ALPHA ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : b == NB_LERP_DEST ? VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA : VK_BLEND_FACTOR_ONE;
            ba.colorBlendOp = b == NB_SUB ? VK_BLEND_OP_REVERSE_SUBTRACT : VK_BLEND_OP_ADD;
            // the frame's alpha takes As, not a blend; the passes by Ad leave it for the next
            ba.srcAlphaBlendFactor = by_dest ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE;
            ba.dstAlphaBlendFactor = by_dest ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ZERO;
            ba.alphaBlendOp = VK_BLEND_OP_ADD;
            for (int t = 0; t < 2; t++) {
                ds.depthCompareOp = t ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_ALWAYS;
                if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &pipes[b][i][t])) return false;
                if (VkShaderModule pv = v ? vert_pull : vert_pull_clip) {
                    VkGraphicsPipelineCreateInfo pp = pi;
                    VkPipelineShaderStageCreateInfo pst[2] = {st[0], st[1]};
                    pst[0].module = pv;
                    pp.pStages = pst;
                    pp.pVertexInputState = &vin_none;
                    if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pp, nullptr, &pull_pipes[b][i][t])) return false;
                }
                // (and the GS's depth test's twins: a draw that tests the depth and writes none, kTieFlag)
                if (i == 0 && t == 1) tie_twins(v ? tie_old : tie_clip, v ? vert_pull : vert_pull_clip, g.tie[set][v][at][b], g.tie_pull[set][v][at][b]);
            }
        }
    ds.depthWriteEnable = VK_FALSE;
    ba.blendEnable = VK_FALSE;
    ba.colorWriteMask = VK_COLOR_COMPONENT_A_BIT;
    for (int t = 0; t < 2; t++) {
        ds.depthCompareOp = t ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_ALWAYS;
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &alpha_pipes[t])) return false;
        // (and its PULL twin: the world's objects as index lists draw their passes with them, draw_target's obj_twin)
        if (VkShaderModule pv = v ? vert_pull : vert_pull_clip) {
            VkGraphicsPipelineCreateInfo pp = pi;
            VkPipelineShaderStageCreateInfo pst[2] = {st[0], st[1]};
            pst[0].module = pv;
            pp.pStages = pst;
            pp.pVertexInputState = &vin_none;
            if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pp, nullptr, &g.pull_alpha[set][v][at][t])) {
                g.pull_alpha[set][v][at][t] = VK_NULL_HANDLE;
                g_pull_twins_ok = false;
            }
        }
        if (t == 1) tie_twins(v ? tie_old : tie_clip, v ? vert_pull : vert_pull_clip, g.tie_alpha[set][v][at], g.tie_pull_alpha[set][v][at]);
    }
    // A subtracting draw (NB_SUB, Cd - Cs As) on the half-float picture of Bloom: the GS stopped its result at 0, 8 bits do the same,
    // half floats keep less than black, and every later draw over it starts from there (the user, 2026-12-09: Bloom and AO together,
    // "too dark a black": the AO darkens first, the subtracting draws then go further below 0, and the fog, the smoke, the glass, the
    // reflections laid over it never came back up). The draw's geometry again, the shader's colour 0 (factor 0), blended by MAX: the
    // colour max(Cd, 0), the alpha left. Cs As is never below 0 (native.frag), so the stop after the whole draw or run is the GS's
    // stop after each primitive. Any depth: more pixels than the draw's own only find their colour already at 0 or above.
    {
        VkPipeline &floor_pipe = (set ? g.sub_floor_ms : g.sub_floor)[v][at];
        floor_pipe = VK_NULL_HANDLE;
        if (g.hdr) {
            ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
            ba.blendEnable = VK_TRUE;
            ba.colorBlendOp = VK_BLEND_OP_MAX;
            ba.srcColorBlendFactor = ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;      // (MAX takes no factors)
            ba.alphaBlendOp = VK_BLEND_OP_ADD;
            ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            ba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
            if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &floor_pipe)) return false;
            ba.blendEnable = VK_FALSE;
            ba.colorBlendOp = VK_BLEND_OP_ADD;
        }
    }
    ba.colorWriteMask = 0xf;
    }
    }
    }
    st[1].pSpecializationInfo = nullptr;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    {   // (2026-12-15) the cars' blended layers by the GS's whole-number depth test
        unsigned made = 0;
        for (int s = 0; s < 2; s++)
            for (int vv = 0; vv < 2; vv++)
                for (int at = 0; at < 2; at++) {
                    for (int b = 0; b < NB_COUNT; b++) made += (g.tie[s][vv][at][b] != VK_NULL_HANDLE) + (g.tie_pull[s][vv][at][b] != VK_NULL_HANDLE);
                    made += (g.tie_alpha[s][vv][at] != VK_NULL_HANDLE) + (g.tie_pull_alpha[s][vv][at] != VK_NULL_HANDLE);
                }
        fprintf(g_hle_log, "native: the cars' blended layers by the GS's whole-number depth test (2026-12-15, native.frag's GS_TIE): %s, %u pipelines%s\n",
                !tie_on ? "off (HP2_CARTIE=0)" : made ? "on (HP2_CARTIE=0 off)" : "off (its shaders or pipelines not made)", made, g_d3d11 ? " (D3D11)" : "");
    }

    // Particles: High, the soft sprites: the scene's pipelines again with native.frag's SOFT, which reads the depth's copy as a third
    // set. The first two sets and the constants are the scene's own, so what the scene has bound stays bound. No depth is written.
    if (g.depth_copy) {
        VkDescriptorSetLayout soft_sets[4] = {g.set_layout, g.light_layout, g.set_layout, g.array_layout};
        VkPipelineLayoutCreateInfo sli = li;
        sli.setLayoutCount = g.bindless ? 4 : 3;
        sli.pSetLayouts = soft_sets;
        if (vkCreatePipelineLayout(g.dev, &sli, nullptr, &g.soft_layout)) return false;
        st[0].module = g.clip_far ? vert_clip : vert_old;
        st[1].module = bl ? shader(kFragSoftBl, sizeof kFragSoftBl) : tw ? shader(kFragSoftW, sizeof kFragSoftW) : shader(kFragSoft, sizeof kFragSoft);
        g.scene_frag[2] = st[1].module;     // variants (variant_of)
        spec_alpha_test = VK_TRUE;
        st[1].pSpecializationInfo = &spec;
        pi.layout = g.soft_layout;
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_FALSE;
        ba.colorWriteMask = 0xf;
        for (int set = 0; set < (g.samples != VK_SAMPLE_COUNT_1_BIT ? 2 : 1); set++) {
            pi.renderPass = set ? g.pass : g.env_pass;
            ms.rasterizationSamples = set ? g.samples : VK_SAMPLE_COUNT_1_BIT;
            for (int b = 0; b < NB_COUNT; b++) {
                ba.blendEnable = b != NB_OPAQUE;
                const bool by_dest = b == NB_DEST || b == NB_LERP_DEST;
                ba.srcColorBlendFactor = by_dest ? VK_BLEND_FACTOR_DST_ALPHA : b == NB_KEEP ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE;
                ba.dstColorBlendFactor = b == NB_ALPHA ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : b == NB_LERP_DEST ? VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA : VK_BLEND_FACTOR_ONE;
                ba.colorBlendOp = b == NB_SUB ? VK_BLEND_OP_REVERSE_SUBTRACT : VK_BLEND_OP_ADD;
                ba.srcAlphaBlendFactor = by_dest ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE;
                ba.dstAlphaBlendFactor = by_dest ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ZERO;
                ba.alphaBlendOp = VK_BLEND_OP_ADD;
                for (int t = 0; t < 2; t++) {
                    ds.depthCompareOp = t ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_ALWAYS;
                    if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.soft_pipeline[set][b][t])) return false;
                }
            }
        }
        // the working build's Optimized: the same sprites into the smoke's image. Its colour as the picture's blend has it; its
        // alpha what of the picture behind still shows, multiplied down by each sprite's (1 - A); an added sprite leaves that as it is
        if (g.smoke) {
            const uint32_t *const codes[2] = {bl ? kFragSoftLow4Bl : tw ? kFragSoftLow4W : kFragSoftLow4, bl ? kFragSoftLow4ZBl : tw ? kFragSoftLow4ZW : kFragSoftLow4Z};
            const size_t sizes[2] = {bl ? sizeof kFragSoftLow4Bl : tw ? sizeof kFragSoftLow4W : sizeof kFragSoftLow4,
                                     bl ? sizeof kFragSoftLow4ZBl : tw ? sizeof kFragSoftLow4ZW : sizeof kFragSoftLow4Z};
            pi.renderPass = g.smoke_pass;
            ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            ds.depthTestEnable = VK_FALSE;
            ds.depthWriteEnable = VK_FALSE;
            ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
            ba.blendEnable = VK_TRUE;
            ba.colorBlendOp = ba.alphaBlendOp = VK_BLEND_OP_ADD;
            ba.colorWriteMask = 0xf;
            for (int t = 0; t < 2; t++) {
                g.smoke_frag[t] = shader(codes[t], sizes[t]);
                st[1].module = g.smoke_frag[t];
                for (int add = 0; add < 2; add++) {
                    ba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
                    ba.dstColorBlendFactor = add ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                    ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
                    ba.dstAlphaBlendFactor = add ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                    if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.smoke_pipeline[add][t])) return false;
                }
            }
            // laid over the picture: its colour plus the picture times what still shows; the picture's alpha left as it is
            // (its second set the copy of the depth, for the edges: native_smoke_mix.frag)
            VkPushConstantRange mpc = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float) * 8};
            const VkDescriptorSetLayout mix_sets[2] = {g.set_layout, g.set_layout};
            VkPipelineLayoutCreateInfo ml = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            ml.setLayoutCount = 2;
            ml.pSetLayouts = mix_sets;
            ml.pushConstantRangeCount = 1;
            ml.pPushConstantRanges = &mpc;
            if (vkCreatePipelineLayout(g.dev, &ml, nullptr, &g.smoke_mix_layout)) return false;
            const VkShaderModule vert_was = st[0].module;
            const VkPipelineVertexInputStateCreateInfo *vin_was = pi.pVertexInputState;
            VkPipelineVertexInputStateCreateInfo no_vin = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            st[0].module = shader(kPostVert, sizeof kPostVert);
            st[1].module = shader(kSmokeMixFrag, sizeof kSmokeMixFrag);
            st[1].pSpecializationInfo = nullptr;
            pi.pVertexInputState = &no_vin;
            pi.layout = g.smoke_mix_layout;
            pi.renderPass = g.pass;
            ba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            ba.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.smoke_mix_pipeline)) return false;
            st[0].module = vert_was;
            pi.pVertexInputState = vin_was;
            ds.depthTestEnable = VK_TRUE;
            g.smoke_ok = true;
        }
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        ds.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
        ba.blendEnable = VK_FALSE;
        pi.layout = g.layout;
        st[1].pSpecializationInfo = nullptr;
        g.soft_ok = true;
    }

    // Shadows: High: a car as the sun sees it, into its cell of the map. The scene's vertex shader alone: depth, the furthest kept
    {
        st[0].module = g.clip_far ? vert_clip_plain : vert_plain;
        pi.stageCount = 1;
        pi.renderPass = g.shadow_pass;
        ds.depthTestEnable = ds.depthWriteEnable = VK_TRUE;
        ds.depthCompareOp = VK_COMPARE_OP_GREATER;
        cb.attachmentCount = 0;
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.shadow_cast)) return false;
        // and with the scene's fragment shader for the draws with the alpha test: what it throws away is no car
        pi.stageCount = 2;
        st[1].module = g.clip_far ? frag_clip_plain : frag_plain;
        spec_alpha_test = VK_TRUE;
        st[1].pSpecializationInfo = &spec;
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.shadow_cast_test)) return false;
        // the sun's own depth (sun_depth_own): the picture's shaders (draw_target's v, the clip distance's or the old) and its depth
        // states for a draw that writes depth, in its samples; no colour. Without the alpha test and with the clip distance the
        // fragment shader discards nothing: the vertex shader alone
        memset(g_sun_pipe, 0, sizeof g_sun_pipe);
        memset(g_sun_pull, 0, sizeof g_sun_pull);
        if (g_sun_pass) {
            pi.renderPass = g_sun_pass;
            ms.rasterizationSamples = g.samples;
            st[0].module = g.clip_far ? vert_clip : vert_old;
            st[1].module = g.clip_far ? frag_clip : frag_old;
            st[1].pSpecializationInfo = &spec;
            for (int at = 0; at < 2; at++) {
                spec_alpha_test = !g.clip_far || at == 1;      // (as the picture's: the old shaders keep the test whatever the draw)
                pi.stageCount = at == 0 && g.clip_far ? 1 : 2;
                for (int t = 0; t < 2; t++) {
                    ds.depthCompareOp = t ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_ALWAYS;
                    if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g_sun_pipe[at][t])) g_sun_pipe[at][t] = VK_NULL_HANDLE;
                    // (its PULL twin: the world's objects as index lists, sun_depth_own)
                    if (VkShaderModule pv = g.clip_far ? vert_pull_clip : vert_pull) {
                        VkGraphicsPipelineCreateInfo pp = pi;
                        VkPipelineShaderStageCreateInfo pst[2] = {st[0], st[1]};
                        pst[0].module = pv;
                        pp.pStages = pst;
                        pp.pVertexInputState = &vin_none;
                        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pp, nullptr, &g_sun_pull[at][t])) {
                            g_sun_pull[at][t] = VK_NULL_HANDLE;
                            g_pull_twins_ok = false;
                        }
                    }
                }
            }
            pi.stageCount = 2;
            ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        }
        cb.attachmentCount = 1;
        ds.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
    }

    // the fold
    VkDescriptorSetLayout fold_sets[2] = {g.set_layout, g.set_layout};
    VkPushConstantRange fold_pc = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(int)};
    VkPipelineLayoutCreateInfo fl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    fl.setLayoutCount = 2;
    fl.pSetLayouts = fold_sets;
    fl.pushConstantRangeCount = 1;
    fl.pPushConstantRanges = &fold_pc;
    if (vkCreatePipelineLayout(g.dev, &fl, nullptr, &g.fold_layout)) return false;
    st[0].module = shader(kFoldVert, sizeof kFoldVert);
    st[1].module = shader(kFoldFrag, sizeof kFoldFrag);
    VkVertexInputBindingDescription fbind = {0, sizeof(FoldVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription fattr[2] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32_SFLOAT, 8}};
    vin.vertexBindingDescriptionCount = 1;      // the scene's has two (the place halfway is the second)
    vin.pVertexBindingDescriptions = &fbind;
    vin.vertexAttributeDescriptionCount = 2;
    vin.pVertexAttributeDescriptions = fattr;
    ds.depthTestEnable = ds.depthWriteEnable = VK_FALSE;
    ba.blendEnable = VK_FALSE;              // the shader does the GS's blend
    pi.layout = g.fold_layout;
    pi.renderPass = g.fold_pass;
    pi.pDepthStencilState = nullptr;
    if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.fold_pipeline)) return false;
    ba.blendEnable = VK_TRUE;
    ba.colorBlendOp = VK_BLEND_OP_ADD;

    // what is laid over the view
    VkPushConstantRange ppc = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PostPush)};
    VkPipelineLayoutCreateInfo pl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &g.post_set_layout;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &ppc;
    if (vkCreatePipelineLayout(g.dev, &pl, nullptr, &g.post_layout)) return false;
    st[0].module = shader(kPostVert, sizeof kPostVert);
    st[1].module = shader(kPostFrag, sizeof kPostFrag);
    VkPipelineVertexInputStateCreateInfo no_in = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    pi.pVertexInputState = &no_in;
    pi.layout = g.post_layout;
    pi.renderPass = g.post_pass;
    for (int m = 0; m < 3; m++) {
        ba.srcColorBlendFactor = m == 1 ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE;     // the shader has multiplied by As
        ba.dstColorBlendFactor = m == 0 ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : m == 1 ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ZERO;
        ba.srcAlphaBlendFactor = m == 2 ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ZERO;
        ba.dstAlphaBlendFactor = m == 2 ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE;
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.post_pipeline[m])) return false;
    }
    // Shadows: High: a shadow over the picture by its depth (native_shadow.frag): the depth's set, and the patch's texture or the map
    {
        const VkPipelineColorBlendAttachmentState ba_was = ba;
        // the third: the frame's lights, for the tunnel lamps' blocks (mode 3)
        // the fourth: the map's coarse sketch (mode 1, native_occ.frag)
        VkDescriptorSetLayout shadow_sets[4] = {g.post_set_layout, g.set_layout, g.light_layout, g.set_layout};
        VkPushConstantRange spc = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ShadowPush)};
        VkPipelineLayoutCreateInfo sl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        sl.setLayoutCount = 4;
        sl.pSetLayouts = shadow_sets;
        sl.pushConstantRangeCount = 1;
        sl.pPushConstantRanges = &spc;
        if (vkCreatePipelineLayout(g.dev, &sl, nullptr, &g.shadow_layout)) return false;
        st[1].module = shader(kShadowFrag, sizeof kShadowFrag);
        pi.layout = g.shadow_layout;
        ba.blendEnable = VK_TRUE;
        ba.colorBlendOp = ba.alphaBlendOp = VK_BLEND_OP_ADD;
        ba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;           // the shader has multiplied by its alpha
        ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.shadow_pipeline)) return false;
        // Ambient Occlusion: laid over the picture with the shadows' own blend and sets; and made, unblended, into its image
        st[1].module = shader(kAoApplyFrag, sizeof kAoApplyFrag);
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.ao_apply_pipeline)) return false;
        st[1].module = shader(kAoFrag, sizeof kAoFrag);
        ba.blendEnable = VK_FALSE;
        pi.renderPass = g.ao_pass;
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.ao_pipeline)) return false;
        if (g_aopyr_on) {                   // and the same reading the depth pyramid (aopyr_make)
            st[1].module = shader(kAoPyrFrag, sizeof kAoPyrFrag);
            if (!st[1].module || vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g_aopyr_ao))
                g_aopyr_on = false, g_aopyr_why = "off: its AO pass could not be made", g_aopyr_ao = VK_NULL_HANDLE;
        }
        fprintf(g_hle_log, "native: Ambient Occlusion by a depth pyramid (2026-12-11: the taps 16 pixels out and more read the depth at "
                           "a half, a quarter, ... of the picture): %s",
                g_aopyr_on ? "on" : g_aopyr_why);
        if (g_aopyr_on) fprintf(g_hle_log, ", %u levels from %d x %d (HP2_AOPYR=0 off)", g_aopyr_levels, g_aopyr_w, g_aopyr_h);
        fprintf(g_hle_log, "\n");
        // Shadows: Optimized (the working build): the sun's shadows at half the picture into the same image, each car's a laid over
        // the others' as over the picture: a + the image's (1 - a) (the shader gives a in all four)
        {
            const VkPipelineColorBlendAttachmentState ba_keep = ba;
            st[1].module = shader(kShadowFrag, sizeof kShadowFrag);
            ba.blendEnable = VK_TRUE;
            ba.colorBlendOp = ba.alphaBlendOp = VK_BLEND_OP_ADD;
            ba.srcColorBlendFactor = ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            ba.dstColorBlendFactor = ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
            if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.shadow_half_pipeline)) return false;
            ba = ba_keep;
        }
        st[1].module = shader(kOccFrag, sizeof kOccFrag);      // the map's coarse sketch, unblended into its image
        pi.renderPass = g.occ_pass;
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.occ_pipeline)) return false;
        ba.blendEnable = VK_TRUE;
        pi.renderPass = g.post_pass;
        if (g.ms_read_pass) {               // the same over the picture's samples, once a sample (the shader reads gl_SampleID)
            st[1].module = shader(kShadowFragMs, sizeof kShadowFragMs);
            pi.renderPass = g.ms_read_pass;
            pi.pDepthStencilState = &ds;    // the pass has the depth, read by the shader: neither tested nor written (ds since the fold)
            ms.rasterizationSamples = g.samples;
            ms.sampleShadingEnable = VK_TRUE;
            ms.minSampleShading = 1.0f;
            if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.shadow_ms_pipeline)) return false;
            ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            ms.sampleShadingEnable = VK_FALSE;
            ms.minSampleShading = 0;
            pi.pDepthStencilState = nullptr;
            pi.renderPass = g.post_pass;
        }
        ba = ba_was;
        st[1].module = shader(kPostFrag, sizeof kPostFrag);
        pi.layout = g.post_layout;
    }

    // Bloom (NFS ProStreet's, native_bloom.frag): unblended into its images, and onto the picture in the post pass
    if (g.bloom_ok) {
        VkDescriptorSetLayout bsets[2] = {g.post_set_layout, g.set_layout};
        VkPushConstantRange bpc = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float) * 10};
        VkPipelineLayoutCreateInfo bl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        bl.setLayoutCount = 2;
        bl.pSetLayouts = bsets;
        bl.pushConstantRangeCount = 1;
        bl.pPushConstantRanges = &bpc;
        if (vkCreatePipelineLayout(g.dev, &bl, nullptr, &g.bloom_layout)) return false;
        const VkPipelineColorBlendAttachmentState ba_keep = ba;
        const VkShaderModule frag_keep = st[1].module;
        ba.blendEnable = VK_FALSE;
        ba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        st[1].module = shader(kBloomFrag, sizeof kBloomFrag);
        pi.layout = g.bloom_layout;
        pi.renderPass = g.bloom_pass;
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.bloom_pipeline)) return false;
        pi.renderPass = g.post_pass;
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.bloom_mix_pipeline)) return false;
        ba = ba_keep;
        st[1].module = frag_keep;
        pi.layout = g.post_layout;
    }

    // the picture back into the samples
    if (g.samples != VK_SAMPLE_COUNT_1_BIT) {
        if (vkAllocateDescriptorSets(g.dev, &la, &g.restore_set)) return false;
        bind_view(g.restore_set, scene_view, g.sampler[0]);
        VkPipelineLayoutCreateInfo rl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        rl.setLayoutCount = 1;
        rl.pSetLayouts = &g.set_layout;
        if (vkCreatePipelineLayout(g.dev, &rl, nullptr, &g.restore_layout)) return false;
        st[1].module = shader(kRestoreFrag, sizeof kRestoreFrag);
        ms.rasterizationSamples = g.samples;
        ds.depthTestEnable = ds.depthWriteEnable = VK_FALSE;
        ba.blendEnable = VK_FALSE;
        pi.pDepthStencilState = &ds;
        pi.layout = g.restore_layout;
        pi.renderPass = g.pass;
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.restore_pipeline)) return false;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    }

    // the settings' brightness, contrast and gamma, last of all on the picture
    {
        la.pSetLayouts = &g.set_layout;
        if (vkAllocateDescriptorSets(g.dev, &la, &g.grade_set)) return false;
        bind_view(g.grade_set, scene_view, g.sampler[0]);
        if (g.post_swap) {
            if (vkAllocateDescriptorSets(g.dev, &la, &g.grade_color_set)) g.post_swap = false;
            else bind_view(g.grade_color_set, cv, g.sampler[0]);
        }
        // the window's one pass (blit_to_window): g.color by a set of its own, a layout of this set_layout, its pipeline made again
        if (vkAllocateDescriptorSets(g.dev, &la, &g.win_color_set)) g.win_color_set = VK_NULL_HANDLE;
        else bind_view(g.win_color_set, cv, g.sampler[0]);
        // (its pipeline is made at a frame, not written down: destroyed here. Its layout is made just below, written down, and
        // rebuild's g_undo has destroyed it already: destroying it here too was the crash of 2026-12-04 at any change of settings)
        if (g.win_pipeline) vkDestroyPipeline(g.dev, g.win_pipeline, nullptr);
        if (g.hdr_pipeline) vkDestroyPipeline(g.dev, g.hdr_pipeline, nullptr);
        g.win_pipeline = g.hdr_pipeline = VK_NULL_HANDLE;
        g.win_layout = VK_NULL_HANDLE;
        VkPushConstantRange wpc = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float) * 12};       // (native_hdr.frag's, the larger)
        VkPipelineLayoutCreateInfo wl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        wl.setLayoutCount = 1;
        wl.pSetLayouts = &g.set_layout;
        wl.pushConstantRangeCount = 1;
        wl.pPushConstantRanges = &wpc;
        if (vkCreatePipelineLayout(g.dev, &wl, nullptr, &g.win_layout)) g.win_layout = VK_NULL_HANDLE;
#ifdef HP2_DEBUGCAM
        VkPushConstantRange gpc = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float) * 5};      // and the colours (native_grade.frag)
#else
        VkPushConstantRange gpc = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float) * 4};
#endif
        VkPipelineLayoutCreateInfo gl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        gl.setLayoutCount = 1;
        gl.pSetLayouts = &g.set_layout;
        gl.pushConstantRangeCount = 1;
        gl.pPushConstantRanges = &gpc;
        if (vkCreatePipelineLayout(g.dev, &gl, nullptr, &g.grade_layout)) return false;
        st[0].module = shader(kPostVert, sizeof kPostVert);
        st[1].module = shader(kGradeFrag, sizeof kGradeFrag);
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        ba.blendEnable = VK_FALSE;
        ba.colorWriteMask = 0xf;
        pi.pDepthStencilState = nullptr;
        pi.layout = g.grade_layout;
        pi.renderPass = g.post_pass;
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.grade_pipeline)) return false;
    }

    // SMAA: two images of the picture's size for the edges and the weights, the two tables, and a pipeline a pass
    g.smaa = false;
    static const bool exact_smaa = getenv("HP2_NATIVEEXACT") != nullptr;
    if (g_cfg.aa_mode == 2 && !exact_smaa) {
        VkImageView ev, wv, av, sv2;
        const VkImageUsageFlags target = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        const VkImageUsageFlags table = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        void *stage_map = nullptr;
        if (!make_image(g.smaa_edges, ev, VK_FORMAT_R8G8B8A8_UNORM, target, VK_IMAGE_ASPECT_COLOR_BIT) ||
            !make_image(g.smaa_weights, wv, VK_FORMAT_R8G8B8A8_UNORM, target, VK_IMAGE_ASPECT_COLOR_BIT) ||
            !make_image(g.smaa_area, av, VK_FORMAT_R8G8_UNORM, table, VK_IMAGE_ASPECT_COLOR_BIT, AREATEX_WIDTH, AREATEX_HEIGHT) ||
            !make_image(g.smaa_search, sv2, VK_FORMAT_R8_UNORM, table, VK_IMAGE_ASPECT_COLOR_BIT, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT) ||
            !make_buffer(g.smaa_stage, &stage_map, AREATEX_SIZE + SEARCHTEX_SIZE, VK_BUFFER_USAGE_TRANSFER_SRC_BIT))
            return false;
        memcpy(stage_map, areaTexBytes, AREATEX_SIZE);
        memcpy((uint8_t *)stage_map + AREATEX_SIZE, searchTexBytes, SEARCHTEX_SIZE);
        g.smaa_tables = false;
        VkAttachmentDescription sa2 = at[0];
        sa2.format = VK_FORMAT_R8G8B8A8_UNORM;
        sa2.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        sa2.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        sa2.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        frp.pAttachments = &sa2;
        if (vkCreateRenderPass(g.dev, &frp, nullptr, &g.smaa_pass)) return false;
        frp.pAttachments = &fa;
        VkFramebufferCreateInfo sf = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        sf.renderPass = g.smaa_pass;
        sf.attachmentCount = 1;
        sf.width = W;
        sf.height = H;
        sf.layers = 1;
        sf.pAttachments = &ev;
        if (vkCreateFramebuffer(g.dev, &sf, nullptr, &g.smaa_fb[0])) return false;
        sf.pAttachments = &wv;
        if (vkCreateFramebuffer(g.dev, &sf, nullptr, &g.smaa_fb[1])) return false;
        // bilinear, clamped, the first level only: what SMAA's fetches between texels count on
        VkSamplerCreateInfo sc = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sc.magFilter = sc.minFilter = VK_FILTER_LINEAR;
        sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        VkSampler linear;
        if (vkCreateSampler(g.dev, &sc, nullptr, &linear)) return false;
        la.pSetLayouts = &g.set_layout;
        struct {
            VkDescriptorSet *set;
            VkImageView view;
        } sets[5] = {{&g.smaa_scene_set, scene_view}, {&g.smaa_edges_set, ev}, {&g.smaa_weights_set, wv}, {&g.smaa_area_set, av}, {&g.smaa_search_set, sv2}};
        for (auto &e : sets) {
            if (vkAllocateDescriptorSets(g.dev, &la, e.set)) return false;
            bind_view(*e.set, e.view, linear);
        }
        if (g.post_swap) {
            if (vkAllocateDescriptorSets(g.dev, &la, &g.smaa_color_set)) g.post_swap = false;
            else bind_view(g.smaa_color_set, cv, linear);
        }
        const VkDescriptorSetLayout three[3] = {g.set_layout, g.set_layout, g.set_layout};
        VkPushConstantRange spc = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float) * 5 + sizeof(int) * 3};
        const struct {
            const uint32_t *vert, *frag;
            size_t vert_bytes, frag_bytes;
            uint32_t sets;
            VkRenderPass pass;
        } passes[3] = {{kSmaaEdgeVert, kSmaaEdgeFrag, sizeof kSmaaEdgeVert, sizeof kSmaaEdgeFrag, 1, g.smaa_pass},
                       {kSmaaWeightVert, kSmaaWeightFrag, sizeof kSmaaWeightVert, sizeof kSmaaWeightFrag, 3, g.smaa_pass},
                       {kSmaaBlendVert, kSmaaBlendFrag, sizeof kSmaaBlendVert, sizeof kSmaaBlendFrag, 2, g.post_pass}};
        for (int i = 0; i < 3; i++) {
            VkPipelineLayoutCreateInfo sl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            sl.setLayoutCount = passes[i].sets;
            sl.pSetLayouts = three;
            sl.pushConstantRangeCount = 1;
            sl.pPushConstantRanges = &spc;
            if (vkCreatePipelineLayout(g.dev, &sl, nullptr, &g.smaa_layout[i])) return false;
            st[0].module = shader(passes[i].vert, passes[i].vert_bytes);
            st[1].module = shader(passes[i].frag, passes[i].frag_bytes);
            ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            ba.blendEnable = VK_FALSE;
            ba.colorWriteMask = 0xf;
            pi.pDepthStencilState = nullptr;
            pi.layout = g.smaa_layout[i];
            pi.renderPass = passes[i].pass;
            if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.smaa_pipeline[i])) return false;
        }
        g.smaa = true;
    }

    // the picture's alpha to 1, before the window takes it (opaque_picture)
    {
        VkPipelineLayoutCreateInfo ol = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        if (vkCreatePipelineLayout(g.dev, &ol, nullptr, &g.opaque_layout)) return false;
        st[0].module = shader(kPostVert, sizeof kPostVert);
        st[1].module = shader(kOpaqueFrag, sizeof kOpaqueFrag);
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        ba.blendEnable = VK_FALSE;
        ba.colorWriteMask = VK_COLOR_COMPONENT_A_BIT;
        pi.pDepthStencilState = nullptr;
        pi.layout = g.opaque_layout;
        pi.renderPass = g.post_pass;
        if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &g.opaque_pipeline)) return false;
        ba.colorWriteMask = 0xf;
    }

    VkCommandPoolCreateInfo cp = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cp.queueFamilyIndex = family;
    VkCommandPool pool;
    if (vkCreateCommandPool(g.dev, &cp, nullptr, &pool)) return false;
    VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = pool;
    ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ca.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(g.dev, &ca, &g.cmd)) return false;
    VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (vkCreateFence(g.dev, &fi, nullptr, &g.fence)) return false;
    // depth_send_early's: without them the rects go at the end of the frame, as before
    if (vkAllocateCommandBuffers(g.dev, &ca, &g.cmd_b) || vkCreateFence(g.dev, &fi, nullptr, &g.depth_fence)) {
        g.cmd_b = VK_NULL_HANDLE;
        g.depth_fence = VK_NULL_HANDLE;
    }
    if (vkAllocateCommandBuffers(g.dev, &ca, &g.cmd_c)) g.cmd_c = VK_NULL_HANDLE;     // kick_early's: without it, as before
    if (vkAllocateCommandBuffers(g.dev, &ca, &g.cmd_d)) g.cmd_d = VK_NULL_HANDLE;     // send_first's: without it, as before
    return true;
}

// The settings changed: all of it is taken apart and made again. The textures go too, native_texture decodes them again as they are used.
// The device and the swapchain stay, so the window goes on.
static void depth_join();                   // (the frame before's depth's own thread: done with the other set)
static bool rebuild()
{
    depth_join();
    const double idle0 = pipe_clock();
    vkDeviceWaitIdle(g.dev);
    fprintf(g_hle_log, "native: the settings changed: the device waited for %.0f ms\n", pipe_clock() - idle0);
    pipes_retire();                         // before what the pipelines are made of goes
    free_dead_textures(true);
    for (VkTex *t : g.textures) free_texture(t);
    g.textures.clear();
    for (auto &e : g_shared) shared_destroy(e.second);      // (build 49: the device is idle)
    g_shared.clear();
    pages_free_all();
    g.tex_pools.clear();                    // they are among what is undone here
    trail_free();                           // the trail's ring: made at a frame, not written down
    sun_free();                             // and the sun's own depth (sun_depth_own)
    for (auto it = g_undo.rbegin(); it != g_undo.rend(); ++it) (*it)();
    g_undo.clear();
    // the scene's catalog's sets went with their pool: none to write till cat_make makes them again (bind_frame_buffers writes them
    // with the lights; the user's Alt+Enter, 2026-12-11 16:50: written gone, the driver read 0x104)
    g.cat_set = g_fs_other.cat_set = VK_NULL_HANDLE;
    g.color_ms = g.depth_ms = VK_NULL_HANDLE;
    g.rvm_ready = g.prev_ready = g.sphere_ready = g.scene_ready = false;
    for (int i = 0; i < 6; i++) g.env_ready[i] = g.env_drawn_now[i] = false;
    g.waiting = false;
    g.depth_rects.clear();
    g.depth_places.clear();
    g.depth_early = false;
    g_tracking = true;
    const bool made = make_resources();
    g_tracking = false;
    fprintf(stderr, "native: picture %dx%d, %d samples, anisotropy %d\n", W, H, (int)g.samples, g.aniso);
    return made;
}

// this frame's 512 x 448 in the picture
static void active_region(const NativeFrame &frame, float &ox, float &sx, float &sy)
{
    int w = frame.wide ? W : W43;
    ox = (float)((W - w) / 2);
    sx = w / 512.0f;
    sy = H / 448.0f;
}

static void copy_scene(bool levels = true);

// ---- the picture's last passes, cheaper (2026-11-24) ---------------------------------------------------------------------------
// Intel's UHD 630 at 3840x2180 (the user's ride, speed_uhd630_prof.log): the brightness / contrast / gamma and the dithering (since
// taken out) took some 20 ms of a frame, SMAA 20 more and the alpha's pass before the window its share of 6. Each read a copy of the
// picture made for it, and every copy came with the five smaller levels the blur effects need and these never read (texelFetch
// and textureLod at level 0; SMAA's sampler has the first level only). Now:
//   - their copies are the picture's first level alone (copy_scene(false));
//   - the last of these passes writes the alpha 1 that opaque_picture wrote after it, over the same part of the picture the
//     window is shown (blit_to_window takes the scissor's own columns), and opaque_picture is then left out. Not with
//     HP2_NATIVESHOT: a shot is read between the two and has the game's alpha.
// HP2_POSTMERGE=0: all as before.
static const bool g_post_merge = !(getenv("HP2_POSTMERGE") && atoi(getenv("HP2_POSTMERGE")) == 0);
static bool g_opaque_done;                  // this picture's alpha is 1 already (draw_frame clears it before the passes)

static bool post_graded()
{
    static const bool exact = getenv("HP2_NATIVEEXACT") != nullptr;
#ifdef HP2_DEBUGCAM
    if (!exact && g_cfg.colour) return true;
#endif
    return !exact && !(g_cfg.brightness == 0 && g_cfg.contrast == 100 && g_cfg.gamma == 100);
}
static bool post_folds_alpha()
{
    static const bool shots = getenv("HP2_NATIVESHOT") != nullptr;
    return g_post_merge && !shots;
}

// ---- the picture's last passes with no copy (2026-12-03, the user's "everything checkable on the stand") -----------------------------
// Each of SMAA and the grade read a copy of the picture made for it (copy_scene(false)): 0.80 ms at 1920x1080 on the UHD 630, 3.09 at
// 3840x2160 (work/gpubench/copycost_uhd630.txt). Now a pass reads the picture where it is and writes the other image: g.color into
// the scene's first level, and back. The same texels are read with the same samplers by the same shaders, so the same picture; it
// ends where the last pass left it (g_final), and the window, the opaque alpha and Photo Mode's picture take it from there. Outside
// the frame's part (the bars beside a 4:3 frame) the scene's level holds nothing that counts: the window and the photo take the
// part alone. Not with HP2_NATIVESHOT (its shots are the whole image), not on D3D11; HP2_POSTSWAP=0: the copies as before.
// Resting layouts kept: g.color TRANSFER_SRC between passes, the scene's levels SHADER_READ_ONLY (draw_frame puts its first level
// back after the window has it).
static VkImage g_final;                     // the finished picture: g.color, or the scene's first level

static bool post_begin(VkDescriptorSet color_set, VkDescriptorSet scene_set, VkDescriptorSet &read, VkFramebuffer &write)
{
    static const bool shots = getenv("HP2_NATIVESHOT") != nullptr;
    if (!g.post_swap || !g_post_merge || shots || !g.scene_ready || !color_set) return false;
    pass_barrier();
    if (g_final == g.color) {
        image_barrier(g.color, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        // (what the scene's level held goes: whatever read it this frame is done first)
        image_barrier(g.scene, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0,
                      VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
        read = color_set;
        write = g.post_scene_fb;
    } else {
        image_barrier(g.scene, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        read = scene_set;
        write = g.post_fb;
    }
    return true;
}

// after the pass that post_begin set up: the image read goes back to its rest, the other one has the picture
static void post_end()
{
    pass_barrier();
    if (g_final == g.color) {
        image_barrier(g.color, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
                      VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
        g_final = g.scene;
    } else {
        g_final = g.color;                  // (the scene's level stays SHADER_READ_ONLY, its rest)
    }
}

// Brightness, contrast and gamma from the settings on the finished picture, in the frame's own part of it: the bars beside stay black.
// At their defaults nothing runs. After the copy for the next frame's DisplayBlendPrevious, so it does not build up from frame to frame.
static void grade_picture(const NativeFrame &frame)
{
    if (!post_graded()) return;
    const bool last = post_folds_alpha();
    VkDescriptorSet read = g.grade_set;
    VkFramebuffer write = g.post_fb;
    const bool swap = post_begin(g.grade_color_set, g.grade_set, read, write);
    if (!swap) copy_scene(false);
    float ox, sx, sy;
    active_region(frame, ox, sx, sy);
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g.post_pass;
    rb.framebuffer = write;
    rb.renderArea.extent = {(uint32_t)W, (uint32_t)H};
    vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp = {0, 0, (float)W, (float)H, 0, 1};
    VkRect2D sc = {{(int32_t)ox, 0}, {(uint32_t)(W - 2 * (int)ox), (uint32_t)H}};
    vkCmdSetViewport(g.cmd, 0, 1, &vp);
    vkCmdSetScissor(g.cmd, 0, 1, &sc);
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.grade_pipeline);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.grade_layout, 0, 1, &read, 0, nullptr);
#ifdef HP2_DEBUGCAM
    const float push[5] = {g_cfg.brightness / 100.0f, g_cfg.contrast / 100.0f, g_cfg.gamma / 100.0f, (last ? 1.0f : 0.0f) + (g.hdr && hdr_scene_on() ? 2.0f : 0.0f),
                           (float)g_cfg.colour};
#else
    const float push[4] = {g_cfg.brightness / 100.0f, g_cfg.contrast / 100.0f, g_cfg.gamma / 100.0f, (last ? 1.0f : 0.0f) + (g.hdr && hdr_scene_on() ? 2.0f : 0.0f)};
#endif
    vkCmdPushConstants(g.cmd, g.grade_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, push);
    vkCmdDraw(g.cmd, 3, 1, 0, 0);
    end_pass(g.cmd);
    pass_barrier();
    if (swap) post_end();
    if (last) g_opaque_done = true;
}

// SMAA on the finished picture, the 2D over it included (the game's 3D and 2D are one list in one picture): the edges by luma, the weights,
// the blend. Level 2 is the reference's HIGH preset, 4 its ULTRA. The tables go to the GPU with the first frame that needs them.
static void smaa_picture()
{
    if (!g.smaa) return;
    if (!g.smaa_tables) {
        g.smaa_tables = true;
        const struct {
            VkImage img;
            int w, h;
            VkDeviceSize at;
        } tables[2] = {{g.smaa_area, AREATEX_WIDTH, AREATEX_HEIGHT, 0}, {g.smaa_search, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, AREATEX_SIZE}};
        for (const auto &t : tables) {
            image_barrier(t.img, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkBufferImageCopy copy = {};
            copy.bufferOffset = t.at;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {(uint32_t)t.w, (uint32_t)t.h, 1};
            vkCmdCopyBufferToImage(g.cmd, g.smaa_stage, t.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
            image_barrier(t.img, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        }
    }
    VkDescriptorSet read = g.smaa_scene_set;
    VkFramebuffer write = g.post_fb;
    const bool swap = post_begin(g.smaa_color_set, g.smaa_scene_set, read, write);
    if (!swap) copy_scene(false);
    struct {
        float rt[4], threshold;
        int steps, diag, corner;
    } push = {{1.0f / W, 1.0f / H, (float)W, (float)H}, 0.1f, 16, 8, 25};
    if (g_cfg.aa_level >= 4) push.threshold = 0.05f, push.steps = 32, push.diag = 16;
    const VkViewport vp = {0, 0, (float)W, (float)H, 0, 1};
    const VkRect2D sc = {{0, 0}, {(uint32_t)W, (uint32_t)H}};
    const VkDescriptorSet sets[3][3] = {{read}, {g.smaa_edges_set, g.smaa_area_set, g.smaa_search_set}, {read, g.smaa_weights_set}};
    const uint32_t counts[3] = {1, 3, 2};
    for (int i = 0; i < 3; i++) {
        VkClearValue clear = {};
        VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rb.renderPass = i < 2 ? g.smaa_pass : g.post_pass;
        rb.framebuffer = i < 2 ? g.smaa_fb[i] : write;
        rb.renderArea.extent = {(uint32_t)W, (uint32_t)H};
        rb.clearValueCount = i < 2 ? 1 : 0;
        rb.pClearValues = &clear;
        vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdSetViewport(g.cmd, 0, 1, &vp);
        vkCmdSetScissor(g.cmd, 0, 1, &sc);
        vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.smaa_pipeline[i]);
        vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.smaa_layout[i], 0, counts[i], sets[i], 0, nullptr);
        vkCmdPushConstants(g.cmd, g.smaa_layout[i], VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        vkCmdDraw(g.cmd, 3, 1, 0, 0);
        end_pass(g.cmd);
        pass_barrier();
    }
    if (swap) post_end();
}

// The picture's alpha to 1, last of all and only for the window: the game's alpha (depth for the fog, the blends' masks) has been read by
// whatever reads it (the next frame's copy, a screenshot), and the next frame clears the picture. The window's image is then opaque
// everywhere, so nothing that shows it by its alpha (a display plane of a fullscreen window, a capture, an overlay) can darken it.
static void opaque_picture()
{
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g.post_pass;
    rb.framebuffer = g_final == g.scene ? g.post_scene_fb : g.post_fb;
    rb.renderArea.extent = {(uint32_t)W, (uint32_t)H};
    vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp = {0, 0, (float)W, (float)H, 0, 1};
    VkRect2D sc = {{0, 0}, {(uint32_t)W, (uint32_t)H}};
    vkCmdSetViewport(g.cmd, 0, 1, &vp);
    vkCmdSetScissor(g.cmd, 0, 1, &sc);
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.opaque_pipeline);
    vkCmdDraw(g.cmd, 3, 1, 0, 0);
    end_pass(g.cmd);
    pass_barrier();
}

// HP2_PERFAB: every other frame the old way (variant 1), so that a change is measured on the same scenes; the log line gives both
static const bool g_ab_on = getenv("HP2_PERFAB") != nullptr;
static int g_ab;                            // this frame's variant
static double g_ab_scene[2], g_ab_total[2];
static int g_ab_n[2];

// HP2_DRAWPROF=<n>: once every n frames (600 without a number above 1) the main picture's pass is timed in stretches, and the
// log says where its time went. A stretch is up to 16 draws of one kind (opaque, opaque with the alpha test, blended), or what is
// laid over the picture between two of its passes (an effect: the fog, the shadows, the ambient occlusion ...; the depth's copy for
// the soft sprites). Made full on 2026-11-24 for Intel's UHD 630, where the whole frame is the GPU's (the scene 90 to 220 ms of
// it) and the question is what in the scene: each stretch also counts the pixels its draws shaded (a pipeline statistics query,
// the fragment shader's runs: a pixel the depth test turned away before the shader is not among them), so the sums say how many
// times over the picture is shaded, and by what. That frame's draws go one by one (not merged), so its own time is a little more.
static const int g_dp_period = [] {
    const char *e = getenv("HP2_DRAWPROF");
    if (!e) return 0;
    const int n = atoi(e);
    return n >= 2 ? n : 600;
}();
static const bool g_dp_on = g_dp_period != 0;
enum { kDpMax = 2048 };
enum { DP_OPAQUE, DP_TEST, DP_BLEND, DP_FX, DP_END };
enum { DP_FX_SOFT_DEPTH = 5 };              // DP_FX's sub: the effect's kind (FX_FOG ...), or this
static VkQueryPool g_dp_pool, g_dp_stat_pool;
static bool g_dp_now, g_dp_pending;
static bool g_dp_open;                      // the last stretch's count of pixels is running
static bool g_dp_fresh;                     // the next draw begins a stretch (a pass has just begun)
struct DpSeg { uint32_t draw, draws, vertices, sphere, road, alpha, blended, big, kind, sub; };
static DpSeg g_dp_seg[kDpMax];
static uint32_t g_dp_n, g_dp_frame;

// A stretch begins here and the one before ends. counted: inside the picture's pass, its pixels are counted (a count begins and
// ends within one pass, so every pass's end is a mark too).
static void dp_mark(uint32_t draw, uint32_t kind, uint32_t fx, bool counted)
{
    if (!g_dp_now) return;
    if (g_dp_open) {
        vkCmdEndQuery(g.cmd, g_dp_stat_pool, g_dp_n - 1);
        g_dp_open = false;
    }
    if (g_dp_n >= kDpMax) return;
    vkCmdWriteTimestamp(g.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_dp_pool, g_dp_n);
    g_dp_seg[g_dp_n] = {draw, 0, 0, 0, 0, 0, 0, 0, kind, fx};
    if (counted && g_dp_stat_pool && g_dp_n + 1 < kDpMax) {
        vkCmdBeginQuery(g.cmd, g_dp_stat_pool, g_dp_n, 0);
        g_dp_open = true;
    }
    g_dp_n++;
}

static void dp_read()
{
    if (!g_dp_pending) return;
    g_dp_pending = false;
    if (g_dp_n < 3) return;
    static uint64_t t[kDpMax];
    static uint64_t st[kDpMax][2];          // the pixels shaded, and whether the count is there
    if (vkGetQueryPoolResults(g.dev, g_dp_pool, 0, g_dp_n, sizeof t, t, sizeof t[0], VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) return;
    memset(st, 0, sizeof st);
    bool counted = false;
    if (g_dp_stat_pool) {
        const VkResult r = vkGetQueryPoolResults(g.dev, g_dp_stat_pool, 0, g_dp_n, sizeof st, st, sizeof st[0],
                                                 VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        counted = r == VK_SUCCESS || r == VK_NOT_READY;
        if (!counted) memset(st, 0, sizeof st);
    }
    const double ns = g.props.limits.timestampPeriod, picture = (double)W * (double)H;
    struct Sum {
        double ms, px;
        unsigned long long draws, vertices;
        unsigned n;
    };
    Sum by[3] = {}, fx[8] = {}, cars = {}, road = {}, rest = {}, tenth[10] = {}, all = {};
    const uint32_t last_draw = std::max(g_dp_seg[g_dp_n - 1].draw, 1u);
    std::vector<std::pair<double, uint32_t>> d;
    double total = 0;
    static double px_of[kDpMax];
    for (uint32_t i = 0; i + 1 < g_dp_n; i++) {
        double ms = t[i + 1] > t[i] ? (double)(t[i + 1] - t[i]) * ns / 1e6 : 0;
        total += ms;
        d.push_back({ms, i});
        const DpSeg &s = g_dp_seg[i];
        const double px = st[i][1] ? (double)st[i][0] : 0;
        px_of[i] = px;
        auto add = [&](Sum &to) {
            to.ms += ms, to.px += px, to.draws += s.draws, to.vertices += s.vertices, to.n++;
        };
        add(all);
        if (s.kind == DP_FX) {
            add(fx[std::min(s.sub, 7u)]);
        } else if (s.kind <= DP_BLEND) {
            add(by[s.kind]);
            add(s.sphere * 2 > s.draws ? cars : s.road * 2 > s.draws ? road : rest);
            add(tenth[std::min((uint32_t)((uint64_t)s.draw * 10 / last_draw), 9u)]);
        }
    }
    std::sort(d.begin(), d.end(), [](auto &a, auto &b) { return a.first > b.first; });
    fprintf(g_hle_log, "native: drawprof frame %u: the picture's pass %.2f ms over %u stretches, %llu draws, %llu vertices; picture %dx%d, %d samples%s\n", g_dp_frame,
            total, g_dp_n - 1, all.draws, all.vertices, W, H, (int)g.samples, g_dp_n >= kDpMax ? " (MORE STRETCHES THAN THERE IS ROOM FOR: the end is missing)" : "");
    if (counted)
        fprintf(g_hle_log, "native: drawprof   pixels shaded %.2f M = %.2f times the picture\n", all.px / 1e6, all.px / picture);
    else
        fprintf(g_hle_log, "native: drawprof   (the device does not count the pixels shaded)\n");
    const auto line = [&](const char *name, const Sum &m) {
        if (!m.n) return;
        fprintf(g_hle_log, "native: drawprof   %-22s %8.2f ms (%4.1f%%), %5llu draws, %7llu vertices, %7.2f M pixels = %5.2f pictures, %.2f ms a picture\n", name, m.ms,
                total > 0 ? m.ms * 100 / total : 0, m.draws, m.vertices, m.px / 1e6, m.px / picture, m.px > 0 ? m.ms * picture / m.px : 0);
    };
    line("opaque", by[DP_OPAQUE]);
    line("opaque, alpha test", by[DP_TEST]);
    line("blended", by[DP_BLEND]);
    static const char *const fx_name[8] = {"fx: fog", "fx: grey", "fx: depth of field", "fx: shadows", "fx: ambient occlusion", "soft sprites' depth", "fx: ambient occlusion's world", "fx: bloom"};
    for (int k = 0; k < 8; k++)
        if (fx[k].n)
            fprintf(g_hle_log, "native: drawprof   %-22s %8.2f ms (%4.1f%%), %u times (with the draws left of the stretch before it)\n", fx_name[k], fx[k].ms,
                    total > 0 ? fx[k].ms * 100 / total : 0, fx[k].n);
    line("of the draws: cars", cars);
    line("of the draws: road", road);
    line("of the draws: the rest", rest);
    fprintf(g_hle_log, "native: drawprof   by tenths of the draws' order, ms:");
    for (int k = 0; k < 10; k++) fprintf(g_hle_log, " %.1f", tenth[k].ms);
    fprintf(g_hle_log, "; pictures shaded:");
    for (int k = 0; k < 10; k++) fprintf(g_hle_log, " %.2f", tenth[k].px / picture);
    fprintf(g_hle_log, "\n");
    static const char *const kind_name[5] = {"opaque", "alpha test", "blended", "fx", "end"};
    for (size_t k = 0; k < d.size() && k < 12; k++) {
        const DpSeg &s = g_dp_seg[d[k].second];
        fprintf(g_hle_log, "native: drawprof %.3f ms from draw %u (%s%s%s): %u draws, %u vertices, %.2f pictures shaded, sphere %u, road %u, alpha-test %u, blended %u, over 3000 vertices %u\n",
                d[k].first, s.draw, kind_name[std::min(s.kind, 4u)], s.kind == DP_FX ? " " : "", s.kind == DP_FX ? fx_name[std::min(s.sub, 7u)] : "", s.draws,
                s.vertices, px_of[d[k].second] / picture, s.sphere, s.road, s.alpha, s.blended, s.big);
    }
    // the spread: how many stretches it takes for half of the time
    double half = 0;
    size_t k = 0;
    while (k < d.size() && half < total / 2) half += d[k++].first;
    fprintf(g_hle_log, "native: drawprof half the time in %zu of %zu stretches\n", k, d.size());
}

enum { GP_UPLOAD, GP_SHADOW_MAP, GP_REFLECT, GP_DRAWS, GP_CAR_SHADOWS, GP_AO, GP_FOG, GP_SOFT_DEPTH, GP_OTHER_FX, GP_POST, GP_SMAA, GP_WINDOW, GP_SMOKE,
       GP_MIRROR, GP_MIRROR_SMOKE,
       // the working build (2026-12-02, the user's "делай разбивку с 4 выборками"): the car shadows' effect in its pieces. What is
       // left in GP_CAR_SHADOWS is the seams: the scene's pass ended and begun again, the depth turned to be read and back, the
       // shadows' own passes begun and ended
       GP_SH_HALF,                          // Optimized: the sun's shadows at half the picture (draw_fx, ao_pass)
       GP_SH_APPLY,                         // Optimized: the half image laid on (native_ao_apply.frag, 4 taps)
       GP_SH_DRAWN,                         // the shadows drawn at the picture's own size: all at High and up, the patches at Optimized
       // 2026-12-11 (the user's "1 и 2 делай"): from the end of a command buffer sent in the middle of a picture (kick_early,
       // depth_send_early) to the start of the next one on the card: the card idle while this thread writes what follows. Till then
       // that was in the scene's part (kick_early) and in "other post" (depth_send_early)
       GP_FEED,
       // 2026-12-12: from the picture sent (send_first) to the window's part on the card: the card waiting for the window's image, the
       // screen's pace with VSync. Not in the frame's time ("gpu by part"'s first number), which is the card's work
       GP_SCREEN,
       // stage D (2026-12-15): the copy of the picture an effect reads (draw_fx's copy_scene), out of the effect's own part; the log
       // gives it inside "other effects", whose effects alone copy the picture (the depth of field, the black and white, Bloom)
       GP_FX_COPY,
       // 2026-12-16 (the user's «один раз добавь все что нужно в логгирование»): inside "uploads" the world's objects' upload and their
       // cull (obj_upload, obj_cull), inside "other effects" the depth of field and Bloom; the line "inside the parts" has them
       GP_OBJ_UP, GP_OBJ_CULL, GP_DOF, GP_BLOOM,
       GP_COUNT, GP_END = GP_COUNT };
enum { kPartMarks = 512 };                  // (128 till the mirror's smoke had its own part: a mark at each change)
static int g_part_cur;                      // the part the last mark began
static VkQueryPool g_part_pool;
static uint8_t g_part_of[kPartMarks];
static uint32_t g_part_n;
static bool g_part_written;
static double g_part_sum[GP_COUNT], g_part_total, g_part_max;
static double g_part_worst[GP_COUNT];       // the longest frame's own parts, and its smoke's pixels
static uint64_t g_part_worst_px, g_part_px_sum, g_part_px_most;
static uint64_t g_part_worst_all, g_part_all_sum;   // and all the scene draws' pixel shader runs (smoke_query): the longest frame's, the sum
// the scene's runs by kind (smoke_query's PK_): the sums of the frames, the longest frame's; and of them the cars'
enum { PK_OPAQUE, PK_ATEST, PK_BLEND, PK_SMOKE, PK_ALPHA, PK_ROAD, PK_SPHERE, PK_COUNT, PK_CAR = 8 };
static uint64_t g_part_kind_sum[PK_COUNT], g_part_kind_worst[PK_COUNT], g_part_car_sum, g_part_car_worst;
static double g_part_px_most_ms;            // the frame with the most smoke: its smoke's time
static bool g_part_px_full;
static double g_part_cpu[2];                // the CPU's frame: the game's, the wait for the GPU
static double g_part_verts, g_part_draws;
static double g_view_n[3][2];               // the working build: draws and vertices of the picture, the mirror, the reflections' faces
static int g_part_frames, g_part_cpu_n;
static uint64_t g_part_t0;
// One picture in ten measured (2026-12-11, the renderer plan's stage 1, the user's "давай все три сразу одной сборкой"). Since
// 2026-12-03 23:59 the parts' timestamps and the pixel counts went into every picture, and a picture with them is written whole,
// draw by draw (reuse_begin): the written-once pieces were off in every race since. Now the marks and the counts go into one
// picture in g_part_every (gpu_mark, the picture's first mark) and the others go by the frame's pieces; the line's means are the
// measured pictures', as they were all pictures'. D3D11 measures every picture as before (its turn is later). HP2_PARTEVERY=1:
// every picture, as before.
static int g_part_every = 1;
static bool g_part_now;                     // this picture is measured
static uint64_t g_part_pick;                // counts the pictures, for the one measured
// what the line under "gpu by part" says of the last 10 s (graph_line): the pictures measured, those written by the frame's
// pieces, the longest picture of all of them (gpu_times_read: the GPU's start to end), the recording's CPU time; and a picture's
// passes, barriers made and left out (pass_barrier), copies of the picture and of the depth
static int g_graph_pics, g_graph_reuse;
static double g_graph_all_max, g_graph_rec;
// The renderer's thread a picture (2026-12-11, the user's "1 и 2 делай"; his log of 13:30: 12.35 ms of recording a picture where
// the frame rate fell, 5 elsewhere at as many draws): where its recording goes and where its wait for the card goes, for the pictures
// by the frame's pieces and for those written whole (the measured one, 1 in 10) apart, every 10 s; and a line of each picture of
// more than 12 ms of this thread's own (at most one a second)
enum { RP_SETUP, RP_FIRST, RP_KICK, RP_SCENE, RP_DEPTH, RP_REST, RP_COUNT };
static double g_rp_at;                      // pipe_clock at the last phase's end
static double g_rp_now[RP_COUNT];           // this picture's phases
static double g_rp_wnow[3];                 // this picture's wait: the frame in flight, the frame before's depth, textures freed
static double g_rp_seg_ms;                  // this picture's: segs_prepare's writing, on this thread
static uint32_t g_rp_seg_written, g_rp_seg_found, g_rp_seg_run;     // (found: run, written for an earlier picture)
static std::atomic<int64_t> g_rp_seg_us{0}; // the pieces' writing, all threads' time together (us)
static std::atomic<uint32_t> g_rp_seg_slots{0};
static double g_rp_sum[2][RP_COUNT], g_rp_wait[2][3], g_rp_pieces[2][6];    // [0] by pieces, [1] written whole
static uint32_t g_rp_n[2];
// The window's image waited for (2026-12-12, the user's UHD 630 race of 00:25: 55-60 pictures drawn a second and 26-50 shown). The
// acquire did not wait: a picture that found no image free was drawn by the card all the same and thrown away, the card's whole
// frame for nothing, and the next one late for it. Now it waits up to two refreshes, so a picture the card draws is one shown (the
// renderer's thread goes at the screen's pace, as the present's own wait does). Three in a row with none in time (a window the
// driver gives no images, hidden or between two sizes): the old way, no wait, for 60 pictures. D3D11 waits in vk_d3d11.cpp already.
// HP2_ACQWAIT=0: as before.
static const bool g_acq_wait_on = !(getenv("HP2_ACQWAIT") && atoi(getenv("HP2_ACQWAIT")) == 0);
static double g_acq_now;                    // this picture's wait for it, ms (not the recording's, not this thread's own)
static double g_acq_sum, g_acq_most;        // the log's 10 s
static uint32_t g_acq_asked, g_acq_none, g_acq_rests;
static uint32_t g_acq_rest_until, g_acq_streak;
static void rec_phase(int k)
{
    const double t = pipe_clock();
    g_rp_now[k] += t - g_rp_at;
    g_rp_at = t;
}

static int g_pass_part_now;                 // (P0: the part now, whether or not the parts are measured)
static void part_mark(int part)
{
    g_pass_part_now = part;
    if (!g_part_pool || !g_part_now || g_part_n >= kPartMarks || (part != GP_END && g_part_n + 1 >= kPartMarks)) return;
    // (with two frames in flight the first too at the bottom: after the frame's first barrier, when the frame before is done)
    vkCmdWriteTimestamp(g.cmd, g_part_n || g_two ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_part_pool, g_part_n);
    g_part_of[g_part_n++] = (uint8_t)part;
    g_part_cur = part;
    if (part == GP_END) g_part_written = true;
}

// The smoke's pixels (2026-12-02, the user: the frame rate falls hard where the smoke is made, at the lowest settings too; the
// 10 s means hide it): a query of the fragment shader's runs over each run of soft sprites in the picture's pass, summed a frame.
// A query begun in a render pass ends in it: end_pass ends an open one before every pass's end.
// Since 2026-12-04 (the user's "да": is the scene's time its pixels drawn over and over, or each pixel's cost) every run of the
// scene's draws has one too, the smoke's tagged: the line gets all the scene's pixel shader runs a frame, in screens.
// 2026-12-04 00:34 (his «давай 1»: 6.5-8.3 screens a frame, which draws make them): a query a run of one kind of pass (PK_), the
// cars' apart (PK_CAR), up to 2048 a frame; the line "by kind" after "gpu by part".
enum { kSmokeQueries = 2048 };
static VkQueryPool g_smoke_pool;
static uint32_t g_smoke_n;                  // this frame's queries, the open one not counted
static int g_smoke_open = -1;               // the open one's kind (g_smoke_kind); -1: none open
static uint8_t g_smoke_kind[kSmokeQueries]; // each query's PK_ (| PK_CAR)
static bool g_smoke_full;                   // the frame had more runs than the queries: those past them not counted

// ---- the deep picture's recording (above lazy_vkCmdBindPipeline; deep_read below) ------------------------------------------------
enum { kDeepBufs = 8 };                     // the picture's command buffers its counters go over, its window made again included
static VkQueryPool g_perf_pool, g_kts_pool, g_occ_pool;    // the card's counters a command buffer; the runs' times; their pixels passed
static bool g_deep_pending;                 // recorded and sent: read at a later frame's start (deep_read)
static bool g_deep_parts;                   // parts_read: the parts it reads next are the deep picture's
static bool g_deep_parts_got;
static bool g_deep_lock, g_deep_open, g_deep_kinds;   // the counters' lock held; their query open; the runs timed and counted
static uint64_t g_deep_last;                // GetTickCount64 of the last
static uint32_t g_deep_frame, g_deep_bufs, g_deep_wait, g_deep_kn;
static const char *g_deep_buf_what[kDeepBufs];
static uint8_t g_deep_kind[kSmokeQueries];  // the runs' kinds as the picture ended (smoke_query's)
static uint64_t g_deep_fs[kSmokeQueries];   // and their pixel shader runs (parts_read)
static double g_deep_parts_ms[GP_COUNT], g_deep_total, g_deep_mean;
// a command buffer of the deep picture's: the counters over it, from its first command to its last
static void deep_cb_begin(const char *what)
{
    if (!g_deep_now.load(std::memory_order_relaxed) || !g_deep_lock || g_deep_open || g_deep_bufs >= kDeepBufs) return;
    vkCmdBeginQuery(g.cmd, g_perf_pool, g_deep_bufs, 0);
    g_deep_buf_what[g_deep_bufs] = what;
    g_deep_open = true;
}
static void deep_cb_end()
{
    if (!g_deep_open) return;
    vkCmdEndQuery(g.cmd, g_perf_pool, g_deep_bufs++);
    g_deep_open = false;
}
// the line "inside the parts" (2026-12-16): the copies' bytes; the car shadows' pixels laid on, by their boxes and by their common box
static double g_fx_copy_bytes, g_sh_px[2];
static uint32_t g_sh_pics;
static bool shboxes_on()
{
    static const bool off = getenv("HP2_SHBOXES") && atoi(getenv("HP2_SHBOXES")) == 0;
    return !off;
}
static void copy_count(double px)
{
    if (g_part_now && g_part_cur == GP_FX_COPY && !g_deep_now.load(std::memory_order_relaxed))
        g_fx_copy_bytes += px * (g_pic_format == VK_FORMAT_R16G16B16A16_SFLOAT ? 8.0 : 4.0);
}
// the lines of the pictures' spread and of what was on (2026-12-16), every 10 s with "gpu by part"
static std::vector<float> g_pic_ms, g_gpu_ms;   // a picture's time from the one before on the CPU; the card's frame (gpu_times_read)
static uint32_t g_cond[8];                  // racing, paused, a replay, loading, the menus, the depth of field on, pipelines being made, settings other
static uint64_t g_cond_cfg;                 // the settings at the 10 s's start
static unsigned g_cond_asked;               // g_pipe_asked then
static double g_cond_asked_ms;
static uint64_t cfg_sum()
{
    const int v[] = {g_cfg.render_scale, g_cfg.aa_mode, g_cfg.aa_level, g_cfg.aniso, g_cfg.ao, g_cfg.bloom, g_cfg.bloom_strength, g_cfg.hdr, g_cfg.shadows,
                     g_cfg.shadow_softness, g_cfg.particles, g_cfg.reflections, g_cfg.max_detail, g_cfg.draw_distance, g_cfg.frame_rate, g_cfg.pictures,
                     g_cfg.vsync, g_cfg.fov, W, H};
    uint64_t h = 1469598103934665603ull;
    for (int x : v) h = (h ^ (uint32_t)x) * 1099511628211ull;
    return h;
}
static void cond_frame(const NativeFrame &frame)
{
    static LARGE_INTEGER freq, last;
    LARGE_INTEGER now;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    if (last.QuadPart && g_pic_ms.size() < 100000) g_pic_ms.push_back((float)((double)(now.QuadPart - last.QuadPart) * 1000.0 / (double)freq.QuadPart));
    last = now;
    if (frame.state & 1) g_cond[0]++;
    if (frame.state & 2) g_cond[1]++;
    if (frame.state & 4) g_cond[2]++;
    if (frame.state & 8) g_cond[3]++;
    if (!(frame.state & 9)) g_cond[4]++;
    for (const NativeFx &f : frame.fx)
        if (f.kind == FX_DOF) {
            g_cond[5]++;
            break;
        }
    bool making = g_pipe_running.load() > 0;
    {
        std::lock_guard<std::mutex> lock(g_var_mx);
        making = making || !g_var_queue.empty() || g_var_busy > 0;
    }
    if (making) g_cond[6]++;
    if (!g_cond_cfg) g_cond_cfg = cfg_sum();
    if (cfg_sum() != g_cond_cfg) g_cond[7]++;
}

// kind: what the pass about to be recorded is (PK_, | PK_CAR), -1 none of the scene's (the open query ends)
static void smoke_query(int kind)
{
    if (!g_smoke_pool || !g_part_now || kind == g_smoke_open) return;
    if (g_smoke_open >= 0) {
        vkCmdEndQuery(g.cmd, g_smoke_pool, g_smoke_n);
        if (g_deep_kinds) {                 // (the deep picture: the run's pixels passed, its end on the card)
            vkCmdEndQuery(g.cmd, g_occ_pool, g_smoke_n);
            vkCmdWriteTimestamp(g.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_kts_pool, 2 * g_smoke_n + 1);
        }
        g_smoke_n++;
        g_smoke_open = -1;
    }
    if (kind < 0) return;
    if (g_smoke_n >= kSmokeQueries) {
        g_smoke_full = true;
        return;
    }
    if (g_deep_kinds) {                     // (its start, once what came before is done: each run timed alone)
        vkCmdWriteTimestamp(g.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_kts_pool, 2 * g_smoke_n);
        vkCmdBeginQuery(g.cmd, g_occ_pool, g_smoke_n, g_deep_precise ? VK_QUERY_CONTROL_PRECISE_BIT : 0);
    }
    vkCmdBeginQuery(g.cmd, g_smoke_pool, g_smoke_n, 0);
    g_smoke_kind[g_smoke_n] = (uint8_t)kind;
    g_smoke_open = kind;
}

// The GPU's crumbs (2026-12-16, the S23 Ultra: twice a 2-2.5 s submit in a race, then the device lost, the picture stopped): after
// every pass the card writes the pass's number into a buffer the CPU sees, so where it stopped is known when it is lost (crumb_told).
// Each number's place in the code (the caller of end_pass) is kept on the CPU; the log says it as an offset in the library, for
// addr2line on the unstripped libmain.so. On by default on Android (HP2_CRUMBS=0 off), off elsewhere (HP2_CRUMBS=1 on)
#ifdef __ANDROID__
#include <dlfcn.h>
static const bool g_crumbs_on = !(getenv("HP2_CRUMBS") && atoi(getenv("HP2_CRUMBS")) == 0);
#else
static const bool g_crumbs_on = getenv("HP2_CRUMBS") && atoi(getenv("HP2_CRUMBS")) != 0;
#endif
static VkBuffer g_crumb_buf;
static VkDeviceMemory g_crumb_mem;
static volatile uint32_t *g_crumb_map;
static bool g_crumb_tried;
static uint32_t g_crumb_seq;
static const uint32_t kCrumbRing = 8192;
static struct { uint32_t frame; uintptr_t at; } g_crumb_ring[kCrumbRing];
static void crumb(VkCommandBuffer cmd, uintptr_t at)
{
    if (!g_crumbs_on) return;
    if (!g_crumb_tried) {
        g_crumb_tried = true;
        void *map = nullptr;
        if (own_buffer(g_crumb_buf, g_crumb_mem, &map, 256, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
            g_crumb_map = (volatile uint32_t *)map;
        fprintf(g_hle_log, "native: the GPU's crumbs (a pass's number written after it, for where a lost device stopped): %s\n",
                g_crumb_map ? "on (HP2_CRUMBS=0 off)" : "off (no buffer)");
    }
    if (!g_crumb_map) return;
    const uint32_t id = ++g_crumb_seq;
    g_crumb_ring[id % kCrumbRing] = {g.frame, at};
    // (after the pass's work: its writes need not be seen, the order alone)
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 0, nullptr);
    vkCmdUpdateBuffer(cmd, g_crumb_buf, 0, 4, &id);     // (its data taken as it is recorded)
}
// the device lost: the last pass the card finished and the ones recorded after it, by their places in the code
static void crumb_told()
{
    static bool told;
    if (told || !g_crumb_map) return;
    told = true;
    const uint32_t last = g_crumb_map[0];
    uintptr_t base = 0;
#ifdef __ANDROID__
    Dl_info info = {};
    if (dladdr((void *)&crumb_told, &info)) base = (uintptr_t)info.dli_fbase;
#endif
    fprintf(g_hle_log, "native: the GPU's crumbs at the device's loss: the last pass finished is %u of %u recorded (the library at %#llx)\n", last,
            g_crumb_seq, (unsigned long long)base);
    for (uint32_t i = last > 6 ? last - 6 : 1; i <= g_crumb_seq && i <= last + 24; i++) {
        const auto &c = g_crumb_ring[i % kCrumbRing];
        fprintf(g_hle_log, "native:   crumb %u%s: frame %u, end_pass called from +%#llx\n", i, i == last ? " (the last finished)" : i > last ? " (not finished)" : "",
                c.frame, (unsigned long long)(c.at - base));
    }
}

// P0 of work/android/mobile_render_research.md (2026-12-16): the card's time by pass, right on a phone. A timestamp inside a pass
// breaks a tiler's pass into the picture's whole (the parts' line, off on Android); one between passes splits nothing. One picture
// in ten gets a timestamp at its start and after every pass of the frame's command buffers; a pass's time goes to the part it began
// in (pass_began), and the line "gpu by pass" says every 600 pictures what a measured picture had: each part's passes and ms.
// On by default on Android (HP2_PASSTIME=0 off), off elsewhere (HP2_PASSTIME=1 on)
#ifdef __ANDROID__
static const bool g_pass_ts_on = !(getenv("HP2_PASSTIME") && atoi(getenv("HP2_PASSTIME")) == 0);
#else
static const bool g_pass_ts_on = getenv("HP2_PASSTIME") && atoi(getenv("HP2_PASSTIME")) != 0;
#endif
enum { kPassMarks = 160 };
static VkQueryPool g_pass_pool;
static bool g_pass_tried, g_pass_now, g_pass_written, g_pass_lost;
static uint32_t g_pass_n, g_pass_pick, g_pass_pics;
static uint8_t g_pass_part_of[kPassMarks];  // the part each pass began in (mark n closes pass n - 1)
static int g_pass_part_begun;
static double g_pass_ms[GP_COUNT], g_pass_all;
static uint32_t g_pass_cnt[GP_COUNT];
static_assert(GP_COUNT == 25, "kPassPart: a name for each part");
static const char *const kPassPart[GP_COUNT] = {"uploads", "shadow map", "reflections", "scene", "car shadows' seams", "AO", "fog",
    "soft depth", "other effects", "post", "SMAA", "window", "smoke", "mirror", "mirror's smoke", "shadows at half", "shadows laid on",
    "shadows drawn", "fed", "screen", "effects' copy", "objects' upload", "objects' cull", "depth of field", "Bloom"};
static void pass_began(VkCommandBuffer cmd)
{
    if (cmd == g.cmd) g_pass_part_begun = g_pass_part_now;
}
// the picture's start (gpu_mark's first, outside any pass)
static void pass_ts_start()
{
    if (!g_pass_tried) {
        g_pass_tried = true;
        if (g_pass_ts_on && g.props.limits.timestampComputeAndGraphics && !g_d3d11) {
            VkQueryPoolCreateInfo qi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qi.queryCount = kPassMarks;
            if (vkCreateQueryPool(g.dev, &qi, nullptr, &g_pass_pool)) g_pass_pool = VK_NULL_HANDLE;
        }
        fprintf(g_hle_log, "native: the card's time by pass (P0, 2026-12-16: a timestamp between passes only, 1 picture in 10): %s\n",
                g_pass_pool ? "on (HP2_PASSTIME=0 off)" : !g_pass_ts_on ? "off (HP2_PASSTIME=1 on)" : "off (no timestamps)");
    }
    g_pass_now = false;
    if (!g_pass_pool || g_pass_lost) return;
    if (g_pass_pick++ % 10) return;
    vkCmdResetQueryPool(g.cmd, g_pass_pool, 0, kPassMarks);
    vkCmdWriteTimestamp(g.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_pass_pool, 0);
    g_pass_n = 1;
    g_pass_now = true;
    g_pass_written = false;
}
static void pass_ts_mark(VkCommandBuffer cmd)
{
    if (!g_pass_now || cmd != g.cmd || g_pass_n >= kPassMarks) return;
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_pass_pool, g_pass_n);
    g_pass_part_of[g_pass_n++] = (uint8_t)g_pass_part_begun;
    g_pass_written = true;
}
// after the frame's fence: the measured picture's passes into the sums; the line every 60 measured pictures
static void pass_ts_read()
{
    if (!g_pass_pool || !g_pass_written || g_pass_lost) return;
    g_pass_written = false;
    const uint32_t n = g_pass_n;
    static uint64_t t[kPassMarks];
    if (vkGetQueryPoolResults(g.dev, g_pass_pool, 0, n, (size_t)n * sizeof t[0], t, sizeof t[0], VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) return;
    const double ns = g.props.limits.timestampPeriod;
    for (uint32_t i = 1; i < n; i++)
        if (t[i] < t[i - 1]) return;
    for (uint32_t i = 1; i < n; i++) {
        const int k = g_pass_part_of[i] < GP_COUNT ? g_pass_part_of[i] : GP_OTHER_FX;
        g_pass_ms[k] += (double)(t[i] - t[i - 1]) * ns / 1e6;
        g_pass_cnt[k]++;
    }
    g_pass_all += (double)(t[n - 1] - t[0]) * ns / 1e6;
    if (++g_pass_pics < 60) return;
    char line[2048];
    double passes = 0;
    for (int k = 0; k < GP_COUNT; k++) passes += g_pass_cnt[k];
    int at = snprintf(line, sizeof line, "native: gpu by pass (P0), a measured picture of %u: %.2f ms in %.1f passes =", g_pass_pics,
                  g_pass_all / g_pass_pics, passes / g_pass_pics);
    for (int k = 0; k < GP_COUNT && at < (int)sizeof line - 80; k++)
        if (g_pass_cnt[k])
            at += snprintf(line + at, sizeof line - at, " %s %.2f (%.1f)%s", kPassPart[k], g_pass_ms[k] / g_pass_pics,
                           (double)g_pass_cnt[k] / g_pass_pics, ",");
    if (at > 0 && line[at - 1] == ',') line[at - 1] = 0;
    fprintf(g_hle_log, "%s\n", line);
    memset(g_pass_ms, 0, sizeof g_pass_ms), memset(g_pass_cnt, 0, sizeof g_pass_cnt);
    g_pass_all = 0;
    g_pass_pics = 0;
}

__attribute__((noinline)) static void end_pass(VkCommandBuffer cmd)
{
    g_graph_passes++;
    if (cmd == g.cmd) smoke_query(-1);
    vkCmdEndRenderPass(cmd);
    pass_ts_mark(cmd);
    crumb(cmd, (uintptr_t)__builtin_return_address(0));
}

// every strip of a target from [first, last) of the draws, up to three passes each
// The working build (2026-12-02, the user's word: the frame rate falls where the picture has 1800-1950 draws): on unless
// HP2_MERGESTAT=0, and it says why a draw does not go into a run (n_*) and why a run ends (b_*)
static const bool g_merge_stat = getenv("HP2_MERGESTAT") && atoi(getenv("HP2_MERGESTAT")) != 0;     // (off by default since 2026-12-02 night, as the phases)
static struct {
    unsigned long long frames, draws, singles, opaque, passes, pipelines, sets, calls, runs;
    unsigned long long elig, n_off, n_road, n_sphere, n_dest, n_alpha, n_indexed, n_mid, n_room;
    unsigned long long m_runs, b_start, b_pipe, b_set, b_view, b_state, b_rest;
    unsigned long long b_flags, b_tfx, b_lod, b_mode, b_atest;      // b_state by its field, the first that differs
} g_ms;

// D3D11's count of why the main picture's draws go out one by one (the user's "Делай все 5", 2026-12-03: his log had stretches of
// a race at 13 thousand calls a picture with a tenth of them merged). draw_target's own count (HP2_MERGESTAT) turns the written-once
// pieces off, and they are recorded once for many frames; this one looks at every frame's draws as draw_target's test does, reading
// nothing it writes, and says every 600 frames what a picture had: draws, and the calls they would take, by the first reason.
static struct {
    unsigned long long frames, draws, can, calls_can;
    unsigned long long n[7], c[7];      // road, sphere map, laid on twice (DEST), a blend whose alpha is read, indexed with no
                                        // ranges, own vertices for a picture between, no texture yet
} g_mw;

static void merge_why(const NativeFrame &frame)
{
    static const bool multi = getenv("HP2_MULTIMERGE") ? atoi(getenv("HP2_MULTIMERGE")) != 0 : true;
    static const int off = getenv("HP2_NATIVEOFF") ? atoi(getenv("HP2_NATIVEOFF")) : 0;
    const bool road = frame.road_specular && frame.road_specular->vk;
    const bool env = frame.env_override && frame.env_override->vk;
    const bool between = g_between || g_reuse;      // (the written-once pieces are recorded as a picture between has them)
    for (const NativeDraw &d : frame.draws) {
        const bool mine = d.target <= 4 || (d.target == 6 && !frame.env_override);
        if (!d.count || !mine) continue;
        g_mw.draws++;
        const uint32_t cmds = d.ranges ? d.ranges : 1;
        int why = -1;
        if (d.tex && !d.tex->vk) {
            why = 6;
        } else {
            const bool has_road = d.light >= 0 && (d.flags & 0x40) && road && !(off & 1);
            const bool has_sphere = d.light >= 0 && (d.flags & 0x100) && (g.sphere_ready || env) && !(off & 2);
            const bool gloss = (d.flags & 4) != 0;
            const bool alpha_extra = d.blend != NB_OPAQUE && d.blend != NB_KEEP && d.blend != NB_LERP_DEST && (has_road || (has_sphere && gloss));
            const bool one_pass = d.blend != NB_DEST && !alpha_extra && !has_road && !has_sphere;
            const bool multi_ok = multi && !one_pass && d.blend == NB_OPAQUE && d.depth_write && d.depth_test && (has_road || has_sphere) &&
                                  !(d.flags & kSoftKinds);
            if (!(one_pass || multi_ok)) why = d.blend == NB_DEST ? 2 : alpha_extra ? 3 : has_road ? 0 : 1;
            else if (!(d.ranges || !d.indexed)) why = 4;
            else if (between && d.mid_verts) why = 5;
        }
        if (why < 0) {
            g_mw.can++, g_mw.calls_can += cmds;
        } else {
            g_mw.n[why]++;
            g_mw.c[why] += cmds;
        }
    }
    if (++g_mw.frames < 600) return;
    const double n = (double)g_mw.frames;
    fprintf(g_hle_log, "native: d3d11: a picture's %.0f draws: %.0f may go into runs (%.0f ranges); one by one, draws (ranges): the road's pass %.0f (%.0f), "
                       "the sphere map %.0f (%.0f), laid on twice (DEST) %.0f (%.0f), a blend whose alpha is read %.0f (%.0f), indexed with no ranges "
                       "%.0f (%.0f), own vertices for a picture between %.0f (%.0f), texture not there yet %.0f\n",
            g_mw.draws / n, g_mw.can / n, g_mw.calls_can / n, g_mw.n[0] / n, g_mw.c[0] / n, g_mw.n[1] / n, g_mw.c[1] / n, g_mw.n[2] / n, g_mw.c[2] / n,
            g_mw.n[3] / n, g_mw.c[3] / n, g_mw.n[4] / n, g_mw.c[4] / n, g_mw.n[5] / n, g_mw.c[5] / n, g_mw.n[6] / n);
    memset(&g_mw, 0, sizeof g_mw);
}

// ---- a run as one draw of the GPU's (S2, 2026-12-11, the user's "S1 и S2 одной сборкой") -------------------------------------
// The scene analysed the same night (handoff.md, "the scene analysed"): its time goes with its draws, ~0.23 ms a thousand at 4K on
// the RTX 3090 whatever their size, of ~90 vertices each. A run of merged draws (draw_target) was one call, but each of its commands
// was still a draw of its own on the card, with its own start. Now a run of one pass, of the strips' indices, goes out as one draw of
// the card's for up to g_pull_most of its draws:
//  - its commands are written as before, each now a job (MergeCmd: instances 2 + the draw's number within its call, the vertex
//    offset where its indices go in the set's own buffer, PullSlot::out);
//  - at the next point (pull_point: after the picture's uploads, and at the start of the command buffers kick_early and
//    depth_send_early begin) native_pull.comp writes them there one after another, each the index as it was (the vertex's place in
//    the vertex buffer) with the draw's number above it. Which commands it takes is written into the set's meta buffer just before
//    the command buffer is sent (pull_seal), and the pass reads its own size there (vkCmdDispatchIndirect);
//  - native.vert's PULL reads the vertex at that place itself (the vertex buffer is the light set's binding 2; R8G8B8A8's colour and
//    normal converted as the vertex input does, to the bit) and its DrawData by gl_InstanceIndex (the call's first draw) + the number.
// The same indices in the same order, each with its own draw's DrawData: the same triangles in the same order as the run's commands
// drew. A piece of the frame's ("written once") keeps its runs' commands (Seg::pulls) and gives them to the point of each picture
// that runs it (pull_seg). Vulkan only (D3D11 has its own, vk_d3d11.cpp's "fewer calls"), with the textures in one array and
// indices of all 32 bits. HP2_PULL=0: off, the runs as before.
struct PullSlot {
    VkBuffer out = VK_NULL_HANDLE, meta = VK_NULL_HANDLE;
    VkDeviceMemory out_mem = VK_NULL_HANDLE, meta_mem = VK_NULL_HANDLE;
    uint32_t *meta_map = nullptr;
    uint32_t out_cap = 0, meta_cap = 0;     // indices; chunks of commands
    uint32_t out_want = 0;                  // a picture found too little room: so many at the set's next picture
    VkDescriptorSet set = VK_NULL_HANDLE;   // native_pull.comp's: the vertex buffer, out, the commands, meta
    VkBuffer set_of[4] = {};                // what it has now
    VkDescriptorSet light_set = VK_NULL_HANDLE;     // the light set whose binding 2 has the vertex buffer light_vb
    VkBuffer light_vb = VK_NULL_HANDLE;
};
static PullSlot g_pull_store[2];            // by the frame-in-flight set, as g_rc_store
static PullSlot &pull_slot() { return g_pull_store[g_rc == &g_rc_store[0] ? 0 : 1]; }
// (FRAMEPIECES: out, out_cap, out_want, light_set and light_vb are the frame's data's, pull_slot; meta, its map and size, the pass's
// set and set_of the picture's set's, pull_meta. The same slot as before without it)
static PullSlot &pull_meta() { return g_pull_store[g_set_i]; }
static const uint32_t kPullPoints = 6, kPullChunk = 8, kPullLeast = 4;
// a set's indices: 16 MB at first, 128 MB at most
static const uint32_t kPullOutStart = g_small_bufs ? 1u << 16 : 1u << 22, kPullOutMost = 1u << 25;
static const char *g_pull_why = "";         // or why not
static bool g_pull_now;                     // this picture's runs may go so
static bool g_pull_open;                    // a point's pass is in the command buffer being written, its list not sealed yet
static uint32_t g_pull_bits = 1, g_pull_most = 1;  // a vertex's place: the index's low bits; draws in one call at most
static uint32_t g_pull_out, g_pull_out_end; // the picture's own room in PullSlot::out (as g.merge_cmds is in cmds_buf)
static uint32_t g_pull_point, g_pull_head;  // the points this picture has opened; the open one's header in meta (words)
static uint32_t g_pull_chunk_at;            // the chunks the picture's points have taken
static std::vector<PullReg> g_pull_regs;    // the open point's commands
static VkDescriptorSetLayout g_pull_set_layout;
static VkPipelineLayout g_pull_layout;
static VkPipeline g_pull_pipe;
// S1 (the same word): what the views' draws (draw_target) are on the card in the measured pictures: calls, the card's draws, the
// pipelines bound, the runs' indirect calls and their commands, and S2's runs
static uint64_t g_s1_pics, g_s1_calls, g_s1_gpu, g_s1_binds, g_s1_ind_calls, g_s1_ind_cmds, g_s1_pull_calls, g_s1_pull_draws, g_s1_pull_runs;
static uint64_t g_s1_pull_idx, g_s1_pull_short;

// what the device can do of it, before the light set's layout is made (setup_resources)
static void pull_decide()
{
    static const bool off = getenv("HP2_PULL") && atoi(getenv("HP2_PULL")) == 0;
    memset(g.pull, 0, sizeof g.pull);
    memset(g.pull_alpha, 0, sizeof g.pull_alpha);
    g_pull_why = off ? "off (HP2_PULL=0)"
                 : g_d3d11 ? "off: D3D11 has its own"
                 : !g.bindless ? "off: no textures in one array"
                 : !g.can_merge ? "off: no merged draws"
                 : !g.full_index || g.props.limits.maxDrawIndexedIndexValue != 0xffffffffu ? "off: no indices of all 32 bits"
                 : !vkCreateComputePipelines || !vkCmdDispatchIndirect ? "off: no compute"
                 : nullptr;
    g_pull_on = g_pull_why == nullptr;
}

// its pass, with the renderer's things (setup_resources, after the textures' array: rebuild destroys it with the rest)
static bool pull_make()
{
    for (PullSlot &s : g_pull_store) {      // (the sets go with the renderer's things; the buffers stay, as the growing ones do)
        s.set = VK_NULL_HANDLE;
        memset(s.set_of, 0, sizeof s.set_of);
        s.light_set = VK_NULL_HANDLE;
        s.light_vb = VK_NULL_HANDLE;
    }
    g_pull_pipe = VK_NULL_HANDLE;
    g_pull_layout = VK_NULL_HANDLE;
    g_pull_set_layout = VK_NULL_HANDLE;
    if (g_pull_on && !g.bindless) g_pull_on = false, g_pull_why = "off: no textures in one array";
    if (g_pull_on) {
        VkDescriptorSetLayoutBinding b[4];
        for (uint32_t i = 0; i < 4; i++) b[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo sl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        sl.bindingCount = 4;
        sl.pBindings = b;
        VkPushConstantRange pc = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};
        VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount = 1;
        li.pSetLayouts = &g_pull_set_layout;
        li.pushConstantRangeCount = 1;
        li.pPushConstantRanges = &pc;
        VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 8};
        VkDescriptorPoolCreateInfo dp = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dp.maxSets = 2;
        dp.poolSizeCount = 1;
        dp.pPoolSizes = &ps;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        const VkShaderModule cs = shader(kCompPull, sizeof kCompPull);
        bool ok = cs && vkCreateDescriptorSetLayout(g.dev, &sl, nullptr, &g_pull_set_layout) == VK_SUCCESS &&
                  vkCreatePipelineLayout(g.dev, &li, nullptr, &g_pull_layout) == VK_SUCCESS && vkCreateDescriptorPool(g.dev, &dp, nullptr, &pool) == VK_SUCCESS;
        if (ok) {
            VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            ci.stage.module = cs;
            ci.stage.pName = "main";
            ci.layout = g_pull_layout;
            ok = vkCreateComputePipelines(g.dev, g_pipe_cache, 1, &ci, nullptr, &g_pull_pipe) == VK_SUCCESS;
            if (ok && g_tracking) {
                const VkDevice d = g.dev;
                const VkPipeline h = g_pull_pipe;
                g_undo.push_back([d, h] { ((PFN_vkDestroyPipeline)vkGetDeviceProcAddr(d, "vkDestroyPipeline"))(d, h, nullptr); });
            }
        }
        for (int i = 0; ok && i < 2; i++) {
            VkDescriptorSetAllocateInfo a = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            a.descriptorPool = pool;
            a.descriptorSetCount = 1;
            a.pSetLayouts = &g_pull_set_layout;
            ok = vkAllocateDescriptorSets(g.dev, &a, &g_pull_store[i].set) == VK_SUCCESS;
        }
        if (!ok) {
            g_pull_on = false;
            g_pull_why = "off: its pass could not be made";
            g_pull_pipe = VK_NULL_HANDLE;
            for (PullSlot &s : g_pull_store) s.set = VK_NULL_HANDLE;
        }
    }
    fprintf(g_hle_log, "native: S2 (2026-12-11): a run of merged draws as one draw of the GPU's (its indices written by a compute pass, its vertices "
                       "read by the vertex shader): %s\n", g_pull_on ? "on (HP2_PULL=0 off)" : g_pull_why);
    return g_pull_on;
}

// A picture's start, after its set's fence and the buffers' growth (merge_room, vertices_grow), before reuse_begin: the set's buffers
// and sets as they are to be, and whether this picture's runs may be pulled
static void pull_begin()
{
    g_pull_now = g_pull_open = false;
    g_pull_point = g_pull_chunk_at = 0;
    g_pull_regs.clear();
    g_pull_out = g_pull_out_end = 0;
    if (!g_pull_on || !g_pull_pipe || !g.vb_in_vram || !g.vb_dev || !g.cmds_buf || !g.light_set) return;
    if (g.vb_total > g.props.limits.maxStorageBufferRange) {
        static bool told;
        if (!told) fprintf(g_hle_log, "native: S2: the vertex buffer (%llu MB) is more than a shader may read at once here (%u MB): runs drawn as before\n",
                           (unsigned long long)(g.vb_total >> 20), g.props.limits.maxStorageBufferRange >> 20);
        told = true;
        return;
    }
    PullSlot &s = pull_slot(), &pm = pull_meta();
    if (!pm.set) return;
    // its indices' buffer: more when a picture had too little (none is drawn wrong meanwhile: such a run goes as before)
    const uint32_t want = std::max(s.out_want, kPullOutStart);
    s.out_want = 0;
    if (s.out_cap < want && s.out_cap < kPullOutMost) {
        uint32_t cap = s.out_cap ? s.out_cap : kPullOutStart;
        while (cap < want && cap < kPullOutMost) cap *= 2;
        if (fs_on() && s.out) slot_wait_other();       // (FRAMEPIECES: the other set's picture may read it)
        if (own_buffer(s.out, s.out_mem, nullptr, (VkDeviceSize)cap * 4, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
            if (s.out_cap)
                fprintf(g_hle_log, "native: S2: a picture's runs drawn as one draw had more indices than room: their buffer grows from %u to %u MB\n",
                        s.out_cap >> 18, cap >> 18);
            s.out_cap = cap;
        }
    }
    // the points' lists: a chunk is up to kPullChunk commands of a run, and a run has kPullLeast or more, so the commands' room
    // takes 3 / 8 as many chunks at most
    const uint32_t chunks = g.cmds_cap / 8 * 3 + 64;
    if (pm.meta_cap < chunks) {
        void *map = nullptr;
        if (own_buffer(pm.meta, pm.meta_mem, &map, ((VkDeviceSize)kPullPoints * 8 + (VkDeviceSize)chunks * 2) * 4,
                       VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
            pm.meta_map = (uint32_t *)map, pm.meta_cap = chunks;
    }
    if (!s.out || !pm.meta_map || pm.meta_cap < chunks) return;
    // the light set's binding 2: the vertex buffer for native.vert's PULL; written again only when either is another, and the set's
    // pieces, written against the set as it was, are written again
    if (s.light_set != g.light_set || s.light_vb != g.vb_dev) {
        VkDescriptorBufferInfo vi = {g.vb_dev, 0, g.vb_total};
        VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = g.light_set;
        w.dstBinding = 2;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &vi;
        vkUpdateDescriptorSets(g.dev, 1, &w, 0, nullptr);
        s.light_set = g.light_set, s.light_vb = g.vb_dev;
        g_rc->serial = 0;
    }
    // the pass's set
    const VkBuffer bufs[4] = {g.vb_dev, s.out, g.cmds_buf, pm.meta};
    if (memcmp(bufs, pm.set_of, sizeof bufs)) {
        const VkDescriptorBufferInfo bi[4] = {{g.vb_dev, 0, g.vb_total},
                                              {s.out, 0, (VkDeviceSize)s.out_cap * 4},
                                              {g.cmds_buf, 0, (VkDeviceSize)g.cmds_cap * sizeof(MergeCmd)},
                                              {pm.meta, 0, ((VkDeviceSize)kPullPoints * 8 + (VkDeviceSize)pm.meta_cap * 2) * 4}};
        VkWriteDescriptorSet w[4];
        for (uint32_t i = 0; i < 4; i++) {
            w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w[i].dstSet = pm.set;
            w[i].dstBinding = i;
            w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[i].pBufferInfo = &bi[i];
        }
        vkUpdateDescriptorSets(g.dev, 4, w, 0, nullptr);
        memcpy(pm.set_of, bufs, sizeof bufs);
    }
    // a vertex's place in an index's low bits (2^25 places in a buffer of 1 GB), the draw's number in the call above them
    uint32_t bits = 1;
    while (bits < 30 && ((VkDeviceSize)1 << bits) < g.vb_total / sizeof(NativeVertex)) bits++;
    g_pull_bits = bits;
    g_pull_most = std::min((1u << (32 - bits)) - 2, 1022u);
    if (g_pull_most < kPullLeast) return;
    g_pull_out_end = s.out_cap;
    g_pull_now = true;
}

// A point: native_pull.comp's pass here in the command buffer being written (outside any render pass), for the runs pulled from
// here to its seal. Its size is read from its header, which says none until pull_seal writes it.
static void pull_point()
{
    g_pull_open = false;
    if (!g_pull_now || g_pull_point >= kPullPoints) return;
    PullSlot &s = pull_meta();
    g_pull_head = g_pull_point++ * 8;
    uint32_t *h = s.meta_map + g_pull_head;
    h[0] = 0, h[1] = 1, h[2] = 1, h[3] = 0, h[4] = 0, h[5] = g_pull_bits;
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;       // the indices the picture's uploads copied
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pull_pipe);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pull_layout, 0, 1, &s.set, 0, nullptr);
    vkCmdPushConstants(g.cmd, g_pull_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &g_pull_head);
    vkCmdDispatchIndirect(g.cmd, s.meta, (VkDeviceSize)g_pull_head * 4);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;         // the runs' indices, for the draws after it
    mb.dstAccessMask = VK_ACCESS_INDEX_READ_BIT;
    vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    g_pull_open = true;
}

// Before the command buffer with the open point's pass is sent: the commands its pass is to take, in chunks, and its size
static void pull_seal()
{
    if (!g_pull_open) return;
    g_pull_open = false;
    PullSlot &s = pull_meta();
    uint32_t *const m = s.meta_map;
    const uint32_t first = kPullPoints * 8 + g_pull_chunk_at * 2;
    uint32_t n = 0;
    bool full = false;
    for (const PullReg &r : g_pull_regs) {
        for (uint32_t k = 0; k < r.n && !full; k += kPullChunk) {
            if (g_pull_chunk_at >= s.meta_cap) {
                full = true;
                break;
            }
            m[kPullPoints * 8 + g_pull_chunk_at * 2] = r.from + k;
            m[kPullPoints * 8 + g_pull_chunk_at * 2 + 1] = std::min(kPullChunk, r.n - k);
            g_pull_chunk_at++;
            n++;
        }
    }
    uint32_t *h = m + g_pull_head;
    h[0] = std::min(n, 65535u), h[1] = (n + 65534) / 65535, h[2] = 1, h[3] = n, h[4] = first, h[5] = g_pull_bits;
    if (full) {                             // (by the count in pull_begin, never)
        static int told;
        if (told++ < 5) fprintf(g_hle_log, "native: S2: MORE PULLED RUNS THAN ROOM IN THEIR LIST: some are drawn wrong\n");
    }
    g_pull_regs.clear();
}

// a piece's pulled runs, for the open point's pass, once a picture. False: no point open, the piece is not to be run (seg_draw
// draws its draws as the picture's own instead)
static bool pull_seg(Seg &s)
{
    if (s.pulls.empty()) return true;
    if (!g_pull_open) return false;
    if (s.pull_pic != g_pic_serial) {
        s.pull_pic = g_pic_serial;
        g_pull_regs.insert(g_pull_regs.end(), s.pulls.begin(), s.pulls.end());
    }
    return true;
}

// A picture's own room in the merged draws' buffers (the pieces' is seg_room's, in their first half): written whole, all of them,
// by pieces the second half; with FRAMEPIECES the set's quarter of the second half, as the other set's picture of the same frame
// may be on the card with the same buffers
static uint32_t g_own_draws_at, g_own_draws_end, g_own_cmds_at, g_own_cmds_end;
static void own_room(bool by_pieces)
{
    if (fs_on()) {
        const uint32_t qd = g.draws_cap / 4, qc = g.cmds_cap / 4;
        g_own_draws_at = g.draws_cap / 2 + (uint32_t)g_set_i * qd, g_own_draws_end = g_own_draws_at + qd;
        g_own_cmds_at = g.cmds_cap / 2 + (uint32_t)g_set_i * qc, g_own_cmds_end = g_own_cmds_at + qc;
    } else {
        g_own_draws_at = by_pieces ? g.draws_cap / 2 : 0, g_own_draws_end = g.draws_cap;
        g_own_cmds_at = by_pieces ? g.cmds_cap / 2 : 0, g_own_cmds_end = g.cmds_cap;
    }
    g.merge_draws = g_own_draws_at, g.merge_cmds = g_own_cmds_at;
}
// a piece's moving draw whose picture's matrix native.vert makes (DrawData::mid): all but a wheel's turn, which is no line between
// the two matrices (picture_clip's spin): that one this thread makes for each picture, as before
static bool card_mix(const NativeDraw &d) { return gmix_on() && d.has_mid && !(d.spin && !env_own(d.target)); }
static void own_matrix(DrawData &own, const NativeDraw &d, bool mix)
{
    if (mix) {
        memcpy(own.clip, d.clip, sizeof own.clip);
        memcpy(own.clip_mid, d.clip_mid, sizeof own.clip_mid);
        own.mid = 1;
    } else {
        picture_clip(own.clip, d);
        own.mid = 0;
    }
}

// The draws merged. A run: draws one after another, each of one pass, that have the same pipeline, texture and constants, all but
// the matrix and the light. Its draws' matrices and lights go into g.draws_buf, their ranges of vertices into g.cmds_buf as
// commands with the draw's number in that buffer as the instance, and the run is one vkCmdDrawIndirect: the commands are drawn in
// their order, so the picture is made of the same triangles in the same order as draw by draw. A draw of more passes (the
// road's shine, a car's reflection, a blend that leaves its alpha) ends the run and goes out as before. A run's key:
struct RunKey {
    VkPipeline pipeline;
    VkDescriptorSet set;
    float factor, scroll[2], snap[2], view[4];
    int flags, tfx, lod_l, tex_mode, alpha_test, textured, upscaled, min_linear, q_one;
    int by_indices;                         // the run's commands are indexed ones: strips' draws do not share a run with the others
    int passes;                             // a run of draws of more passes (multi_merge): what decides the passes, all alike in the run
    // the scene's catalog (below): the run's camera, its draws' matrices native.vert's of it and theirs (DrawData::mid 2), 0: none;
    // cat 1: a run of the catalog's records, whose DrawData are the catalog's (its set for the run)
    int cam, cat;
};

// ---- the scene's catalog (2026-12-11, the user's "Да, делай": the renderer as ProStreet's, its first build) -----------------------
// The world's still draws (the track's strips, no car's) were made into the GPU's draws anew for every picture: each one's matrix (the
// camera times its own), its DrawData, its commands, in pieces of 192 written again with each of the game's frames (his log of 15:04:
// the first picture of a heavy frame 12-14 ms of writing, 878 pieces, where a picture written whole took 4). ProStreet, on the same
// engine, keeps its models on the card and gives each draw the camera apart. So here:
//  - a still draw of the world's strips (native.cpp's strip_draw: no car's, in the players' views, the mirror's, the reflections';
//    not moved since the frame before) has its view's camera (NativeCam) and its local-world matrix (NativeMat) apart;
//  - each such draw a run can take is a record of the catalog, made once: its DrawData kept on the card (its local matrix, its
//    texture's place, its bits), found again by what it is (cat_keys: its strips' places in the vertex cache, its matrix, its
//    texture, its state, the views' kind) and kept with its run's key, so a picture writes only its commands (and its light, once a
//    frame). Two halves, one a frame's set (FrameSet), as the light differs from frame to frame;
//  - the camera is the run's push constant, the picture's own (between two frames on the line through vmid and v, as picture_clip
//    has a draw's), and native.vert makes the draw's matrix of it and the record's (DrawData::mid 2);
//  - the other still draws of those views have the camera apart too (a DrawData of the picture, mid 2), so all the world's draws
//    there have their matrices made the same way (two surfaces on one plane: the same sums);
//  - a record's draws of more passes (the road's shine, the sphere map) go in runs as multi_merge has them: each pass for the run;
//  - the pictures with it are written whole, in the game's order (no pieces: what they saved is the catalog's now).
// What stays as it was: the cars, the particles, the 2D, all draws of other views. Vulkan with the textures in one array; D3D11 as
// before. HP2_CATALOG=0: off, as before.
struct CatRec {
    uint64_t key[2];                        // what the draw is (cat_keys)
    const VkTex *vt;                        // its texture when its run's key was made, and that one's number (VkTex::serial)
    uint64_t serial;
    uint32_t epoch;                         // g_cat_epoch when run was made (0: not made)
    RunKey run;                             // draw_target's key of the draw's run (its cam and cat 0)
    bool smooth;                            // g.smooth then (pick's filter: the key made again where the setting is another)
    int tex, tex_hi;                        // its DrawData's texture: its place in the array, tex_mode's bits of its own
    uint32_t ver;                           // its DrawData as made (0: not yet), and as each half has it
    uint32_t half_ver[2];
    int light[2];                           // the light each half has, and the frame it was written for (one light a frame)
    uint64_t light_frame[2];
    float sd[2][2];                         // builds 2-4: the scroll's way each half has (DrawData::scroll_d)
    uint64_t mat_frame[2];                  // a car's part: the frame whose matrices each half has
};
static const uint32_t kCatCap = 1u << 17;   // records a half (two halves: 40 MB of DrawData)
// a half's DrawData: the records', then the world's objects' jobs' (kCatCap + the job: "the world's objects by the card", 2026-12-11)
static const uint32_t kCatHalf = kCatCap + kObjJobCap;
static std::vector<CatRec> g_cat;           // [0] none: a record's number is its place in a half
static std::vector<uint32_t> g_cat_table;   // by key, open: the records' numbers, 0 empty
static VkBuffer g_cat_buf = VK_NULL_HANDLE;
static VkDeviceMemory g_cat_mem = VK_NULL_HANDLE;
static void *g_cat_map;
static uint32_t g_cat_epoch = 1;
static bool g_cat_pic;                      // this picture draws its views' still draws by the catalog (cat_begin)
static uint64_t g_cat_drawn, g_cat_new, g_cat_keyed, g_cat_apart, g_cat_runs, g_cat_resets, g_cat_pics, g_cat_full;
static uint64_t g_cat_pulled;                // (2026-12-16) of the runs, drawn by S2 (no multi-draw)

// a draw whose matrix goes by its view's camera apart (NativeDraw::cam): none whose halfway matrix is made otherwise (a sprite's of Q 1,
// particles, a wheel's turn, the sprites and sheets halfway by the clip space's line)
static inline bool cam_apart(const NativeFrame &f, const NativeDraw &d)
{
    return d.cam && d.local && d.cam <= f.cams.size() && d.local <= f.locals.size() && !d.q_one && !d.mid_verts && !d.spin &&
           !(d.flags & (kMidWFlag | 0x10000000u));
}
static bool cat_on()
{
    static const bool off = getenv("HP2_CATALOG") && atoi(getenv("HP2_CATALOG")) == 0;
    return !off && !native_vk_d3d11() && g.bindless && g.can_merge && g_cat_map && g.cat_set;
}
// ---- builds 2, 3 and 4 of the catalog's plan in one (2026-12-11, the user's "Да, делай") -----------------------------------------
// 2. A texture that scrolls (water, the moving ones): its record kept too. Its scroll is the run's (RunKey::scroll, from the draw
//    each picture) and its way in the frame the record's DrawData's (scroll_d, written when it changes). HP2_CATSCROLL=0: as before.
// 3. A car's part (native.cpp, NativeDraw::owner): a record whose DrawData has the frame's matrix and the halfway one (mid 1, as a
//    piece's draw that moves had them: native.vert's picture_mix, picture_clip's sums), written once a frame; found again by what it
//    is, which car, and which of that car's draws of the same kind in the frame (a car draws one model at more places: its wheels'
//    hubs, mirrors). Its wheels, which turn between frames on their own, stay as they were. HP2_CATCARS=0 (native.cpp): as before.
// 4. The world's opaque draws near to far (draw_target, front_back_order): in a stretch of the game's order where every draw of the
//    view is a still one of the world's records that blends nothing, writes and tests the depth, has no alpha test and one pass,
//    the draws of one place (one local-world matrix: one model where the track put it) go together in the game's order, and the
//    places nearest the camera first: what is nearer fills the depth first and the card skips the pixels hidden behind it. The
//    alpha-tested, blended and multi-pass draws (decals, the road's shine, the sphere map) and everything else keep their places.
//    HP2_FRONTBACK=0: the game's order.
static bool cat_scroll_on()
{
    static const bool off = getenv("HP2_CATSCROLL") && atoi(getenv("HP2_CATSCROLL")) == 0;
    return !off;
}
static bool front_back_on()
{
    static const bool off = getenv("HP2_FRONTBACK") && atoi(getenv("HP2_FRONTBACK")) == 0;
    return !off;
}
static uint64_t g_cat_cars_drawn, g_cat_scroll_drawn, g_fb_stretches, g_fb_moved;
// Stage C of the plan of 2026-12-15 (occlusion and near to far for all opaque): build 4's near to far also for the records with the
// road's shine or a sphere map (their passes go with them: on Vulkan such a draw is drawn alone, its base and then its adds, so a nearer
// one drawn first hides a farther one's base and adds alike) and for the reflection's six faces (targets 8-13). Build 4's rule: only
// two draws at the same place to the bit could come out otherwise. The card's objects (bins) go near to far in every view already
// (stage 7, HP2_OBJFB) and are left out behind the occluders in the players' views. HP2_FBMORE=0: build 4's (the plain records of the
// players' views and the mirror).
static bool fb_more_on()
{
    static const bool on = [] {
        const bool v = !(getenv("HP2_FBMORE") && atoi(getenv("HP2_FBMORE")) == 0);
        fprintf(g_hle_log, "native: stage C (2026-12-15): near to far also the records with the road's shine or a sphere map, and those of the "
                           "reflection's faces: %s\n", v ? "on (HP2_FBMORE=0 off)" : "off, as before (HP2_FBMORE=0)");
        return v;
    }();
    return on;
}
static uint64_t g_fb_shine_moved, g_fb_face_moved;
static void cat_reset()
{
    g_cat.clear();
    g_cat.reserve(kCatCap);
    g_cat.emplace_back();
    g_cat_table.assign((size_t)kCatCap * 2, 0u);
}
static inline size_t cat_slot(const uint64_t key[2]) { return (size_t)((key[0] ^ key[1] >> 17) & ((uint64_t)kCatCap * 2 - 1)); }
static uint32_t cat_find(const uint64_t key[2])
{
    if (g_cat_table.empty()) return 0;
    const size_t mask = g_cat_table.size() - 1;
    for (size_t s = cat_slot(key);; s = (s + 1) & mask) {
        const uint32_t n = g_cat_table[s];
        if (!n) return 0;
        if (g_cat[n].key[0] == key[0] && g_cat[n].key[1] == key[1]) return n;
    }
}
static uint32_t cat_put(const uint64_t key[2])
{
    if (g_cat_table.empty() || g_cat.size() >= kCatCap) return 0;     // (the table half empty at most: the search ends)
    const size_t mask = g_cat_table.size() - 1;
    size_t s = cat_slot(key);
    while (g_cat_table[s]) s = (s + 1) & mask;
    const uint32_t n = (uint32_t)g_cat.size();
    g_cat.emplace_back();
    CatRec &r = g_cat.back();
    r.key[0] = key[0], r.key[1] = key[1];
    g_cat_table[s] = n;
    return n;
}
// a set of the light set's layout: the frame's lights (binding 0) and the half of the catalog's records (binding 1)
static void cat_bind(VkDescriptorSet set, VkBuffer lights, VkDeviceSize light_cap, int half)
{
    if (!set || !lights || !g_cat_buf) return;
    const VkDeviceSize bytes = (VkDeviceSize)kCatHalf * sizeof(DrawData);
    VkDescriptorBufferInfo lbi = {lights, 0, light_cap};
    VkDescriptorBufferInfo cbi = {g_cat_buf, (VkDeviceSize)(half & 1) * bytes, bytes};
    VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    for (uint32_t i = 0; i < 2; i++) {
        w[i].dstSet = set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    }
    w[0].pBufferInfo = &lbi;
    w[1].pBufferInfo = &cbi;
    vkUpdateDescriptorSets(g.dev, 2, w, 0, nullptr);
}
// make_resources (and rebuild): the two sets, of a pool rebuild takes apart with the rest; the buffer once, kept; the records
// emptied (their textures' places and the pipelines are made anew)
static void cat_make()
{
    g.cat_set = g_fs_other.cat_set = VK_NULL_HANDLE;
    g_obj_cat_vb[0] = g_obj_cat_vb[1] = {VK_NULL_HANDLE, VK_NULL_HANDLE};     // (new sets: binding 2 not written)
    g.cat_half = 0, g_fs_other.cat_half = 1;
    g_cat_epoch++;
    cat_reset();
    static const bool off = getenv("HP2_CATALOG") && atoi(getenv("HP2_CATALOG")) == 0;
    const char *no = off ? "off (HP2_CATALOG=0)" : native_vk_d3d11() ? "off (D3D11)" : !g.bindless ? "off (no textures in one array)"
                     : !g.can_merge ? "off (no merged draws)" : nullptr;
    if (!no && !g_cat_buf &&
        !own_buffer(g_cat_buf, g_cat_mem, &g_cat_map, 2 * (VkDeviceSize)kCatHalf * sizeof(DrawData),
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,     // (stage A build 2: obj_spin_pictures)
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
        no = "off (no memory for its records)";
    if (!no) {
        VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 6};
        VkDescriptorPoolCreateInfo pc = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pc.maxSets = 2;
        pc.poolSizeCount = 1;
        pc.pPoolSizes = &ps;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        const VkDescriptorSetLayout layouts[2] = {g.light_layout, g.light_layout};
        VkDescriptorSet sets[2] = {};
        VkDescriptorSetAllocateInfo la = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        la.descriptorSetCount = 2;
        la.pSetLayouts = layouts;
        if (vkCreateDescriptorPool(g.dev, &pc, nullptr, &pool) != VK_SUCCESS) {
            no = "off (no pool for its sets)";
        } else {
            la.descriptorPool = pool;
            if (vkAllocateDescriptorSets(g.dev, &la, sets) != VK_SUCCESS) no = "off (no sets)";
        }
        if (!no) {
            g.cat_set = sets[0], g_fs_other.cat_set = sets[1];
            cat_bind(g.cat_set, g.lights, g.light_cap, g.cat_half);
            cat_bind(g_fs_other.cat_set, g_fs_other.lights, g_fs_other.light_cap, g_fs_other.cat_half);
        }
    }
    fprintf(g_hle_log, "native: the scene's catalog (2026-12-11: the world's still draws kept on the card, the camera apart): %s\n",
            no ? no : "on, the pictures written whole, not by pieces (HP2_CATALOG=0 off)");
    if (!no) {
        const bool cars_off = getenv("HP2_CATCARS") && atoi(getenv("HP2_CATCARS")) == 0;
        fprintf(g_hle_log, "native: the catalog's builds 2-4 (2026-12-11): scrolling textures %s, the cars' parts %s, the world's opaque draws "
                           "near to far %s\n", cat_scroll_on() ? "kept (HP2_CATSCROLL=0 off)" : "as before (HP2_CATSCROLL=0)",
                cars_off ? "as before (HP2_CATCARS=0)" : "kept (HP2_CATCARS=0 off)", front_back_on() ? "on (HP2_FRONTBACK=0 off)" : "off (HP2_FRONTBACK=0)");
    }
    g_native_catalog.store(cat_on());
}
// The frame's still draws: what each is (its key) and its record as the catalog has it now, on the workers at once (native_vk_draw,
// before the frame's pictures; nothing changes the catalog meanwhile). Only a draw a record can stand for: its strips all in the vertex
// cache (not the frame's own vertices), a texture of the game's, no scroll, no part that moves by itself.
static void cat_keys(NativeFrame &frame)
{
    if (!cat_on() || frame.cams.empty() || !frame.geo_indexed) return;
    const uint64_t cache_words = (uint64_t)frame.dyn_base * 8u;
    const size_t nr = frame.ranges.size();
    const bool scroll_ok = cat_scroll_on();
    auto one = [&](NativeDraw &d) {
        d.cat_key[0] = d.cat_key[1] = 0;
        d.cat_rec = 0;
        // a car's part (build 3): no camera apart, its matrices the frame's; none whose halfway matrix is made otherwise
        const bool car = d.owner != 0;
        if (car ? d.cam || d.spin || d.q_one || d.mid_verts || (d.flags & (kMidWFlag | 0x10000000u)) : !cam_apart(frame, d)) return;
        if (!d.count || !d.indexed || !d.ranges || !d.tex || d.rt >= 0 || (d.car && !car) || (d.flags & (kSoftKinds | 0x80000u))) return;
        if (!scroll_ok && (d.scroll_s != 0.0f || d.scroll_t != 0.0f || d.scroll_ds != 0.0f || d.scroll_dt != 0.0f)) return;
        if ((size_t)d.first + d.ranges > nr) return;
        const uint32_t kind = d.target <= 4 ? 0u : d.target == 7 ? 1u : 2u;      // (draw_target's cat_kind)
        uint64_t a = 0x9E3779B97F4A7C15ull ^ d.ranges, b = 0xC2B2AE3D27D4EB4Full + kind;
        auto put = [&](uint64_t w) {
            a = (a ^ w) * 0x9E3779B97F4A7C15ull;
            a ^= a >> 29;
            b = (b + w) * 0xBF58476D1CE4E5B9ull;
            b ^= b >> 31;
        };
        const NativeRange *r = frame.ranges.data() + d.first;
        for (uint32_t k = 0; k < d.ranges; k++) {
            if ((uint64_t)r[k].first + r[k].count > cache_words) return;
            put((uint64_t)r[k].first | (uint64_t)r[k].count << 32);
        }
        if (car) {                          // which car (its place in the frame: the ordinal below)
            put(0xCA4u | (uint64_t)d.owner << 32);
        } else {
            uint64_t w[8];
            memcpy(w, frame.locals[d.local - 1].m, sizeof w);
            for (uint64_t x : w) put(x);
        }
        put((uint64_t)(uintptr_t)d.tex);
        put((uint64_t)d.tex_mode | (uint64_t)d.tex_upscaled << 16 | (uint64_t)d.tex_min_linear << 17 | (uint64_t)d.alpha_test << 18 |
            (uint64_t)d.depth_write << 19 | (uint64_t)d.depth_test << 20 | (uint64_t)d.blend << 24 | (uint64_t)d.tfx << 32 | (uint64_t)d.lod_l << 40 |
            (uint64_t)(d.flags & 0xffffu) << 48);
        put((uint64_t)d.flags);
        uint32_t f[8];
        memcpy(&f[0], &d.blend_fix, 4);
        memcpy(&f[1], &d.snap_x, 4);
        memcpy(&f[2], &d.snap_y, 4);
        memcpy(&f[3], d.view, 16);
        f[7] = kind;
        for (int k = 0; k < 8; k += 2) put((uint64_t)f[k] | (uint64_t)f[k + 1] << 32);
        if (!(a | b)) a = 1;
        d.cat_key[0] = a, d.cat_key[1] = b;
        if (!car) d.cat_rec = cat_find(d.cat_key);
    };
    const size_t n = frame.draws.size(), piece = 256;
    if (n > piece) {
        jobs_each((int)((n + piece - 1) / piece), [&](int i, int) {
            const size_t a = (size_t)i * piece, b = std::min(n, a + piece);
            for (size_t k = a; k < b; k++) one(frame.draws[k]);
        });
    } else {
        for (NativeDraw &d : frame.draws) one(d);
    }
    // the cars' parts: the n-th of a car's draws of one key in the frame (the game draws a car's parts in the same order each frame)
    static std::unordered_map<uint64_t, uint32_t> seen;
    seen.clear();
    for (NativeDraw &d : frame.draws) {
        if (!d.owner || !(d.cat_key[0] | d.cat_key[1])) continue;
        const uint32_t nth = seen[d.cat_key[0] ^ d.cat_key[1] * 0x9E3779B97F4A7C15ull]++;
        if (nth) d.cat_key[0] = (d.cat_key[0] ^ ((uint64_t)nth * 0xD6E8FEB86659FD93ull)) * 0x9E3779B97F4A7C15ull, d.cat_key[1] += nth;
        if (!(d.cat_key[0] | d.cat_key[1])) d.cat_key[0] = 1;
        d.cat_rec = cat_find(d.cat_key);
    }
}
// the draw's record: the workers' (cat_rec), else found by its key now, else made; null: the draw goes as before (the catalog is full,
// or the record was drawn in this frame with another light)
static CatRec *cat_record(const NativeDraw &d, const VkTex *t)
{
    uint32_t n = d.cat_rec;
    if (n >= g_cat.size() || (n && (g_cat[n].key[0] != d.cat_key[0] || g_cat[n].key[1] != d.cat_key[1]))) n = 0;
    if (!n) n = cat_find(d.cat_key);
    if (!n) {
        n = cat_put(d.cat_key);
        if (!n) {
            g_cat_full++;
            return nullptr;
        }
        g_cat_new++;
    }
    CatRec &r = g_cat[n];
    if (r.vt != t || r.serial != t->serial) r.vt = t, r.serial = t->serial, r.epoch = 0;     // another texture: its key made again
    const int h = g.cat_half & 1;
    if (r.light_frame[h] == g_frame_serial && r.light[h] != d.light) return nullptr;
    return &r;
}
// what draw_target's merged branch made of the record's draw: its run's key, its texture's place
static void cat_keyed(CatRec &r, const RunKey &key, int tex, int tex_hi)
{
    r.run = key;
    r.epoch = g_cat_epoch;
    if (!r.ver || r.tex != tex || r.tex_hi != tex_hi) r.tex = tex, r.tex_hi = tex_hi, r.ver++;
    g_cat_keyed++;
}
// the record's DrawData in this frame's half: whole where the half has an older one, else its light where that is another
static void cat_write(CatRec &r, uint32_t n, const NativeDraw &d, const NativeFrame &frame, int target)
{
    const int h = g.cat_half & 1;
    DrawData *dd = (DrawData *)g_cat_map + (size_t)h * kCatHalf + n;
    const bool car = d.owner != 0;
    const float sd0 = scroll_moves(d, target) ? d.scroll_ds : 0.0f, sd1 = scroll_moves(d, target) ? d.scroll_dt : 0.0f;
    if (r.half_ver[h] != r.ver) {
        DrawData x;
        memset(&x, 0, sizeof x);
        if (car) {                          // the frame's matrices (picture_clip's: exactly clip_mid at the half and clip at 1)
            memcpy(x.clip, d.clip, sizeof x.clip);
            memcpy(x.clip_mid, d.clip_mid, sizeof x.clip_mid);
            x.mid = d.has_mid ? 1 : 0;
        } else {
            memcpy(x.clip, frame.locals[d.local - 1].m, sizeof x.clip);
            x.mid = 2;
        }
        x.light = d.light;
        x.flags = (int)d.flags;
        x.tex = r.tex;
        x.tex_hi = r.tex_hi;
        x.lod_l = (float)d.lod_l;
        x.scroll_d[0] = sd0, x.scroll_d[1] = sd1;
        memcpy(dd, &x, sizeof x);
        r.half_ver[h] = r.ver;
        r.sd[h][0] = sd0, r.sd[h][1] = sd1;
        r.mat_frame[h] = g_frame_serial;
    } else {
        if (r.light[h] != d.light) dd->light = d.light;
        if (r.sd[h][0] != sd0 || r.sd[h][1] != sd1) dd->scroll_d[0] = sd0, dd->scroll_d[1] = sd1, r.sd[h][0] = sd0, r.sd[h][1] = sd1;
        if (car && r.mat_frame[h] != g_frame_serial) {     // once a frame: the car has moved
            memcpy(dd->clip, d.clip, sizeof dd->clip);
            memcpy(dd->clip_mid, d.clip_mid, sizeof dd->clip_mid);
            dd->mid = d.has_mid ? 1 : 0;
            r.mat_frame[h] = g_frame_serial;
        }
    }
    r.light[h] = d.light;
    r.light_frame[h] = g_frame_serial;
    if (car) g_cat_cars_drawn++;
    if (d.scroll_s != 0.0f || d.scroll_t != 0.0f || d.scroll_ds != 0.0f || d.scroll_dt != 0.0f) g_cat_scroll_drawn++;
}
// a camera in this picture: as picture_clip has a draw's (the frame's, the halfway one, or on the line through them), with the view's
// shift across (native_frame_clips' view_shift) as the draws of its targets have it
static void cam_clip(float *out, const NativeFrame &frame, int cam, bool shift)
{
    const NativeCam &c = frame.cams[(size_t)cam - 1];
    if (!g_between || !c.has_mid || env_own(c.target)) {
        memcpy(out, c.v, sizeof c.v);
    } else if (g_pic_f == 0.5f) {
        memcpy(out, c.vmid, sizeof c.vmid);
    } else {
        const float t = 2.0f * g_pic_f - 1.0f;
        for (int i = 0; i < 16; i++) out[i] = c.vmid[i] * (1.0f - t) + c.v[i] * t;
    }
    if (shift && c.target >= 1 && c.target <= 2) {     // (what VU1 transforms: snap_x)
        const float sh = frame.view_shift[c.target];
        if (sh != 0.0f)
            for (int k = 0; k < 4; k++) out[k * 4] += sh * out[k * 4 + 3];
    }
}
// the log's line, every two seconds the catalog draws
static void obj_line();
static void cat_line()
{
    static double next;
    const double now = pipe_clock();
    if (next == 0.0) next = now + 2000.0;
    if (now < next) return;
    next = now + 2000.0;
    fprintf(g_hle_log, "native: catalog: %zu records (%llu new), %llu draws by them in %llu pictures (%llu runs), %llu with the camera apart alone; "
                       "%llu keyed again, %llu not had for want of room, emptied %llu times so far; of the draws by records %llu cars' parts, %llu "
                       "scrolling; near to far: %llu stretches, %llu draws put elsewhere; runs drawn as one draw (S2, no multi-draw) %llu\n",
            g_cat.size() - 1, (unsigned long long)g_cat_new, (unsigned long long)g_cat_drawn, (unsigned long long)g_cat_pics, (unsigned long long)g_cat_runs,
            (unsigned long long)g_cat_apart, (unsigned long long)g_cat_keyed, (unsigned long long)g_cat_full, (unsigned long long)g_cat_resets,
            (unsigned long long)g_cat_cars_drawn, (unsigned long long)g_cat_scroll_drawn, (unsigned long long)g_fb_stretches, (unsigned long long)g_fb_moved, (unsigned long long)g_cat_pulled);
    fprintf(g_hle_log, "native: stage C (2026-12-15), near to far in these two seconds: %llu of the draws put elsewhere had the road's shine or a "
                       "sphere map, %llu were the reflection's faces' (%s)\n",
            (unsigned long long)g_fb_shine_moved, (unsigned long long)g_fb_face_moved, fb_more_on() ? "HP2_FBMORE=0 off" : "off, HP2_FBMORE=0");
    g_cat_new = g_cat_drawn = g_cat_pics = g_cat_runs = g_cat_apart = g_cat_keyed = g_cat_full = g_cat_pulled = 0;
    g_cat_cars_drawn = g_cat_scroll_drawn = g_fb_stretches = g_fb_moved = 0;
    g_fb_shine_moved = g_fb_face_moved = 0;
    obj_line();                             // (the world's objects' line with the catalog's)
}
// a picture's start (reuse_begin): does it draw by the catalog; three quarters full, emptied first (the other picture on the card
// may draw by its records: waited for)
static bool cat_begin(const NativeFrame &frame)
{
    if (!cat_on() || frame.cams.empty()) return false;
    if (g_cat.size() > (size_t)kCatCap * 3 / 4) {
        slot_wait_other();
        cat_reset();
        g_cat_resets++;
        fprintf(g_hle_log, "native: catalog: three quarters full, emptied\n");
    }
    g_cat_pics++;
    cat_line();
    return true;
}

// Build 4 (above, "builds 2, 3 and 4"): the order draw_target draws [first, last) in, out[k] the draw at the k-th place; false: the
// game's order, nothing moved. A stretch: the view's draws one after another in the game's order (other views' draws between them
// are not drawn here and do not end it) that are all plain opaque records of one camera and one place on the screen. In a stretch,
// the draws one after another with the same local-world matrix are one place, and the places go by how far their origin is ahead of
// the camera (W of the camera's matrix), the nearest first; a place's draws, and places as far as each other, in the game's order.
static bool front_back_order(const NativeFrame &frame, int target, size_t first, size_t last, std::vector<uint32_t> &out)
{
    const auto mine = [&](const NativeDraw &d) {
        return d.count && (target == 1 ? d.target <= 4 || (d.target == 6 && !frame.env_override) : d.target == target);
    };
    const auto plain = [&](const NativeDraw &d) {
        return (d.cat_key[0] | d.cat_key[1]) && !d.owner && cam_apart(frame, d) && d.blend == NB_OPAQUE && d.depth_write && d.depth_test &&
               !d.alpha_test && (!(d.flags & (0x40u | 0x100u | 4u)) || fb_more_on()) && d.rt < 0 && d.tex;     // (stage C: the shines too)
    };
    struct Place {
        float w;
        uint32_t from, n;                   // its draws in `seg`
    };
    static thread_local std::vector<uint32_t> seg, at;
    static thread_local std::vector<Place> places;
    bool moved = false;
    out.resize(last - first);
    for (size_t k = first; k < last; k++) out[k - first] = (uint32_t)k;
    size_t i = first;
    while (i < last) {
        const NativeDraw &d0 = frame.draws[i];
        if (!mine(d0) || !plain(d0)) {
            i++;
            continue;
        }
        // the stretch from i: its draws (seg) and their places in the game's order (at)
        seg.clear(), at.clear();
        size_t j = i;
        for (; j < last; j++) {
            const NativeDraw &d = frame.draws[j];
            if (!mine(d)) continue;
            if (!plain(d) || d.cam != d0.cam || memcmp(d.view, d0.view, sizeof d.view)) break;
            seg.push_back((uint32_t)j);
            at.push_back((uint32_t)j);
        }
        i = j;
        if (seg.size() < 2) continue;
        const float *v = frame.cams[(size_t)d0.cam - 1].v;
        places.clear();
        for (uint32_t k = 0; k < (uint32_t)seg.size(); k++) {
            const NativeDraw &d = frame.draws[seg[k]];
            const float *L = frame.locals[d.local - 1].m;
            if (k && !memcmp(L, frame.locals[frame.draws[seg[k - 1]].local - 1].m, 16 * sizeof(float))) {
                places.back().n++;
                continue;
            }
            const float w = v[3] * L[12] + v[7] * L[13] + v[11] * L[14] + v[15];
            places.push_back({w == w ? w : 0.0f, k, 1});
        }
        if (places.size() < 2) continue;
        std::stable_sort(places.begin(), places.end(), [](const Place &a, const Place &b) { return a.w < b.w; });
        uint32_t put = 0;
        for (const Place &p : places)
            for (uint32_t k = 0; k < p.n; k++, put++) {
                const uint32_t draw = seg[p.from + k];
                if (draw != at[put]) {
                    g_fb_moved++, moved = true;
                    if (frame.draws[draw].flags & 0x144u) g_fb_shine_moved++;
                    if (target >= 8) g_fb_face_moved++;
                }
                out[at[put] - first] = draw;
            }
        g_fb_stretches++;
    }
    return moved;
}

// ---- the world's objects by the card (2026-12-11, stages 3 and 4 of the user's plan of 15:33; native.h, NativeObjStrip) ---------------
// What the game's thread hands over (native.cpp, "the world's objects by the card"): the registry's new strips, the frame's objects
// and their jobs, a draw for each bin whose node was read. Each goes into a buffer of the card's own, written in the command stream
// at the frame's first picture (vkCmdUpdateBuffer: after everything before it on the card, as a picture's start has a barrier of all
// of it), and native_objects.comp tests each job's strips' boxes against its object's matrix (the game's CullVisibleStrips; the
// object's own box was the game's thread's test) and writes each strip's draw, 0 indices for one out of sight, in the bins' order.
// A bin is drawn where its node was read, as the catalog's records are: its jobs' DrawData in the catalog's half after the records
// (kCatCap + the job: the object's local-world matrix, the camera the run's push constant), its draws one indirect call a pass.
// Vulkan with the catalog (its camera apart, its DrawData). HP2_OBJECTS=0: the lists' way, as before.
// 2026-12-11 21:00 (the user's "Да, делай" after his Intel run, where 23-44 thousand draws a picture, most of them 0 indices, cost the
// scene 10-18 ms): pieces of up to 32 strips (native.h, NativeObjStrip), the card writes only the draws in sight, one after another
// in each bin's order, and each bin's count, and the bin is drawn by that count (vkCmdDrawIndexedIndirectCountKHR, obj_draw).
struct ObjGpuJob {                          // native_objects.comp's Job: its first piece in the registry, its pieces, their place
    uint32_t inst, strip0, n, e0, data;
    uint32_t flags;                         // (stage 7) 1: its pieces may be left out behind the occluders
    uint32_t pad[2];
};
struct ObjGpuBin {                          // native_objects.comp's Bin: a bin (draws) or a part (index lists)
    uint32_t e0, n, out0, cap;              // its pieces' place and number; its draws' place and most (a part: its command)
    uint32_t io0, icap, data0, pad;         // a part's indices' place and most, its first DrawData
};
static VkBuffer g_obj_reg = VK_NULL_HANDLE, g_obj_inst = VK_NULL_HANDLE, g_obj_job = VK_NULL_HANDLE, g_obj_cmd = VK_NULL_HANDLE;
static VkDeviceMemory g_obj_reg_mem = VK_NULL_HANDLE, g_obj_inst_mem = VK_NULL_HANDLE, g_obj_job_mem = VK_NULL_HANDLE, g_obj_cmd_mem = VK_NULL_HANDLE;
static VkBuffer g_obj_bin = VK_NULL_HANDLE, g_obj_cnt = VK_NULL_HANDLE;
static VkDeviceMemory g_obj_bin_mem = VK_NULL_HANDLE, g_obj_cnt_mem = VK_NULL_HANDLE;
// 21:40 (the user's "Список + без записи кэша"): each bin one call. The card writes the indices of its pieces in sight into g_obj_idx,
// each with its object's number in the part above the vertex's place, and one command a part (native_objects.comp's index lists);
// the bin's passes draw them with the scene's pipelines' PULL twins (native.vert reads its vertices itself: the catalog's set's
// binding 2), and the sun's own depth with its own twins. Where it cannot (no PULL twins, the vertices not in the card's memory, a
// buffer over what a shader may read), the draws as at 21:00. HP2_OBJLISTS=0: the draws always.
static VkBuffer g_obj_idx = VK_NULL_HANDLE;
static VkDeviceMemory g_obj_idx_mem = VK_NULL_HANDLE;
static VkBuffer g_obj_src_vb = VK_NULL_HANDLE;     // the vertex buffer the pass's set reads the cache's indices from
static bool g_obj_lists;                    // this frame's objects are index lists (obj_upload)
static uint32_t g_obj_bits = 1;             // and a vertex's place's bits in an index (PULL's)
static uint64_t g_obj_lists_frames, g_obj_parts_up, g_obj_idx_up, g_obj_no_twin;
static const char *g_obj_lists_why = "";
static VkDescriptorSetLayout g_obj_set_layout = VK_NULL_HANDLE;
static VkPipelineLayout g_obj_layout = VK_NULL_HANDLE;
static VkPipeline g_obj_pipe = VK_NULL_HANDLE;
static VkDescriptorSet g_obj_set = VK_NULL_HANDLE;
static bool g_obj_ok;
static uint64_t g_obj_up_serial;            // the frame whose objects the card has (obj_upload)
static uint64_t g_obj_half_serial[2];       // the frame whose jobs' DrawData each half of the catalog has, and of which bins
static std::vector<uint8_t> g_obj_half_done[2];
static uint64_t g_obj_bins_drawn, g_obj_jobs_up, g_obj_strips_up, g_obj_frames, g_obj_put_n, g_obj_over, g_obj_pieces_up, g_obj_calls;
static NativeObjStats g_obj_sum;            // the frames' since the log's last line
// ---- stage 7 of the user's plan (2026-12-11 23:45, "для слабых карт"): what lies behind the big objects is not drawn ---------------
// Each picture of a frame, before its pass: the biggest of the world's objects in the players' views (their box's radius over how far
// it is, HP2_OCCSIZE, at most HP2_OCCMAX a view) that the picture draws opaque, with the depth written and tested and no alpha test,
// their strips in sight drawn into a depth of their own at half the picture's size (native_occz.vert: the picture's camera and the
// objects' matrices of this picture, no depth clamp); its pyramid of the farthest of each 2x2 (native_occpyr.comp); then the pass that
// writes the objects' draws (native_objects.comp, mode 2) leaves out a piece of an opaque, depth-tested bin whose box, in this picture,
// is wholly behind the farthest occluder over the box's rect, one pixel wider each way (the rect's pixels' middles are what the depth
// has). Only real geometry the picture itself draws hides anything, at the same picture's camera: nothing is left out that would show.
// The occluders' pass is no depth pre-pass of the picture: a few hundred big objects. Then each opaque bin's objects near to far
// (inst dist, HP2_OBJFB=0 off). Vulkan with the card's count (vkCmdDrawIndexedIndirectCount); HP2_OCCLUSION=0: none of it.
static const uint32_t kOccCmdCap = 1u << 16;        // a view's occluders' draws
static const uint32_t kOccPicWords = 128;           // OccPic: the cameras 0-31, the views' rects 32-39, t 40, levels 41, the halfway
                                                    // matrices' word 42, kOccCmdCap 43, the margin 44, the levels' widths 48, heights 64,
                                                    // places 80
static VkBuffer g_occ_buf = VK_NULL_HANDLE, g_occ_pic = VK_NULL_HANDLE, g_occ_cmd = VK_NULL_HANDLE, g_occ_cnt = VK_NULL_HANDLE;
static VkDeviceMemory g_occ_buf_mem = VK_NULL_HANDLE, g_occ_pic_mem = VK_NULL_HANDLE, g_occ_cmd_mem = VK_NULL_HANDLE, g_occ_cnt_mem = VK_NULL_HANDLE;
static VkBuffer g_occ_pyr = VK_NULL_HANDLE;
static VkImage g_occ_img = VK_NULL_HANDLE;
static VkImageView g_occ_view = VK_NULL_HANDLE;
static VkRenderPass g_occ_pass = VK_NULL_HANDLE;
static VkFramebuffer g_occ_fb = VK_NULL_HANDLE;
static VkSampler g_occ_samp = VK_NULL_HANDLE;
static VkPipeline g_occ_pipe = VK_NULL_HANDLE, g_occ_pyr_pipe = VK_NULL_HANDLE;
static uint32_t g_occ_pyr_words;            // (R1: the pyramid's texels; its counter is the word after them)
static VkPipelineLayout g_occ_gfx_layout = VK_NULL_HANDLE, g_occ_pyr_layout = VK_NULL_HANDLE;
static VkDescriptorSet g_occ_gfx_set = VK_NULL_HANDLE, g_occ_pyr_set = VK_NULL_HANDLE;
static bool g_occ_ok;
static int g_occ_w, g_occ_h;                // the occluders' depth's size
static uint32_t g_occ_levels, g_occ_lw[16], g_occ_lh[16], g_occ_loff[16];
// the frame's (obj_upload): its occluders' jobs after its own in the jobs' buffer, their pieces; its own jobs and bins; the views
static bool g_occ_frame;
static uint32_t g_occ_jobs, g_occ_pieces, g_occ_main_jobs, g_occ_main_groups;
static int g_occ_cam[2];                    // a view's camera (NativeDraw::cam), 0: the view has none here
static float g_occ_rect[2][4];              // its NativeDraw::view
static bool g_occ_snap[2];
static uint64_t g_occ_frames, g_occ_pictures, g_occ_objects, g_occ_occ_jobs, g_occ_occ_pieces, g_occ_tested_jobs, g_occ_off_frames;
static const char *g_occ_why = "";
static bool occ_on()
{
    static const bool off = getenv("HP2_OCCLUSION") && atoi(getenv("HP2_OCCLUSION")) == 0;
    return !off;
}
static bool objfb_on()
{
    static const bool off = getenv("HP2_OBJFB") && atoi(getenv("HP2_OBJFB")) == 0;
    return !off;
}
static bool obj_on()
{
    static const bool off = getenv("HP2_OBJECTS") && atoi(getenv("HP2_OBJECTS")) == 0;
    return !off;
}
// make_resources (and rebuild), from obj_make: stage 7's things. The buffers of a fixed size once, kept; the depth, its pyramid, the
// pass and the pipelines with the renderer's things. nullptr: made; else why not
static const char *occ_make()
{
    g_occ_ok = false;
    g_occ_pyr = VK_NULL_HANDLE, g_occ_img = VK_NULL_HANDLE, g_occ_view = VK_NULL_HANDLE, g_occ_pass = VK_NULL_HANDLE, g_occ_fb = VK_NULL_HANDLE;
    g_occ_samp = VK_NULL_HANDLE, g_occ_pipe = VK_NULL_HANDLE, g_occ_pyr_pipe = VK_NULL_HANDLE;
    g_occ_gfx_layout = VK_NULL_HANDLE, g_occ_pyr_layout = VK_NULL_HANDLE, g_occ_gfx_set = VK_NULL_HANDLE, g_occ_pyr_set = VK_NULL_HANDLE;
    g_occ_frame = false;
    if (!occ_on()) return "off (HP2_OCCLUSION=0)";
    if (g_d3d11) return "off (D3D11)";
    if (!g_draw_count) return "off (no vkCmdDrawIndexedIndirectCount)";
    const VkBufferUsageFlags u = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    const VkMemoryPropertyFlags dl = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    if (!(g_occ_buf || own_buffer(g_occ_buf, g_occ_buf_mem, nullptr, (VkDeviceSize)kObjInstCap * (20 + 16) * 4, u, dl)) ||
        !(g_occ_pic || own_buffer(g_occ_pic, g_occ_pic_mem, nullptr, kOccPicWords * 4, u, dl)) ||
        !(g_occ_cmd || own_buffer(g_occ_cmd, g_occ_cmd_mem, nullptr, (VkDeviceSize)2 * kOccCmdCap * sizeof(MergeCmd),
                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, dl)) ||
        !(g_occ_cnt || own_buffer(g_occ_cnt, g_occ_cnt_mem, nullptr, 16, u | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, dl)))
        return "off (no memory for its buffers)";
    // the depth at half the picture's size, and its pyramid's levels (level 0: its pixels two by two)
    g_occ_w = std::max(1, (W + 1) / 2), g_occ_h = std::max(1, (H + 1) / 2);
    g_occ_levels = 0;
    uint32_t lw = (uint32_t)(g_occ_w + 1) / 2, lh = (uint32_t)(g_occ_h + 1) / 2, at = 0;
    for (;;) {
        g_occ_lw[g_occ_levels] = lw, g_occ_lh[g_occ_levels] = lh, g_occ_loff[g_occ_levels] = at;
        at += lw * lh;
        g_occ_levels++;
        if ((lw == 1 && lh == 1) || g_occ_levels == 16) break;
        lw = (lw + 1) / 2, lh = (lh + 1) / 2;
    }
    // (R1: a word after the levels, the one-pass pyramid's counter of groups done, zeroed by obj_cull each picture)
    g_occ_pyr_words = at;
    if (!make_buffer_in(g_occ_pyr, nullptr, (VkDeviceSize)(at + 4) * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, dl))
        return "off (no memory for the pyramid)";
    if (!make_image(g_occ_img, g_occ_view, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT, g_occ_w, g_occ_h))
        return "off (no memory for its depth)";
    {   // the pass: the depth cleared (0: nothing), kept, left for the pyramid's pass to read
        VkAttachmentDescription a = {};
        a.format = VK_FORMAT_D32_SFLOAT;
        a.samples = VK_SAMPLE_COUNT_1_BIT;
        a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        a.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference r = {0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub = {};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.pDepthStencilAttachment = &r;
        VkSubpassDependency dep[2] = {};
        dep[0].srcSubpass = VK_SUBPASS_EXTERNAL, dep[0].dstSubpass = 0;
        dep[0].srcStageMask = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dep[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dep[0].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dep[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dep[1].srcSubpass = 0, dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        dep[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dep[1].dstStageMask = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        dep[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dep[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        VkRenderPassCreateInfo rp = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount = 1;
        rp.pAttachments = &a;
        rp.subpassCount = 1;
        rp.pSubpasses = &sub;
        rp.dependencyCount = 2;
        rp.pDependencies = dep;
        if (vkCreateRenderPass(g.dev, &rp, nullptr, &g_occ_pass) != VK_SUCCESS) return "off (no pass)";
        VkFramebufferCreateInfo fi = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = g_occ_pass;
        fi.attachmentCount = 1;
        fi.pAttachments = &g_occ_view;
        fi.width = (uint32_t)g_occ_w;
        fi.height = (uint32_t)g_occ_h;
        fi.layers = 1;
        if (vkCreateFramebuffer(g.dev, &fi, nullptr, &g_occ_fb) != VK_SUCCESS) return "off (no framebuffer)";
        VkSamplerCreateInfo si = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.maxLod = 0;
        if (vkCreateSampler(g.dev, &si, nullptr, &g_occ_samp) != VK_SUCCESS) return "off (no sampler)";
    }
    // the sets: the occluders' draws (the objects' matrices, the picture's numbers) and the pyramid's pass (the depth, the pyramid, the
    // picture's numbers)
    VkDescriptorSetLayout gfx_sl = VK_NULL_HANDLE, pyr_sl = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    {
        VkDescriptorSetLayoutBinding gb[2] = {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
                                              {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr}};
        VkDescriptorSetLayoutBinding pb[3] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                                              {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                                              {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
        VkDescriptorSetLayoutCreateInfo sl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        sl.bindingCount = 2;
        sl.pBindings = gb;
        if (vkCreateDescriptorSetLayout(g.dev, &sl, nullptr, &gfx_sl) != VK_SUCCESS) return "off (no set)";
        sl.bindingCount = 3;
        sl.pBindings = pb;
        if (vkCreateDescriptorSetLayout(g.dev, &sl, nullptr, &pyr_sl) != VK_SUCCESS) return "off (no set)";
        VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount = 1;
        li.pSetLayouts = &gfx_sl;
        if (vkCreatePipelineLayout(g.dev, &li, nullptr, &g_occ_gfx_layout) != VK_SUCCESS) return "off (no layout)";
        VkPushConstantRange pc = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};
        li.pSetLayouts = &pyr_sl;
        li.pushConstantRangeCount = 1;
        li.pPushConstantRanges = &pc;
        if (vkCreatePipelineLayout(g.dev, &li, nullptr, &g_occ_pyr_layout) != VK_SUCCESS) return "off (no layout)";
        VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}};
        VkDescriptorPoolCreateInfo dp = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dp.maxSets = 2;
        dp.poolSizeCount = 2;
        dp.pPoolSizes = ps;
        if (vkCreateDescriptorPool(g.dev, &dp, nullptr, &pool) != VK_SUCCESS) return "off (no pool)";
        VkDescriptorSetAllocateInfo a = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        a.descriptorPool = pool;
        a.descriptorSetCount = 1;
        a.pSetLayouts = &gfx_sl;
        if (vkAllocateDescriptorSets(g.dev, &a, &g_occ_gfx_set) != VK_SUCCESS) return "off (no set)";
        a.pSetLayouts = &pyr_sl;
        if (vkAllocateDescriptorSets(g.dev, &a, &g_occ_pyr_set) != VK_SUCCESS) return "off (no set)";
        VkDescriptorBufferInfo bi[4] = {{g_occ_buf, 0, VK_WHOLE_SIZE}, {g_occ_pic, 0, VK_WHOLE_SIZE}, {g_occ_pyr, 0, VK_WHOLE_SIZE}, {g_occ_pic, 0, VK_WHOLE_SIZE}};
        VkDescriptorImageInfo ii = {g_occ_samp, g_occ_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w[5] = {};
        for (int i = 0; i < 5; i++) w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, w[i].descriptorCount = 1;
        w[0].dstSet = g_occ_gfx_set, w[0].dstBinding = 0, w[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, w[0].pBufferInfo = &bi[0];
        w[1].dstSet = g_occ_gfx_set, w[1].dstBinding = 1, w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, w[1].pBufferInfo = &bi[1];
        w[2].dstSet = g_occ_pyr_set, w[2].dstBinding = 0, w[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w[2].pImageInfo = &ii;
        w[3].dstSet = g_occ_pyr_set, w[3].dstBinding = 1, w[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, w[3].pBufferInfo = &bi[2];
        w[4].dstSet = g_occ_pyr_set, w[4].dstBinding = 2, w[4].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, w[4].pBufferInfo = &bi[3];
        vkUpdateDescriptorSets(g.dev, 5, w, 0, nullptr);
    }
    {   // the occluders' pipeline: the vertex's place and w as the scene's (NativeVertex), the depth alone, no clamp, GEQUAL
        VkPipelineShaderStageCreateInfo st = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        st.stage = VK_SHADER_STAGE_VERTEX_BIT;
        st.module = shader(kVertOccZ, sizeof kVertOccZ);
        st.pName = "main";
        if (!st.module) return "off (no shader)";
        VkVertexInputBindingDescription bind = {0, sizeof(NativeVertex), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attr[2] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {4, 0, VK_FORMAT_R32_SFLOAT, 28}};
        VkPipelineVertexInputStateCreateInfo vin = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vin.vertexBindingDescriptionCount = 1;
        vin.pVertexBindingDescriptions = &bind;
        vin.vertexAttributeDescriptionCount = 2;
        vin.pVertexAttributeDescriptions = attr;
        VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vs = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vs.viewportCount = vs.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo ra = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        ra.polygonMode = VK_POLYGON_MODE_FILL;
        ra.depthClampEnable = VK_FALSE;
        ra.cullMode = VK_CULL_MODE_NONE;
        ra.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_TRUE;
        ds.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
        const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dy.dynamicStateCount = 2;
        dy.pDynamicStates = dyn;
        VkGraphicsPipelineCreateInfo gi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gi.stageCount = 1;
        gi.pStages = &st;
        gi.pVertexInputState = &vin;
        gi.pInputAssemblyState = &ia;
        gi.pViewportState = &vs;
        gi.pRasterizationState = &ra;
        gi.pMultisampleState = &ms;
        gi.pDepthStencilState = &ds;
        gi.pDynamicState = &dy;
        gi.layout = g_occ_gfx_layout;
        gi.renderPass = g_occ_pass;
        if (vkCreateGraphicsPipelines(g.dev, g_pipe_cache, 1, &gi, nullptr, &g_occ_pipe) != VK_SUCCESS) {
            g_occ_pipe = VK_NULL_HANDLE;
            return "off (no pipeline)";
        }
        // (not written down here: track_vkCreateGraphicsPipelines does it; twice, the rebuild destroyed it twice — the user's
        // resolution change on NVIDIA, 2026-12-12 00:26, crashed in the driver's vkDestroyPipeline)
    }
    {
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = shader(kCompOccPyr, sizeof kCompOccPyr);
        ci.stage.pName = "main";
        ci.layout = g_occ_pyr_layout;
        if (!ci.stage.module || vkCreateComputePipelines(g.dev, g_pipe_cache, 1, &ci, nullptr, &g_occ_pyr_pipe) != VK_SUCCESS) {
            g_occ_pyr_pipe = VK_NULL_HANDLE;
            return "off (no pyramid's pass)";
        }
        if (g_tracking) {
            const VkDevice dv = g.dev;
            const VkPipeline h = g_occ_pyr_pipe;
            g_undo.push_back([dv, h] { ((PFN_vkDestroyPipeline)vkGetDeviceProcAddr(dv, "vkDestroyPipeline"))(dv, h, nullptr); });
        }
    }
    g_occ_ok = true;
    return nullptr;
}
// make_resources (and rebuild), after the catalog: the buffers once, kept; the pass and its set with the renderer's things
static void obj_make()
{
    g_obj_ok = false;
    g_obj_pipe = VK_NULL_HANDLE, g_obj_set = VK_NULL_HANDLE, g_obj_set_layout = VK_NULL_HANDLE, g_obj_layout = VK_NULL_HANDLE;
    g_obj_up_serial = 0;
    g_obj_half_serial[0] = g_obj_half_serial[1] = 0;
    // (2026-12-16) The S23 Ultra's Adreno 740 lost its device three times in a race with these on (build 19), a job over its ~2 s
    // watchdog, no memory fault (its SMMU counts 0); the crumbs (crumb_told) put it in the picture's first piece of the scene, where
    // the bins' draws by the card's count are (obj_draw). Build 20 had them off on Adreno; since A2 of work/android/mobile_render_
    // research.md they are on again there, by the index lists where the vertex buffer is within a shader's reach (A1), and never by
    // the card's count on Adreno (g_obj_nocount: every place drawn, the empty ones with 0 indices), the compute's writes clamped
    const char *no = !obj_on() ? "off (HP2_OBJECTS=0)" : !cat_on() ? "off (no scene's catalog: its camera apart, its DrawData)"
                     : !g.multi_draw ? "off (no multiDrawIndirect: a bin's places would be a call each, the empty ones too)"
                     : !vkCreateComputePipelines || !vkCmdDispatch || !vkCmdUpdateBuffer ? "off (no compute)" : nullptr;
    if (!no) {
        const VkBufferUsageFlags u = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        const VkMemoryPropertyFlags dl = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        const bool ok = (g_obj_reg || own_buffer(g_obj_reg, g_obj_reg_mem, nullptr, (VkDeviceSize)kObjStripCap * sizeof(NativeObjStrip), u, dl)) &&
                        (g_obj_inst || own_buffer(g_obj_inst, g_obj_inst_mem, nullptr, (VkDeviceSize)kObjInstCap * sizeof(NativeObjInst) + kObjConeCap * 4, u, dl)) &&
                        (g_obj_job || own_buffer(g_obj_job, g_obj_job_mem, nullptr, (VkDeviceSize)kObjJobCap * sizeof(ObjGpuJob), u, dl)) &&
                        (g_obj_cmd || own_buffer(g_obj_cmd, g_obj_cmd_mem, nullptr, (VkDeviceSize)kObjCmdCap * sizeof(MergeCmd),
                                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, dl)) &&
                        (g_obj_bin || own_buffer(g_obj_bin, g_obj_bin_mem, nullptr, (VkDeviceSize)kObjJobCap * sizeof(ObjGpuBin), u, dl)) &&
                        (g_obj_cnt || own_buffer(g_obj_cnt, g_obj_cnt_mem, nullptr, (VkDeviceSize)kObjJobCap * sizeof(uint32_t),
                                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, dl)) &&
                        (g_obj_idx || own_buffer(g_obj_idx, g_obj_idx_mem, nullptr, (VkDeviceSize)kObjIdxCap * sizeof(uint32_t),
                                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, dl));
        if (!ok) no = "off (no memory for its buffers)";
    }
    // stage 7 (23:45): its things, before the set that reads them (where it is not, the set's bindings 8-12 have buffers of the objects')
    g_occ_why = no ? "off (no objects)" : occ_make();
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (!no) {
        VkDescriptorSetLayoutBinding b[13];
        for (uint32_t i = 0; i < 13; i++) b[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo sl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        sl.bindingCount = 13;
        sl.pBindings = b;
        VkPushConstantRange pc = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
        VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount = 1;
        li.pSetLayouts = &g_obj_set_layout;
        li.pushConstantRangeCount = 1;
        li.pPushConstantRanges = &pc;
        VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 13};
        VkDescriptorPoolCreateInfo dp = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dp.maxSets = 1;
        dp.poolSizeCount = 1;
        dp.pPoolSizes = &ps;
        if (vkCreateDescriptorSetLayout(g.dev, &sl, nullptr, &g_obj_set_layout) != VK_SUCCESS ||
            vkCreatePipelineLayout(g.dev, &li, nullptr, &g_obj_layout) != VK_SUCCESS || vkCreateDescriptorPool(g.dev, &dp, nullptr, &pool) != VK_SUCCESS)
            no = "off (its set could not be made)";
    }
    if (!no) {
        VkDescriptorSetAllocateInfo a = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        a.descriptorPool = pool;
        a.descriptorSetCount = 1;
        a.pSetLayouts = &g_obj_set_layout;
        if (vkAllocateDescriptorSets(g.dev, &a, &g_obj_set) != VK_SUCCESS) {
            no = "off (no set)";
        } else {
            // (binding 6, the vertex buffer, written by obj_upload when it is there; till then a buffer of its own)
            const bool o = g_occ_ok;
            const VkBuffer bufs[13] = {g_obj_reg, g_obj_inst, g_obj_job, g_obj_cmd, g_obj_bin, g_obj_cnt, g_obj_idx, g_obj_idx,
                                       o ? g_occ_buf : g_obj_idx, o ? g_occ_pic : g_obj_bin, o ? g_occ_pyr : g_obj_idx, o ? g_occ_cmd : g_obj_cmd,
                                       o ? g_occ_cnt : g_obj_cnt};
            g_obj_src_vb = VK_NULL_HANDLE;
            g_obj_cat_vb[0] = g_obj_cat_vb[1] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
            VkDescriptorBufferInfo bi[13];
            VkWriteDescriptorSet w[13] = {};
            for (uint32_t i = 0; i < 13; i++) {
                bi[i] = {bufs[i], 0, VK_WHOLE_SIZE};
                w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                w[i].dstSet = g_obj_set;
                w[i].dstBinding = i;
                w[i].descriptorCount = 1;
                w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                w[i].pBufferInfo = &bi[i];
            }
            vkUpdateDescriptorSets(g.dev, 13, w, 0, nullptr);
        }
    }
    if (!no) {
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = shader(kCompObjects, sizeof kCompObjects);
        ci.stage.pName = "main";
        ci.layout = g_obj_layout;
        if (!ci.stage.module || vkCreateComputePipelines(g.dev, g_pipe_cache, 1, &ci, nullptr, &g_obj_pipe) != VK_SUCCESS) {
            g_obj_pipe = VK_NULL_HANDLE;
            no = "off (its pass could not be made)";
        } else if (g_tracking) {
            const VkDevice dv = g.dev;
            const VkPipeline h = g_obj_pipe;
            g_undo.push_back([dv, h] { ((PFN_vkDestroyPipeline)vkGetDeviceProcAddr(dv, "vkDestroyPipeline"))(dv, h, nullptr); });
        }
    }
    g_obj_ok = !no;
    fprintf(g_hle_log, "native: the world's objects by the card (2026-12-11, stages 3 and 4 of the plan: the models kept on the card while their "
                       "section is, the strips in sight picked by the card, a texture's objects one call; no PS2 lists for them): %s\n",
            no ? no : "on (HP2_OBJECTS=0 off)");
    g_native_objects.store(g_obj_ok);
    static const bool lists_off = getenv("HP2_OBJLISTS") && atoi(getenv("HP2_OBJLISTS")) == 0;
    if (g_obj_ok)
        fprintf(g_hle_log, "native: the objects' bins as index lists, one call a bin (2026-12-11 21:40): %s\n",
                lists_off ? "off (HP2_OBJLISTS=0): the draws, a command a piece in sight"
                : !g_pull_on ? "off (no PULL here): the draws, a command a piece in sight"
                : !g_pull_twins_ok ? "off (the passes' PULL twins not made): the draws, a command a piece in sight"
                : "on where the vertices are in the card's memory (HP2_OBJLISTS=0 off)");
    if (g_obj_ok)
        fprintf(g_hle_log, "native: the objects' buffers written after the frame before's draws read them: %s\n",
                getenv("HP2_OBJORDER") && atoi(getenv("HP2_OBJORDER")) == 0 ? "off (HP2_OBJORDER=0)" : "on (HP2_OBJORDER=0 off)");
    if (g_obj_ok) {
        fprintf(g_hle_log, "native: stage 4's end (2026-12-11 23:45): the scenery's models with a rigid or vertex animation, a back-face cone or a "
                           "matrix that moves, the card's objects too (the game's steps before its test by the port): %s\n",
                getenv("HP2_OBJANIM") && atoi(getenv("HP2_OBJANIM")) == 0 ? "off (HP2_OBJANIM=0)" : "on (HP2_OBJANIM=0 off)");
        fprintf(g_hle_log, "native: stage 7 (23:45): the objects behind the biggest ones left out, by their own depth's pyramid each picture: %s; "
                           "the opaque bins' objects near to far: %s\n",
                g_occ_ok ? "on (HP2_OCCLUSION=0 off)" : g_occ_why, objfb_on() ? "on (HP2_OBJFB=0 off)" : "off (HP2_OBJFB=0)");
    }
}
// a bin drawn opaque, writing and testing the depth, with no alpha test: its objects may hide others (stage 7)
static bool obj_bin_solid(const NativeFrame &frame, const NativeObjBin &b)
{
    if (!b.draw || b.draw > frame.draws.size()) return false;
    const NativeDraw &d = frame.draws[b.draw - 1];
    return d.blend == NB_OPAQUE && d.depth_write && d.depth_test && !d.alpha_test && d.rt < 0 && d.tex;
}
static uint64_t g_occ_fb_bins;              // the bins whose objects went near to far (the log's two seconds)
// (stage A build 2) the frame's car jobs of a part turning on the car: their place in a half after kCatCap, and the job
static std::vector<std::pair<uint32_t, uint32_t>> g_obj_spin_slots;
static uint64_t g_obj_spin_written;         // their matrices written at the pictures' starts (the log's two seconds)
// (stage B) the bins of the card's objects with the road's shine or a sphere map: drawn in one pass, kept in their passes for a seam,
// kept for another reason (the log's two seconds, every picture's); and since the start the strips registered with them, with a seam
static uint64_t g_op_one, g_op_seam, g_op_kept, g_op_reg_shine, g_op_reg_seam;
// (stage B's end) of those in one pass, the mirror's and the faces'; of those kept for another reason, why
static uint64_t g_op_one_mirror, g_op_one_faces, g_op_k_both, g_op_k_test, g_op_k_blend, g_op_k_view, g_op_k_nogloss, g_op_k_chrome, g_op_k_other;
// Stage B's end: one pass also in the mirror (target 7: its alpha pass after the adds wrote the second pass's As, which the mirror's quad
// reads; native.frag makes the frame's alpha that) and the reflection's faces (8-13, 16 bits: each pass's colour to 5 bits, Ad the FBA's
// 0x80). HP2_ONEPASSVIEWS=0: their bins in their passes, as at 18:57.
static bool onepass_views_on()
{
    static const bool on = [] {
        const bool v = !(getenv("HP2_ONEPASSVIEWS") && atoi(getenv("HP2_ONEPASSVIEWS")) == 0);
        fprintf(g_hle_log, "native: stage B's end (2026-12-15): one pass also in the mirror and the reflection's faces: %s\n",
                v ? "on (HP2_ONEPASSVIEWS=0 off)" : "off, their passes as at 18:57 (HP2_ONEPASSVIEWS=0)");
        return v;
    }();
    return on;
}
// Stage B of the plan of 2026-12-15 ("одна проходка на материал"): a bin of the card's objects (the world's, the cars') with the road's
// shine or a gloss body's sphere map drawn in one pass, the second texture read and its two adds made in the first (draw_passes,
// native.frag's ONEPASS), where the PS2 drew two more passes of the whole bin over it. A bin of strips with a seam keeps them
// (native.cpp, kSeamFlag). HP2_ONEPASS=0: every bin in its passes, as before.
static bool onepass_on()
{
    static const bool on = [] {
        const bool v = !(getenv("HP2_ONEPASS") && atoi(getenv("HP2_ONEPASS")) == 0);
        fprintf(g_hle_log, "native: stage B (2026-12-15): a bin of the card's objects with the road's shine or a gloss body's reflection: %s\n",
                v ? "one pass, the second texture and its two adds in the first; a strip with a seam keeps the PS2's passes (HP2_ONEPASS=0 off)"
                  : "its passes, as before (HP2_ONEPASS=0)");
        return v;
    }();
    return on;
}
// once a frame (native_vk_draw): the bins whose nodes were read, their jobs in their order and their commands' places
static void obj_layout(NativeFrame &frame)
{
    frame.obj_order.clear();
    g_obj_spin_slots.clear();
    frame.obj_strips = 0;
    const NativeObjStats &st = frame.obj_stats;
    g_obj_sum.models_card += st.models_card, g_obj_sum.models_lists += st.models_lists, g_obj_sum.strips_lists += st.strips_lists;
    g_obj_sum.alpha_lists += st.alpha_lists, g_obj_sum.moved += st.moved, g_obj_sum.registered += st.registered;
    g_obj_sum.reg_failed += st.reg_failed, g_obj_sum.resets += st.resets, g_obj_sum.no_cam += st.no_cam;
    g_obj_sum.reg_strips += st.reg_strips, g_obj_sum.reg_pieces += st.reg_pieces;
    g_obj_sum.alpha_port += st.alpha_port, g_obj_sum.alpha_merged += st.alpha_merged, g_obj_sum.alpha_after += st.alpha_after;
    g_obj_sum.alpha_keys += st.alpha_keys, g_obj_sum.alpha_lost += st.alpha_lost;
    for (int k = 0; k < 3; k++) g_obj_sum.game_models[k] += st.game_models[k], g_obj_sum.game_strips[k] += st.game_strips[k];
    g_obj_sum.anim_rigid += st.anim_rigid, g_obj_sum.anim_vertex += st.anim_vertex, g_obj_sum.cone_models += st.cone_models;
    g_obj_sum.moved_card += st.moved_card, g_obj_sum.replaced += st.replaced;
    g_obj_sum.car_calls += st.car_calls, g_obj_sum.car_jobs += st.car_jobs, g_obj_sum.car_churn += st.car_churn;
    for (int k = 0; k < 5; k++) g_obj_sum.car_stream[k] += st.car_stream[k];
    for (int k = 0; k < 12; k++) g_obj_sum.car_refused[k] += st.car_refused[k];
    g_obj_sum.car_baked += st.car_baked;
    g_obj_sum.car_table += st.car_table, g_obj_sum.car_cone += st.car_cone, g_obj_sum.car_hashed += st.car_hashed;
    g_obj_sum.car_spin += st.car_spin, g_obj_sum.car_spin_plain += st.car_spin_plain;
    g_op_reg_shine += st.shine_strips, g_op_reg_seam += st.seam_strips;
    g_obj_frames++;
    g_obj_put_n += frame.obj_put.size();
    if (frame.obj_bins.empty()) return;
    const bool fits = frame.obj_insts.size() <= kObjInstCap && frame.obj_jobs.size() <= kObjJobCap;
    if (!fits) g_obj_over++;
    uint32_t out = 0, e = 0, gpu = 0;
    for (NativeObjBin &b : frame.obj_bins) {
        b.out0 = UINT32_MAX;
        b.gpu = UINT32_MAX;
        b.job0 = (uint32_t)frame.obj_order.size();
        if (!fits || !b.draw || !b.strips || !b.cmds || out + b.cmds > kObjCmdCap) continue;
        uint32_t jobs = 0;
        for (uint32_t j = b.first; j != UINT32_MAX && j < frame.obj_jobs.size(); j = frame.obj_jobs[j].next) frame.obj_order.push_back(j), jobs++;
        if (jobs != b.jobs) {               // (cannot be: the links are the game's thread's)
            frame.obj_order.resize(b.job0);
            continue;
        }
        // stage 7: an opaque bin's objects near to far (the box's middle's W; as far: the game's order). Each writes and tests the depth,
        // so the picture is the same but where two lie in the same place to the bit
        if (objfb_on() && jobs > 1 && obj_bin_solid(frame, b)) {
            const auto dist = [&](uint32_t j) {
                const uint32_t i = frame.obj_jobs[j].inst;
                return i < frame.obj_insts.size() ? frame.obj_insts[i].dist : 0.0f;
            };
            std::stable_sort(frame.obj_order.begin() + b.job0, frame.obj_order.end(), [&](uint32_t a, uint32_t c) { return dist(a) < dist(c); });
            g_occ_fb_bins++;
        }
        for (uint32_t k = 0; k < jobs; k++) {     // (stage A build 2) its jobs of a part turning on the car, by their places
            const uint32_t j = frame.obj_order[b.job0 + k];
            if (frame.obj_jobs[j].spin_at && b.job0 + k < kObjJobCap) g_obj_spin_slots.push_back({b.job0 + k, j});
        }
        b.out0 = out;
        b.e0 = e;
        b.gpu = gpu++;
        out += b.cmds;
        e += b.strips;
    }
    frame.obj_strips = out;
    frame.obj_pieces = e;
    frame.obj_gpu_bins = gpu;
    // the index lists' parts: a bin's jobs kObjPartJobs at a time, their indices one after another (a job's pieces follow the one
    // before's: a part's are one range)
    frame.obj_parts.clear();
    frame.obj_idx = 0;
    uint64_t idx = 0;
    for (NativeObjBin &b : frame.obj_bins) {
        b.part0 = (uint32_t)frame.obj_parts.size();
        b.parts = 0;
        if (b.out0 == UINT32_MAX) continue;
        uint32_t pe = b.e0;
        for (uint32_t k0 = 0; k0 < b.jobs; k0 += kObjPartJobs) {
            const uint32_t k1 = std::min(b.jobs, k0 + kObjPartJobs);
            NativeObjPart part = {pe, 0, (uint32_t)std::min<uint64_t>(idx, kObjIdxCap), 0, b.job0 + k0};
            for (uint32_t k = k0; k < k1; k++) {
                const NativeObjJob &x = frame.obj_jobs[frame.obj_order[b.job0 + k]];
                part.n += x.n;
                part.icap += x.idx;
            }
            pe += part.n;
            idx += part.icap;
            frame.obj_parts.push_back(part);
            b.parts++;
        }
    }
    frame.obj_idx = (uint32_t)std::min<uint64_t>(idx, 0xffffffffu);
}
// A2 (2026-12-16): on Adreno the bins' draws never by the card's count (vkCmdDrawIndexedIndirectCount: the S23's lost device was
// in these draws); every place drawn, the compute writing 0 indices into the ones it left empty. HP2_OBJCOUNT=1: by the count there too
static bool obj_nocount()
{
    static const bool count_on = getenv("HP2_OBJCOUNT") && atoi(getenv("HP2_OBJCOUNT")) == 1;
    return !g_draw_count || (g.props.vendorID == 0x5143 && !count_on);
}
// a bin's draws in a pass: as many as the card wrote (its count), or all its places
static void obj_draw(VkCommandBuffer c, uint32_t out0, uint32_t cap, uint32_t gpu)
{
    g_obj_calls++;
    if (!obj_nocount() && gpu != UINT32_MAX)
        g_draw_count(c, g_obj_cmd, (VkDeviceSize)out0 * sizeof(MergeCmd), g_obj_cnt, (VkDeviceSize)gpu * sizeof(uint32_t), cap, sizeof(MergeCmd));
    else
        draw_cmds(c, g_obj_cmd, (VkDeviceSize)out0 * sizeof(MergeCmd), cap, true);
}
// the frame's first picture, after its copies (outside a pass): the registry's new strips, the objects, the jobs, and the pass that
// writes the draws
static void obj_upload(const NativeFrame &frame)
{
    // (a picture of a frame whose objects are there: the card's buffers are this frame's, the commands written)
    if (!g_obj_ok || g_obj_up_serial == g_frame_serial) return;
    g_obj_up_serial = g_frame_serial;
    const auto update = [&](VkBuffer b, VkDeviceSize at, const void *data, size_t bytes) {
        const char *p = (const char *)data;
        while (bytes) {
            const size_t n = std::min<size_t>(bytes, 65536);
            vkCmdUpdateBuffer(g.cmd, b, at, n, p);
            at += n, p += n, bytes -= n;
        }
    };
    // 21:40: the buffers here are one for both frames in flight. The frame before's draws read its commands and index lists (and
    // its pass read the jobs) till its last vertex: this frame's writes wait for that (a write after a read: the order alone).
    // HP2_OBJORDER=0: not waited (as at 21:02)
    static const bool order_off = getenv("HP2_OBJORDER") && atoi(getenv("HP2_OBJORDER")) == 0;
    if (!order_off)
        vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 0, nullptr);
    bool wrote = false;
    for (size_t i = 0; i < frame.obj_put.size();) {
        size_t k = i + 1;
        while (k < frame.obj_put.size() && frame.obj_put_at[k] == frame.obj_put_at[k - 1] + 1) k++;
        if ((size_t)frame.obj_put_at[i] + (k - i) <= kObjStripCap) {
            update(g_obj_reg, (VkDeviceSize)frame.obj_put_at[i] * sizeof(NativeObjStrip), &frame.obj_put[i], (k - i) * sizeof(NativeObjStrip));
            wrote = true;
        }
        i = k;
    }
    // the index lists or the draws, for the whole frame (its pictures draw what was written here)
    static const bool lists_off = getenv("HP2_OBJLISTS") && atoi(getenv("HP2_OBJLISTS")) == 0;
    g_obj_lists = false;
    g_obj_lists_why = lists_off ? "HP2_OBJLISTS=0" : !g_pull_on || !g_pull_twins_ok ? "no PULL twins" : !g.vb_in_vram || !g.vb_dev ? "the vertices in the host's memory"
                      : g.vb_total > g.props.limits.maxStorageBufferRange ? "the vertex buffer over a shader's reach"
                      : frame.obj_idx > kObjIdxCap ? "over the index lists' room" : nullptr;
    if (!g_obj_lists_why) {
        if (g_obj_src_vb != g.vb_dev) {     // (its set is read by the pass the other set's picture may still run: rare, the buffer grew)
            if (g_obj_src_vb) slot_wait_other();
            VkDescriptorBufferInfo vi = {g.vb_dev, 0, g.vb_total};
            VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = g_obj_set;
            w.dstBinding = 6;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w.pBufferInfo = &vi;
            vkUpdateDescriptorSets(g.dev, 1, &w, 0, nullptr);
            g_obj_src_vb = g.vb_dev;
        }
        uint32_t bits = 1;
        while (bits < 30 && ((VkDeviceSize)1 << bits) < g.vb_total / sizeof(NativeVertex)) bits++;
        if ((1ull << (32 - bits)) - 1 >= kObjPartJobs) {
            g_obj_lists = true;
            g_obj_bits = bits;
        } else {
            g_obj_lists_why = "too few bits above a vertex's place";
        }
    }
    static std::vector<ObjGpuJob> jobs;
    static std::vector<ObjGpuBin> bins;
    jobs.clear();
    bins.clear();
    // stage 7: the players' views of this frame (a camera and a rect of their bins'), and a bin's view where it is one of them alike
    g_occ_frame = false;
    const bool occ = g_occ_ok && frame.obj_strips && frame.geo_indexed && g.bindless && cat_on() && frame.obj_insts.size() <= kObjInstCap;
    g_occ_cam[0] = g_occ_cam[1] = 0;
    if (occ)
        for (const NativeObjBin &b : frame.obj_bins) {
            if (b.out0 == UINT32_MAX || !b.draw || b.draw > frame.draws.size()) continue;
            const NativeDraw &d = frame.draws[b.draw - 1];
            if ((d.target != 1 && d.target != 2) || !d.cam || d.cam > frame.cams.size() || g_occ_cam[d.target - 1]) continue;
            g_occ_cam[d.target - 1] = d.cam;
            memcpy(g_occ_rect[d.target - 1], d.view, sizeof g_occ_rect[0]);
            g_occ_snap[d.target - 1] = d.snap_x != 0.0f;
        }
    const auto bin_view = [&](const NativeObjBin &b) -> int {
        if (!occ || !b.draw || b.draw > frame.draws.size()) return -1;
        const NativeDraw &d = frame.draws[b.draw - 1];
        if (d.target != 1 && d.target != 2) return -1;
        const int v = d.target - 1;
        if (!g_occ_cam[v] || d.cam != g_occ_cam[v] || memcmp(d.view, g_occ_rect[v], sizeof g_occ_rect[0]) || (d.snap_x != 0.0f) != g_occ_snap[v]) return -1;
        return v;
    };
    uint32_t tested = 0;
    if (frame.obj_strips)
        for (const NativeObjBin &b : frame.obj_bins) {
            if (b.out0 == UINT32_MAX) continue;
            // (stage 7) its pieces may be left out behind the occluders: an opaque bin that tests the depth, in a player's view
            const NativeDraw *bd = b.draw && b.draw <= frame.draws.size() ? &frame.draws[b.draw - 1] : nullptr;
            const uint32_t flags = bd && bd->blend == NB_OPAQUE && bd->depth_test && bin_view(b) >= 0 ? 1u : 0u;
            uint32_t e = b.e0;
            for (uint32_t k = 0; k < b.jobs; k++) {
                const uint32_t j = frame.obj_order[b.job0 + k];
                const NativeObjJob &x = frame.obj_jobs[j];
                if (x.n) jobs.push_back({x.inst, x.strip0, x.n, e, kCatCap + b.job0 + k, flags, {0, 0}});      // (its DrawData by its place)
                if (x.n && flags) tested++;
                e += x.n;
            }
            if (!g_obj_lists) bins.push_back({b.e0, b.strips, b.out0, b.cmds, 0, 0, 0, 0});
        }
    // stage 7: the occluders (the biggest objects of each view, of the bins that may hide), their jobs after the frame's; the objects'
    // matrices for this frame (native_objects.comp's Occ)
    static std::vector<ObjGpuJob> occ_jobs;
    static std::vector<uint32_t> occ_words;
    static std::vector<float> occ_mids;
    static std::vector<uint8_t> chosen;
    static std::vector<std::pair<float, uint32_t>> by_size;
    occ_jobs.clear();
    occ_mids.clear();
    uint32_t occ_pieces = 0, occ_objects = 0;
    if (occ && tested && !jobs.empty()) {
        static const float min_size = getenv("HP2_OCCSIZE") ? (float)atof(getenv("HP2_OCCSIZE")) : 0.2f;
        static const int most = getenv("HP2_OCCMAX") ? atoi(getenv("HP2_OCCMAX")) : 256;
        const size_t ni = frame.obj_insts.size();
        chosen.assign(ni, 0);
        for (int v = 0; v < 2; v++) {
            if (!g_occ_cam[v]) continue;
            by_size.clear();
            for (size_t i = 0; i < ni && i < frame.obj_size.size(); i++)
                if (frame.obj_insts[i].target == (uint32_t)(v + 1) && frame.obj_size[i] >= min_size) by_size.push_back({frame.obj_size[i], (uint32_t)i});
            const size_t keep = std::min(by_size.size(), (size_t)std::max(0, most));
            std::partial_sort(by_size.begin(), by_size.begin() + (long long)keep, by_size.end(),
                              [](const std::pair<float, uint32_t> &a, const std::pair<float, uint32_t> &c) { return a.first > c.first || (a.first == c.first && a.second < c.second); });
            for (size_t k = 0; k < keep; k++) chosen[by_size[k].second] = 1, occ_objects++;
        }
        for (const NativeObjBin &b : frame.obj_bins) {
            if (b.out0 == UINT32_MAX || !obj_bin_solid(frame, b) || bin_view(b) < 0) continue;
            const NativeDraw &d = frame.draws[b.draw - 1];
            if (!d.tex || !d.tex->vk) continue;     // (as draw_target: a bin whose texture is not on the card is not drawn)
            for (uint32_t k = 0; k < b.jobs; k++) {
                const NativeObjJob &x = frame.obj_jobs[frame.obj_order[b.job0 + k]];
                if (!x.n || x.inst >= ni || !chosen[x.inst]) continue;
                occ_jobs.push_back({x.inst, x.strip0, x.n, occ_pieces, 0, 0, {0, 0}});
                occ_pieces += x.n;
            }
        }
        if (occ_jobs.empty() || jobs.size() + occ_jobs.size() > kObjJobCap) {
            occ_jobs.clear();
        } else {
            occ_words.assign(ni * 20, 0);
            for (size_t i = 0; i < ni; i++) occ_words[i * 20 + 16] = 0xffffffffu;
            std::vector<uint8_t> &done = chosen;     // (its first job's matrices for each object: chosen is done with)
            done.assign(ni, 0);
            for (const NativeObjBin &b : frame.obj_bins) {
                if (b.out0 == UINT32_MAX) continue;
                for (uint32_t k = 0; k < b.jobs; k++) {
                    const NativeObjJob &x = frame.obj_jobs[frame.obj_order[b.job0 + k]];
                    if (x.inst >= ni || done[x.inst] || !x.local || x.local > frame.locals.size()) continue;
                    done[x.inst] = 1;
                    uint32_t *o = &occ_words[(size_t)x.inst * 20];
                    memcpy(o, frame.locals[x.local - 1].m, 64);
                    const uint32_t t = frame.obj_insts[x.inst].target;
                    o[16] = (t == 1 || t == 2) && g_occ_cam[t - 1] ? t - 1 : 0xffffffffu;
                    if (x.local_mid && x.local_mid <= frame.locals.size()) {
                        o[17] = 1u + (uint32_t)(occ_mids.size() / 16);
                        occ_mids.insert(occ_mids.end(), frame.locals[x.local_mid - 1].m, frame.locals[x.local_mid - 1].m + 16);
                    }
                }
            }
        }
    }
    if (g_obj_lists)
        for (size_t i = 0; i < frame.obj_parts.size(); i++) {
            const NativeObjPart &q = frame.obj_parts[i];
            bins.push_back({q.e0, q.n, (uint32_t)i, 0, q.io0, q.icap, kCatCap + q.job0, 0});
        }
    if (!jobs.empty()) {
        update(g_obj_inst, 0, frame.obj_insts.data(), frame.obj_insts.size() * sizeof(NativeObjInst));
        if (!frame.obj_cone.empty())        // (stage 4's end: the objects' cone bits, after the objects' room)
            update(g_obj_inst, (VkDeviceSize)kObjInstCap * sizeof(NativeObjInst), frame.obj_cone.data(),
                   std::min<size_t>(frame.obj_cone.size(), kObjConeCap) * 4);
        update(g_obj_job, 0, jobs.data(), jobs.size() * sizeof(ObjGpuJob));
        update(g_obj_bin, 0, bins.data(), bins.size() * sizeof(ObjGpuBin));
        if (!occ_jobs.empty()) {
            update(g_obj_job, (VkDeviceSize)jobs.size() * sizeof(ObjGpuJob), occ_jobs.data(), occ_jobs.size() * sizeof(ObjGpuJob));
            update(g_occ_buf, 0, occ_words.data(), occ_words.size() * 4);
            if (!occ_mids.empty())
                update(g_occ_buf, (VkDeviceSize)kObjInstCap * 20 * 4, occ_mids.data(), std::min<size_t>(occ_mids.size(), (size_t)kObjInstCap * 16) * 4);
        }
        wrote = true;
    }
    if (wrote) {
        VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    }
    if (jobs.empty()) return;
    if (occ) {
        g_occ_tested_jobs += tested;
        if (occ_jobs.empty()) g_occ_off_frames++;
    }
    if (!occ_jobs.empty()) {
        // stage 7: the objects' draws are written by each picture's obj_cull, behind its occluders' depth
        g_occ_frame = true;
        g_occ_jobs = (uint32_t)occ_jobs.size(), g_occ_pieces = occ_pieces;
        g_occ_main_jobs = (uint32_t)jobs.size(), g_occ_main_groups = (uint32_t)bins.size();
        g_occ_frames++, g_occ_objects += occ_objects, g_occ_occ_jobs += occ_jobs.size(), g_occ_occ_pieces += occ_pieces;
    } else {
        vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_obj_pipe);
        vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_obj_layout, 0, 1, &g_obj_set, 0, nullptr);
        const uint32_t pc[8] = {(uint32_t)jobs.size(), (uint32_t)bins.size(), obj_nocount() ? 1u : 0u, g_obj_lists ? 1u : 0u, g_obj_bits,
                                kObjInstCap * (uint32_t)(sizeof(NativeObjInst) / 4), 0, 0};
        vkCmdPushConstants(g.cmd, g_obj_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        vkCmdDispatch(g.cmd, (uint32_t)bins.size(), 1, 1);
        VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
        vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 1,
                             &mb, 0, nullptr, 0, nullptr);
    }
    if (g_obj_lists) g_obj_lists_frames++, g_obj_parts_up += frame.obj_parts.size(), g_obj_idx_up += frame.obj_idx;
    g_obj_jobs_up += jobs.size();
    g_obj_strips_up += frame.obj_strips;
    g_obj_pieces_up += frame.obj_pieces;
}
// every picture, after obj_upload (outside a pass): a frame with occluders (stage 7) has its objects' draws written here, behind the
// occluders' depth of this very picture: the picture's numbers, the occluders' draws (native_objects.comp's mode 1), their depth
// (native_occz.vert), its pyramid (native_occpyr.comp), then the objects' draws (mode 2)
static void obj_cull(const NativeFrame &frame)
{
    if (!g_occ_frame || !g_obj_ok || !g_occ_ok) return;
    g_occ_pictures++;
    uint32_t q[kOccPicWords] = {};
    float ox, sx, sy;
    active_region(frame, ox, sx, sy);
    const float kx = (float)g_occ_w / (float)W, ky = (float)g_occ_h / (float)H;
    VkViewport vps[2];
    VkRect2D scs[2];
    bool has[2] = {false, false};
    for (int v = 0; v < 2; v++) {
        if (!g_occ_cam[v] || (size_t)g_occ_cam[v] > frame.cams.size()) continue;
        float cam[16];
        cam_clip(cam, frame, g_occ_cam[v], g_occ_snap[v]);     // (the camera of the view's bins' passes in this picture)
        memcpy(q + v * 16, cam, sizeof cam);
        const float *r = g_occ_rect[v];
        const float rect[4] = {(ox + r[0] * sx) * kx, r[1] * sy * ky, r[2] * sx * kx, r[3] * sy * ky};
        memcpy(q + 32 + v * 4, rect, sizeof rect);
        if (!(rect[2] >= 1.0f && rect[3] >= 1.0f)) continue;
        vps[v] = {rect[0], rect[1], rect[2], rect[3], 0, 1};
        const int x0 = std::max(0, (int)floorf(rect[0])), y0 = std::max(0, (int)floorf(rect[1]));
        const int x1 = std::min(g_occ_w, (int)ceilf(rect[0] + rect[2])), y1 = std::min(g_occ_h, (int)ceilf(rect[1] + rect[3]));
        if (x1 <= x0 || y1 <= y0) continue;
        scs[v] = {{x0, y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}};
        has[v] = true;
    }
    const float t = g_between ? 2.0f * g_pic_f - 1.0f : 1.0f, margin = 1.0f / 1024.0f;
    memcpy(q + 40, &t, 4);
    q[41] = g_occ_levels;
    q[42] = kObjInstCap * 20;
    q[43] = kOccCmdCap;
    memcpy(q + 44, &margin, 4);
    for (uint32_t k = 0; k < g_occ_levels && k < 16; k++) q[48 + k] = g_occ_lw[k], q[64 + k] = g_occ_lh[k], q[80 + k] = g_occ_loff[k];
    const auto barrier = [](VkPipelineStageFlags src, VkAccessFlags sa, VkPipelineStageFlags dst, VkAccessFlags da) {
        VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = sa;
        mb.dstAccessMask = da;
        vkCmdPipelineBarrier(g.cmd, src, dst, 0, 1, &mb, 0, nullptr, 0, nullptr);
    };
    // the picture before's reads and writes of these done first
    barrier(VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    vkCmdUpdateBuffer(g.cmd, g_occ_pic, 0, sizeof q, q);
    static const uint32_t zeros[4] = {0, 0, 0, 0};
    vkCmdUpdateBuffer(g.cmd, g_occ_cnt, 0, sizeof zeros, zeros);
    // R1 (2026-12-17, the user's simple way): the pyramid in one dispatch (native_occpyr.comp, level 0xffffffff) where it has the
    // six levels a group makes and level 5's groups fit; its counter zeroed with the rest. HP2_OCCPYR1=0: level by level as before
    static const bool pyr1_on = !(getenv("HP2_OCCPYR1") && atoi(getenv("HP2_OCCPYR1")) == 0);
    const bool pyr1 = pyr1_on && g_occ_levels > 6 && g_occ_lw[5] <= 65535 && g_occ_lh[5] <= 65535;
    if (pyr1) vkCmdUpdateBuffer(g.cmd, g_occ_pyr, (VkDeviceSize)g_occ_pyr_words * 4, sizeof zeros, zeros);
    {
        static bool said;
        if (!said) {
            said = true;
            fprintf(g_hle_log, "native: R1 (2026-12-17): the occluders' pyramid %s (%u levels)\n", pyr1 ? "in one dispatch" : "level by level",
                    g_occ_levels);
        }
    }
    barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
    const uint32_t cone0 = kObjInstCap * (uint32_t)(sizeof(NativeObjInst) / 4);
    // the occluders' draws
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_obj_pipe);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_obj_layout, 0, 1, &g_obj_set, 0, nullptr);
    const uint32_t pc1[8] = {g_occ_jobs, g_occ_pieces, 0, 0, g_obj_bits, cone0, 1, g_occ_main_jobs};
    vkCmdPushConstants(g.cmd, g_obj_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc1, pc1);
    vkCmdDispatch(g.cmd, (g_occ_pieces + 63) / 64, 1, 1);
    barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
            VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT);
    // their depth
    VkClearValue clear = {};
    clear.depthStencil = {0.0f, 0};
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g_occ_pass;
    rb.framebuffer = g_occ_fb;
    rb.renderArea = {{0, 0}, {(uint32_t)g_occ_w, (uint32_t)g_occ_h}};
    rb.clearValueCount = 1;
    rb.pClearValues = &clear;
    vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_occ_pipe);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_occ_gfx_layout, 0, 1, &g_occ_gfx_set, 0, nullptr);
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(g.cmd, 0, 1, &g.vb, &zero);
    vkCmdBindIndexBuffer(g.cmd, g.vb, 0, VK_INDEX_TYPE_UINT32);
    for (int v = 0; v < 2; v++) {
        if (!has[v]) continue;
        vkCmdSetViewport(g.cmd, 0, 1, &vps[v]);
        vkCmdSetScissor(g.cmd, 0, 1, &scs[v]);
        g_draw_count(g.cmd, g_occ_cmd, (VkDeviceSize)v * kOccCmdCap * sizeof(MergeCmd), g_occ_cnt, (VkDeviceSize)v * 4, kOccCmdCap, sizeof(MergeCmd));
    }
    end_pass(g.cmd);                        // (P0 and the crumbs see it too)
    // its pyramid
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_occ_pyr_pipe);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_occ_pyr_layout, 0, 1, &g_occ_pyr_set, 0, nullptr);
    if (pyr1) {
        const uint32_t all = 0xffffffffu;
        vkCmdPushConstants(g.cmd, g_occ_pyr_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &all);
        vkCmdDispatch(g.cmd, g_occ_lw[5], g_occ_lh[5], 1);
        barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    } else
        for (uint32_t k = 0; k < g_occ_levels; k++) {
            vkCmdPushConstants(g.cmd, g_occ_pyr_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &k);
            vkCmdDispatch(g.cmd, (g_occ_lw[k] + 15) / 16, (g_occ_lh[k] + 15) / 16, 1);
            barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        }
    // the objects' draws, what is behind left out
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_obj_pipe);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_obj_layout, 0, 1, &g_obj_set, 0, nullptr);
    const uint32_t pc2[8] = {g_occ_main_jobs, g_occ_main_groups, obj_nocount() ? 1u : 0u, g_obj_lists ? 1u : 0u, g_obj_bits, cone0, 2, 0};
    vkCmdPushConstants(g.cmd, g_obj_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc2, pc2);
    vkCmdDispatch(g.cmd, g_occ_main_groups, 1, 1);
    barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
            VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_INDEX_READ_BIT);
}
// every picture, after obj_upload: the catalog's set this picture binds has the vertex buffer at binding 2 for PULL (the set is this
// picture's slot's: its picture before is done, its fence waited)
static void obj_cat_bind()
{
    // (2026-12-16) and the catalog's runs drawn as one draw where the device has no multi-draw (draw_target's pull_plan, cat_run)
    if (!(g_obj_lists || (g_pull_on && !g.multi_draw)) || !g.cat_set || !g.vb_dev) return;
    int at = g_obj_cat_vb[0].set == g.cat_set ? 0 : g_obj_cat_vb[1].set == g.cat_set ? 1 : -1;
    if (at >= 0 && g_obj_cat_vb[at].vb == g.vb_dev) return;
    if (at < 0) at = g_obj_cat_vb[0].set == g_fs_other.cat_set ? 1 : 0;     // (the other slot's set keeps its place)
    VkDescriptorBufferInfo vi = {g.vb_dev, 0, g.vb_total};
    VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = g.cat_set;
    w.dstBinding = 2;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w.pBufferInfo = &vi;
    vkUpdateDescriptorSets(g.dev, 1, &w, 0, nullptr);
    g_obj_cat_vb[at] = {g.cat_set, g.vb_dev};
}
// a bin's jobs' DrawData in this picture's half of the catalog, once a frame each half: the object's local-world matrix (the camera
// the run's, native.vert's mid 2), the light, the bits, the texture's place and L, the scroll's way
static void obj_data(const NativeFrame &frame, const NativeObjBin &bin, uint32_t b, const NativeDraw &d, int tex, int tex_hi, int target)
{
    const int h = g.cat_half & 1;
    if (g_obj_half_serial[h] != g_frame_serial) {
        g_obj_half_serial[h] = g_frame_serial;
        g_obj_half_done[h].assign(frame.obj_bins.size(), 0);
    }
    if (b >= g_obj_half_done[h].size() || g_obj_half_done[h][b]) return;
    g_obj_half_done[h][b] = 1;
    const float sd0 = scroll_moves(d, target) ? d.scroll_ds : 0.0f, sd1 = scroll_moves(d, target) ? d.scroll_dt : 0.0f;
    DrawData *base = (DrawData *)g_cat_map + (size_t)h * kCatHalf + kCatCap;
    for (uint32_t k = 0; k < bin.jobs; k++) {
        const uint32_t j = frame.obj_order[bin.job0 + k];
        if (j >= frame.obj_jobs.size() || bin.job0 + k >= kObjJobCap) continue;
        const NativeObjJob &x = frame.obj_jobs[j];
        DrawData dd;
        memset(&dd, 0, sizeof dd);
        if (x.local && x.local <= frame.locals.size()) memcpy(dd.clip, frame.locals[x.local - 1].m, sizeof dd.clip);
        // (stage 4's end) one that moves: its matrix halfway too, native.vert's mid 3
        const bool moves = x.local_mid && x.local_mid <= frame.locals.size();
        if (moves) memcpy(dd.clip_mid, frame.locals[x.local_mid - 1].m, sizeof dd.clip_mid);
        // (stage 8, 2026-12-12 02:00) a car's: the stream's own matrices (native.cpp, obj_marker), the frame's and halfway: mid 0 / 1
        int mid = moves ? 3 : 2;
        if (x.clip_at && x.clip_at <= frame.locals.size()) {
            memcpy(dd.clip, frame.locals[x.clip_at - 1].m, sizeof dd.clip);
            const bool half = x.clip_mid_at && x.clip_mid_at <= frame.locals.size();
            if (half) memcpy(dd.clip_mid, frame.locals[x.clip_mid_at - 1].m, sizeof dd.clip_mid);
            else memset(dd.clip_mid, 0, sizeof dd.clip_mid);
            mid = half ? 1 : 0;
        }
        // (stage A build 2) a part turning on the car (a wheel): this picture's matrix as the stream's wheel's (mid 0); the later pictures'
        // written at their starts (obj_spin_pictures)
        if (job_spin_clip(dd.clip, frame, x, target)) mid = 0;
        dd.light = x.light;
        dd.flags = (int)x.flags;
        dd.tex = tex;
        dd.tex_hi = tex_hi;
        dd.lod_l = (float)d.lod_l;
        dd.scroll_d[0] = sd0, dd.scroll_d[1] = sd1;
        dd.mid = mid;
        memcpy(base + bin.job0 + k, &dd, sizeof dd);      // (by its place in the bins' order: a part's are one after another)
    }
}
// (stage A build 2) at a picture's start: the car jobs of a part turning on the car get this picture's matrix in this set's half of the
// catalog (obj_data writes a half once a frame), by the card in its order of the pictures (FRAMEPIECES) or by this thread, as the
// stream's wheels' (rc.mids)
static void obj_spin_pictures(const NativeFrame &frame, bool by_card)
{
    if (!g_cat_buf || !g_cat_map || g_obj_spin_slots.empty()) return;
    const size_t h = (size_t)(g.cat_half & 1);
    for (const auto &s : g_obj_spin_slots) {
        if (s.second >= frame.obj_jobs.size()) continue;
        const NativeObjJob &x = frame.obj_jobs[s.second];
        const int target = x.inst < frame.obj_insts.size() ? (int)frame.obj_insts[x.inst].target : 0;
        float c[16];
        if (!job_spin_clip(c, frame, x, target)) continue;
        const size_t at = h * kCatHalf + kCatCap + s.first;
        if (by_card) vkCmdUpdateBuffer(g.cmd, g_cat_buf, (VkDeviceSize)at * sizeof(DrawData), sizeof c, c);
        else memcpy(((DrawData *)g_cat_map + at)->clip, c, sizeof c);
        g_obj_spin_written++;
    }
}
// the log's line, with the catalog's (every two seconds): what of the world went by the card and what by the game's lists, a frame
static void obj_line()
{
    if (!g_obj_frames) return;
    const double f = (double)g_obj_frames;
    if (g_obj_lists_frames || g_obj_no_twin)
        fprintf(g_hle_log, "native: objects as index lists: %llu of %.0f frames (%.0f parts, %.2f M indices' room a frame), %llu passes with no PULL twin%s%s\n",
                (unsigned long long)g_obj_lists_frames, f, g_obj_lists_frames ? g_obj_parts_up / (double)g_obj_lists_frames : 0.0,
                g_obj_lists_frames ? g_obj_idx_up / (double)g_obj_lists_frames / 1e6 : 0.0, (unsigned long long)g_obj_no_twin,
                g_obj_lists_why ? "; the draws now: " : "", g_obj_lists_why ? g_obj_lists_why : "");
    g_obj_lists_frames = g_obj_parts_up = g_obj_idx_up = g_obj_no_twin = 0;
    // stage 6: the world's transparent strips sorted by the port (native.cpp, AlphaEntry)
    static const bool alpha_off = getenv("HP2_OBJALPHA") && atoi(getenv("HP2_OBJALPHA")) == 0;
    fprintf(g_hle_log, "native: the world's transparent strips (stage 6): %s; a frame %.1f sorted by the port (%.1f drawn among the game's keys, "
                       "%.1f after a view's last key or in a view with none; %.1f not drawn), %.1f by the game's keys; the game's own keys %.1f a frame\n",
            alpha_off ? "the game's keys (HP2_OBJALPHA=0)" : "sorted by the port (HP2_OBJALPHA=0 off)", g_obj_sum.alpha_port / f, g_obj_sum.alpha_merged / f,
            g_obj_sum.alpha_after / f, g_obj_sum.alpha_lost / f, g_obj_sum.alpha_lists / f, g_obj_sum.alpha_keys / f);
    fprintf(g_hle_log, "native: the PS2 stream's models (eModel::Render into the game's lists), a frame: the scenery's (animated, unplanned) %.1f "
                       "(%.0f strips at most), the cars' %.1f (%.0f), the rest (world objects, drivers, scenes) %.1f (%.0f)\n",
            g_obj_sum.game_models[0] / f, g_obj_sum.game_strips[0] / f, g_obj_sum.game_models[1] / f, g_obj_sum.game_strips[1] / f,
            g_obj_sum.game_models[2] / f, g_obj_sum.game_strips[2] / f);
    // stage 8 (2026-12-12): the cars as objects on the card (native.cpp, obj_car_emit)
    static const bool cars_off = getenv("HP2_OBJCARS") && atoi(getenv("HP2_OBJCARS")) == 0;
    fprintf(g_hle_log, "native: stage 8, the cars as objects (%s): a frame %.1f of the cars' RenderStrips calls by the card (%.1f jobs; the cars' "
                       "eModel::Render calls above count them too); kept on the stream: %.1f blended, %.1f the registry's not, %.1f a texture not as "
                       "registered, %.1f a part turning on the car between pictures, %.1f no room; %u models whose memory kept changing\n",
            cars_off ? "off, HP2_OBJCARS=0" : "on, HP2_OBJCARS=0 off", g_obj_sum.car_calls / f, g_obj_sum.car_jobs / f, g_obj_sum.car_stream[0] / f,
            g_obj_sum.car_stream[1] / f, g_obj_sum.car_stream[2] / f, g_obj_sum.car_stream[3] / f, g_obj_sum.car_stream[4] / f, g_obj_sum.car_churn);
    {   // (2026-12-12 02:00) the registry's not, by why; the jobs with the stream's matrices
        extern const char *const kCarRefused[12];
        char why[1024];
        int at = 0;
        for (int k = 0; k < 12 && at < (int)sizeof why - 160; k++)
            if (g_obj_sum.car_refused[k])
                at += snprintf(why + at, sizeof why - (size_t)at, "%s%.1f %s", at ? ", " : "", g_obj_sum.car_refused[k] / f, kCarRefused[k]);
        fprintf(g_hle_log, "native: stage 8, the cars' calls the registry has not, a frame, by why: %s; %.1f cars' jobs a frame drawn with the stream's own matrices\n",
                at ? why : "none", g_obj_sum.car_baked / f);
    }
    // (2026-12-15) stage A of the plan of 2026-12-15: all of a car's on the card (native.cpp, obj_car_emit, car_spans_add)
    fprintf(g_hle_log, "native: stage A (2026-12-15), a frame: %.1f cars' calls drawn by the game's own list of their strips in sight (%.1f of them a "
                       "model's with a back-face cone; HP2_CARCONE=0 off); %.0f KB of the cars' models read to see them changed (the pages their own "
                       "calls write, and those written too often to watch; HP2_CARBUSY=0 off)\n",
            g_obj_sum.car_table / f, g_obj_sum.car_cone / f, g_obj_sum.car_hashed / f / 1024.0);
    fprintf(g_hle_log, "native: stage A build 2, a frame: %.1f cars' calls of a part turning on the car (a wheel) drawn by the card, turned back "
                       "for each picture between as the stream's (HP2_CARSPIN=0 off); %.1f such parts whose turn was not made out (the halfway "
                       "matrix, as the stream's had); %.1f of their jobs' matrices written at the pictures' starts\n",
            g_obj_sum.car_spin / f, g_obj_sum.car_spin_plain / f, g_obj_spin_written / f);
    g_obj_spin_written = 0;
    fprintf(g_hle_log, "native: stage B (2026-12-15), a frame (its pictures together): %.1f bins of the card's objects with the road's shine or a gloss "
                       "body's reflection drawn in one pass (two draws of the bin fewer each; %.1f of them the mirror's, %.1f the reflection's faces'), "
                       "%.1f kept in their passes for a seam (a strip whose own triangles lie over each other: the PS2's double reflection there), "
                       "%.1f kept for another reason: %.1f both shines in a strip, %.1f the alpha test, %.1f a blend, %.1f the mirror or the faces "
                       "(HP2_ONEPASSVIEWS=0), %.1f a sphere map with no gloss (Cs As + Cd), %.1f chrome or a showroom's map, %.1f other (another "
                       "pipeline, the shadows' debug colours, the second texture's way); since the start %llu strips with the shine or the sphere map "
                       "registered, %llu of them with a seam (%s; one pass a constant of the variants: %s)\n",
            g_op_one / f, g_op_one_mirror / f, g_op_one_faces / f, g_op_seam / f, g_op_kept / f, g_op_k_both / f, g_op_k_test / f, g_op_k_blend / f,
            g_op_k_view / f, g_op_k_nogloss / f, g_op_k_chrome / f, g_op_k_other / f, (unsigned long long)g_op_reg_shine,
            (unsigned long long)g_op_reg_seam, onepass_on() ? "HP2_ONEPASS=0 off" : "off, HP2_ONEPASS=0",
            onepass_var_on() ? "on, HP2_ONEPASSVAR=0 off" : "off, HP2_ONEPASSVAR=0");
    g_op_one = g_op_seam = g_op_kept = 0;
    g_op_one_mirror = g_op_one_faces = g_op_k_both = g_op_k_test = g_op_k_blend = g_op_k_view = g_op_k_nogloss = g_op_k_chrome = g_op_k_other = 0;
    fprintf(g_hle_log, "native: objects: a frame %.0f models by the card (%.0f jobs, %.0f pieces tested on the card, %.0f places for their draws, "
                       "%.1f bins drawn a picture, %.1f indirect calls a picture, draws %s), "
                       "%.0f models by the game's lists (%.0f strips), %.0f alpha strips' nodes; %.1f moved; registered %u (%u not), "
                       "%u strips into %u pieces, %llu records into the registry, emptied %u times; %u bins with no camera; %llu frames over the room\n",
            g_obj_sum.models_card / f, g_obj_jobs_up / f, g_obj_pieces_up / f, g_obj_strips_up / f, g_obj_bins_drawn / f, g_obj_calls / f,
            g_draw_count ? "by the card's count" : "all places", g_obj_sum.models_lists / f,
            g_obj_sum.strips_lists / f, g_obj_sum.alpha_lists / f, g_obj_sum.moved / f, g_obj_sum.registered, g_obj_sum.reg_failed,
            g_obj_sum.reg_strips, g_obj_sum.reg_pieces, (unsigned long long)g_obj_put_n, g_obj_sum.resets, g_obj_sum.no_cam, (unsigned long long)g_obj_over);
    fprintf(g_hle_log, "native: stage 4's end, a frame: %.1f models with a rigid animation, %.1f with a vertex one, %.1f objects with a back-face "
                       "cone, %.1f objects that moved drawn by the card, %.1f models with a replacement texture table still the game's\n",
            g_obj_sum.anim_rigid / f, g_obj_sum.anim_vertex / f, g_obj_sum.cone_models / f, g_obj_sum.moved_card / f, g_obj_sum.replaced / f);
    if (g_occ_ok)
        fprintf(g_hle_log, "native: stage 7: %llu of %.0f frames with occluders (%llu without any), %.1f pictures each; a frame %.1f occluding objects, "
                           "%.1f of their jobs, %.1f of their pieces; %.1f jobs that may be left out behind them; %.1f bins near to far\n",
                (unsigned long long)g_occ_frames, f, (unsigned long long)g_occ_off_frames, g_occ_frames ? g_occ_pictures / (double)g_occ_frames : 0.0,
                g_occ_frames ? g_occ_objects / (double)g_occ_frames : 0.0, g_occ_frames ? g_occ_occ_jobs / (double)g_occ_frames : 0.0,
                g_occ_frames ? g_occ_occ_pieces / (double)g_occ_frames : 0.0, g_occ_tested_jobs / f, g_occ_fb_bins / f);
    g_occ_frames = g_occ_pictures = g_occ_objects = g_occ_occ_jobs = g_occ_occ_pieces = g_occ_tested_jobs = g_occ_off_frames = g_occ_fb_bins = 0;
    g_obj_sum = NativeObjStats();
    g_obj_frames = g_obj_jobs_up = g_obj_strips_up = g_obj_bins_drawn = g_obj_put_n = g_obj_over = g_obj_pieces_up = g_obj_calls = 0;
}

// the cars' blended layers by the GS's whole-number depth test (native.cpp, kTieFlag): a pass of such a draw drawn so (by a run as
// one draw or the objects' lists of them), without a twin (drawn as before); and the log's line every ten seconds
static std::atomic<uint64_t> g_tie_passes{0}, g_tie_listed{0}, g_tie_missed{0};
static uint64_t g_tie_frames, g_tie_marked_sum;
static void tie_line()
{
    if (!native_car_tie_on()) return;
    g_tie_frames++;
    g_tie_marked_sum += g_native_tie_marked;
    static double next;
    const double now = pipe_clock();
    if (!next) next = now + 10000.0;
    if (now < next) return;
    next = now + 10000.0;
    const double f = (double)g_tie_frames;
    fprintf(g_hle_log, "native: the cars' blended layers by the GS's depth test: a frame %.1f draws marked, %.1f passes drawn so (%.1f of them a run as "
                       "one draw or by the objects' lists), %.1f passes without a twin (drawn as before)\n",
            g_tie_marked_sum / f, g_tie_passes.load() / f, g_tie_listed.load() / f, g_tie_missed.load() / f);
    g_tie_frames = g_tie_marked_sum = 0;
    g_tie_passes = 0, g_tie_listed = 0, g_tie_missed = 0;
}

// C1 + C2 (2026-12-17, the user's approved list; the parked new renderer's nr_order, work/parked/newrender, taken over without its
// materials): draw_target's order for the players' picture (target 1), over front_back_order's (or the game's):
//  - C2, the bins near to far: in a stretch of the view's solid draws (opaque, the depth tested and written; the view's other draws
//    end it, other targets' between do not), the bins of the card's objects at the bins' places in it, the ones with no alpha test
//    first, each by its nearest object (W of its origin by the bin's camera, front_back_order's measure); the stretch's other draws
//    stay where they are. Equal keys keep the game's order (an object's layers: the same objects, the same key). HP2_BINFB=0: off.
//  - C1, the sky after the world: what the view draws first and writes no depth into (the sky, its clouds and sun), when solid draws
//    follow it, goes after them, before the first draw that is not solid, as copies with the depth tested and the depth range 0..0
//    (draw_target's viewport): only where nothing nearer was drawn (the depth as cleared) is it shaded. It was a whole screen of
//    pixels shaded under the world. Copies carry no catalog key. HP2_SKYLAST=0: off.
// Only the solid world moves, and only among solid draws: what is drawn over what stays as it was, so the picture is the same.
static thread_local std::vector<uint32_t> t_so_order, t_so_apos;
static thread_local std::vector<NativeDraw> t_so_sky;      // the sky's copies; draw_target's places past the frame's draws
static thread_local std::vector<uint32_t> t_so_sky_from;   // each copy's draw
struct SoBinKey {
    float w;
    uint32_t draw;
    uint8_t test;
};
static thread_local std::vector<SoBinKey> t_so_keys;
static std::atomic<uint64_t> g_so_pics{0}, g_so_moved{0}, g_so_sky_pics{0}, g_so_sky_draws{0};
static inline const NativeDraw &so_draw_at(const NativeFrame &frame, size_t i)
{
    return i < frame.draws.size() ? frame.draws[i] : t_so_sky[i - frame.draws.size()];
}
static inline size_t so_draw_from(const NativeFrame &frame, size_t i)
{
    return i < frame.draws.size() ? i : t_so_sky_from[i - frame.draws.size()];
}
static const uint32_t *scene_order(const NativeFrame &frame, int target, size_t first, size_t last, const uint32_t *in)
{
    static const bool bins_on = !(getenv("HP2_BINFB") && atoi(getenv("HP2_BINFB")) == 0);
    static const bool sky_on = !(getenv("HP2_SKYLAST") && atoi(getenv("HP2_SKYLAST")) == 0);
    t_so_sky.clear(), t_so_sky_from.clear();
    if ((!bins_on && !sky_on) || target != 1 || last <= first + 1) return in;
    const size_t n = last - first;
    t_so_order.resize(n);
    for (size_t k = 0; k < n; k++) t_so_order[k] = in ? in[k] : (uint32_t)(first + k);
    const auto mine = [&](const NativeDraw &d) { return d.count && (d.target <= 4 || (d.target == 6 && !frame.env_override)); };
    const auto solid = [](const NativeDraw &d) { return d.blend == NB_OPAQUE && d.depth_write && d.depth_test; };
    const auto at = [&](size_t k) -> const NativeDraw & { return frame.draws[t_so_order[k]]; };
    bool changed = false;
    g_so_pics.fetch_add(1, std::memory_order_relaxed);
    for (size_t k = 0; bins_on && k < n;) {
        const NativeDraw &d0 = at(k);
        if (!mine(d0) || !solid(d0)) {
            k++;
            continue;
        }
        t_so_apos.clear();
        size_t j = k;
        for (; j < n; j++) {
            const NativeDraw &d = at(j);
            if (!mine(d)) continue;
            if (!solid(d) || memcmp(d.view, d0.view, sizeof d.view)) break;
            if (d.obj && d.obj <= frame.obj_bins.size() && d.cam && d.cam <= frame.cams.size()) t_so_apos.push_back((uint32_t)j);
        }
        k = j;
        if (t_so_apos.size() < 2) continue;
        t_so_keys.clear();
        for (uint32_t p : t_so_apos) {
            const NativeDraw &d = at(p);
            const NativeObjBin &bin = frame.obj_bins[d.obj - 1];
            const float *v = frame.cams[(size_t)d.cam - 1].v;
            float nearest = 3.0e38f;
            uint32_t guard = 0;
            for (uint32_t jb = bin.first; jb != UINT32_MAX && jb < frame.obj_jobs.size() && guard < (1u << 20); jb = frame.obj_jobs[jb].next, guard++) {
                const NativeObjJob &job = frame.obj_jobs[jb];
                if (!job.local || job.local > frame.locals.size()) continue;
                const float *L = frame.locals[job.local - 1].m;
                const float w = v[3] * L[12] + v[7] * L[13] + v[11] * L[14] + v[15];
                if (w > 0.0f && w < nearest) nearest = w;
            }
            t_so_keys.push_back({nearest, t_so_order[p], (uint8_t)(d.alpha_test ? 1 : 0)});
        }
        std::stable_sort(t_so_keys.begin(), t_so_keys.end(), [](const SoBinKey &a, const SoBinKey &b) { return a.test != b.test ? a.test < b.test : a.w < b.w; });
        uint64_t moved = 0;
        for (size_t q = 0; q < t_so_apos.size(); q++) {
            moved += t_so_order[t_so_apos[q]] != t_so_keys[q].draw;
            t_so_order[t_so_apos[q]] = t_so_keys[q].draw;
        }
        changed = changed || moved;
        g_so_moved.fetch_add(moved, std::memory_order_relaxed);
    }
    // the sky: the picture's first draws (a range of the frame's later draws, its pieces', starts with no sky: the depth before it is
    // not the cleared one where a draw of the picture wrote it)
    size_t k0 = 0;
    while (k0 < n && !mine(at(k0))) k0++;
    bool picture_start = true;
    for (size_t q = 0; q < first && picture_start; q++) picture_start = !(mine(frame.draws[q]) && frame.draws[q].depth_write);
    if (sky_on && k0 < n && picture_start) {
        const NativeDraw &v0 = at(k0);
        t_so_apos.clear();
        size_t k = k0;
        for (; k < n; k++) {
            const NativeDraw &d = at(k);
            if (!mine(d)) continue;
            if (d.depth_write || memcmp(d.view, v0.view, sizeof d.view) || d.rt >= 0 || d.obj || (d.flags & kSoftKinds)) break;
            t_so_apos.push_back((uint32_t)k);
        }
        size_t end = k, solids = 0;
        for (; end < n; end++) {
            const NativeDraw &d = at(end);
            if (!mine(d)) continue;
            if (!solid(d) || memcmp(d.view, v0.view, sizeof d.view)) break;
            solids++;
        }
        if (!t_so_apos.empty() && solids) {
            t_so_sky.reserve(t_so_apos.size());
            static thread_local std::vector<uint32_t> moved_order;
            moved_order.clear();
            moved_order.insert(moved_order.end(), t_so_order.begin(), t_so_order.begin() + (ptrdiff_t)k0);
            size_t a = 0;
            for (size_t q = k0; q < end; q++) {
                if (a < t_so_apos.size() && t_so_apos[a] == q) {
                    a++;
                    continue;
                }
                moved_order.push_back(t_so_order[q]);
            }
            for (uint32_t p : t_so_apos) {
                NativeDraw c = frame.draws[t_so_order[p]];
                c.depth_test = 1, c.depth_write = 0;
                c.cat_key[0] = c.cat_key[1] = 0;
                t_so_sky_from.push_back(t_so_order[p]);
                t_so_sky.push_back(c);
                moved_order.push_back((uint32_t)(frame.draws.size() + t_so_sky.size() - 1));
            }
            moved_order.insert(moved_order.end(), t_so_order.begin() + (ptrdiff_t)end, t_so_order.end());
            t_so_order.swap(moved_order);
            changed = true;
            g_so_sky_pics.fetch_add(1, std::memory_order_relaxed);
            g_so_sky_draws.fetch_add(t_so_apos.size(), std::memory_order_relaxed);
        }
    }
    static std::atomic<bool> told{false};
    if (!told.exchange(true))
        fprintf(g_hle_log, "native: C1 + C2 (2026-12-17): the sky after the world %s (HP2_SKYLAST=0 off), the bins near to far %s (HP2_BINFB=0 off)\n",
                sky_on ? "on" : "off", bins_on ? "on" : "off");
    return changed ? t_so_order.data() : in;
}

static void draw_target(const NativeFrame &frame, int target, int vw, int vh, size_t first = 0, size_t last = SIZE_MAX)
{
    // A piece of the frame's ("written once" above): into the piece's own command buffer, with the room in the merged draws'
    // buffers the piece was given, as a picture between would have it whichever picture it is drawn in (piece: a draw that moves
    // takes its matrix from a DrawData of its own, the picture's place is D[0]'s); else g.cmd and g's counters, as before
    const bool piece = t_rec.cmd != VK_NULL_HANDLE;
    const VkCommandBuffer cmd = piece ? t_rec.cmd : g.cmd;
    const bool soft_now = piece ? t_rec.soft_now : g_soft_now, soft_rvm = piece ? t_rec.soft_rvm : g_soft_rvm;
    const bool soft_live = piece ? t_rec.soft_live : g_soft_live_now;
    const int smoke_low = piece ? t_rec.smoke_low : g_smoke_low;
    uint32_t m_draws = piece ? t_rec.mc->draws : g.merge_draws, m_cmds = piece ? t_rec.mc->cmds : g.merge_cmds;
    const uint32_t m_draws_end = piece ? t_rec.mc->draws_end : g_own_draws_end, m_cmds_end = piece ? t_rec.mc->cmds_end : g_own_cmds_end;
    const bool between = g_between || piece;
    // S2 ("a run as one draw of the GPU's"): the room for the pulled runs' indices, the list their commands go on, and the state
    uint32_t p_out = piece ? t_rec.mc->out : g_pull_out;
    const uint32_t p_out_end = piece ? t_rec.mc->out_end : g_pull_out_end;
    std::vector<PullReg> *const p_regs = piece ? t_rec.pulls : &g_pull_regs;
    const bool pull_can = g_pull_now && p_regs && (piece || g_pull_open) && p_out < p_out_end;
    const VkBuffer pull_buf = pull_can ? pull_slot().out : VK_NULL_HANDLE;
    int ib_now = 0;                         // the index buffer bound now: 0 the strips' (g.vb), 1 the pulled runs', 2 the objects' lists
    struct PullSub {
        uint32_t count, out, base;          // a call: its indices, where they begin, its first draw's DrawData
    };
    static thread_local std::vector<MergeCmd> run_cmds;    // the run's commands as written (the buffer is the card's: not read back)
    static thread_local std::vector<PullSub> pull_subs;    // the pulled run's calls
    bool run_pull = false;                  // the run being drawn goes so
    VkPipeline run_twin = VK_NULL_HANDLE;
    const bool s1 = !piece && g_part_now;   // S1: this picture's calls counted (the measured one is written whole)
    uint32_t own_inst = UINT32_MAX;         // a piece's draw that moves, not in a run: its DrawData (its matrix for each picture)
    // the scene's catalog: the camera pass() gives the draws drawn now (cam_clip; 0: picture_clip), and is the catalog's set set 1
    const bool cat_pic = g_cat_pic && !piece;
    int pass_cam = 0;
    bool cat_bound = false;
    const bool in_samples = target == 1 && g.samples != VK_SAMPLE_COUNT_1_BIT;
    // HP2_PERFAB's odd frames: the old shaders, with the far plane's discard in all
    const int v = g.clip_far && g_ab != 1 ? 0 : 1;
    auto &pipes_at = in_samples ? g.pipeline_ms[v] : g.pipeline[v];
    auto &alpha_at = in_samples ? g.alpha_only_ms[v] : g.alpha_only[v];
    auto &pull_at = g.pull[in_samples ? 1 : 0][v];
    auto &pull_alpha_at = g.pull_alpha[in_samples ? 1 : 0][v];
    // the world's objects as index lists (obj_upload): a pass's pipeline's PULL twin (none: the pass is not drawn, and counted)
    auto obj_twin = [&](VkPipeline pl) -> VkPipeline {
        if (!pl) return VK_NULL_HANDLE;
        for (int at = 0; at < 2; at++) {
            for (int t = 0; t < 2; t++)
                if (alpha_at[at][t] == pl) return pull_alpha_at[at][t];
            for (int b = 0; b < NB_COUNT; b++)
                for (int i = 0; i < 2; i++)
                    for (int t = 0; t < 2; t++)
                        if (pipes_at[at][b][i][t] == pl) return pull_at[at][b][i][t];
        }
        return VK_NULL_HANDLE;
    };
    // a car's blended layer (kTieFlag): the pass's pipeline's twin with native.frag's GS_TIE, found by its handle or by the variable it
    // was asked for into (a run's pipeline may be the stand-in a bind has replaced since); none: the pipeline as it is
    const int tie_set = in_samples ? 1 : 0;
    auto tie_of = [&](VkPipeline pl, bool listed) -> VkPipeline {
        const VkPipeline *var = pl ? pipe_var(pl) : nullptr;
        VkPipeline twin = VK_NULL_HANDLE;
        for (int at = 0; at < 2 && pl && !twin; at++) {
            if (alpha_at[at][1] == pl || &alpha_at[at][1] == var) twin = g.tie_alpha[tie_set][v][at];
            else if (pull_alpha_at[at][1] == pl || &pull_alpha_at[at][1] == var) twin = g.tie_pull_alpha[tie_set][v][at];
            else
                for (int b = 0; b < NB_COUNT && !twin; b++)
                    if (pipes_at[at][b][0][1] == pl || &pipes_at[at][b][0][1] == var) twin = g.tie[tie_set][v][at][b];
                    else if (pull_at[at][b][0][1] == pl || &pull_at[at][b][0][1] == var) twin = g.tie_pull[tie_set][v][at][b];
        }
        if (!twin) {
            g_tie_missed.fetch_add(1, std::memory_order_relaxed);
            return pl;
        }
        g_tie_passes.fetch_add(1, std::memory_order_relaxed);
        if (listed) g_tie_listed.fetch_add(1, std::memory_order_relaxed);
        return twin;
    };
    VkViewport vp = {0, 0, (float)vw, (float)vh, 0, 1};
    VkRect2D sc = {{0, 0}, {(uint32_t)vw, (uint32_t)vh}};
    if (smoke_low && target != 1) {       // the mirror's smoke into the smoke's image: the target at 1 / 4 (rvm_draws)
        vp.width = (float)vw / (float)smoke_low, vp.height = (float)vh / (float)smoke_low;
        sc.extent = {(uint32_t)ceilf(vp.width), (uint32_t)ceilf(vp.height)};
    }
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);
    const VkBuffer both[2] = {g.vb, g.vb};
    const VkDeviceSize zeros[2] = {0, 0};
    vkCmdBindVertexBuffers(cmd, 0, 2, both, zeros);
    VkDeviceSize mid_off = 0;               // where the second binding starts: a draw's second copy of its vertices less its first
    vkCmdBindIndexBuffer(cmd, g.vb, frame.geo_indexed ? 0 : g.draw_idx_off, VK_INDEX_TYPE_UINT32);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 1, 1, &g.light_set, 0, nullptr);
    // the textures in one array: the scene's set 3, for all the draws here (set 0, a texture's own, is then bound for none of them)
    if (g.bindless) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 3, 1, &g.array_set, 0, nullptr);
    VkTex *road = frame.road_specular ? (VkTex *)frame.road_specular->vk : nullptr;
    VkTex *env_tex = frame.env_override ? (VkTex *)frame.env_override->vk : nullptr;
    const VkDescriptorSet env_set = env_tex ? env_tex->set : g.sphere_set;
    auto tex_mode = [](const NativeTexture &t) {
        return (t.repeat_s ? 1 : 0) | (t.repeat_t ? 2 : 0) | (t.mag_linear ? 4 : 0) | (t.min_linear ? 8 : 0) | (t.mip_linear ? 16 : 0) | (t.levels - 1) << 8;
    };
    // Particles: High: a sprite of the port's own that blends and writes no depth is drawn as a ball of smoke (native.frag, SOFT),
    // once this picture has its copy of the depth (soft_now). Its pipeline, null: drawn as it is
    auto soft_of = [&](const NativeDraw &d) -> VkPipeline {
        if (!((soft_now && target == 1) || (soft_rvm && target == 7)) || !(d.flags & kSoftKinds) || d.depth_write || d.blend == NB_OPAQUE ||
            d.blend >= NB_COUNT)
            return VK_NULL_HANDLE;
        if (smoke_low) return g.smoke_pipeline[d.blend == NB_ADD][d.depth_test ? 1 : 0];      // (the run has only these two blends)
        return g.soft_pipeline[in_samples ? 1 : 0][d.blend][d.depth_test ? 1 : 0];
    };
    // what is bound already: the passes of a strip go between a few pipelines and sets, and binding again what is there costs the GPU's front end
    VkPipeline bound_pipeline = VK_NULL_HANDLE;
    VkDescriptorSet bound_set = VK_NULL_HANDLE;
    // C0 of work/android/mobile_render_research.md (2026-12-16): the soft sprites' set bound again only when it is another, and the
    // push constants pushed again only when their bytes differ from the last push of this loop (the same layout's, which binding a
    // pipeline or a set of it leaves in place). HP2_PUSHSAME=0: every call as before
    static const bool push_every = getenv("HP2_PUSHSAME") && atoi(getenv("HP2_PUSHSAME")) == 0;
    const VkDescriptorSet *bound_soft = nullptr;
    alignas(16) unsigned char last_push[sizeof(Push)];
    bool pushed = false;
    // the window of textures (g_texwin): what this command buffer's window holds as given so far, and the run's being made
    VkDescriptorSet cur_win[kWin] = {}, run_win[kWin] = {};
    uint32_t cur_n = 0, run_win_n = 0;
    // a texture's place in the window: where it is, else the next place (the window begins again when full)
    auto win_place = [&](VkDescriptorSet s) -> uint32_t {
        for (uint32_t i = 0; i < cur_n; i++)
            if (cur_win[i] == s) return i;
        if (cur_n >= kWin) cur_n = 0;
        cur_win[cur_n] = s;
        vk_d3d11_cmd_window(cmd, cur_n, &cur_win[cur_n], 1);
        return cur_n++;
    };
    // the run's textures as the window's first places (their DrawData::tex)
    auto win_run = [&] {
        if (!run_win_n) return;
        if (cur_n >= run_win_n && !memcmp(cur_win, run_win, sizeof(VkDescriptorSet) * run_win_n)) return;
        memcpy(cur_win, run_win, sizeof(VkDescriptorSet) * run_win_n);
        cur_n = run_win_n;
        vk_d3d11_cmd_window(cmd, 0, run_win, run_win_n);
    };
    // A pass's tex_mode as native.frag takes it, and its set: the texture's, or its exact one for the GS's sampling by the card's
    // sampler (pass, and a run's draws with the textures in one array: draw_target's runs)
    // the pages (g_texarr): the layer of the texture pick gave last, the draw's own in the window's place (native.frag's TEXWIN)
    uint32_t pick_layer = 0;
    auto pick = [&](const NativeDraw &d, int which, bool textured, VkDescriptorSet &set) -> int {
        // the pictures of this renderer: clamped and linear, as TEX1's 0xe0 has it at level 0
        int mode = which == 2 && env_tex ? frame.env_mode | 64
                   : which == 2 || d.rt >= 0 || !d.tex ? 4 | 8 : which == 1 ? frame.road_mode : d.tex_mode;
        // the mirror's picture on a car's own mirror glass: native.frag's sample_glass (native.cpp, mirror_glass_now)
        if (which == 0 && d.rt == NATIVE_RT_MIRROR && (d.tex_mode & 128)) mode |= 128;
        if (which == 0 && d.q_one) mode |= kTexQOne;
        // what VU1 transforms, the world, whatever filter the game gave the texture; the setting's filter leaves the 2D and the envmap views
        // to the GS's sampling. HP2_AFOLD: only the textures the game filters linear, as it was; HP2_AFFLIP: that and this by turns of
        // 120 frames, for two pictures of one place
        static const bool af_old = getenv("HP2_AFOLD") != nullptr, af_flip = getenv("HP2_AFFLIP") != nullptr;
        const bool af_every = af_flip ? (g.frame / 120 & 1) != 0 : !af_old;
        if (which == 0 && d.tex && d.rt < 0 && (d.tex_upscaled || (g.smooth && (af_every || d.tex_min_linear) && d.snap_x != 0 && target < 8))) mode |= 32;
        if ((mode & 32) && own_af_on()) mode |= kTexOwnAf | own_af_bits();
        // the texture's size where it is known, a power of two each way: native.frag's tex_size reads it instead of asking the image
        {
            const VkTex *st = which == 0 && d.rt < 0 && d.tex ? (const VkTex *)d.tex->vk : which == 1 ? road : nullptr;
            auto log2_of = [](int n) { int l = 0; while ((1 << l) < n) l++; return (1 << l) == n && l < 16 ? l : -1; };
            const int lw = st ? log2_of(st->w) : -1, lh = st ? log2_of(st->h) : -1;
            if (lw >= 0 && lh >= 0) mode |= 0x1000000 | lw << 16 | lh << 20;
            // The GS's sampling by the card's sampler (native.frag's sample_card; the user's choice of 2026-12-02, to bring the UHD 630
            // to 60 frames at his settings): what the card's filter (32) does not take, the 2D, the road's gloss, the envmap views, with
            // the texture's exact sampler. One fetch where the GS's way did up to eight with integer sums (work/gpubench: 1.0-2.9 ms a
            // layer of the picture to 0.56 on the UHD 630), a byte off here and there (the card's own fractions in the filter). Only a
            // texture of known size (a power of two: REPEAT is the GS's mask) and not the sphere map (its texels go to 5 bits first).
            // HP2_NATIVEEXACT or HP2_CARDSAMPLE=0: the GS's way, every byte as the GS.
            static const bool card_off = getenv("HP2_NATIVEEXACT") != nullptr || (getenv("HP2_CARDSAMPLE") && atoi(getenv("HP2_CARDSAMPLE")) == 0);
            if (!card_off && textured && st && st->exact_set && (mode & 0x1000000) && !(mode & (32 | 128 | 0x8000)) && which != 2) {
                mode |= 0x2000000;
                set = st->exact_set;
            }
        }
        {
            const VkTex *lt = which == 0 ? (d.rt < 0 && d.tex ? (const VkTex *)d.tex->vk : nullptr) : which == 1 ? road : env_tex;
            pick_layer = lt && lt->page && set && (set == lt->set || set == lt->exact_set) ? lt->layer : 0;
        }
        return mode;
    };
    // merged_cmds not 0: d is the first of a run of draws, and the run's commands are merged_cmds of g.cmds_buf from merged_from
    // (stage B) a bin's first pass with its second texture in it: the constants' bit, the texture's place, its way of sampling (pass)
    uint32_t op_flags = 0;
    int op_slot = 0, op_word = 0;
    bool obj_ind = false;                   // the world's objects by the card: the run's commands are native_objects.comp's (g_obj_cmd)
    uint32_t obj_gpu = UINT32_MAX;          // and the bin's count's place (obj_draw)
    auto pass = [&](const NativeDraw &d, int which, VkDescriptorSet set, VkPipeline pipeline, float factor, bool textured, uint32_t merged_cmds = 0,
                    uint32_t merged_from = 0) {
        // the world's objects as index lists: the bin's parts' commands, drawn by the pipeline's PULL twin
        const bool obj_listed = obj_ind && g_obj_lists && merged_cmds;
        const VkPipeline asked = pipeline;  // (the pass's own, for what it is: the smoke's count's kinds)
        if (obj_listed) {
            pipeline = obj_twin(pipeline);
            if (!pipeline) {
                g_obj_no_twin++;
                return;
            }
        }
        Push p;
        const bool own = !merged_cmds && own_inst != UINT32_MAX;
        const uint32_t inst = own ? own_inst : 0;
        // 2: a run's draws each have their own texture in their DrawData (the textures in one array; the first pass only, whose
        // texture is the draw's: the road's and the sphere map's are the run's one)
        p.merged = (merged_cmds || own ? 1 : 0) | (merged_cmds && (g.bindless || g_texwin) && which == 0 ? 2 : 0);
        // S2: the run as one draw of the card's for up to g_pull_most of its draws; native.vert's PULL takes the vertex's place in
        // an index's low bits, the draw's number in the call above them
        const bool pulled = merged_cmds && run_pull;
        if (pulled) p.merged |= 4 | (int)g_pull_bits << 8;
        if (obj_listed) p.merged |= 4 | (int)g_obj_bits << 8;
        if (pass_cam) cam_clip(p.clip, frame, pass_cam, d.snap_x != 0.0f);
        else picture_clip(p.clip, d);
        p.scroll[0] = which == 2 ? 0 : d.scroll_s;
        p.scroll[1] = which == 2 ? 0 : d.scroll_t;
        if (!p.merged && which != 2 && g_between && g_pic_f < 1.0f && scroll_moves(d, target))     // (scroll_moves)
            p.scroll[0] -= (1.0f - g_pic_f) * d.scroll_ds, p.scroll[1] -= (1.0f - g_pic_f) * d.scroll_dt;
        p.alpha_test = d.alpha_test ? 1.0f : 0.0f;
        p.blend_alpha = factor;
        p.textured = textured ? 1.0f : 0.0f;
        p.light = d.light;
        p.flags = d.flags;
        if (op_flags && which == 0) p.flags |= (int)op_flags;
        // a sprite drawn as a ball (soft_of): the vertex shader tests it at the ball's front, and the depth's copy is its third set
        const bool soft = ((soft_now && target == 1) || (soft_rvm && target == 7)) && (d.flags & kSoftKinds) && pipeline == soft_of(d);
        if (soft) p.flags |= kSoftFlag;
        if (soft && target == 1 && g_cfg.particles == 2 && !d.alpha_test &&
            (d.blend == NB_ALPHA || d.blend == NB_ADD || d.blend == NB_SUB) && (d.flags & kSoft2dFlag) && !(d.flags & kParticleFlag) &&
            (smoke_low || (&d >= frame.draws.data() && &d < frame.draws.data() + frame.draws.size() && (int64_t)(&d - frame.draws.data()) > g_ad_last)))
            p.flags |= kSoftDropFlag;
        // the line's smoke (parts_frame): a run of the soft sprites in the picture's pass is a part of its own
        // (not in a written-once piece: its commands are another buffer's, maybe recorded on another core, and g.cmd is the frame's)
        if (!piece && target == 1 && (g_part_cur == GP_DRAWS || g_part_cur == GP_SMOKE) && soft != (g_part_cur == GP_SMOKE)) part_mark(soft ? GP_SMOKE : GP_DRAWS);
        if (!piece && target == 1 && g_smoke_pool && g_part_now) {
            int kind = -1;
            if (g_part_cur == GP_DRAWS || g_part_cur == GP_SMOKE) {
                // (the alpha-only passes by their pipeline: factor -2 is also every opaque draw's first pass)
                kind = soft ? PK_SMOKE : asked == alpha_at[d.alpha_test ? 1 : 0][d.depth_test] ? PK_ALPHA : which == 1 ? PK_ROAD : which == 2 ? PK_SPHERE : d.alpha_test ? PK_ATEST
                       : d.blend == NB_OPAQUE ? PK_OPAQUE : PK_BLEND;
                if (d.car) kind |= PK_CAR;
            }
            smoke_query(kind);
        }
        // and the mirror's (the working build, 2026-12-02): its smoke, flat or soft, a part of its own
        if (!piece && target == 7 && (g_part_cur == GP_MIRROR || g_part_cur == GP_MIRROR_SMOKE)) {
            const bool smoke = (d.flags & kSoftKinds) && !d.depth_write && d.blend != NB_OPAQUE;
            if (smoke != (g_part_cur == GP_MIRROR_SMOKE)) part_mark(smoke ? GP_MIRROR_SMOKE : GP_MIRROR);
        }
        p.pass = which;
        p.tfx = which == 0 ? d.tfx : 0;
        p.lod_l = which == 0 ? (float)d.lod_l : 0.0f;
        p.bits16 = target >= 8 && target <= 13;
        p.snap[0] = d.snap_x;
        p.snap[1] = d.snap_y;
        p.between = env_own(target) ? 1.0f : piece ? -1.0f : g_pic_f;     // (the mirror once a frame: the frame's own, g_env_own)
        p.tex_mode = pick(d, which, textured, set);
        if (g.bindless) p.bits16 |= (int)slot_of(set) << 1;     // the texture's place in the array, above the bit of 16 bits
        else if (g_texwin) {                                    // or in the window: a run's first pass, its own; else this one's
            if (p.merged & 2) win_run();
            else if (set) p.bits16 |= (int)(win_place(set) | pick_layer << 4) << 1;
        }
        // (stage B) the second texture's place where a run's first pass has its own texture's (native.vert reads that from the run's
        // DrawData, u.merged 2), and its tex_mode and kind as lod_l's bits (the same: a run's L is its DrawData's)
        if (op_flags && which == 0) {
            p.bits16 = (p.bits16 & 1) | op_slot << 1;
            memcpy(&p.lod_l, &op_word, sizeof op_word);
        }
        {
            VkPipeline use = pulled ? run_twin : pipeline;
            if (d.flags & kTieFlag) use = tie_of(use, pulled || obj_listed);      // (a car's blended layer: the GS's depth test)
            pipeline = variant_of(use, p);
        }
        if (s1) {                           // S1: the calls, the card's draws, the binds
            g_s1_binds += pipeline != bound_pipeline;
            const uint64_t n = pulled ? pull_subs.size() : merged_cmds ? 1 : d.ranges ? d.ranges : 1;
            g_s1_calls += n;
            g_s1_gpu += merged_cmds && !pulled ? merged_cmds : n;
            if (pulled) g_s1_pull_calls += n;
            else if (merged_cmds) g_s1_ind_calls++, g_s1_ind_cmds += merged_cmds;
        }
        if (g_merge_stat && target == 1) {
            g_ms.passes++;
            g_ms.pipelines += pipeline != bound_pipeline;
            g_ms.sets += set != bound_set;
            g_ms.calls += merged_cmds ? 1 : d.ranges ? d.ranges : 1;
        }
        if (pipeline != bound_pipeline) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        if (set != bound_set && !g.bindless && !g_texwin) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &set, 0, nullptr);
            bound_soft = nullptr;           // (C0: as if the sets above it were gone)
        }
        bound_pipeline = pipeline;
        bound_set = set;
        if (soft) {
            const VkDescriptorSet *ss = target == 7 ? &g.rvm_soft_set : soft_live ? &g.soft_live_set : &g.soft_set;
            if (push_every || ss != bound_soft) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.soft_layout, 2, 1, ss, 0, nullptr);
            bound_soft = ss;
        }
        if (push_every || !pushed || memcmp(last_push, &p, sizeof p) != 0) {
            vkCmdPushConstants(cmd, g.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
            memcpy(last_push, &p, sizeof p);
            pushed = true;
        }
        const VkDeviceSize mid_want = between && d.mid_verts && !merged_cmds && !d.ranges && !d.indexed
                                          ? (VkDeviceSize)(d.mid_first - d.first) * sizeof(NativeVertex) : 0;
        if (mid_want != mid_off) {
            vkCmdBindVertexBuffers(cmd, 1, 1, &g.vb, &mid_want);
            mid_off = mid_want;
        }
        if (ib_now && !pulled && !obj_listed) {     // (S2, the objects' lists: the strips' indices again)
            vkCmdBindIndexBuffer(cmd, g.vb, frame.geo_indexed ? 0 : g.draw_idx_off, VK_INDEX_TYPE_UINT32);
            ib_now = 0;
        }
        if (obj_listed) {
            if (ib_now != 2) vkCmdBindIndexBuffer(cmd, g_obj_idx, 0, VK_INDEX_TYPE_UINT32);
            ib_now = 2;
            g_obj_calls++;
            draw_cmds(cmd, g_obj_cmd, (VkDeviceSize)merged_from * sizeof(MergeCmd), merged_cmds, true);
        } else if (obj_ind && merged_cmds) {
            obj_draw(cmd, merged_from, merged_cmds, obj_gpu);
        } else if (pulled) {
            if (ib_now != 1) vkCmdBindIndexBuffer(cmd, pull_buf, 0, VK_INDEX_TYPE_UINT32);
            ib_now = 1;
            for (const PullSub &s : pull_subs) vkCmdDrawIndexed(cmd, s.count, 1, s.out, 0, s.base);
        } else if (merged_cmds && frame.geo_indexed && d.ranges) {
            draw_cmds(cmd, g.cmds_buf, (VkDeviceSize)merged_from * sizeof(MergeCmd), merged_cmds, true);
        } else if (merged_cmds) {
            draw_cmds(cmd, g.cmds_buf, (VkDeviceSize)merged_from * sizeof(MergeCmd), merged_cmds, false);
        } else if (d.ranges) {
            // the strips' vertices where they lie in the buffer: the same triangles in the same order as their indices gave
            const NativeRange *r = frame.ranges.data() + d.first;
            if (frame.geo_indexed)
                for (uint32_t i = 0; i < d.ranges; i++) vkCmdDrawIndexed(cmd, r[i].count, 1, r[i].first, 0, inst);
            else
                for (uint32_t i = 0; i < d.ranges; i++) vkCmdDraw(cmd, r[i].count, 1, r[i].first, inst);
        } else if (d.indexed) {
            vkCmdDrawIndexed(cmd, d.count, 1, d.first, 0, inst);
        } else {
            vkCmdDraw(cmd, d.count, 1, g.draw_dyn_first + d.first, inst);
        }
    };
    // The draws merged (RunKey, above draw_target)
    RunKey run_key;
    const NativeDraw *run_first = nullptr;
    uint32_t run_from = 0;
    const bool merging = g.can_merge && !(g_dp_now && target == 1);
    static const int off = getenv("HP2_NATIVEOFF") ? atoi(getenv("HP2_NATIVEOFF")) : 0;     // 1 road, 2 sphere map
    // A draw's passes, in the game's order. merged_cmds not 0: d is the first of a run (RunKey), and each pass is drawn for the whole
    // run before the next (multi_merge below).
    auto draw_passes = [&](const NativeDraw &d, VkDescriptorSet set, VkPipeline main_pipeline, float factor, bool textured,
                           uint32_t merged_cmds, uint32_t merged_from) {
        const bool has_road = d.light >= 0 && (d.flags & 0x40) && road && !(off & 1);
        const bool has_sphere = d.light >= 0 && (d.flags & 0x100) && (g.sphere_ready || env_tex) && !(off & 2);
        const bool gloss = (d.flags & 4) != 0;
        auto &pipes = pipes_at[d.alpha_test ? 1 : 0];
        auto &alpha_pipes = alpha_at[d.alpha_test ? 1 : 0];
        const bool rvm_soft = target == 7 && main_pipeline == soft_of(d) && main_pipeline != VK_NULL_HANDLE;
        VkPipeline dest_pipeline = pipes[NB_DEST][0][d.depth_test];
        const uint32_t mc = merged_cmds, mf = merged_from;
        // Stage B (2026-12-15): a bin of the card's objects, opaque, with the road's shine alone or a gloss body's sphere map alone, its
        // strips with no seam: one pass. The second texture is read in the first as its pass read it (pick: its mode, its set; native.frag's
        // op_sample), and its two adds of Cs Ad + Cd made there, each rounded to the frame's byte (HDR's half floats: none). The frame's
        // alpha is the first pass's As, which they read as Ad, and stays it. Kept in their passes: a seam's bin (native.cpp, kSeamFlag), the
        // mirror (its quad reads the alpha) and the reflection's faces (16 bits), the alpha test, a blend, the soft sprites, the shadows'
        // debug colours, a showroom's own map, chrome (the cheat, Photo Mode's), and both shines in one strip.
        if (obj_ind && (has_road || has_sphere) && onepass_on()) {
            const bool road_ok = has_road && !has_sphere;
            bool sphere_ok = has_sphere && !has_road && gloss && !env_tex && !frame.chrome;
#ifdef HP2_DEBUGCAM
            sphere_ok = sphere_ok && !frame.photo_chrome;
#endif
            // (stage B's end) the mirror (7) and the reflection's faces (8-13) too: 0x08000000 in the word, the mirror's alpha
            const bool view_ok = target < 7 || (target <= 13 && onepass_views_on());
            const bool plain = g.bindless && d.blend == NB_OPAQUE && !d.alpha_test && view_ok &&
                               main_pipeline == pipes[NB_OPAQUE][d.depth_write][d.depth_test] && !(d.flags & (0x100000u | 0x200000u));
            int word = 0, slot2 = 0;
            if (plain && !(d.flags & kSeamFlag) && (road_ok || sphere_ok)) {
                VkDescriptorSet s2 = road_ok ? road->set : env_set;
                const int mode2 = pick(d, road_ok ? 1 : 2, true, s2);
                if (!(mode2 & 0x78000000)) {
                    word = 0x40000000 | (sphere_ok ? 0x20000000 : 0) | (g.hdr ? 0x10000000 : 0) | (target == 7 ? 0x08000000 : 0) | mode2;
                    slot2 = (int)slot_of(s2);
                }
            }
            if (!piece) {
                if (word) {
                    g_op_one++;
                    if (target == 7) g_op_one_mirror++;
                    else if (target >= 8) g_op_one_faces++;
                } else if (d.flags & kSeamFlag) {
                    g_op_seam++;
                } else {
                    g_op_kept++;
                    if (has_road && has_sphere) g_op_k_both++;
                    else if (d.alpha_test) g_op_k_test++;
                    else if (d.blend != NB_OPAQUE) g_op_k_blend++;
                    else if (!view_ok) g_op_k_view++;
                    else if (has_sphere && !gloss) g_op_k_nogloss++;
                    else if (has_sphere && !sphere_ok) g_op_k_chrome++;
                    else g_op_k_other++;
                }
            }
            if (word) {
                op_flags = kOnePassFlag, op_slot = slot2, op_word = word;
                pass(d, 0, set, main_pipeline, factor, textured, mc, mf);
                op_flags = 0;
                return;
            }
        }
        pass(d, 0, set, main_pipeline, factor, textured, mc, mf);
        if (d.blend == NB_DEST) pass(d, 0, set, main_pipeline, factor, textured, mc, mf);
        // Bloom's half floats: a subtracting draw stops at black, as on the GS (sub_floor); not in the smoke's own image
        if (d.blend == NB_SUB && g.hdr && !smoke_low && g_sub_floor) {
            const VkPipeline floor_pipe = (in_samples ? g.sub_floor_ms : g.sub_floor)[v][d.alpha_test ? 1 : 0];
            if (floor_pipe) pass(d, 0, set, floor_pipe, 0.0f, textured, mc, mf);
        }
        // A blend's alpha is its factor here, on the GS it is As. As matters if a later pass or the mirror's quad reads it.
        bool alpha_read = (target == 7 && !rvm_soft) || has_road || (has_sphere && gloss);
        if (d.blend != NB_OPAQUE && d.blend != NB_KEEP && d.blend != NB_LERP_DEST && alpha_read)
            pass(d, 0, set, alpha_pipes[d.depth_test], -2.0f, textured, mc, mf);
        // VU1's second kick (0x320): the falloff with Cs Ad + Cd, FIX unused
        if (has_road) {
            pass(d, 1, road->set, dest_pipeline, -3.0f, true, mc, mf);
            pass(d, 1, road->set, dest_pipeline, -3.0f, true, mc, mf);
            if (target == 7 || (has_sphere && gloss)) pass(d, 1, road->set, alpha_pipes[d.depth_test], -2.0f, true, mc, mf);
        }
        // the third (0x318, 0x31c with a gloss map): the sphere map, Cs As + Cd or Cs Ad + Cd
        // In the frontend (eDisplayFrame's header for 0x318 and 0x31c alike, 0x10af58 and 0x10b040) both are ALPHA 0x48, Cs As + Cd:
        // a body's reflection there goes by the material's strength and the map's alpha, not by the gloss the first pass left
        if (has_sphere) {
#ifdef HP2_DEBUGCAM
            // Photo Mode's own Chrome Cars (photomode.cpp): the race's reflection by the gloss as always (it keeps the frame's alpha,
            // the gloss), then the map over that at 55 %, with NB_ALPHA and the factor itself: Cs f + Cd (1 - f). The paint shows
            // through, tinting the chrome, where the cheat's ALPHA puts the map alone (the user, 2026-12-02). Last, as it writes f
            // into the frame's alpha.
            if (gloss && !env_tex && frame.photo_chrome && !frame.chrome) {
                pass(d, 2, env_set, dest_pipeline, -3.0f, true, mc, mf);
                pass(d, 2, env_set, dest_pipeline, -3.0f, true, mc, mf);
                pass(d, 2, env_set, pipes[NB_ALPHA][0][d.depth_test], 0.55f, true, mc, mf);
            } else
#endif
            if (gloss && !env_tex && frame.chrome) {
                // the Chrome Cars cheat: ALPHA (0 - 0) Ad + Cs, the map as it is over the paint (NativeFrame::chrome)
                pass(d, 2, env_set, pipes[NB_OPAQUE][0][d.depth_test], -2.0f, true, mc, mf);
            } else if (gloss && !env_tex) {
                pass(d, 2, env_set, dest_pipeline, -3.0f, true, mc, mf);
                pass(d, 2, env_set, dest_pipeline, -3.0f, true, mc, mf);
            } else {
                pass(d, 2, env_set, pipes[NB_ADD][0][d.depth_test], -1.0f, true, mc, mf);
            }
            if (target == 7) pass(d, 2, env_set, alpha_pipes[d.depth_test], -2.0f, true, mc, mf);
        }
    };
    // Runs of draws of more passes (the road's shine, the sphere map): each pass for the whole run, then the next. Only draws that
    // write and test the depth and blend nothing: a later draw in front hides an earlier one's later passes by the depth test, as it
    // hid them drawn draw by draw; only two draws on one plane could differ. On D3D11 by default, where each call costs the driver
    // (Intel: ~2.4 us a call); HP2_MULTIMERGE=0 off, =1 on also on Vulkan.
    static const bool multi_merge = getenv("HP2_MULTIMERGE") ? atoi(getenv("HP2_MULTIMERGE")) != 0 : native_vk_d3d11();
    // S2: does the run so far go as one draw of the card's (for each g_pull_most of its draws)? A run of one pass, of the strips'
    // indices, with a twin of its pipeline (g.pull), of kPullLeast draws or more, and room for its indices. Then each of its commands
    // becomes a job of the point's pass (instances 2 + the draw's number in its call, its indices' place for its vertex offset),
    // the commands go on the point's list, and its calls into pull_subs.
    auto pull_plan = [&]() -> bool {
        // (2026-12-16, the phone) a catalog's run too where the device has no multi-draw: there its commands would be a call each
        const bool cat_run = run_key.cat && !g.multi_draw;
        if (!pull_can || (run_key.cat && !cat_run) || !run_key.by_indices || run_key.passes || run_cmds.empty() ||
            run_cmds.size() != m_cmds - run_from) return false;
        const NativeDraw &d = *run_first;
        if (d.blend == NB_SUB && g.hdr && !smoke_low && g_sub_floor) return false;     // (its floor is a second pass: draw_passes)
        const int at = d.alpha_test ? 1 : 0;
        if (run_key.pipeline != pipes_at[at][d.blend][d.depth_write][d.depth_test]) return false;     // (the soft sprites': no twin)
        run_twin = pull_at[at][d.blend][d.depth_write][d.depth_test];
        if (cat_run) {
            // The records of a catalog's run are where the catalog put them, not one after another: a call takes the commands, in their
            // order, while their records lie within g_pull_most of each other, its first instance the lowest of them (native.vert's
            // PULL adds a command's place above it from its index's top bits). The catalog's set has the vertices at binding 2
            // (obj_cat_bind). Worth it only where the calls come to half the commands or fewer.
            if (!run_twin || run_cmds.size() < kPullLeast || !g.cat_set || !g.vb_dev) return false;
            uint64_t total = 0;
            for (const MergeCmd &c : run_cmds) total += c.count;
            if (total > p_out_end - p_out) {
                if (!piece) {
                    PullSlot &ps = pull_slot();
                    ps.out_want = std::max(ps.out_want, std::min(ps.out_cap * 2, kPullOutMost));
                }
                if (s1) g_s1_pull_short++;
                return false;
            }
            static thread_local std::vector<std::pair<uint32_t, uint32_t>> cuts;   // a call's first command, its lowest record
            cuts.clear();
            uint32_t lo = run_cmds[0].e, hi = lo;
            cuts.push_back({0, lo});
            for (uint32_t k = 1; k < (uint32_t)run_cmds.size(); k++) {
                const uint32_t e = run_cmds[k].e, nlo = std::min(lo, e), nhi = std::max(hi, e);
                if (nhi - nlo >= g_pull_most) {
                    cuts.back().second = lo;
                    cuts.push_back({k, e});
                    lo = hi = e;
                } else {
                    lo = nlo, hi = nhi;
                }
            }
            cuts.back().second = lo;
            if (cuts.size() * 2 > run_cmds.size()) return false;
            MergeCmd *out = (MergeCmd *)g.cmds_map + run_from;
            pull_subs.clear();
            for (size_t j = 0; j < cuts.size(); j++) {
                const uint32_t k0 = cuts[j].first, k1 = j + 1 < cuts.size() ? cuts[j + 1].first : (uint32_t)run_cmds.size();
                PullSub cur = {0, p_out, cuts[j].second};
                for (uint32_t k = k0; k < k1; k++) {
                    const MergeCmd &c = run_cmds[k];
                    out[k] = {c.count, 2 + (c.e - cur.base), c.first, p_out, c.e};
                    p_out += c.count;
                    cur.count += c.count;
                }
                pull_subs.push_back(cur);
            }
            p_regs->push_back({run_from, m_cmds - run_from});
            if (s1) g_s1_pull_runs++, g_s1_pull_draws += run_cmds.size(), g_s1_pull_idx += total;
            g_cat_pulled++;
            return true;
        }
        const uint32_t base = run_cmds.front().e, draws = run_cmds.back().e - base + 1;
        if (!run_twin || draws < kPullLeast) return false;
        uint64_t total = 0;
        for (const MergeCmd &c : run_cmds) total += c.count;
        if (total > p_out_end - p_out) {
            if (!piece) {                   // (a piece's room is seg_room's, which asks for more itself)
                PullSlot &ps = pull_slot();
                ps.out_want = std::max(ps.out_want, std::min(ps.out_cap * 2, kPullOutMost));
            }
            if (s1) g_s1_pull_short++;
            return false;
        }
        const uint32_t calls = (draws + g_pull_most - 1) / g_pull_most, per = (draws + calls - 1) / calls;
        MergeCmd *out = (MergeCmd *)g.cmds_map + run_from;
        pull_subs.clear();
        PullSub cur = {0, p_out, base};
        for (size_t k = 0; k < run_cmds.size(); k++) {
            const MergeCmd &c = run_cmds[k];
            if (c.e - cur.base >= per) {    // the next call's first draw
                pull_subs.push_back(cur);
                cur = {0, p_out, c.e};
            }
            out[k] = {c.count, 2 + (c.e - cur.base), c.first, p_out, c.e};
            p_out += c.count;
            cur.count += c.count;
        }
        pull_subs.push_back(cur);
        p_regs->push_back({run_from, m_cmds - run_from});
        if (s1) g_s1_pull_runs++, g_s1_pull_draws += draws, g_s1_pull_idx += total;
        return true;
    };
    auto flush_run = [&] {
        if (!run_first) return;
        if (m_cmds > run_from) {
            run_pull = pull_plan();
            if ((run_key.cat != 0) != cat_bound) {     // (the catalog's records, or the picture's own DrawData)
                cat_bound = run_key.cat != 0;
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 1, 1, cat_bound ? &g.cat_set : &g.light_set, 0, nullptr);
            }
            pass_cam = run_key.cam;
            draw_passes(*run_first, run_key.set, run_key.pipeline, run_key.factor, run_key.textured != 0, m_cmds - run_from, run_from);
            pass_cam = 0;
            run_pull = false;
            if (run_key.cat) g_cat_runs++;
        }
        run_first = nullptr;
    };
    if (last > frame.draws.size()) last = frame.draws.size();
    float last_view[4] = {-1, -1, -1, -1};
    // build 4: the world's opaque records near to far (front_back_order); null: the game's order
    static thread_local std::vector<uint32_t> fb_order;
    const uint32_t *order = cat_pic && (target == 1 || target == 7 || (target >= 8 && target <= 13 && fb_more_on())) && front_back_on() && last > first + 1 &&
                                    front_back_order(frame, target, first, last, fb_order)
                                ? fb_order.data()
                                : nullptr;
    if (!smoke_low) order = scene_order(frame, target, first, last, order);     // (C1 + C2: the sky after the world, the bins near to far)
    bool last_sky = false;
    for (size_t oi = first; oi < last; oi++) {
        const size_t i = order ? order[oi - first] : oi;
        const NativeDraw &d = so_draw_at(frame, i);     // (past the frame's draws: scene_order's copies of the sky)
        const bool nr_sky = i >= frame.draws.size();
        own_inst = UINT32_MAX;
        // the players' views and the 2D layer share a picture and go in the game's order
        // Target 6 in the frontend is the car a second time, half a line off, which the GS averages with the first (eAttachBlendTargets):
        // its antialiasing. Here the first is the picture, and the second would only be drawn over it.
        bool mine = target == 1 ? d.target <= 4 || (d.target == 6 && !frame.env_override) : d.target == target;
        if (!d.count || !mine) continue;
        if (g_dp_now && target == 1) {
            static uint32_t since;
            const uint32_t kind = d.blend != NB_OPAQUE ? DP_BLEND : d.alpha_test ? DP_TEST : DP_OPAQUE;
            if (g_dp_n == 0 || g_dp_fresh || ++since >= 16 || g_dp_seg[g_dp_n - 1].kind != kind) {
                since = 0;
                g_dp_fresh = false;
                dp_mark((uint32_t)so_draw_from(frame, i), kind, 0, true);
            }
            DpSeg &s = g_dp_seg[g_dp_n - 1];
            s.draws++;
            s.vertices += d.count;
            s.sphere += (d.flags & 0x100) != 0;
            s.road += (d.flags & 0x40) != 0;
            s.alpha += d.alpha_test;
            s.blended += d.blend != NB_OPAQUE;
            s.big += d.count > 3000;
        }
        if (target == 1 && (memcmp(d.view, last_view, sizeof last_view) || nr_sky != last_sky)) {
            flush_run();                    // the run so far is the last view's
            memcpy(last_view, d.view, sizeof last_view);
            last_sky = nr_sky;
            float ox, sx, sy;
            active_region(frame, ox, sx, sy);
            VkViewport dv = {ox + d.view[0] * sx, d.view[1] * sy, d.view[2] * sx, d.view[3] * sy, 0, 1};
            if (nr_sky) dv.maxDepth = 0.0f;     // (the sky after the world: at the depth as cleared, drawn only where it still is)
            if (smoke_low) {              // the smoke's image: the view at 1 / 2 or 1 / 4
                const float k = 1.0f / (float)smoke_low;
                dv.x *= k, dv.y *= k, dv.width *= k, dv.height *= k;
            }
            VkRect2D ds = {{(int32_t)dv.x, (int32_t)dv.y}, {(uint32_t)dv.width, (uint32_t)dv.height}};
            vkCmdSetViewport(cmd, 0, 1, &dv);
            vkCmdSetScissor(cmd, 0, 1, &ds);
        }
        VkTex *t = d.tex ? (VkTex *)d.tex->vk : nullptr;
        if (d.tex && !t) continue;                          // not in the GPU yet
        if (d.rt == NATIVE_RT_MIRROR && !g.rvm_ready) continue;
        if (d.rt == NATIVE_RT_PREVIOUS && !g.prev_ready) continue;
        // textured = 0 does not read the set, but one must be bound
        VkDescriptorSet set = d.rt == NATIVE_RT_MIRROR ? g.rvm_set : d.rt == NATIVE_RT_PREVIOUS ? g.prev_set : t ? t->set : g.sphere_set;
        float factor = d.blend == NB_OPAQUE ? -2.0f : d.blend == NB_KEEP ? -4.0f : d.blend == NB_DEST || d.blend == NB_LERP_DEST ? -3.0f : d.blend_fix;
        bool textured = d.tex != nullptr || d.rt >= 0;
        bool has_road = d.light >= 0 && (d.flags & 0x40) && road && !(off & 1);
        bool has_sphere = d.light >= 0 && (d.flags & 0x100) && (g.sphere_ready || env_tex) && !(off & 2);
        bool gloss = (d.flags & 4) != 0;
        auto &pipes = pipes_at[d.alpha_test ? 1 : 0];
        auto &alpha_pipes = alpha_at[d.alpha_test ? 1 : 0];
        VkPipeline main_pipeline = pipes[d.blend][d.depth_write][d.depth_test];
        if (VkPipeline soft = soft_of(d)) main_pipeline = soft;
        // The working build (2026-12-02, the user's picture: black blots of smoke in the mirror): the mirror's soft sprites (Particles:
        // Optimized, rvm_draws) take no second pass for the frame's alpha. Drawn into the smoke's image at 1 / 4 that pass overwrote
        // the image's alpha (what of the mirror behind still shows) with the sprite's As: the mirror came out the smoke's colour over
        // black. Under such smoke the mirror keeps the alpha of what is behind it, at either size, so a puff going from one way to
        // the other changes nothing in what the mirror's quad reads.
        const bool rvm_soft = target == 7 && main_pipeline == soft_of(d) && main_pipeline != VK_NULL_HANDLE;
        if (d.obj) {
            // the world's objects by the card: a bin, a texture's objects in the view (native.cpp's obj_marker). Its draws are
            // native_objects.comp's (the strips in sight, the rest 0 indices), its jobs' DrawData after the catalog's records (the
            // object's local-world matrix, the camera the run's): one indirect call a pass, each pass for the whole bin, as a run is
            flush_run();
            const uint32_t b = d.obj - 1;
            const NativeObjBin *bin = b < frame.obj_bins.size() ? &frame.obj_bins[b] : nullptr;
            if (!cat_pic || !g_obj_ok || !frame.geo_indexed || !g.bindless || !bin || bin->out0 == UINT32_MAX || !bin->strips || !t || !d.cam ||
                d.cam > frame.cams.size())
                continue;
            VkDescriptorSet pset = set;
            const int pmode = pick(d, 0, textured, pset);
            obj_data(frame, *bin, b, d, (int)slot_of(pset), pmode & kTexHi, target);
            if (!cat_bound) {
                cat_bound = true;
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 1, 1, &g.cat_set, 0, nullptr);
            }
            pass_cam = d.cam;
            obj_ind = true;
            obj_gpu = bin->gpu;
            if (g_obj_lists) draw_passes(d, set, main_pipeline, factor, textured, bin->parts, bin->part0);     // (its parts' commands)
            else draw_passes(d, set, main_pipeline, factor, textured, bin->cmds, bin->out0);
            obj_ind = false;
            obj_gpu = UINT32_MAX;
            pass_cam = 0;
            if (!piece) g_obj_bins_drawn++;
            continue;
        }
        if (g_merge_stat && target == 1) {
            // a draw of one pass, and what a draw next to it must share to go out with it in one call
            const bool alpha_extra = d.blend != NB_OPAQUE && d.blend != NB_KEEP && d.blend != NB_LERP_DEST && (has_road || (has_sphere && gloss));
            const bool single = d.blend != NB_DEST && !alpha_extra && !has_road && !has_sphere;
            struct Key {
                VkPipeline pipeline;
                VkDescriptorSet set;
                float factor, scroll[2], snap[2], view[4];
                int flags, tfx, lod_l, tex_mode, alpha_test, textured, strips;
            } key = {main_pipeline, set, factor, {d.scroll_s, d.scroll_t}, {d.snap_x, d.snap_y}, {d.view[0], d.view[1], d.view[2], d.view[3]},
                     (int)d.flags, d.tfx, d.lod_l, d.tex_mode, d.alpha_test, textured, d.ranges != 0};
            static Key last;
            static bool last_single;
            g_ms.draws++;
            g_ms.singles += single;
            g_ms.opaque += d.blend == NB_OPAQUE;
            if (!(single && last_single && !memcmp(&key, &last, sizeof key))) g_ms.runs++;
            last = key;
            last_single = single;
        }
        {
            const bool alpha_extra = d.blend != NB_OPAQUE && d.blend != NB_KEEP && d.blend != NB_LERP_DEST && ((target == 7 && !rvm_soft) || has_road || (has_sphere && gloss));
            const bool one_pass = d.blend != NB_DEST && !alpha_extra && !has_road && !has_sphere;
            const uint32_t cmds = d.ranges ? d.ranges : 1;
            if (g_merge_stat && target == 1) {     // why not in a run: the first reason of the test below
                if (!merging) g_ms.n_off++;
                else if (has_road) g_ms.n_road++;
                else if (has_sphere) g_ms.n_sphere++;
                else if (d.blend == NB_DEST) g_ms.n_dest++;
                else if (alpha_extra) g_ms.n_alpha++;
                else if (!(d.ranges || !d.indexed)) g_ms.n_indexed++;
                else if (g_between && d.mid_verts) g_ms.n_mid++;
                else if (!(m_draws < m_draws_end && m_cmds + cmds <= m_cmds_end)) g_ms.n_room++;
                else g_ms.elig++;
            }
            // (a draw with a second copy of its vertices has its own start of the second binding in a picture between: not merged)
            // multi_merge: a draw of more passes in a run of its own kind (draw_passes); its blend, depth and passes in the key
            const bool multi_ok = multi_merge && !one_pass && d.blend == NB_OPAQUE && d.depth_write && d.depth_test && (has_road || has_sphere) &&
                                  main_pipeline == pipes[d.blend][d.depth_write][d.depth_test];
            // the scene's catalog: a still draw of the world's with its view's camera apart, and its record where it has one
            const bool apart = cat_pic && cam_apart(frame, d);
            CatRec *cr = nullptr;
            uint32_t cn = 0;
            if ((apart || (cat_pic && d.owner)) && (d.cat_key[0] | d.cat_key[1]) && t && g.bindless && !g_texwin && merging && (one_pass || multi_ok) &&
                m_cmds + cmds <= m_cmds_end) {
                cr = cat_record(d, t);
                if (cr) cn = (uint32_t)(cr - g_cat.data());
            }
            const int passes_now = multi_ok ? 1 | (has_road ? 2 : 0) | (has_sphere ? 4 : 0) | (gloss ? 8 : 0) | (d.light >= 0 ? 16 : 0) : 0;
            if (cr && cr->epoch == g_cat_epoch && cr->run.pipeline == main_pipeline && cr->run.factor == factor && cr->run.passes == passes_now &&
                cr->smooth == g.smooth) {
                // its run's key as made, its DrawData kept: only its commands (and its light, once a frame)
                RunKey key = cr->run;
                key.cam = d.cam, key.cat = 1;
                key.scroll[0] = d.scroll_s, key.scroll[1] = d.scroll_t;    // (build 2: the picture's scroll is the draw's)
                if (!run_first || memcmp(&key, &run_key, sizeof key)) {
                    flush_run();
                    run_key = key;
                    run_first = &d;
                    run_from = m_cmds;
                    run_cmds.clear();
                    run_win_n = 0;
                }
                cat_write(*cr, cn, d, frame, target);
                MergeCmd *out = (MergeCmd *)g.cmds_map + m_cmds;
                const NativeRange *r = frame.ranges.data() + d.first;
                for (uint32_t k = 0; k < d.ranges; k++) out[k] = {r[k].count, 1, r[k].first, 0, cn};
                m_cmds += cmds;
                g_cat_drawn++;
                continue;
            }
            if (merging && (one_pass || multi_ok) && (d.ranges || !d.indexed) && !(between && d.mid_verts) && (cr || m_draws < m_draws_end) &&
                m_cmds + cmds <= m_cmds_end) {
                RunKey key;
                memset(&key, 0, sizeof key);
                // the textures in one array: the texture, its tex_mode bits and L are the draw's own (DrawData), not the run's; the
                // ways of sampling (pick's bits below kTexHi, the card's sampler among them) stay the run's, as the variant has them
                VkDescriptorSet pset = set;
                const bool arr = g.bindless || g_texwin;
                const int pmode = arr ? pick(d, 0, textured, pset) : 0;
                const uint32_t player = pick_layer;     // (flush_run below picks again)
                key.pipeline = main_pipeline;
                key.set = arr ? VK_NULL_HANDLE : set;
                key.factor = factor;
                key.scroll[0] = d.scroll_s, key.scroll[1] = d.scroll_t;
                key.snap[0] = d.snap_x, key.snap[1] = d.snap_y;
                memcpy(key.view, d.view, sizeof key.view);
                key.flags = g_merge_flags ? (int)(d.flags & ~0xffffu) : (int)d.flags, key.tfx = d.tfx, key.lod_l = d.lod_l, key.tex_mode = d.tex_mode, key.alpha_test = d.alpha_test;
                if (arr) key.lod_l = 0, key.tex_mode = pmode & ~kTexHi;
                key.textured = textured, key.upscaled = d.tex_upscaled, key.min_linear = d.tex_min_linear, key.q_one = d.q_one;
                key.by_indices = frame.geo_indexed && d.ranges;
                key.passes = passes_now;
                if (cr) {                   // the record's key made (again): kept with it, the draw by it
                    cr->smooth = g.smooth;
                    cat_keyed(*cr, key, (int)slot_of(pset), pmode & kTexHi);
                    key.cat = 1;
                }
                key.cam = apart ? d.cam : 0;
                // the window of textures: a run has 16 places; a 17th texture begins a run of its own
                auto in_run_win = [&] {
                    for (uint32_t w = 0; w < run_win_n; w++)
                        if (run_win[w] == pset) return (int)w;
                    return -1;
                };
                const bool win_full = g_texwin && run_first && run_win_n >= kWin && in_run_win() < 0;
                if (!run_first || memcmp(&key, &run_key, sizeof key) || win_full) {
                    if (g_merge_stat && target == 1) {     // a run begins: why the last one ended
                        g_ms.m_runs++;
                        if (!run_first) g_ms.b_start++;
                        else if (key.pipeline != run_key.pipeline) g_ms.b_pipe++;
                        else if (key.set != run_key.set) g_ms.b_set++;
                        else if (memcmp(key.view, run_key.view, sizeof key.view)) g_ms.b_view++;
                        else if (key.flags != run_key.flags || key.tfx != run_key.tfx || key.lod_l != run_key.lod_l || key.tex_mode != run_key.tex_mode ||
                                 key.alpha_test != run_key.alpha_test) {
                            g_ms.b_state++;
                            if (key.flags != run_key.flags) g_ms.b_flags++;
                            else if (key.tfx != run_key.tfx) g_ms.b_tfx++;
                            else if (key.lod_l != run_key.lod_l) g_ms.b_lod++;
                            else if (key.tex_mode != run_key.tex_mode) g_ms.b_mode++;
                            else g_ms.b_atest++;
                        }
                        else g_ms.b_rest++;
                    }
                    flush_run();
                    run_key = key;
                    run_first = &d;
                    run_from = m_cmds;
                    run_cmds.clear();
                    run_win_n = 0;
                }
                int wplace = 0;
                if (g_texwin) {
                    wplace = in_run_win();
                    if (wplace < 0) run_win[run_win_n] = pset, wplace = (int)run_win_n++;
                }
                if (cr) {
                    cat_write(*cr, cn, d, frame, target);
                    MergeCmd *out = (MergeCmd *)g.cmds_map + m_cmds;
                    const NativeRange *r = frame.ranges.data() + d.first;
                    for (uint32_t k = 0; k < d.ranges; k++) out[k] = {r[k].count, 1, r[k].first, 0, cn};
                    m_cmds += cmds;
                    g_cat_drawn++;
                    continue;
                }
                DrawData &own = ((DrawData *)g.draws_map)[m_draws];
                const bool mix = piece && card_mix(d);
                if (key.cam) {              // the camera apart: the local-world matrix alone (native.vert, mid 2)
                    memcpy(own.clip, frame.locals[d.local - 1].m, sizeof own.clip);
                    own.mid = 2;
                    g_cat_apart++;
                } else {
                    own_matrix(own, d, mix);
                }
                own.light = d.light;
                own.flags = (int)d.flags;
                own.tex = g.bindless ? (int)slot_of(pset) : wplace | (int)player << 4;
                own.tex_hi = pmode & kTexHi;
                own.lod_l = (float)d.lod_l;
                own.scroll_d[0] = scroll_moves(d, target) ? d.scroll_ds : 0.0f;
                own.scroll_d[1] = scroll_moves(d, target) ? d.scroll_dt : 0.0f;
                if (piece && d.has_mid && !mix) t_rec.mids->push_back({m_draws, (uint32_t)so_draw_from(frame, i)});     // its matrix again for each picture
                MergeCmd *out = (MergeCmd *)g.cmds_map + m_cmds;
                if (d.ranges && frame.geo_indexed) {
                    const NativeRange *r = frame.ranges.data() + d.first;
                    for (uint32_t k = 0; k < d.ranges; k++) {
                        const MergeCmd c = {r[k].count, 1, r[k].first, 0, m_draws};
                        out[k] = c;
                        if (pull_can) run_cmds.push_back(c);
                    }
                } else if (d.ranges) {
                    const NativeRange *r = frame.ranges.data() + d.first;
                    for (uint32_t k = 0; k < d.ranges; k++) out[k] = {r[k].count, 1, r[k].first, m_draws, 0};
                } else {
                    out[0] = {d.count, 1, g.draw_dyn_first + d.first, m_draws, 0};
                }
                m_cmds += cmds;
                m_draws++;
                continue;
            }
            flush_run();
        }
        // a piece's draw that moves: its matrix in a DrawData of its own, written again for each picture; with no room for one, the
        // picture's own matrix goes into the piece, which is then this picture's alone (t_rec.bound). And one whose texture scrolls
        // (scroll_moves): its way in its DrawData, for native.vert to take off by the picture's f
        if (piece && (d.has_mid || scroll_moves(d, target))) {
            if (m_draws < m_draws_end) {
                own_inst = m_draws++;
                DrawData &own = ((DrawData *)g.draws_map)[own_inst];
                const bool mix = card_mix(d);
                own_matrix(own, d, mix);
                own.light = d.light;
                own.flags = (int)d.flags;
                own.tex = own.tex_hi = 0;           // (its texture is its push constants': Push::merged has not 2)
                own.lod_l = 0.0f;
                own.scroll_d[0] = scroll_moves(d, target) ? d.scroll_ds : 0.0f;
                own.scroll_d[1] = scroll_moves(d, target) ? d.scroll_dt : 0.0f;
                if (d.has_mid && !mix) t_rec.mids->push_back({own_inst, (uint32_t)so_draw_from(frame, i)});      // (none moving: the frame's matrix is the picture's)
            } else {
                t_rec.bound = true;
            }
        } else if (cat_pic && cam_apart(frame, d) && m_draws < m_draws_end) {
            // the scene's catalog: a still draw of the world's drawn alone (its passes) has its matrix of the camera too, as all
            // the world's draws of the view (two on one plane: the same sums)
            own_inst = m_draws++;
            DrawData &own = ((DrawData *)g.draws_map)[own_inst];
            memcpy(own.clip, frame.locals[d.local - 1].m, sizeof own.clip);
            own.light = d.light;
            own.flags = (int)d.flags;
            own.tex = own.tex_hi = 0;               // (its texture is its push constants': Push::merged has not 2)
            own.lod_l = 0.0f;
            own.scroll_d[0] = scroll_moves(d, target) ? d.scroll_ds : 0.0f;
            own.scroll_d[1] = scroll_moves(d, target) ? d.scroll_dt : 0.0f;
            own.mid = 2;
            pass_cam = d.cam;
            if (cat_bound) {
                cat_bound = false;
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 1, 1, &g.light_set, 0, nullptr);
            }
            g_cat_apart++;
        }
        draw_passes(d, set, main_pipeline, factor, textured, 0, 0);
        pass_cam = 0;
    }
    flush_run();
    if (cat_bound) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 1, 1, &g.light_set, 0, nullptr);     // (as it was given)
    if (piece) t_rec.mc->draws = m_draws, t_rec.mc->cmds = m_cmds, t_rec.mc->out = p_out;
    else g.merge_draws = m_draws, g.merge_cmds = m_cmds, g_pull_out = p_out;
    if (ib_now) vkCmdBindIndexBuffer(cmd, g.vb, frame.geo_indexed ? 0 : g.draw_idx_off, VK_INDEX_TYPE_UINT32);     // (as it was given)
}

// ---- the frame's pieces ("written once" above) ------------------------------------------------------------------------------------
// what draw_target goes by besides the frame and its arguments, as one number (SegKey::state): a piece is used again only where all
// of it is as it was when the piece was written
static uint32_t seg_state(bool soft_now, bool soft_rvm, int smoke_low, bool soft_live = g_soft_live_now)
{
    return (soft_live ? 4096u : 0u) | (soft_now ? 1u : 0u) | (soft_rvm ? 2u : 0u) | ((uint32_t)smoke_low & 15u) << 2 | (g.rvm_ready ? 64u : 0u) | (g.prev_ready ? 128u : 0u) |
           (g.sphere_ready ? 256u : 0u) | (g.clip_far ? 512u : 0u) | ((uint32_t)g_ab & 3u) << 10 |
           (g_cfg.particles == 2 ? 16384u : 0u);        // Optimized: its dropped sprites (kSoftDropFlag)
}
static bool seg_same(const SegKey &a, const SegKey &b)
{
    return a.pass == b.pass && a.target == b.target && a.vw == b.vw && a.vh == b.vh && a.first == b.first && a.last == b.last && a.state == b.state;
}
// a view's draws [first, last) as pieces, cut at every kPieceDraws-th draw of the frame: a view cut at other places in another
// picture (the smoke's runs) still finds all its pieces but the two at the ends
static void seg_pieces(std::vector<SegKey> &out, VkRenderPass pass, int target, int vw, int vh, size_t first, size_t last, uint32_t state)
{
    for (size_t a = first; a < last;) {
        const size_t b = std::min(last, (a / kPieceDraws + 1) * kPieceDraws);
        out.push_back({pass, target, vw, vh, (uint32_t)a, (uint32_t)b, state});
        a = b;
    }
}
// the room a piece may take in the set's merged draws' buffers, at most (a DrawData for each of its draws, a command for each
// range of them), in their first half (the second is the picture's own: reuse_begin). None left: the piece goes out draw by draw
static void seg_room(const NativeFrame &frame, const SegKey &k, MergeCursor &mc)
{
    RecCache &rc = *g_rc;
    uint32_t draws = 0, cmds = 0, outs = 0;
    for (uint32_t i = k.first; i < k.last; i++) {
        const NativeDraw &d = frame.draws[i];
        if (!d.count) continue;
        draws++;
        cmds += d.ranges ? d.ranges : 1;
        if (g_pull_now && frame.geo_indexed && d.ranges) {     // S2: its indices, if its runs are pulled
            const NativeRange *r = frame.ranges.data() + d.first;
            for (uint32_t q = 0; q < d.ranges; q++) outs += r[q].count;
        }
    }
    mc = {0, 0, 0, 0, 0, 0};
    if (rc.merge_draws + draws > g.draws_cap / 2 || rc.merge_cmds + cmds > g.cmds_cap / 2) return;
    mc = {rc.merge_draws, rc.merge_draws + draws, rc.merge_cmds, rc.merge_cmds + cmds, 0, 0};
    rc.merge_draws += draws, rc.merge_cmds += cmds;
    if (outs) {                             // and in the first half of PullSlot::out (the second is the picture's own)
        PullSlot &ps = pull_slot();
        if (rc.pull_out + outs <= ps.out_cap / 2) mc.out = rc.pull_out, mc.out_end = rc.pull_out + outs, rc.pull_out += outs;
        else ps.out_want = std::max(ps.out_want, std::min(ps.out_cap * 2, kPullOutMost));
    }
}
static VkCommandBuffer rec_buffer(VkCommandPool pool, std::vector<VkCommandBuffer> &bufs, uint32_t &used)
{
    if (!pool) return VK_NULL_HANDLE;
    if (used == bufs.size()) {
        VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
        ai.commandBufferCount = 16;
        VkCommandBuffer more[16];
        if (vkAllocateCommandBuffers(g.dev, &ai, more) != VK_SUCCESS) return VK_NULL_HANDLE;
        bufs.insert(bufs.end(), more, more + 16);
    }
    return bufs[used++];
}
// a command buffer of a pass's: run inside it (vkCmdExecuteCommands), in any picture of the set's after its fence
static bool rec_begin(VkCommandBuffer cb, VkRenderPass pass)
{
    VkCommandBufferInheritanceInfo ih = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
    ih.renderPass = pass;
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT | VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
    bi.pInheritanceInfo = &ih;
    return vkBeginCommandBuffer(cb, &bi) == VK_SUCCESS;
}
struct SegJob {
    SegKey key;
    MergeCursor mc;
    VkCommandBuffer cb;
    bool bound;
    std::vector<std::pair<uint32_t, uint32_t>> mids;
    std::vector<PullReg> pulls;             // S2
};
// a piece written, by whichever thread: `slot` is the jobs' (cores.h), each its own pool
static void seg_write(const NativeFrame &frame, SegJob &j, int slot)
{
    RecCache &rc = *g_rc;
    j.cb = slot >= 0 && (size_t)slot < rc.pools.size() ? rec_buffer(rc.pools[slot], rc.bufs[slot], rc.used[slot]) : VK_NULL_HANDLE;
    if (!j.cb || !rec_begin(j.cb, j.key.pass)) {
        j.cb = VK_NULL_HANDLE;
        return;
    }
    t_rec.cmd = j.cb;
    t_rec.mc = &j.mc;
    t_rec.mids = &j.mids;
    t_rec.pulls = &j.pulls;
    t_rec.soft_now = (j.key.state & 1) != 0;
    t_rec.soft_live = (j.key.state & 4096) != 0;
    t_rec.soft_rvm = (j.key.state & 2) != 0;
    t_rec.smoke_low = (int)(j.key.state >> 2 & 15);
    t_rec.bound = false;
    draw_target(frame, j.key.target, j.key.vw, j.key.vh, j.key.first, j.key.last);
    j.bound = t_rec.bound;
    t_rec = RecThread();
    if (vkEndCommandBuffer(j.cb) != VK_SUCCESS) j.cb = VK_NULL_HANDLE;
}
static const Seg *seg_find(const SegKey &k)
{
    for (const Seg &s : g_rc->segs)
        if (seg_same(s.key, k)) return &s;
    return nullptr;
}
// the pieces asked for that the set has not written yet this frame: written, by the workers and this thread at once (HP2_RECJOBS=0:
// here alone, in order). Each piece's room in the merged draws' buffers is given out here first, in the order asked, so the
// pieces' DrawData and commands do not depend on which thread wrote what when.
static void segs_prepare(const NativeFrame &frame, const std::vector<SegKey> &keys)
{
    RecCache &rc = *g_rc;
    static std::vector<SegJob> jobs;
    jobs.clear();
    for (const SegKey &k : keys) {
        bool have = seg_find(k) != nullptr;
        for (const SegJob &j : jobs) have = have || seg_same(j.key, k);
        if (have) continue;
        jobs.emplace_back();
        SegJob &j = jobs.back();
        j.key = k;
        j.cb = VK_NULL_HANDLE;
        j.bound = false;
        seg_room(frame, k, j.mc);
    }
    if (jobs.empty()) return;
    const double t0 = pipe_clock();
    auto write = [&](SegJob &j, int slot) {     // (timed: the renderer's thread's line, 2026-12-11)
        const double w0 = pipe_clock();
        seg_write(frame, j, slot);
        g_rp_seg_us += (int64_t)((pipe_clock() - w0) * 1000.0);
        g_rp_seg_slots.fetch_or(1u << (slot & 31));
    };
    if (g_rec_jobs && jobs.size() > 1) jobs_each((int)jobs.size(), [&](int i, int slot) { write(jobs[(size_t)i], slot); });
    else
        for (SegJob &j : jobs) write(j, 0);
    g_rp_seg_ms += pipe_clock() - t0;
    g_rp_seg_written += (uint32_t)jobs.size();
    for (SegJob &j : jobs) {
        if (!j.cb) continue;                // no buffer for it: seg_draw draws it as a picture's own
        rc.mids.insert(rc.mids.end(), j.mids.begin(), j.mids.end());
        rc.segs.push_back({j.key, j.cb, j.bound ? g_pic_serial : 0, std::move(j.pulls)});
        rc.segs.back().made = g_pic_serial;
    }
}
// the passes the pieces are run in: their contents are command buffers (vkCmdExecuteCommands) and nothing else
static VkSubpassContents pass_contents()
{
    return g_reuse ? VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS : VK_SUBPASS_CONTENTS_INLINE;
}
// what a picture draws of its own inside such a pass: written into a command buffer of the picture's (g.cmd is that meanwhile)
template <typename F> static void in_pass(VkRenderPass pass, F &&f)
{
    if (!g_reuse) {
        f();
        return;
    }
    RecCache &rc = g_rc_store[g_set_i];     // (the picture's set's: FRAMEPIECES)
    const VkCommandBuffer cb = rec_buffer(rc.pic_pool, rc.pic_bufs, rc.pic_used);
    if (!cb || !rec_begin(cb, pass)) {
        static int told;
        if (told++ < 5) fprintf(g_hle_log, "native: no command buffer for a picture's own in a pass: not drawn\n");
        return;
    }
    const VkCommandBuffer was = g.cmd;
    g.cmd = cb;
    f();
    g.cmd = was;
    vkEndCommandBuffer(cb);
    vkCmdExecuteCommands(g.cmd, 1, &cb);
}
// draw_target's view in a pass: by the frame's pieces when this picture goes by them (g_reuse), else as before
static void seg_draw(const NativeFrame &frame, VkRenderPass pass, int target, int vw, int vh, size_t first, size_t last = SIZE_MAX)
{
    if (!g_reuse) {
        draw_target(frame, target, vw, vh, first, last);
        return;
    }
    if (last > frame.draws.size()) last = frame.draws.size();
    static std::vector<SegKey> keys;
    keys.clear();
    seg_pieces(keys, pass, target, vw, vh, first, last, seg_state(g_soft_now, g_soft_rvm, g_smoke_low));
    segs_prepare(frame, keys);
    static std::vector<VkCommandBuffer> cbs;
    cbs.clear();
    for (const SegKey &k : keys) {
        if (Seg *s = const_cast<Seg *>(seg_find(k))) {
            if (pull_seg(*s)) {             // (S2: its pulled runs to the open point; with none open, drawn as the picture's own)
                cbs.push_back(s->cb);
                g_rp_seg_run++;
                if (s->made != g_pic_serial) g_rp_seg_found++;
                continue;
            }
        }
        if (!cbs.empty()) vkCmdExecuteCommands(g.cmd, (uint32_t)cbs.size(), cbs.data());
        cbs.clear();
        in_pass(pass, [&] { draw_target(frame, target, vw, vh, k.first, k.last); });
    }
    if (!cbs.empty()) vkCmdExecuteCommands(g.cmd, (uint32_t)cbs.size(), cbs.data());
}
// the pools of the sets' pieces, with the renderer's things (make_resources; rebuild destroys them with the rest)
static void rec_make()
{
    g_rec_ok = false;
    g_vb_serial = g_shadow_serial = 0;
    for (RecCache &rc : g_rc_store) rc = RecCache();
    g_fs_frame = g_fs_other.frame = 0;
    if (!g_reuse_on) return;
    VkCommandPoolCreateInfo cp = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    cp.queueFamilyIndex = g.family;
    const size_t slots = (size_t)cores_workers() + 1;
    for (RecCache &rc : g_rc_store) {
        rc.pools.assign(slots, VK_NULL_HANDLE);
        rc.bufs.assign(slots, {});
        rc.used.assign(slots, 0);
        for (size_t s = 0; s < slots; s++)
            if (vkCreateCommandPool(g.dev, &cp, nullptr, &rc.pools[s]) != VK_SUCCESS) return;
        if (vkCreateCommandPool(g.dev, &cp, nullptr, &rc.pic_pool) != VK_SUCCESS) return;
    }
    g_rec_ok = true;
}
// A picture's start, after the set's fence and its uploads: does it go by the frame's pieces, and are the set's pieces still the
// frame's and written against what is there now. Then the picture's own numbers into the set's DrawData: its place (D[0]) and the
// matrices of the pieces' draws that move.
static void reuse_begin(const NativeFrame &frame)
{
    static const bool off_env = getenv("HP2_PIXAB") != nullptr || getenv("HP2_AFFLIP") != nullptr;
    RecCache &rc = *g_rc;
    g_cat_pic = cat_begin(frame);           // the scene's catalog: the picture written whole, its still draws by their records
    g_reuse = g_reuse_on && g_rec_ok && g.vb_in_vram && g.can_merge && g.draws_map && g.cmds_map && g.draws_cap >= 64 && g.cmds_cap >= 64 &&
              !g_part_now && !g_dp_now && !g_merge_stat && !g_ab_on && !off_env && !g_cat_pic;     // (the measured picture: written whole, gpu_mark)
    if (g_reuse) g_graph_reuse++;
    if (!g_reuse) {
        if (!fs_on()) rc.serial = 0;        // the picture's own merged draws go over the pieces' room (FRAMEPIECES: in its quarter)
        return;
    }
    const RecStamp stamp = {g.draws_buf, g.cmds_buf, g.lights, g.vb, g.light_set, g.draw_idx_off, g_tex_gen, g.draw_dyn_first, pull_slot().out, g_pull_now};
    if (rc.serial != g_frame_serial || !rec_stamp_same(rc.stamp, stamp)) {
        if (fs_on() && !g_fs_fresh) slot_wait_other();     // (FRAMEPIECES: the other set's picture on the card may run them)
        for (size_t s = 0; s < rc.pools.size(); s++) {
            vkResetCommandPool(g.dev, rc.pools[s], 0);
            rc.used[s] = 0;
        }
        rc.segs.clear();
        rc.mids.clear();
        rc.merge_draws = 1;
        rc.merge_cmds = 0;
        rc.pull_out = 0;
        rc.serial = g_frame_serial;
        rc.stamp = stamp;
    } else {
        rc.segs.erase(std::remove_if(rc.segs.begin(), rc.segs.end(), [](const Seg &s) { return s.once != 0; }), rc.segs.end());
    }
    RecCache &pc = g_rc_store[g_set_i];     // (a picture's own: its set's, FRAMEPIECES)
    vkResetCommandPool(g.dev, pc.pic_pool, 0);
    pc.pic_used = 0;
    if (fs_on()) {
        // by the card, in its order of the pictures: the other set's picture of this frame may be on it with the same DrawData (the
        // barrier at the picture's start has all before it done)
        vkCmdUpdateBuffer(g.cmd, g.draws_buf, 0, sizeof g_pic_f, &g_pic_f);
        for (const auto &m : rc.mids) {
            float c[16];
            picture_clip(c, frame.draws[m.second]);
            vkCmdUpdateBuffer(g.cmd, g.draws_buf, (VkDeviceSize)m.first * sizeof(DrawData), sizeof c, c);
        }
        obj_spin_pictures(frame, true);     // (stage A build 2: the cars' wheels on the card)
        VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mb,
                             0, nullptr, 0, nullptr);
    } else {
        DrawData *dd = (DrawData *)g.draws_map;
        dd[0].clip[0] = g_pic_f;
        for (const auto &m : rc.mids) picture_clip(dd[m.first].clip, frame.draws[m.second]);
        obj_spin_pictures(frame, false);
    }
    own_room(true);
    g_fs_fresh = false;                     // (its pieces run in this picture)
    if (g_pull_now) g_pull_out = g_pull_out_end / 2;    // (S2: the pieces' are the first half)
}

static VkBuffer g_env_log_rb;
static void *g_env_log_map;
static int g_env_log_have;

// ---- Shadows: High (native.cpp, "Shadows: High, Very High and Ultra") ----
static void depth_image_barrier(VkImage image, VkImageLayout from, VkImageLayout to)
{
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
    b.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}

// The map's cells that this frame draws or reads, cleared (2026-12-02, the user's word: the shadows' cost on the UHD 630). The whole
// map was cleared each frame, and at Ultra (gone since 2026-12-04) that was 8192 x 10240 of depth: 15.3 ms of the frame on the UHD 630, where the cells in
// use (a car's body and its glass, the lamps' cells) take 0.26 (work/gpubench/cleartest). The rest of the map keeps what it had and
// is never read: native_shadow.frag takes its taps inside the car's own cell (each clamped to it), the glass's twin of that cell
// and the lamps' cells of its block. So a cell is cleared where a caster goes into it, and where a shadow reads it: a car's cell
// with its glass's (mode 1), a lamp's cell named in the lights (mode 3). HP2_SHADOWCLEAR=all: the whole map, as it was.
// It gives the cars' cells it cleared, by number (shadow_occ makes their sketch).
static uint64_t shadow_map_clear(const NativeFrame &frame, VkClearValue clear)
{
    const uint32_t wide = (uint32_t)(g.shadow_cell * kShadowAcross), half = (uint32_t)g.shadow_cell / 2;
    VkClearAttachment ca = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, clear};
    static const bool all = getenv("HP2_SHADOWCLEAR") && !strcmp(getenv("HP2_SHADOWCLEAR"), "all");
    const int cells = kShadowAcross * kShadowDown;
    uint64_t body = 0, lamps = 0;           // by number: a car's cell (its glass's twin with it), a lamp's
    for (const NativeShadowCaster &k : frame.casters) {
        if (k.cell < cells) body |= 1ull << k.cell;
        else if (k.cell - cells < kLampCellsAll) lamps |= 1ull << (k.cell - cells);
    }
    const float *L = frame.lights.empty() ? nullptr : &frame.lights[0].q[0][0];
    const size_t quads = frame.lights.size() * 22;
    for (const NativeShadow &s : frame.shadows) {
        if (s.kind == 1 && s.cell < cells) body |= 1ull << s.cell;
        if (s.kind == 3 && L) {             // native_shadow.frag, lamps: the head's count, then 8 quads a lamp, its cell in the fifth's x
            const size_t B = s.block;
            if (B >= quads) continue;
            const int count = std::min((int)(L[B * 4] + 0.5f), 4);
            for (int i = 0; i < count; i++) {
                const size_t b = B + 1 + 8 * (size_t)i;
                if (b + 4 >= quads) break;
                const int cell = (int)(L[(b + 4) * 4] + 0.5f);
                if (cell >= 0 && cell < kLampCellsAll) lamps |= 1ull << cell;
            }
        }
    }
    if (all) {
        VkClearRect r = {{{0, 0}, {wide, (uint32_t)g.shadow_h}}, 0, 1};
        vkCmdClearAttachments(g.cmd, 1, &ca, 1, &r);
        return body;
    }
    VkClearRect r[2 * kShadowAcross * kShadowDown + kLampCellsAll];
    uint32_t n = 0;
    for (int c = 0; c < cells; c++) {
        if (!(body >> c & 1)) continue;
        const int32_t x = (c % kShadowAcross) * g.shadow_cell, y = (c / kShadowAcross) * g.shadow_cell;
        r[n++] = {{{x, y}, {(uint32_t)g.shadow_cell, (uint32_t)g.shadow_cell}}, 0, 1};
        r[n++] = {{{x, y + kShadowDown * g.shadow_cell}, {(uint32_t)g.shadow_cell, (uint32_t)g.shadow_cell}}, 0, 1};      // its glass
    }
    if (g.lamp_row)
        for (int c = 0; c < kLampCellsAll; c++)
            if (lamps >> c & 1)
                r[n++] = {{{(int32_t)((c % kLampCellsAcross) * half), (int32_t)(kShadowRows * g.shadow_cell + (c / kLampCellsAcross) * half)}, {half, half}}, 0, 1};
    if (n) vkCmdClearAttachments(g.cmd, 1, &ca, n, r);
    return body;
}

// The map's coarse sketch (native_occ.frag), for the cars' cells of this frame, once the map is made (2026-12-02, the user's word:
// the car shadows were 17-20 ms of the frame on the UHD 630 with the cars close). A car shadow's pixel with neither body nor glass
// within its taps' reach goes at once, and one with no glass there takes no glass taps: the same picture to the bit, with less
// read (native_shadow.frag). HP2_SHADOWOCC=0: none.
static void shadow_occ(uint64_t body)
{
    static const bool off = getenv("HP2_SHADOWOCC") && atoi(getenv("HP2_SHADOWOCC")) == 0;
    g.occ_ok = false;
    if (off || !body || !g.occ_pipeline || g.shadow_cell % 128) return;
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g.occ_pass;
    rb.framebuffer = g.occ_fb;
    rb.renderArea.extent = {64u * kShadowAcross, 64u * kShadowDown};
    vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.occ_pipeline);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_layout, 1, 1, &g.shadow_set, 0, nullptr);
    ShadowPush p = {};
    p.texel = (float)(g.shadow_cell / 64);  // a block's side in the map's texels
    vkCmdPushConstants(g.cmd, g.shadow_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
    for (int c = 0; c < kShadowAcross * kShadowDown; c++) {
        if (!(body >> c & 1)) continue;
        const VkViewport vp = {(float)(c % kShadowAcross * 64), (float)(c / kShadowAcross * 64), 64, 64, 0, 1};
        const VkRect2D sc = {{c % kShadowAcross * 64, c / kShadowAcross * 64}, {64, 64}};
        vkCmdSetViewport(g.cmd, 0, 1, &vp);
        vkCmdSetScissor(g.cmd, 0, 1, &sc);
        vkCmdDraw(g.cmd, 3, 1, 0, 0);
    }
    end_pass(g.cmd);
    g.occ_ok = true;
}


// the cars as the sun sees them, each into its cell of the map: once for every picture, before anything reads the map
static void draw_shadow_map(const NativeFrame &frame)
{
    // made by a picture of this frame before, with the same textures (both sets read the one map; the frames go one after another
    // on the card): the casters' matrices are the frame's own (k.clip, between 1), so the map is the same to the bit ("once a frame")
    if (g_frame_once && g_shadow_serial == g_frame_serial && g_shadow_gen == g_tex_gen && g.shadow_ready) return;
    g.occ_ok = false;
    if (!frame.shadow_level || (frame.casters.empty() && frame.shadows.empty())) return;
    if (g.shadow_fresh) {                   // the pass loads it: its first time, from nothing
        depth_image_barrier(g.shadow_map, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        g.shadow_fresh = false;
    }
    VkClearValue clear = {};
    clear.depthStencil.depth = 0;
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g.shadow_pass;
    rb.framebuffer = g.shadow_fb;
    rb.renderArea.extent = {(uint32_t)(g.shadow_cell * kShadowAcross), (uint32_t)g.shadow_h};
    vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    const uint64_t body = shadow_map_clear(frame, clear);
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_cast);
    const VkBuffer both[2] = {g.vb, g.vb};
    const VkDeviceSize zeros[2] = {0, 0};
    vkCmdBindVertexBuffers(g.cmd, 0, 2, both, zeros);
    vkCmdBindIndexBuffer(g.cmd, g.vb, frame.geo_indexed ? 0 : g.draw_idx_off, VK_INDEX_TYPE_UINT32);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 1, 1, &g.light_set, 0, nullptr);
    bool tested_bound = false;              // the pipeline bound: shadow_cast_test (else shadow_cast)
    // a caster's place in the map; false: none
    auto cell_vp = [&](const NativeShadowCaster &k, VkViewport &vp) {
        if (k.cell >= kShadowAcross * kShadowDown) {        // a tunnel lamp's cell, in the row below the glass
            const int lamp = k.cell - kShadowAcross * kShadowDown, half = g.shadow_cell / 2;
            if (!g.lamp_row || lamp >= kLampCellsAll) return false;
            vp = {(float)((lamp % kLampCellsAcross) * half), (float)(kShadowRows * g.shadow_cell + (lamp / kLampCellsAcross) * half), (float)half, (float)half, 0, 1};
        } else {
            vp = {(float)((k.cell % kShadowAcross) * g.shadow_cell), (float)((k.cell / kShadowAcross + (k.glass ? kShadowDown : 0)) * g.shadow_cell),
                  (float)g.shadow_cell, (float)g.shadow_cell, 0, 1};
        }
        return true;
    };
    // The casters in runs (cast_merge): what a cell keeps is the furthest depth of all drawn into it, whatever their order, so
    // the casters go sorted by their place and texture, and each run of them is one indirect call with their matrices in
    // g.draws_buf (native.vert's merged draws). What cannot (indices with no ranges, no room) goes one by one below.
    std::vector<uint32_t> singles;
    const bool runs = cast_merge() && g.can_merge && g.draws_map && g.cmds_map;
    const bool sun_cells = true;
    if (runs) {
        struct CastKey {
            float vp[4];
            VkTex *t;                       // the alpha test's texture, else none
            int tfx, lod_l, tex_mode, by_indices;
            float scroll[2];
            uint32_t at;                    // the caster
        };
        std::vector<CastKey> keys;
        keys.reserve(frame.casters.size());
        for (uint32_t i = 0; i < frame.casters.size(); i++) {
            const NativeShadowCaster &k = frame.casters[i];
            if (k.draw >= frame.draws.size()) continue;
            const NativeDraw &d = frame.draws[k.draw];
            VkViewport vp;
            if (!d.count || !cell_vp(k, vp) || (!sun_cells && k.cell < kShadowAcross * kShadowDown)) continue;
            // (stage 8: a car's part drawn by the card casts by its own ranges, the registry's pieces of its job)
            if (k.ranges && (!frame.geo_indexed || (size_t)k.first + k.ranges > frame.ranges.size())) continue;
            if (!k.ranges && d.indexed && !d.ranges) {
                singles.push_back(i);
                continue;
            }
            VkTex *t = d.alpha_test && d.tex && d.rt < 0 ? (VkTex *)d.tex->vk : nullptr;
            if (t && !t->set) t = nullptr;
            CastKey c = {{vp.x, vp.y, vp.width, vp.height}, t, t ? d.tfx : 0, t ? d.lod_l : 0, t ? d.tex_mode : 0,
                         frame.geo_indexed && (k.ranges || d.ranges) ? 1 : 0, {t ? d.scroll_s : 0.0f, t ? d.scroll_t : 0.0f}, i};
            keys.push_back(c);
        }
        auto same = [](const CastKey &a, const CastKey &b) {
            return !memcmp(a.vp, b.vp, sizeof a.vp) && a.t == b.t && a.tfx == b.tfx && a.lod_l == b.lod_l && a.tex_mode == b.tex_mode &&
                   a.by_indices == b.by_indices && a.scroll[0] == b.scroll[0] && a.scroll[1] == b.scroll[1];
        };
        std::sort(keys.begin(), keys.end(), [](const CastKey &a, const CastKey &b) {
            for (int i = 0; i < 4; i++)
                if (a.vp[i] != b.vp[i]) return a.vp[i] < b.vp[i];
            if (a.t != b.t) return a.t < b.t;
            if (a.by_indices != b.by_indices) return a.by_indices < b.by_indices;
            if (a.tfx != b.tfx) return a.tfx < b.tfx;
            if (a.lod_l != b.lod_l) return a.lod_l < b.lod_l;
            if (a.tex_mode != b.tex_mode) return a.tex_mode < b.tex_mode;
            if (a.scroll[0] != b.scroll[0]) return a.scroll[0] < b.scroll[0];
            if (a.scroll[1] != b.scroll[1]) return a.scroll[1] < b.scroll[1];
            return a.at < b.at;
        });
        uint32_t m_draws = g.merge_draws, m_cmds = g.merge_cmds;
        for (size_t a = 0; a < keys.size();) {
            size_t b = a + 1;
            while (b < keys.size() && same(keys[a], keys[b])) b++;
            const CastKey &c = keys[a];
            const uint32_t from = m_cmds;
            for (size_t j = a; j < b; j++) {
                const NativeShadowCaster &k = frame.casters[keys[j].at];
                const NativeDraw &d = frame.draws[k.draw];
                const uint32_t nr = k.ranges ? k.ranges : d.ranges, r0 = k.ranges ? k.first : d.first;
                const uint32_t cmds = nr ? nr : 1;
                if (m_draws >= g_own_draws_end || m_cmds + cmds > g_own_cmds_end) {
                    singles.push_back(keys[j].at);
                    continue;
                }
                DrawData &own = ((DrawData *)g.draws_map)[m_draws];
                memcpy(own.clip, k.clip, sizeof own.clip);
                own.mid = 0;
                own.light = -1;
                own.flags = 0;
                own.tex = own.tex_hi = 0;               // (the casters' shaders are the plain ones)
                own.lod_l = 0.0f;
                own.scroll_d[0] = own.scroll_d[1] = 0.0f;
                MergeCmd *out = (MergeCmd *)g.cmds_map + m_cmds;
                const NativeRange *r = nr ? frame.ranges.data() + r0 : nullptr;
                if (nr && frame.geo_indexed)
                    for (uint32_t q = 0; q < nr; q++) out[q] = {r[q].count, 1, r[q].first, 0, m_draws};
                else if (nr)
                    for (uint32_t q = 0; q < nr; q++) out[q] = {r[q].count, 1, r[q].first, m_draws, 0};
                else
                    out[0] = {d.count, 1, g.draw_dyn_first + d.first, m_draws, 0};
                m_cmds += cmds;
                m_draws++;
            }
            if (m_cmds > from) {
                const bool tested = c.t != nullptr;
                if (tested != tested_bound) {
                    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, tested ? g.shadow_cast_test : g.shadow_cast);
                    tested_bound = tested;
                }
                if (tested) {
                    c.t->used = g.frame;
                    {
                        const VkDescriptorSet ps = plain_set(c.t);
                        if (ps) vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &ps, 0, nullptr);
                    }
                }
                const VkViewport vp = {c.vp[0], c.vp[1], c.vp[2], c.vp[3], 0, 1};
                const VkRect2D sc = {{(int32_t)vp.x, (int32_t)vp.y}, {(uint32_t)vp.width, (uint32_t)vp.height}};
                vkCmdSetViewport(g.cmd, 0, 1, &vp);
                vkCmdSetScissor(g.cmd, 0, 1, &sc);
                Push p = {};
                p.merged = 1;
                p.blend_alpha = -2.0f;
                p.light = -1;
                p.between = 1.0f;
                if (tested) {
                    p.alpha_test = 1.0f;
                    p.textured = 1.0f;
                    p.tfx = c.tfx;
                    p.lod_l = (float)c.lod_l;
                    p.tex_mode = c.tex_mode | 32;
                    p.scroll[0] = c.scroll[0], p.scroll[1] = c.scroll[1];
                }
                vkCmdPushConstants(g.cmd, g.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
                if (c.by_indices)
                    draw_cmds(g.cmd, g.cmds_buf, (VkDeviceSize)from * sizeof(MergeCmd), m_cmds - from, true);
                else
                    draw_cmds(g.cmd, g.cmds_buf, (VkDeviceSize)from * sizeof(MergeCmd), m_cmds - from, false);
            }
            a = b;
        }
        g.merge_draws = m_draws, g.merge_cmds = m_cmds;
        std::sort(singles.begin(), singles.end());          // the rest in the game's order
    }
    // one caster by itself, into vp, by the pipelines given (the furthest's or the nearest's)
    auto one_caster = [&](const NativeShadowCaster &k, const NativeDraw &d, const VkViewport &vp, VkPipeline plain, VkPipeline with_test) {
        // the alpha test: with the draw's texture, by the scene's shader
        VkTex *t = d.alpha_test && d.tex && d.rt < 0 ? (VkTex *)d.tex->vk : nullptr;
        const bool tested = t && t->set;   // every level (the user, 2026-11-26)
        vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, tested ? with_test : plain);
        if (tested) {
            t->used = g.frame;
            const VkDescriptorSet ps = plain_set(t);
            if (ps) vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &ps, 0, nullptr);
        }
        VkRect2D sc = {{(int32_t)vp.x, (int32_t)vp.y}, {(uint32_t)vp.width, (uint32_t)vp.height}};
        vkCmdSetViewport(g.cmd, 0, 1, &vp);
        vkCmdSetScissor(g.cmd, 0, 1, &sc);
        Push p = {};
        memcpy(p.clip, k.clip, sizeof p.clip);
        p.blend_alpha = -2.0f;
        p.light = -1;
        p.between = 1.0f;
        if (tested) {
            p.alpha_test = 1.0f;
            p.textured = 1.0f;
            p.tfx = d.tfx;
            p.lod_l = (float)d.lod_l;
            p.tex_mode = d.tex_mode | 32;           // the texture by its own sampler: its alpha is what is asked
            p.scroll[0] = d.scroll_s, p.scroll[1] = d.scroll_t;
        }
        vkCmdPushConstants(g.cmd, g.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
        if (k.ranges) {                     // (stage 8: a car's part drawn by the card, its job's pieces)
            const NativeRange *r = frame.ranges.data() + k.first;
            for (uint32_t i = 0; i < k.ranges; i++) vkCmdDrawIndexed(g.cmd, r[i].count, 1, r[i].first, 0, 0);
        } else if (d.ranges) {
            const NativeRange *r = frame.ranges.data() + d.first;
            if (frame.geo_indexed)
                for (uint32_t i = 0; i < d.ranges; i++) vkCmdDrawIndexed(g.cmd, r[i].count, 1, r[i].first, 0, 0);
            else
                for (uint32_t i = 0; i < d.ranges; i++) vkCmdDraw(g.cmd, r[i].count, 1, r[i].first, 0);
        } else if (d.indexed) {
            vkCmdDrawIndexed(g.cmd, d.count, 1, d.first, 0, 0);
        } else {
            vkCmdDraw(g.cmd, d.count, 1, g.draw_dyn_first + d.first, 0);
        }
    };
    const size_t n_one = runs ? singles.size() : frame.casters.size();
    for (size_t one = 0; one < n_one; one++) {
        const uint32_t at = runs ? singles[one] : (uint32_t)one;
        const NativeShadowCaster &k = frame.casters[at];
        if (k.draw >= frame.draws.size()) continue;
        VkViewport vp;
        if (!cell_vp(k, vp) || (!sun_cells && k.cell < kShadowAcross * kShadowDown)) continue;
        const NativeDraw &d = frame.draws[k.draw];
        if (!d.count) continue;
        if (k.ranges && (!frame.geo_indexed || (size_t)k.first + k.ranges > frame.ranges.size())) continue;
        one_caster(k, d, vp, g.shadow_cast, g.shadow_cast_test);
    }
    end_pass(g.cmd);
    pass_barrier();
    shadow_occ(body);
    g.shadow_ready = true;
    g_shadow_serial = g_frame_serial, g_shadow_gen = g_tex_gen;
}

// A view's shadows, inside a pass over its colour with its depth being read. The outline's shadow fades as the car gets small on
// the real picture: all there above 36 pixels of the car's length, none below 12 (the game's own went by the PS2's pixels).
// What draw_shadows draws of a view's shadows: all of them; the sun's only, at half the picture into the AO's image (the caller has
// begun ao_pass; Shadows: Optimized; not with the debug's colours); all but the sun's (those laid on from that image already)
enum { SH_ALL, SH_HALF, SH_REST };
struct ShadowSpan {
    bool any;                               // SH_HALF: some were drawn
    VkViewport vp;                          // the view they lie in
    int32_t x0, y0, x1, y1;                 // where they can fall, the picture's pixels
    int n;                                  // and each car's box (2026-12-16: laid on by them), the first 16
    int32_t box[16][4];
    bool many;                              // more than 16: laid on by the common box
};

static ShadowSpan draw_shadows(const NativeFrame &frame, int target, bool mirror, bool samples = false, int which = SH_ALL)
{
    ShadowSpan span = {};
    float ox = 0, sx = 1, sy = 1;
    if (!mirror) active_region(frame, ox, sx, sy);
    // one shadow's push, viewport, scissor and set: false, not drawn
    const auto prepare = [&](const NativeShadow &s, ShadowPush &p, VkViewport &vp, VkRect2D &sc, VkDescriptorSet &set) -> bool {
        vp = {0, 0, (float)g.rvm_w, (float)g.rvm_h, 0, 1};
        if (!mirror) vp = {ox + s.view[0] * sx, s.view[1] * sy, s.view[2] * sx, s.view[3] * sy, 0, 1};
        if (!(vp.width >= 1 && vp.height >= 1)) return false;
        // only where it can fall (NativeShadow::box, the view's -1..1): not over the whole view for every car
        const float bx0 = std::max(vp.x + (s.box[0] * 0.5f + 0.5f) * vp.width - 2.0f, std::max(vp.x, 0.0f));
        const float by0 = std::max(vp.y + (s.box[1] * 0.5f + 0.5f) * vp.height - 2.0f, std::max(vp.y, 0.0f));
        const float bx1 = std::min(vp.x + (s.box[2] * 0.5f + 0.5f) * vp.width + 2.0f, vp.x + vp.width);
        const float by1 = std::min(vp.y + (s.box[3] * 0.5f + 0.5f) * vp.height + 2.0f, vp.y + vp.height);
        if (!(bx1 - bx0 >= 1 && by1 - by0 >= 1)) return false;     // off the picture
        const int32_t x0 = (int32_t)bx0, y0 = (int32_t)by0;
        const int32_t x1 = std::min((int32_t)(bx1 + 0.999f), (int32_t)(vp.x + vp.width)), y1 = std::min((int32_t)(by1 + 0.999f), (int32_t)(vp.y + vp.height));
        if (x1 <= x0 || y1 <= y0) return false;
        sc = {{x0, y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}};
        p = {};
        const bool moves = g_between && s.has_mid && !(mirror && g_env_own);    // (the mirror once a frame: the frame's own)
        if (moves) {
            inverse_on_line(s.to_mid, s.to, g_pic_f, p.to);
        } else {
            memcpy(p.to, s.to, sizeof p.to);
        }
        p.view[0] = vp.x, p.view[1] = vp.y, p.view[2] = vp.width, p.view[3] = vp.height;
        memcpy(p.dbg, s.dbg_row, sizeof p.dbg);
        if (s.kind == 1) {
            if (!g.shadow_ready || s.cell >= kShadowAcross * kShadowDown) return false;
            const float pixels = s.size * vp.width;
            const float fade = std::min(std::max((pixels - 12.0f) / (36.0f - 12.0f), 0.0f), 1.0f);
            if (!(fade > 0)) return false;
            p.colour[3] = s.colour[3] * fade;
            p.mode = g.occ_ok ? 1 + 4096 : 1;     // bit 12: with the map's coarse sketch (shadow_occ)
            if (frame.shadow_level == 4) p.mode += 8192;    // bit 13: the working build's Optimized, the soft edge by 16 taps
            p.texel = 1.0f / (float)g.shadow_cell;
            // the soft edge: no narrower than a texel of the map (what smooths the texels' stairs), no wider than its widest
            p.low = std::max(s.soft > 0 ? s.soft : 1.5f * p.texel, p.texel);
            p.high = std::min(std::max(s.low, p.texel), p.low);
            p.colour[0] = s.high;
            p.colour[1] = s.metres[0], p.colour[2] = s.metres[1];
            p.rect[0] = (float)(s.cell % kShadowAcross) / kShadowAcross, p.rect[1] = (float)((s.cell / kShadowAcross) * g.shadow_cell) / (float)g.shadow_h;
            p.rect[2] = 1.0f / kShadowAcross, p.rect[3] = (float)g.shadow_cell / (float)g.shadow_h;
            set = g.shadow_set;
        } else if (s.kind == 3) {               // the light a car's tunnel lamps lose to it (native.cpp, "the tunnels' lamps")
            if (!g.shadow_ready || !g.lamp_row || !g.light_set) return false;
            const float pixels = s.size * vp.width;
            const float fade = std::min(std::max((pixels - 12.0f) / (36.0f - 12.0f), 0.0f), 1.0f);
            if (!(fade > 0)) return false;
            p.colour[3] = fade;
            p.mode = 3;
            p.texel = (float)s.block;           // its block's first quad in the lights: whole, and well below 2^24
            set = g.shadow_set;
        } else {
            VkTex *t = s.tex ? (VkTex *)s.tex->vk : nullptr;
            if (!t) return false;               // not in the GPU yet
            t->used = g.frame;
            memcpy(p.colour, s.colour, sizeof p.colour);
            p.low = s.low, p.high = s.high;
            p.rect[0] = s.metres[0], p.rect[1] = s.metres[1];
            set = plain_set(t);
            if (!set) return false;
        }
        // the colours' debug: the car's number plus 1 in the mode's bits above the kind (native_shadow.frag); 0 none
        if (g_shadow_debug) p.mode += 16.0f * (float)(s.dbg_car ? s.dbg_car : 255);
        return true;
    };
    // Shadows: Optimized: the sun's shadows, each its own pass as over the picture, into the AO's image at half the picture (its
    // pixel (x, y) the picture's (2x + 1, 2y + 1), mode bit 15), over the whole image, each scissored to its box's half
    if (which == SH_HALF) {
        vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_half_pipeline);
        vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_layout, 0, 1, &g.post_set, 0, nullptr);
        if (g.light_set) vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_layout, 2, 1, &g.light_set, 0, nullptr);
        if (g.occ_ok) vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_layout, 3, 1, &g.occ_set, 0, nullptr);
        const VkViewport fv = {0, 0, (float)g.ao_w, (float)g.ao_h, 0, 1};
        vkCmdSetViewport(g.cmd, 0, 1, &fv);
        bool bound = false;
        for (const NativeShadow &s : frame.shadows) {
            if (s.target != target || s.kind != 1) continue;
            ShadowPush p;
            VkViewport vp;
            VkRect2D sc;
            VkDescriptorSet set;
            if (!prepare(s, p, vp, sc, set)) continue;
            const int32_t x0 = sc.offset.x, y0 = sc.offset.y, x1 = x0 + (int32_t)sc.extent.width, y1 = y0 + (int32_t)sc.extent.height;
            const int32_t hx0 = x0 / 2, hy0 = y0 / 2, hx1 = std::min((x1 + 1) / 2, g.ao_w), hy1 = std::min((y1 + 1) / 2, g.ao_h);
            if (hx1 <= hx0 || hy1 <= hy0) continue;
            const VkRect2D hs = {{hx0, hy0}, {(uint32_t)(hx1 - hx0), (uint32_t)(hy1 - hy0)}};
            p.mode += 32768.0f;
            if (!bound) vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_layout, 1, 1, &set, 0, nullptr);
            bound = true;                   // every sun shadow's set is the map's
            vkCmdSetScissor(g.cmd, 0, 1, &hs);
            vkCmdPushConstants(g.cmd, g.shadow_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
            vkCmdDraw(g.cmd, 3, 1, 0, 0);
            if (!span.any) span.vp = vp, span.x0 = x0, span.y0 = y0, span.x1 = x1, span.y1 = y1;
            span.any = true;
            if (span.n < 16) span.box[span.n][0] = x0, span.box[span.n][1] = y0, span.box[span.n][2] = x1, span.box[span.n][3] = y1, span.n++;
            else span.many = true;
            span.x0 = std::min(span.x0, x0), span.y0 = std::min(span.y0, y0), span.x1 = std::max(span.x1, x1), span.y1 = std::max(span.y1, y1);
        }
        return span;
    }
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, samples ? g.shadow_ms_pipeline : g.shadow_pipeline);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_layout, 0, 1, samples ? &g.ms_post_set : mirror ? &g.rvm_post_set : &g.post_set, 0,
                            nullptr);
    if (g.light_set) vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_layout, 2, 1, &g.light_set, 0, nullptr);
    if (g.occ_ok) vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_layout, 3, 1, &g.occ_set, 0, nullptr);
    for (const NativeShadow &s : frame.shadows) {
        if (s.target != target) continue;
        if (s.kind == 1 && which == SH_REST) continue;     // laid on from the half image already
        ShadowPush p;
        VkViewport vp;
        VkRect2D sc;
        VkDescriptorSet set;
        if (!prepare(s, p, vp, sc, set)) continue;
        vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_layout, 1, 1, &set, 0, nullptr);
        vkCmdSetViewport(g.cmd, 0, 1, &vp);
        vkCmdSetScissor(g.cmd, 0, 1, &sc);
        vkCmdPushConstants(g.cmd, g.shadow_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
        vkCmdDraw(g.cmd, 3, 1, 0, 0);
    }
    return span;
}

// the targets 8..13 that have strips this frame
// The mirror's depth as it is now, for its soft sprites (rvm_draws; between two of the mirror's passes), as copy_depth_soft's
static void copy_depth_rvm()
{
    const auto copy_layout = [](VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst) {
        VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = src;
        b.dstAccessMask = dst;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = g.rvm_depth_copy;
        b.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    };
    pass_barrier();
    depth_image_barrier(g.rvm_depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    copy_layout(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy c = {};
    c.srcSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
    c.dstSubresource = c.srcSubresource;
    c.extent = {(uint32_t)g.rvm_w, (uint32_t)g.rvm_h, 1};
    vkCmdCopyImage(g.cmd, g.rvm_depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.rvm_depth_copy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    g_graph_depth++;
    copy_layout(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    depth_image_barrier(g.rvm_depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    pass_barrier();
}

// The mirror's draws [from, to) inside its open pass, left open. The working build's Optimized particles (2026-12-02, the user's
// "шаг 1 и 2": his log had the mirror at 4-5 ms in the frames with smoke, 0.6-1 without): the mirror's soft sprites as the picture's
// are. Till now the mirror drew them as the game's flat sprites at its full size (the balls were the picture's only). Now: a copy of
// the mirror's depth before its first, then each run of them (one after another; the mirror's other draws end a run) into the
// smoke's image at 1 / 4 of the mirror and laid over it by native_smoke_mix.frag, the picture's way; a run of few pixels (under
// HP2_SMOKEFULL, as the picture's) drawn as soft balls at the mirror's own size. Other particle settings: as before.
// plan not null ("written once"): nothing drawn, only the pieces it would draw put into plan, by the same way through the runs
// (g_soft_rvm and g_smoke_low go as they would; draw_env_views puts them back)
static void rvm_draws(const NativeFrame &frame, size_t from, size_t to, std::vector<SegKey> *plan = nullptr)
{
    if (to > frame.draws.size()) to = frame.draws.size();
    const auto view = [&](VkRenderPass pass, size_t a, size_t b) {
        if (plan) seg_pieces(*plan, pass, 7, g.rvm_w, g.rvm_h, a, std::min(b, frame.draws.size()), seg_state(g_soft_now, g_soft_rvm, g_smoke_low));
        else seg_draw(frame, pass, 7, g.rvm_w, g.rvm_h, a, b);
    };
    const int s = g.smoke_ok && g.soft_ok && g.rvm_soft_set ? native_smoke_scale() : 1;
    if (s <= 1) {
        view(g.env_pass, from, to);
        return;
    }
    static const double small_px = getenv("HP2_SMOKEFULL") ? atof(getenv("HP2_SMOKEFULL")) : 500000.0;
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g.env_pass_load;
    rb.framebuffer = g.rvm_fb;
    rb.renderArea.extent = {(uint32_t)g.rvm_w, (uint32_t)g.rvm_h};
    const auto low = [](const NativeDraw &d) {
        return d.count && d.target == 7 && (d.flags & kSoftKinds) && !d.depth_write && (d.blend == NB_ALPHA || d.blend == NB_ADD) &&
               !(d.flags & (0x40 | 0x100));
    };
    const float mw = (float)g.rvm_w, mh = (float)g.rvm_h;
    size_t at = from;
    for (size_t i = from; i < to;) {
        if (!low(frame.draws[i])) {
            i++;
            continue;
        }
        // the run, and where its sprites are on the mirror and how many pixels they cover (as the picture's run, native.vert's corners)
        bool known = true, boxed = false;
        float bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
        double area = 0;
        const auto add = [&](const NativeDraw &d) {
            if (!(d.flags & kSoft2dFlag) || (d.flags & kParticleFlag) || d.indexed || d.ranges || d.clip_local || d.count % 3 ||
                (size_t)d.first + d.count > frame.vertices.size() || (d.mid_verts && (size_t)d.mid_first + d.count > frame.vertices.size())) {
                known = false;
                return;
            }
            float c[16];
            picture_clip(c, d);
            if (c[3] != 0.0f || c[7] != 0.0f || c[11] != 0.0f || c[15] != 1.0f) {
                known = false;
                return;
            }
            // the frame's place, the halfway copy's, and this picture's own (as the picture's run has them)
            const bool here = g_between && g_pic_f < 1.0f && d.mid_verts;
            const float t = 2.0f * g_pic_f - 1.0f;
            for (int pass = 0; pass < (d.mid_verts ? (here ? 3 : 2) : 1); pass++) {
                const NativeVertex *v = &frame.vertices[pass == 1 ? d.mid_first : d.first], *h = &frame.vertices[d.mid_first];
                for (uint32_t k = 0; k < d.count; k += 3) {
                    float px[3], py[3];
                    for (int j = 0; j < 3; j++) {
                        NativeVertex q = v[k + j];
                        if (pass == 2) {
                            const NativeVertex &m = h[k + j];
                            const float den = (d.flags & kMidWFlag) ? 1.0f + t * (m.w - 1.0f) : 1.0f, r = (d.flags & kMidWFlag) ? m.w : 1.0f;
                            if (den <= 1.0e-4f) continue;
                            q.x = (m.x + t * (r * q.x - m.x)) / den, q.y = (m.y + t * (r * q.y - m.y)) / den, q.z = (m.z + t * (r * q.z - m.z)) / den;
                        }
                        px[j] = (c[0] * q.x + c[4] * q.y + c[8] * q.z + c[12] + 1.0f) * 0.5f * mw;
                        py[j] = (c[1] * q.x + c[5] * q.y + c[9] * q.z + c[13] + 1.0f) * 0.5f * mh;
                        if (!boxed) bx0 = bx1 = px[j], by0 = by1 = py[j], boxed = true;
                        bx0 = std::min(bx0, px[j]), bx1 = std::max(bx1, px[j]);
                        by0 = std::min(by0, py[j]), by1 = std::max(by1, py[j]);
                    }
                    if (pass == 0) area += 0.5 * fabs((double)(px[1] - px[0]) * (py[2] - py[0]) - (double)(px[2] - px[0]) * (py[1] - py[0]));
                }
            }
        };
        size_t end = i + 1;
        add(frame.draws[i]);
        for (size_t j = i + 1; j < to; j++) {
            const NativeDraw &e = frame.draws[j];
            if (!e.count || e.target != 7) continue;
            if (!low(e)) break;
            add(e);
            end = j + 1;
        }
        view(g.env_pass, at, i);
        if (!plan) part_mark(GP_MIRROR_SMOKE);
        if (!g_soft_rvm) {                  // the copy, once a frame, before the mirror's first
            if (!plan) {
                end_pass(g.cmd);
                copy_depth_rvm();
                vkCmdBeginRenderPass(g.cmd, &rb, pass_contents());
            }
            g_soft_rvm = true;
        }
        if (known && area < small_px) {
            view(g.env_pass, i, end);
        } else if (plan) {
            g_smoke_low = s;
            view(g.smoke_pass, i, end);
            g_smoke_low = 0;
        } else {
            end_pass(g.cmd);
            pass_barrier();
            VkClearValue none = {};
            none.color.float32[3] = 1.0f;
            const uint32_t lw = std::min((uint32_t)ceilf(mw / (float)s), (uint32_t)g.smoke_w), lh = std::min((uint32_t)ceilf(mh / (float)s), (uint32_t)g.smoke_h);
            VkRenderPassBeginInfo kb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            kb.renderPass = g.smoke_pass;
            kb.framebuffer = g.smoke_fb;
            kb.renderArea.extent = {lw, lh};
            kb.clearValueCount = 1;
            kb.pClearValues = &none;
            vkCmdBeginRenderPass(g.cmd, &kb, pass_contents());
            g_smoke_low = s;
            view(g.smoke_pass, i, end);
            g_smoke_low = 0;
            end_pass(g.cmd);
            pass_barrier();
            vkCmdBeginRenderPass(g.cmd, &rb, pass_contents());
            in_pass(g.env_pass_load, [&] {
            VkViewport whole = {0, 0, mw, mh, 0, 1};
            VkRect2D all = {{0, 0}, {(uint32_t)g.rvm_w, (uint32_t)g.rvm_h}};
            if (known && boxed) {
                const float m = 2.0f * (float)s + 2.0f;
                const int x0 = (int)std::max(floorf(bx0 - m), 0.0f), y0 = (int)std::max(floorf(by0 - m), 0.0f);
                const int x1 = (int)std::min(ceilf(bx1 + m), mw), y1 = (int)std::min(ceilf(by1 + m), mh);
                all = x1 > x0 && y1 > y0 ? VkRect2D{{x0, y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}} : VkRect2D{{0, 0}, {0, 0}};
            }
            vkCmdSetViewport(g.cmd, 0, 1, &whole);
            vkCmdSetScissor(g.cmd, 0, 1, &all);
            vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.smoke_mix_pipeline);
            const VkDescriptorSet mix_sets[2] = {g.smoke_set, g.rvm_soft_set};
            vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.smoke_mix_layout, 0, 2, mix_sets, 0, nullptr);
            const float k[8] = {1.0f / ((float)s * (float)g.smoke_w), 1.0f / ((float)s * (float)g.smoke_h), ((float)lw - 0.5f) / (float)g.smoke_w,
                                ((float)lh - 0.5f) / (float)g.smoke_h, (float)s, (float)lw, (float)lh, 0.0f};
            vkCmdPushConstants(g.cmd, g.smoke_mix_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof k, k);
            if (all.extent.width && all.extent.height) vkCmdDraw(g.cmd, 3, 1, 0, 0);
            });
        }
        at = i = end;
    }
    view(g.env_pass, at, to);
}

static void draw_env_views(const NativeFrame &frame, VkDeviceSize &)
{
    // the mirror first: nothing in it reads it
    bool has_rvm = false;
    for (const NativeDraw &d : frame.draws)
        if (d.count && d.target == 7) has_rvm = true;
    bool has[6] = {};
    for (const NativeDraw &d : frame.draws)
        if (d.count && d.target >= 8 && d.target <= 13) has[d.target - 8] = true;
    // "Written once" (his "вариант А", 2026-12-03): the pieces of the mirror and of the reflections' views planned first, by the same
    // way as they are drawn below (the mirror's smoke runs and the copy of its depth, the mirror there for the views after it), and
    // written all at once on the workers; the drawing below then finds them
    if (g_reuse) {
        static std::vector<SegKey> plan;
        plan.clear();
        const bool soft_was = g_soft_rvm, rvm_was = g.rvm_ready;
        if (has_rvm) {
            bool shadows = false;
            for (const NativeShadow &s : frame.shadows) shadows |= s.target == 7;
            const size_t cut = shadows ? std::min((size_t)frame.rvm_shadow_at, frame.draws.size()) : frame.draws.size();
            g_soft_rvm = false;
            rvm_draws(frame, 0, cut, &plan);
            g.rvm_ready = true;
            if (shadows && cut < frame.draws.size()) rvm_draws(frame, cut, SIZE_MAX, &plan);
        }
        for (int i = 0; i < 6; i++)
            if (has[i]) seg_pieces(plan, g.env_pass, 8 + i, ENV_SIZE, ENV_SIZE, 0, frame.draws.size(), seg_state(g_soft_now, g_soft_rvm, 0));
        g_soft_rvm = soft_was, g.rvm_ready = rvm_was, g_smoke_low = 0;
        segs_prepare(frame, plan);
    }
    if (has_rvm) {
        part_mark(GP_MIRROR);               // the line's "of them the mirror" (the working build, 2026-12-02)
        VkClearValue clear[2] = {};
        clear[0].color.float32[3] = 128 / 255.0f;
        VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rb.renderPass = g.env_pass;
        rb.framebuffer = g.rvm_fb;
        rb.renderArea.extent = {(uint32_t)g.rvm_w, (uint32_t)g.rvm_h};
        rb.clearValueCount = 2;
        rb.pClearValues = clear;
        // Shadows: High: the mirror's go over what is drawn before NativeFrame::rvm_shadow_at, and the rest of the mirror (its
        // smoke, sparks, flares) is drawn after them, over them
        bool rvm_shadows = false;
        for (const NativeShadow &s : frame.shadows) rvm_shadows |= s.target == 7;
        const size_t rvm_cut = rvm_shadows ? std::min((size_t)frame.rvm_shadow_at, frame.draws.size()) : frame.draws.size();
        g_soft_rvm = false;
        vkCmdBeginRenderPass(g.cmd, &rb, pass_contents());
        rvm_draws(frame, 0, rvm_cut);
        end_pass(g.cmd);
        g.rvm_ready = true;
        if (rvm_shadows) {
            if (g_part_cur == GP_MIRROR_SMOKE) part_mark(GP_MIRROR);
            pass_barrier();
            depth_image_barrier(g.rvm_depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            VkRenderPassBeginInfo sb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            sb.renderPass = g.rvm_post_pass;
            sb.framebuffer = g.rvm_post_fb;
            sb.renderArea.extent = {(uint32_t)g.rvm_w, (uint32_t)g.rvm_h};
            vkCmdBeginRenderPass(g.cmd, &sb, VK_SUBPASS_CONTENTS_INLINE);
            draw_shadows(frame, 7, true);
            end_pass(g.cmd);
            pass_barrier();
            depth_image_barrier(g.rvm_depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
            if (rvm_cut < frame.draws.size()) {
                rb.renderPass = g.env_pass_load;
                rb.clearValueCount = 0;
                vkCmdBeginRenderPass(g.cmd, &rb, pass_contents());
                rvm_draws(frame, rvm_cut, SIZE_MAX);
                end_pass(g.cmd);
            }
        }
        static const bool shot_images = getenv("HP2_NATIVESHOT") != nullptr;
    if (shot_images && !g.hdr) {
            image_barrier(g.rvm, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkBufferImageCopy copy = {};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {(uint32_t)g.rvm_w, (uint32_t)g.rvm_h, 1};
            vkCmdCopyImageToBuffer(g.cmd, g.rvm, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.rvm_rb, 1, &copy);
            image_barrier(g.rvm, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                          VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        }
    }
    part_mark(GP_REFLECT);
    // TEMP (HP2_ENVLOG=<frames>): the alpha bit the views hold, which decides on the GS what of a view is folded into the sphere map. The
    // views copied the last time are counted first (their frame is long done), then this frame's are copied.
    static const int env_log_every = getenv("HP2_ENVLOG") ? std::max(atoi(getenv("HP2_ENVLOG")), 30) : 0;
    bool env_log_now = false;
    if (env_log_every && g.frame % env_log_every == 0) {
        if (!g_env_log_rb) make_buffer(g_env_log_rb, &g_env_log_map, 6 * 128 * 128 * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);    // room for either size
        if (g_env_log_rb && g_env_log_have) {
            fprintf(g_hle_log, "envlog: frame %llu, pixels with the alpha bit clear (drawn / the clear's grey kept), of 4096:", (unsigned long long)g.frame - env_log_every);
            for (int i = 0; i < 6; i++) {
                if (!(g_env_log_have >> i & 1)) continue;
                const uint8_t *px = (const uint8_t *)g_env_log_map + (size_t)i * ENV_SIZE * ENV_SIZE * 4;
                const int grey = (96 + 16 * i) & 0xf8;
                int drawn = 0, kept = 0;
                for (int k = 0; k < ENV_SIZE * ENV_SIZE; k++)
                    if (px[k * 4 + 3] < 128) (px[k * 4] == grey && px[k * 4 + 1] == grey && px[k * 4 + 2] == grey ? kept : drawn)++;
                fprintf(g_hle_log, " view %d: %d / %d;", i, drawn, kept);
            }
            fputc(10, g_hle_log);
            // what was drawn into the views: each texture once, with what its alpha comes from
            std::string seen;
            for (const NativeDraw &d : frame.draws) {
                if (!d.count || d.target < 8 || d.target > 13) continue;
                char one[160];
                snprintf(one, sizeof one, " %s(blend %d atest %d flags %x)", d.tex ? d.tex->name : "-", d.blend, d.alpha_test, d.flags);
                if (seen.find(one) == std::string::npos && seen.size() < 3000) seen += one;
            }
            fprintf(g_hle_log, "envlog: drawn into the views:%s", seen.c_str());
            fputc(10, g_hle_log);
            fflush(g_hle_log);
        }
        g_env_log_have = 0;
        env_log_now = g_env_log_rb != VK_NULL_HANDLE;
    }
    for (int i = 0; i < 6; i++) {
        if (!has[i]) continue;
        VkClearValue clear[2] = {};
        float grey = (float)(((96 + 16 * i) & 0xf8)) / 255.0f;      // 0x60, 0x90, 0xb0 ...: seen in the GS's stream; its alpha bit is clear
        clear[0].color.float32[0] = clear[0].color.float32[1] = clear[0].color.float32[2] = grey;
        VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rb.renderPass = g.env_pass;
        rb.framebuffer = g.env_fb[i];
        rb.renderArea.extent = {(uint32_t)ENV_SIZE, (uint32_t)ENV_SIZE};
        rb.clearValueCount = 2;
        rb.pClearValues = clear;
        vkCmdBeginRenderPass(g.cmd, &rb, pass_contents());
        seg_draw(frame, g.env_pass, 8 + i, ENV_SIZE, ENV_SIZE, 0);
        end_pass(g.cmd);
        g.env_ready[i] = true;
        g.env_drawn_now[i] = true;
        if (env_log_now && !g.hdr) {
            image_barrier(g.env[i], 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkBufferImageCopy copy = {};
            copy.bufferOffset = (VkDeviceSize)i * ENV_SIZE * ENV_SIZE * 4;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {(uint32_t)ENV_SIZE, (uint32_t)ENV_SIZE, 1};
            vkCmdCopyImageToBuffer(g.cmd, g.env[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_env_log_rb, 1, &copy);
            image_barrier(g.env[i], 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                          VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
            g_env_log_have |= 1 << i;
        }
    }
}

// CreateEnvMap, CreateBackEnvMap: each view drawn this frame but view 2 by its grid, then view 2 round the rim
static void fold_sphere_map(const NativeFrame &frame)
{
    if (!g.sphere_ready) {
        image_barrier(g.sphere, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkClearColorValue black = {};
        VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(g.cmd, g.sphere, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
        image_barrier(g.sphere, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        g.sphere_ready = true;
    }
    // RefSample: x y z s t u v; a grid is 7 by 7 with its last row and column unused
    FoldVertex *out = (FoldVertex *)g.fold_map;
    int first[10] = {}, count[10] = {}, n = 0;
    auto grid = [&](const uint8_t *base, int which) {
        first[which] = n;
        auto at = [&](int r, int c) {
            float q[7];
            memcpy(q, base + (r * 7 + c) * 28, sizeof q);
            // XYZ2 is the whole pixel, trunc(s * 256 - 128 + 2048) on a target at 1920: the PS2's pixel whatever the map's size here, so
            // a larger map is the same picture, finer
            out[n++] = {std::floor(q[3] * 256.0f) / 256.0f, std::floor(q[4] * 256.0f) / 256.0f, q[5], q[6]};
        };
        for (int r = 0; r < 5; r++)
            for (int c = 0; c < 5; c++) {
                at(r, c);
                at(r, c + 1);
                at(r + 1, c);
                at(r + 1, c);
                at(r, c + 1);
                at(r + 1, c + 1);
            }
        count[which] = n - first[which];
    };
    for (int i = 0; i < 6; i++) grid((const uint8_t *)frame.samples + (size_t)i * 49 * 28, i);
    for (int i = 0; i < 4; i++) grid((const uint8_t *)frame.back_samples + (size_t)i * 49 * 28, 6 + i);
    VkDeviceSize zero = 0;
    // a view at a time, each over the map as the one before left it
    auto fold = [&](int view, int from, int vertices) {
        image_barrier(g.sphere, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        image_barrier(g.sphere_prev, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkImageBlit bl = {};
        bl.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        bl.srcOffsets[1] = {SPHERE_SIZE, SPHERE_SIZE, 1};
        bl.dstSubresource = bl.srcSubresource;
        bl.dstOffsets[1] = {SPHERE_SIZE, SPHERE_SIZE, 1};
        vkCmdBlitImage(g.cmd, g.sphere, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.sphere_prev, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_NEAREST);
        image_barrier(g.sphere_prev, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        image_barrier(g.sphere, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
        VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rb.renderPass = g.fold_pass;
        rb.framebuffer = g.sphere_fb;
        rb.renderArea.extent = {(uint32_t)SPHERE_SIZE, (uint32_t)SPHERE_SIZE};
        vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
        VkViewport vp = {0, 0, (float)SPHERE_SIZE, (float)SPHERE_SIZE, 0, 1};
        VkRect2D sc = {{0, 0}, {(uint32_t)SPHERE_SIZE, (uint32_t)SPHERE_SIZE}};
        vkCmdSetViewport(g.cmd, 0, 1, &vp);
        vkCmdSetScissor(g.cmd, 0, 1, &sc);
        vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.fold_pipeline);
        vkCmdBindVertexBuffers(g.cmd, 0, 1, &g.fold_vb, &zero);
        VkDescriptorSet sets[2] = {g.env_set[view], g.sphere_prev_set};
        vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.fold_layout, 0, 2, sets, 0, nullptr);
        int linear = frame.env_linear;
        vkCmdPushConstants(g.cmd, g.fold_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof linear, &linear);
        vkCmdDraw(g.cmd, vertices, 1, from, 0);
        end_pass(g.cmd);
    };
    for (int i = 0; i < 6; i++)
        if (i != 2 && g.env_drawn_now[i]) fold(i, first[i], count[i]);
    if (g.env_drawn_now[2])
        for (int i = 0; i < 4; i++) fold(2, first[6 + i], count[6 + i]);
    memset(g.env_drawn_now, 0, sizeof g.env_drawn_now);
    static const bool shot_images = getenv("HP2_NATIVESHOT") != nullptr;
    if (shot_images) {
        image_barrier(g.sphere, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy copy = {};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {(uint32_t)SPHERE_SIZE, (uint32_t)SPHERE_SIZE, 1};
        vkCmdCopyImageToBuffer(g.cmd, g.sphere, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.sphere_rb, 1, &copy);
        image_barrier(g.sphere, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                      VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    }
}

// ---- HP2_NATIVESHOT=<file with %d>: pictures of the renderer -------------------------------------
// Every HP2_NATIVESHOTN frames (150): n, this frame's picture, finished; s, the sphere map; r, the mirror.
static void write_bmp(const std::string &path, const void *px, int w, int h)
{
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) return;
    uint32_t size = (uint32_t)w * h * 4;
    uint8_t head[54] = {'B', 'M'};
    uint32_t v[] = {size + 54, 0, 54, 40, (uint32_t)w, (uint32_t)-h, 1u | 32u << 16, 0, size};
    memcpy(head + 2, v, sizeof v);
    fwrite(head, 1, 54, f);
    fwrite(px, 1, size, f);
    fclose(f);
}

// HP2_PIXAB=<dir>: every 120 frames the scene twice, the old shaders' then the new, and the two pictures compared to the pixel; the frames
// that differ go to <dir> as a.bmp / b.bmp pairs
static VkBuffer g_cmp_buf[2];
static void *g_cmp_map[2];
static bool g_cmp_pending;
static uint64_t g_cmp_frames, g_cmp_differ;

static void copy_color_to(int which)
{
    if (g.hdr) return;                      // its buffers are 4 bytes a pixel; the picture is 8 then
    if (!g_cmp_buf[which] && !make_buffer(g_cmp_buf[which], &g_cmp_map[which], (VkDeviceSize)W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT)) return;
    all_barrier();
    VkBufferImageCopy copy = {};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {(uint32_t)W, (uint32_t)H, 1};
    vkCmdCopyImageToBuffer(g.cmd, g.color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_cmp_buf[which], 1, &copy);
    all_barrier();
}

static void write_bmp(const std::string &path, const void *px, int w, int h);

static void compare_pictures()
{
    if (!g_cmp_pending || !g_cmp_map[0] || !g_cmp_map[1]) return;
    g_cmp_pending = false;
    const uint8_t *a = (const uint8_t *)g_cmp_map[0], *b = (const uint8_t *)g_cmp_map[1];
    size_t differ = 0;
    int most = 0;
    for (size_t i = 0; i < (size_t)W * H; i++) {
        bool d = false;
        for (int c = 0; c < 3; c++) {
            int k = abs((int)a[i * 4 + c] - (int)b[i * 4 + c]);
            if (k) d = true;
            if (k > most) most = k;
        }
        differ += d;
    }
    g_cmp_frames++;
    if (differ) g_cmp_differ++;
    fprintf(g_hle_log, "native: pixab frame %llu: %zu pixels differ, by up to %d; %llu of %llu compared frames differ\n", (unsigned long long)g.frame - 1,
            differ, most, (unsigned long long)g_cmp_differ, (unsigned long long)g_cmp_frames);
    static int saved;
    if (differ && saved < 6) {
        saved++;
        char p[512];
        snprintf(p, sizeof p, "%s/%03d_new.bmp", getenv("HP2_PIXAB"), saved);
        write_bmp(p, a, W, H);
        snprintf(p, sizeof p, "%s/%03d_old.bmp", getenv("HP2_PIXAB"), saved);
        write_bmp(p, b, W, H);
    }
}

#ifdef HP2_DEBUGCAM
// ---- Photo Mode's screenshot (photomode.cpp, a trial build's) -----------------------------------------
// The next frame's own picture (not one drawn between frames), as the window gets it: after SMAA and the grade, with the game's 2D. Cut
// to the game's picture (the 4:3 middle unless the race is wide, the rows the window shows), opaque, and written as a PNG on a thread
// of its own. photomode.cpp hides its hints a few frames before it asks.
static std::mutex g_photo_mu;
static std::wstring g_photo_path;
static std::atomic<int> g_photo_state{0};   // 0 none, 1 asked, 2 copied in this frame, 3 being written
static int g_photo_from, g_photo_across, g_photo_rows;
void native_photo_shot(const std::wstring &path)
{
    std::lock_guard<std::mutex> lock(g_photo_mu);
    g_photo_path = path;
    g_photo_state = 1;
}
void native_photo_cancel()                  // Photo Mode left before the picture was taken: none
{
    int asked = 1;
    g_photo_state.compare_exchange_strong(asked, 0);
}
bool native_photo_busy()                    // not taken yet (being written is not busy: the picture is copied)
{
    const int st = g_photo_state;
    return st == 1 || st == 2;
}
static void photo_write()
{
    if (g_photo_state != 2) return;
    vkWaitForFences(g.dev, 1, &g.fence, VK_TRUE, UINT64_MAX);
    // Here only the rows, whole, as they are (B, G, R, A): the colours' order and the PNG on the writer's thread, so the renderer
    // goes on at once (the byte-at-a-time copy here was most of the 1.95 s the picture stood still)
    const int w = g_photo_across, h = g_photo_rows, from = g_photo_from;
    std::vector<uint8_t> rgba((size_t)w * h * 4);
    const uint8_t *src = (const uint8_t *)g.rb_map;
    for (int y = 0; y < h; y++) memcpy(&rgba[(size_t)y * w * 4], src + ((size_t)y * W + from) * 4, (size_t)w * 4);
    std::wstring path;
    {
        std::lock_guard<std::mutex> lock(g_photo_mu);
        path = g_photo_path;
    }
    g_photo_state = 3;
    std::thread([path, w, h, px = std::move(rgba)]() mutable {
        for (size_t i = 0; i < px.size(); i += 4) std::swap(px[i], px[i + 2]), px[i + 3] = 255;
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
        const bool ok = install_write_png(path, w, h, px);
        fprintf(g_hle_log, "photo: %s %dx%d %ls\n", ok ? "saved" : "NOT saved", w, h, path.c_str());
        int writing = 3;
        g_photo_state.compare_exchange_strong(writing, 0);
    }).detach();
}
#endif

static bool g_frame_dumping;                // this frame's NativeFrame::dumping
static void shot_this_frame()
{
    static const char *shot = getenv("HP2_NATIVESHOT");
    static const int every = getenv("HP2_NATIVESHOTN") ? atoi(getenv("HP2_NATIVESHOTN")) : 150;
    static int frames;
    const bool forced = g_frame_dumping;
    if (!shot || (++frames % every && !forced)) return;
    vkWaitForFences(g.dev, 1, &g.fence, VK_TRUE, UINT64_MAX);
    char path[512];
    static int presses;
    snprintf(path, sizeof path, shot, forced ? 900 + presses++ : frames / every);     // F11: 900, 901 ...
    std::string name = path;
    size_t slash = name.find_last_of("\\/");
    size_t base = slash == std::string::npos ? 0 : slash + 1;
    auto named = [&](char first) {
        std::string n = name;
        if (n.size() > base) n[base] = first;
        return n;
    };
    write_bmp(named('n'), g.rb_map, W, H);
    write_bmp(named('s'), g.sphere_rb_map, SPHERE_SIZE, SPHERE_SIZE);
    write_bmp(named('r'), g.rvm_rb_map, g.rvm_w, g.rvm_h);
}

// ---- the window ----------------------------------------------------------------------------------
// The window's swapchain, for a client area of w x h. Everything a driver may choose its own way is chosen here, so that the window is shown
// the same on every card:
//  - its size is the surface's own (the process is DPI aware, window_dpi_aware: the client area in real pixels);
//  - 8 bits a channel in sRGB, never a wide or HDR colour space a driver may list first;
//  - the driver is told not to take the screen for itself when the window covers it (VK_EXT_full_screen_exclusive, "disallowed"): NVIDIA's
//    and AMD's do by themselves otherwise, Intel's does not, and an exclusive screen has its own rules (its size is a display mode, it is
//    lost on Alt+Tab, overlays and the driver's scaling take part);
//  - opaque: the picture's alpha is 1 by then (opaque_picture).
// It is made again when the window's size changes, or the driver says it is out of date; "suboptimal" alone only if the surface's size is no
// longer the swapchain's (native_vk_draw): a driver that keeps saying it would have it made on every frame.
static void win_targets_drop();
static bool win_pass_for(VkFormat format);
static const bool g_win_pass_on = !(getenv("HP2_WINDOWPASS") && atoi(getenv("HP2_WINDOWPASS")) == 0);

static void make_swapchain(int w, int h)
{
    vkDeviceWaitIdle(g.dev);
    // the views of the old images first: D3D11's swapchain is made again at another size only with nothing holding its buffers
    win_targets_drop();
    g.swap_cw = w, g.swap_ch = h;
    g.swap_stale = g.swap_check = false;
    auto drop = [] {
        win_targets_drop();
        if (g.swapchain) vkDestroySwapchainKHR(g.dev, g.swapchain, nullptr);
        g.swapchain = VK_NULL_HANDLE;
        g.swap_images.clear();
    };
    static int told;
    if (g.surface_lost) {
        drop();
        vkDestroySurfaceKHR(g.instance, g.surface, nullptr);
        g.surface = VK_NULL_HANDLE;
#ifdef _WIN32
        auto make_surface = (PFN_vkCreateWin32SurfaceKHR)gipa(g.instance, "vkCreateWin32SurfaceKHR");
        VkWin32SurfaceCreateInfoKHR surf = {VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
        surf.hinstance = GetModuleHandleA(nullptr);
        surf.hwnd = (HWND)window_handle();
        if (!make_surface || make_surface(g.instance, &surf, nullptr, &g.surface)) {
            g.surface = VK_NULL_HANDLE;
            return;                             // lost still: the next try makes it
        }
#else
        if (window_surface_lost() || !make_android_surface()) return;      // no window yet: the next try makes it
#endif
        g.surface_lost = false;
        VkBool32 shows = VK_FALSE;              // the spec's: asked of a surface before a swapchain is made on it
        vkGetPhysicalDeviceSurfaceSupportKHR(g.phys, g.family, g.surface, &shows);
        fprintf(g_hle_log, "native: the window's surface was lost and is made again\n");
    }
    VkSurfaceCapabilitiesKHR caps;
    VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g.phys, g.surface, &caps);
    if (r) {
        if (r == VK_ERROR_SURFACE_LOST_KHR) g.surface_lost = true;
        if (told++ < 20) fprintf(g_hle_log, "native: the surface does not answer (%d)\n", (int)r);
        drop();
        return;
    }
    uint32_t n = 64;
    VkSurfaceFormatKHR formats[64];
    vkGetPhysicalDeviceSurfaceFormatsKHR(g.phys, g.surface, &n, formats);
    if (!n) {
        drop();
        return;
    }
    // BGRA as the picture is, else RGBA, else whatever is 8-bit sRGB's, else the first: the blit converts
    VkSurfaceFormatKHR format = formats[0];
    int best = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (formats[i].colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) continue;
        const int rank = formats[i].format == VK_FORMAT_B8G8R8A8_UNORM ? 3 : formats[i].format == VK_FORMAT_R8G8B8A8_UNORM ? 2 : 1;
        if (rank > best) best = rank, format = formats[i];
    }
    // HDR on and the display in HDR (display_hdr_check): scRGB, half floats linear, where the driver has it (Windows' own way), else HDR10.
    // Drawn into by native_hdr.frag, so only a window that may be drawn into.
    display_hdr_check();
    g.swap_want_hdr = hdr_active() && !hdr_compare();     // (the comparison: an SDR window)
    g.swap_hdr = 0;
    if (g.swap_want_hdr && (caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) {
        for (uint32_t i = 0; i < n; i++) {
            if (formats[i].format == VK_FORMAT_R16G16B16A16_SFLOAT && formats[i].colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT) {
                format = formats[i], g.swap_hdr = 1;
                break;
            }
            if ((formats[i].format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || formats[i].format == VK_FORMAT_A2R10G10B10_UNORM_PACK32) &&
                formats[i].colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT && !g.swap_hdr)
                format = formats[i], g.swap_hdr = 2;
        }
        if (!g.swap_hdr) {
            static int told_hdr;
            if (told_hdr++ < 3) fprintf(g_hle_log, "native: HDR: the window has no scRGB or HDR10 format (%u formats), shown in SDR\n", n);
        }
    }
    g.swap_bpp = g.swap_hdr == 1 ? 8 : 4;
    uint32_t m = 8;
    VkPresentModeKHR modes[8];
    vkGetPhysicalDeviceSurfacePresentModesKHR(g.phys, g.surface, &m, modes);
    // VSync (the setting): on, every driver's FIFO, the one mode they all have, a frame shown whole at the screen's refresh. Off, shown at
    // once (it may tear), or by a mailbox where the driver has no such mode. The game keeps its own time either way: a frame that finds no
    // image free is not shown, it does not wait.
    g.swap_vsync = g_cfg.vsync != 0;
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    if (!g.swap_vsync) {
        int best_mode = 0;
        for (uint32_t i = 0; i < m; i++) {
            const int rank = modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR ? 2 : modes[i] == VK_PRESENT_MODE_MAILBOX_KHR ? 1 : 0;
            if (rank > best_mode) best_mode = rank, mode = modes[i];
        }
    }
    VkSwapchainCreateInfoKHR ci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
#ifdef _WIN32
    VkSurfaceFullScreenExclusiveInfoEXT exclusive = {VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT};
    exclusive.fullScreenExclusive = VK_FULL_SCREEN_EXCLUSIVE_DISALLOWED_EXT;
    if (g.no_exclusive) ci.pNext = &exclusive;
#endif
    ci.surface = g.surface;
    ci.minImageCount = caps.minImageCount + 1;
    if (caps.maxImageCount && ci.minImageCount > caps.maxImageCount) ci.minImageCount = caps.maxImageCount;
    ci.imageFormat = format.format;
    ci.imageColorSpace = format.colorSpace;
    ci.imageExtent = caps.currentExtent;
    if (ci.imageExtent.width == UINT32_MAX)
        ci.imageExtent = {std::clamp((uint32_t)w, caps.minImageExtent.width, caps.maxImageExtent.width),
                          std::clamp((uint32_t)h, caps.minImageExtent.height, caps.maxImageExtent.height)};
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if ((g_win_pass_on || g.swap_hdr || hdr_compare()) && (caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
        ci.imageUsage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;      // and drawn into, by the one pass (blit_to_window)
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
#ifdef _WIN32
    ci.preTransform = caps.currentTransform;
#else
    // Android: the images as the window is (landscape), turned to the panel's own way by the screen's compositor (identity where it
    // takes it). Pre-rotation, the picture drawn turned (the panel's way, no turn after), is for after the first run on a phone
    ci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
#endif
    ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(caps.supportedCompositeAlpha & ci.compositeAlpha)) ci.compositeAlpha = (VkCompositeAlphaFlagBitsKHR)(caps.supportedCompositeAlpha & -(int)caps.supportedCompositeAlpha);
    g.swap_opaque = ci.compositeAlpha == VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    ci.presentMode = mode;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = g.swapchain;
    if (!ci.imageExtent.width || !ci.imageExtent.height) {      // a window with no area: nothing to show till it has one
        drop();
        return;
    }
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        if (told++ < 20) fprintf(g_hle_log, "native: the window's images cannot be copied to (usage %08x)\n", (unsigned)caps.supportedUsageFlags);
        drop();
        return;
    }
    VkSwapchainKHR made = VK_NULL_HANDLE;
    r = vkCreateSwapchainKHR(g.dev, &ci, nullptr, &made);
    drop();
    if (r) {
        if (r == VK_ERROR_SURFACE_LOST_KHR) g.surface_lost = true;
        if (told++ < 20) fprintf(g_hle_log, "native: no swapchain (%d)\n", (int)r);
        return;
    }
    g.swapchain = made;
    g.swap_w = (int)ci.imageExtent.width;
    g.swap_h = (int)ci.imageExtent.height;
    g.swap_transform = ci.preTransform;
#ifndef _WIN32
    // (Android: the surface's turn as it was, so a turn of the phone the other way round makes the swapchain again and the driver's
    // "suboptimal" for the identity asked does not, every frame)
    g.swap_transform = caps.currentTransform;
#endif
    uint32_t count = 0;
    vkGetSwapchainImagesKHR(g.dev, made, &count, nullptr);
    g.swap_images.resize(count);
    vkGetSwapchainImagesKHR(g.dev, made, &count, g.swap_images.data());
    g.swap_images.resize(count);
    g.swap_format = format.format;
    // the one pass's targets: an 8-bit window that may be drawn into (the format of the picture's own, so the same values land)
    if ((ci.imageUsage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) &&
        (format.format == VK_FORMAT_B8G8R8A8_UNORM || format.format == VK_FORMAT_R8G8B8A8_UNORM || g.swap_hdr) && win_pass_for(format.format)) {
        g.swap_views.assign(count, VK_NULL_HANDLE);
        g.swap_fbs.assign(count, VK_NULL_HANDLE);
        for (uint32_t i = 0; i < count; i++) {
            VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = g.swap_images[i];
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vi.format = format.format;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            VkFramebufferCreateInfo fi = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fi.renderPass = g.win_pass;
            fi.attachmentCount = 1;
            fi.width = (uint32_t)g.swap_w;
            fi.height = (uint32_t)g.swap_h;
            fi.layers = 1;
            if (vkCreateImageView(g.dev, &vi, nullptr, &g.swap_views[i])) {
                g.swap_views[i] = VK_NULL_HANDLE;
                break;
            }
            fi.pAttachments = &g.swap_views[i];
            if (vkCreateFramebuffer(g.dev, &fi, nullptr, &g.swap_fbs[i])) {
                g.swap_fbs[i] = VK_NULL_HANDLE;
                break;
            }
        }
        if (std::find(g.swap_fbs.begin(), g.swap_fbs.end(), VK_NULL_HANDLE) != g.swap_fbs.end()) win_targets_drop();
    }
    // every one of them, in the log: a window that makes its swapchain again each frame shows here (the first 20, then each 100th)
    static unsigned made_n;
    if (++made_n <= 20 || made_n % 100 == 0)
        fprintf(g_hle_log, "native: swapchain %u: %d x %d for a window of %d x %d, format %d in colour space %d of %u, %u images, present mode %d, "
                           "alpha %x of %x, transform %x (the surface's own %x, P0), at frame %u\n", made_n, g.swap_w, g.swap_h, w, h, (int)format.format, (int)format.colorSpace, n,
                count, (int)mode, (unsigned)ci.compositeAlpha, (unsigned)caps.supportedCompositeAlpha, (unsigned)ci.preTransform,
                (unsigned)caps.currentTransform, g.frame);
}

// the FPS counter: 5 x 7 digits, drawn as pixels straight on the window's image
// ---- the GPU's time, by part of the frame (HP2_NATIVELOG's line): timestamps around the environment maps, the scene with its effects, the
// picture's own passes and the window. Read back a frame later, once its fence is through.
static VkQueryPool g_qpool;
static bool g_qpool_tried, g_qpool_written;
static double g_gpu_sum[5], g_gpu_max_total;
static int g_gpu_frames;

// ---- the counter's second number (2026-12-04, the user: "how many pictures our renderer can give at most now"): with VSync the
// pictures drawn are the screen's rate, whatever the renderer could do. Each second: a picture's cost to the renderer's thread
// with its waits left out (the copy of the vertices, the recording with the workers' pieces, the submit; not the wait for the
// card's fence, not the present, not the time between pictures) and its cost to the card (gpu_times_read: the frame's first
// timestamp to its last), on the mean; the pictures a second are 1000 over the larger of the two, the two frames in flight
// overlapping them. At 60 a second the card and the processor run at lower clocks than flat out, so it is less than they could
// give, not more. Without the card's timestamps (D3D11's layer may have none) the renderer's thread alone.
static double g_can_cpu, g_can_gpu;
static int g_can_cpu_n, g_can_gpu_n;
static int fps_can_read()
{
    const double cpu = g_can_cpu_n ? g_can_cpu / g_can_cpu_n : 0.0, gpu = g_can_gpu_n ? g_can_gpu / g_can_gpu_n : 0.0;
    g_can_cpu = g_can_gpu = 0.0;
    g_can_cpu_n = g_can_gpu_n = 0;
    const double ms = std::max(cpu, gpu);
    return ms > 0.01 ? (int)std::min(99999.0, 1000.0 / ms) : 0;
}
static size_t g_fx_count;

// ---- the GPU's frame by its parts, in the log as it is (2026-12-02: the user's goal of 60 frames on the UHD 630 at his settings,
// and the parts' cost known from his own races, with no switch to set). A timestamp where a part begins, the time to the next
// mark is that part's; read back with gpu_mark's, summed, and a line every 10 seconds: what a frame cost the GPU in each part,
// and what the CPU did meanwhile (its "game" includes the wait for the sun's depth, StuffSun, which is the GPU's too).
// an effect laid over the scene: its part
static int part_of_fx(int kind)
{
    return kind == FX_SHADOW ? GP_CAR_SHADOWS : kind == FX_AO || kind == FX_AO_WORLD ? GP_AO : kind == FX_FOG ? GP_FOG : kind == FX_DOF ? GP_DOF
           : kind == FX_BLOOM ? GP_BLOOM : GP_OTHER_FX;
}

static void parts_read()
{
    if (!g_part_pool || !g_part_written || g_part_n < 2) return;
    g_part_written = false;
    const bool deep = g_deep_parts;         // (the deep picture's: its own line, deep_read, not in the means)
    g_deep_parts = false;
    uint64_t t[kPartMarks];
    if (vkGetQueryPoolResults(g.dev, g_part_pool, 0, g_part_n, sizeof t, t, sizeof t[0], VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) return;
    for (uint32_t i = 1; i < g_part_n; i++)
        if (t[i] < t[i - 1]) return;
    const double ns = g.props.limits.timestampPeriod;
    double cur[GP_COUNT] = {};
    for (uint32_t i = 0; i + 1 < g_part_n; i++) cur[g_part_of[i]] += (double)(t[i + 1] - t[i]) * ns / 1e6;
    if (!deep)
        for (int i = 0; i < GP_COUNT; i++) g_part_sum[i] += cur[i];
    const double total = std::max(0.0, (double)(t[g_part_n - 1] - t[0]) * ns / 1e6 - cur[GP_SCREEN]);    // (without the wait for the screen)
    // the smoke's pixels of the same frame (smoke_query)
    uint64_t px = 0, all = 0, kinds[PK_COUNT] = {}, cars = 0;
    if (g_smoke_pool && g_smoke_n) {
        static uint64_t q[kSmokeQueries];
        if (vkGetQueryPoolResults(g.dev, g_smoke_pool, 0, g_smoke_n, sizeof q, q, sizeof q[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
            for (uint32_t i = 0; i < g_smoke_n; i++) {
                all += q[i];
                kinds[g_smoke_kind[i] & 7] += q[i];
                if (g_smoke_kind[i] & PK_CAR) cars += q[i];
            }
        px = kinds[PK_SMOKE];
        if (deep) memcpy(g_deep_fs, q, sizeof q[0] * std::min(g_smoke_n, (uint32_t)kSmokeQueries));
    }
    if (deep) {
        memcpy(g_deep_parts_ms, cur, sizeof cur);
        g_deep_total = total;
        g_deep_mean = g_part_frames ? g_part_total / g_part_frames : 0.0;
        g_deep_parts_got = true;
        return;
    }
    for (int k = 0; k < PK_COUNT; k++) g_part_kind_sum[k] += kinds[k];
    g_part_car_sum += cars;
    if (g_smoke_full) g_part_px_full = true;
    g_part_px_sum += px;
    g_part_all_sum += all;
    if (px > g_part_px_most) g_part_px_most = px, g_part_px_most_ms = cur[GP_SMOKE];
    g_part_total += total;
    if (total > g_part_max) {
        g_part_max = total;
        memcpy(g_part_worst, cur, sizeof cur);
        g_part_worst_px = px;
        g_part_worst_all = all;
        memcpy(g_part_kind_worst, kinds, sizeof kinds);
        g_part_car_worst = cars;
    }
    g_part_frames++;
}

// after each frame's submit: the CPU's side, and every 10 seconds the line
static void parts_frame(double game_ms, double wait_ms, size_t vertices, size_t draws)
{
    g_part_cpu[0] += game_ms, g_part_cpu[1] += wait_ms;
    g_part_verts += (double)vertices, g_part_draws += (double)draws;
    g_part_cpu_n++;
    const uint64_t now = GetTickCount64();
    if (!g_part_t0) g_part_t0 = now;
    if (now - g_part_t0 < 10000) return;
    if (g_part_frames && g_part_cpu_n) {
        const double n = g_part_frames, c = g_part_cpu_n;
        fprintf(g_hle_log, "native: gpu by part, a frame of the last %.0f s (%d frames, %.1f a second; %.2f M vertices, %.0f draws): %.1f ms, the longest %.1f = "
                           "shadow map %.1f, reflections %.1f (of them the mirror %.1f, its smoke %.1f), scene draws %.1f (of them the soft sprites, the smoke, %.1f; pixel shader runs %.2f M, %.1f screens), car shadows %.1f "
                           "(of them at half size %.1f, laid on %.1f, drawn at full size %.1f, the seams: passes and the depth turned %.1f), ambient occlusion %.1f, fog %.1f, soft sprites' depth %.1f, "
                           "other effects %.1f (of them the copies of the picture they read %.1f), SMAA %.1f, other post %.1f, window %.1f, uploads %.1f; the card idle waiting for this thread's commands %.1f; the card waiting for the window's image %.1f (not in the frame's time); "
                           "cpu: game %.1f, waiting for the gpu %.1f\n",
                (now - g_part_t0) / 1000.0, g_part_cpu_n, c * 1000.0 / (double)(now - g_part_t0), g_part_verts / c / 1e6, g_part_draws / c, g_part_total / n,
                g_part_max, g_part_sum[GP_SHADOW_MAP] / n, (g_part_sum[GP_REFLECT] + g_part_sum[GP_MIRROR] + g_part_sum[GP_MIRROR_SMOKE]) / n, (g_part_sum[GP_MIRROR] + g_part_sum[GP_MIRROR_SMOKE]) / n,
                g_part_sum[GP_MIRROR_SMOKE] / n, (g_part_sum[GP_DRAWS] + g_part_sum[GP_SMOKE]) / n,
                g_part_sum[GP_SMOKE] / n, g_part_all_sum / n / 1e6, g_part_all_sum / n / ((double)W * (double)H), (g_part_sum[GP_CAR_SHADOWS] + g_part_sum[GP_SH_HALF] + g_part_sum[GP_SH_APPLY] + g_part_sum[GP_SH_DRAWN]) / n,
                g_part_sum[GP_SH_HALF] / n, g_part_sum[GP_SH_APPLY] / n, g_part_sum[GP_SH_DRAWN] / n, g_part_sum[GP_CAR_SHADOWS] / n,
                g_part_sum[GP_AO] / n, g_part_sum[GP_FOG] / n, g_part_sum[GP_SOFT_DEPTH] / n, (g_part_sum[GP_OTHER_FX] + g_part_sum[GP_FX_COPY] + g_part_sum[GP_DOF] + g_part_sum[GP_BLOOM]) / n, g_part_sum[GP_FX_COPY] / n, g_part_sum[GP_SMAA] / n,
                g_part_sum[GP_POST] / n, g_part_sum[GP_WINDOW] / n, (g_part_sum[GP_UPLOAD] + g_part_sum[GP_OBJ_UP] + g_part_sum[GP_OBJ_CULL]) / n, g_part_sum[GP_FEED] / n, g_part_sum[GP_SCREEN] / n, g_part_cpu[0] / c, g_part_cpu[1] / c);
        // the scene's pixel shader runs by kind of pass (smoke_query), in screens: the mean, the longest frame's
        if (g_smoke_pool) {
            const double scr = (double)W * (double)H;
            auto m = [&](uint64_t v) { return (double)v / n / scr; };
            auto w1 = [&](uint64_t v) { return (double)v / scr; };
            const uint64_t *s = g_part_kind_sum, *x = g_part_kind_worst;
            fprintf(g_hle_log, "native: the scene's pixel shader runs by kind, screens a frame (the longest frame's): the first pass of opaque draws %.2f (%.2f), "
                               "alpha-tested %.2f (%.2f), blended %.2f (%.2f), the smoke %.2f (%.2f); passes after the first: the frame's alpha only %.2f (%.2f), "
                               "the road's shine %.2f (%.2f), the sphere map %.2f (%.2f); of all of them the cars' %.2f (%.2f); all %.2f (%.2f)\n",
                    m(s[PK_OPAQUE]), w1(x[PK_OPAQUE]), m(s[PK_ATEST]), w1(x[PK_ATEST]), m(s[PK_BLEND]), w1(x[PK_BLEND]), m(s[PK_SMOKE]), w1(x[PK_SMOKE]),
                    m(s[PK_ALPHA]), w1(x[PK_ALPHA]), m(s[PK_ROAD]), w1(x[PK_ROAD]), m(s[PK_SPHERE]), w1(x[PK_SPHERE]), m(g_part_car_sum), w1(g_part_car_worst),
                    m(g_part_all_sum), w1(g_part_worst_all));
        }
        // the working build (2026-12-02): what each view draws, for the reflections' cost (vertices are those drawn, strips' and own)
        fprintf(g_hle_log, "native: a frame's draws by view: the picture %.0f (%.2f M vertices), the mirror %.0f (%.2f M), the reflections' faces %.0f (%.2f M)\n",
                g_view_n[0][0] / c, g_view_n[0][1] / c / 1e6, g_view_n[1][0] / c, g_view_n[1][1] / c / 1e6, g_view_n[2][0] / c, g_view_n[2][1] / c / 1e6);
        // 2026-12-16: inside the parts (their sums are the line's above)
        fprintf(g_hle_log, "native: inside the parts, a measured picture: uploads %.2f ms = the vertices' and lights' copy with the rest %.2f, the world's "
                           "objects' upload %.2f, their cull %.2f; other effects %.2f = the depth of field %.2f, Bloom %.2f, the rest %.2f, the copies of "
                           "the picture they read %.2f (%.1f MB: %.1f GB/s); the car shadows at half size laid on over %.3f M pixels a picture by each "
                           "car's box, %.3f M by their common box (%s)\n",
                (g_part_sum[GP_UPLOAD] + g_part_sum[GP_OBJ_UP] + g_part_sum[GP_OBJ_CULL]) / n, g_part_sum[GP_UPLOAD] / n, g_part_sum[GP_OBJ_UP] / n,
                g_part_sum[GP_OBJ_CULL] / n, (g_part_sum[GP_OTHER_FX] + g_part_sum[GP_FX_COPY] + g_part_sum[GP_DOF] + g_part_sum[GP_BLOOM]) / n,
                g_part_sum[GP_DOF] / n, g_part_sum[GP_BLOOM] / n, g_part_sum[GP_OTHER_FX] / n, g_part_sum[GP_FX_COPY] / n, g_fx_copy_bytes / n / 1e6,
                g_part_sum[GP_FX_COPY] > 0 ? g_fx_copy_bytes / (g_part_sum[GP_FX_COPY] * 1e-3) / 1e9 : 0.0, g_sh_pics ? g_sh_px[1] / g_sh_pics / 1e6 : 0.0,
                g_sh_pics ? g_sh_px[0] / g_sh_pics / 1e6 : 0.0, shboxes_on() ? "laid on by the boxes, HP2_SHBOXES=0 by the common box" : "laid on by the common box, HP2_SHBOXES=0");
        // the longest frame by its parts, and the smoke's pixels: the means above hide a spike of a few frames
        const double *w = g_part_worst, screen = (double)W * (double)H;
        fprintf(g_hle_log, "native: the longest frame of them, %.1f ms = shadow map %.1f, reflections %.1f (the mirror %.1f, its smoke %.1f), scene draws %.1f (all their pixel shader runs %.2f M: %.1f screens; the smoke %.1f, %.2f M pixels: "
                           "%.1f screens), car shadows %.1f (half %.1f, laid on %.1f, full %.1f, seams %.1f), ambient occlusion %.1f, fog %.1f, soft sprites' depth %.1f, other effects %.1f (the copies %.1f), SMAA %.1f, "
                           "other post %.1f, window %.1f, uploads %.1f, the card idle waiting for commands %.1f, for the window's image %.1f; the most smoke in a frame %.2f M pixels (%.1f screens) in %.1f ms, on the mean "
                           "%.2f M (%.1f screens)%s\n",
                g_part_max, w[GP_SHADOW_MAP], w[GP_REFLECT] + w[GP_MIRROR] + w[GP_MIRROR_SMOKE], w[GP_MIRROR] + w[GP_MIRROR_SMOKE], w[GP_MIRROR_SMOKE], w[GP_DRAWS] + w[GP_SMOKE], g_part_worst_all / 1e6, g_part_worst_all / screen, w[GP_SMOKE], g_part_worst_px / 1e6, g_part_worst_px / screen,
                w[GP_CAR_SHADOWS] + w[GP_SH_HALF] + w[GP_SH_APPLY] + w[GP_SH_DRAWN], w[GP_SH_HALF], w[GP_SH_APPLY], w[GP_SH_DRAWN], w[GP_CAR_SHADOWS],
                w[GP_AO], w[GP_FOG], w[GP_SOFT_DEPTH], w[GP_OTHER_FX] + w[GP_FX_COPY] + w[GP_DOF] + w[GP_BLOOM], w[GP_FX_COPY], w[GP_SMAA], w[GP_POST], w[GP_WINDOW],
                w[GP_UPLOAD] + w[GP_OBJ_UP] + w[GP_OBJ_CULL], w[GP_FEED], w[GP_SCREEN],
                g_part_px_most / 1e6, g_part_px_most / screen, g_part_px_most_ms, g_part_px_sum / n / 1e6, g_part_px_sum / n / screen,
                !g_smoke_pool ? " (no pixel count on this card)" : g_part_px_full ? " (some frames had over 2048 runs of the scene: those counted in part)" : "");
        // stage 1 (2026-12-11): which pictures the lines above are of, and what a picture's frame is made of
        if (g_graph_pics) {
            const double p = g_graph_pics;
            fprintf(g_hle_log, "native: the lines above are of 1 picture in %d (%d of %d; the longest picture of all of them %.1f ms); written by the "
                               "frame's pieces %d (HP2_REUSE=0 off), the recording %.2f ms a picture on the CPU; a picture's passes %.1f, barriers of all "
                               "between them (all_barrier) %.1f made and %.1f left out as the passes' own dependencies make them (HP2_GRAPH=0: made), "
                               "copies of the picture %.1f, of the depth %.1f\n",
                    g_part_every, g_part_frames, g_graph_pics, g_graph_all_max, g_graph_reuse, g_graph_rec / p, (double)g_graph_passes / p,
                    (double)g_graph_bar / p, (double)g_graph_left / p, (double)g_graph_copy / p, (double)g_graph_depth / p);
            fprintf(g_hle_log, "native: stage D (2026-12-15), the effects after the scene, a picture: the effects' copies of the picture %.2f, of "
                               "them only the levels the depth of field reads %.2f (%s); the fog and the depth of field laid on with the pixels they "
                               "leave as they are skipped %.2f (%s); effects that followed the one before at the same draw in its stop of the scene "
                               "%.2f (%s)\n",
                    (double)(g_fxd_low + g_fxd_whole) / p, (double)g_fxd_low / p,
                    g_d3d11 ? "off on Direct3D 11" : g_dof_levels ? "on, HP2_DOFLEVELS=0 off" : "off, HP2_DOFLEVELS=0", (double)g_fxd_skip / p,
                    g_fx_skip ? "on, HP2_FXSKIP=0 off" : "off, HP2_FXSKIP=0", (double)g_fxd_joined / p,
                    g_fx_chain ? "on, HP2_FXCHAIN=0 off" : "off, HP2_FXCHAIN=0");
        }
        // S1 (2026-12-11, the user's "S1 и S2 одной сборкой"): what the views' draws are on the card, and S2's runs drawn as one draw
        if (g_s1_pics) {
            const double q = (double)g_s1_pics;
            fprintf(g_hle_log, "native: S1 (2026-12-11): a measured picture's views (draw_target, %.0f pictures) on the card: %.0f calls, %.0f draws of the "
                               "card's, %.0f pipelines bound; runs by indirect calls %.0f with %.0f commands; S2, runs drawn as one draw: %s, %.0f runs of "
                               "%.0f draws (%.2f M indices) in %.0f calls, %.1f runs without room\n",
                    q, (double)g_s1_calls / q, (double)g_s1_gpu / q, (double)g_s1_binds / q, (double)g_s1_ind_calls / q, (double)g_s1_ind_cmds / q,
                    g_pull_on ? "on (HP2_PULL=0 off)" : g_pull_why, (double)g_s1_pull_runs / q, (double)g_s1_pull_draws / q,
                    (double)g_s1_pull_idx / q / 1e6, (double)g_s1_pull_calls / q, (double)g_s1_pull_short / q);
        }
    }
    // the renderer's thread (2026-12-11): by pieces and written whole, a picture's mean
    for (int k = 0; k < 2; k++) {
        if (!g_rp_n[k]) continue;
        const double p = g_rp_n[k], *r = g_rp_sum[k], *w = g_rp_wait[k], *s = g_rp_pieces[k];
        double rec = 0;
        for (int i = 0; i < RP_COUNT; i++) rec += r[i];
        fprintf(g_hle_log, "native: the renderer's thread a picture (2026-12-11), %s (%u pictures): wait for the card %.2f ms (the frame in flight %.2f, the frame "
                           "before's depth %.2f, textures freed %.2f); recording %.2f = setup and uploads %.2f, shadow map, mirror and reflections %.2f, "
                           "their early send %.2f, the scene and its effects %.2f, the depth sent %.2f, the rest %.2f; pieces written %.0f (%.2f ms on this "
                           "thread, %.2f ms of all threads together, on %.1f threads), run %.0f, of them written for an earlier picture %.0f\n",
                k ? "written whole (the measured one and any not by pieces)" : "by the frame's pieces", g_rp_n[k], (w[0] + w[1] + w[2]) / p, w[0] / p,
                w[1] / p, w[2] / p, rec / p, r[RP_SETUP] / p, r[RP_FIRST] / p, r[RP_KICK] / p, r[RP_SCENE] / p, r[RP_DEPTH] / p, r[RP_REST] / p,
                s[0] / p, s[1] / p, s[2] / p, s[3] / p, s[5] / p, s[4] / p);
    }
    if (g_acq_asked)
        fprintf(g_hle_log, "native: the window's image waited for (2026-12-12), %u pictures: %.2f ms on the mean, %.1f the longest; %u found none in "
                           "time (not shown), %u times three in a row (60 pictures without the wait) (HP2_ACQWAIT=0 off)\n",
                g_acq_asked, g_acq_sum / g_acq_asked, g_acq_most, g_acq_none, g_acq_rests);
    g_acq_sum = g_acq_most = 0;
    g_acq_asked = g_acq_none = g_acq_rests = 0;
    if (const uint32_t n = g_dx.shown.exchange(0)) {
        const double d = n * 1000.0;
        const uint32_t cn = g_dx.c_n.exchange(0);       // (2026-12-16: the copy itself on the card, 1 picture in 10)
        const uint64_t cu = g_dx.c_gpu.exchange(0);
        const double cms = cn ? (double)cu / 1000.0 / cn : 0.0;
        fprintf(g_hle_log, "native: the window by DXGI, %u pictures shown: its thread waited for Vulkan's picture %.2f ms on the mean, for the "
                           "swapchain's room (the screen) %.2f, copied and presented in %.2f, waited for D3D11's copy %.2f; Vulkan's picture later than a "
                           "second %u; the copy itself on the card %.2f ms (%u timed)\n",
                n, g_dx.w_pic.exchange(0) / d, g_dx.w_screen.exchange(0) / d, g_dx.w_present.exchange(0) / d, g_dx.w_copy.exchange(0) / d,
                g_dx.late.exchange(0), cms, cn);
    }
    // the pictures' spread and what was on (2026-12-16, the user's «один раз добавь все что нужно в логгирование»)
    {
        const double secs = (now - g_part_t0) / 1000.0;
        const auto at = [](const std::vector<float> &v, double q) -> double {
            if (v.empty()) return 0.0;
            return v[std::min(v.size() - 1, (size_t)(q * (double)(v.size() - 1) + 0.5))];
        };
        std::sort(g_pic_ms.begin(), g_pic_ms.end());
        std::sort(g_gpu_ms.begin(), g_gpu_ms.end());
        unsigned over[3] = {};
        for (float m : g_pic_ms) over[0] += m > 16.7f ? 1 : 0, over[1] += m > 25.0f ? 1 : 0, over[2] += m > 33.4f ? 1 : 0;
        if (!g_pic_ms.empty() && !g_pass_lost)      // (P0: past the device's loss the card's times are stale, nothing is drawn)
            fprintf(g_hle_log, "native: the pictures' spread, the last %.0f s: from one picture to the next on the CPU (%zu): half within %.1f ms, 95%% "
                               "within %.1f, 99%% within %.1f, the longest %.1f; over 16.7 ms %u, over 25 %u, over 33.4 %u; the card's frame (%zu): half "
                               "within %.1f ms, 95%% within %.1f, 99%% within %.1f, the longest %.1f\n",
                    secs, g_pic_ms.size(), at(g_pic_ms, 0.5), at(g_pic_ms, 0.95), at(g_pic_ms, 0.99), (double)g_pic_ms.back(), over[0], over[1], over[2],
                    g_gpu_ms.size(), at(g_gpu_ms, 0.5), at(g_gpu_ms, 0.95), at(g_gpu_ms, 0.99), g_gpu_ms.empty() ? 0.0 : (double)g_gpu_ms.back());
        const unsigned asked = g_pipe_asked >= g_cond_asked ? g_pipe_asked - g_cond_asked : g_pipe_asked;
        const double asked_ms = g_pipe_asked_ms >= g_cond_asked_ms ? g_pipe_asked_ms - g_cond_asked_ms : g_pipe_asked_ms;
        fprintf(g_hle_log, "native: the last %.0f s's pictures: racing %u (paused %u, a replay %u), loading %u, the menus %u; with the depth of field %u; "
                           "while pipelines or variants were made %u (made where first bound meanwhile: %u in %.0f ms); with settings other than at its "
                           "start %u. The settings: the picture %d x %d (render scale %d%%, %s), AA %d (level %d), AF %d, AO %d, Bloom %d (%d%%), HDR %d, "
                           "shadows %d (softness %d%%), particles %d, reflections %d, detail %s, draw distance %d%%, frame rate %d, pictures %d, VSync %d, "
                           "field of view %d%%\n",
                secs, g_cond[0], g_cond[1], g_cond[2], g_cond[3], g_cond[4], g_cond[5], g_cond[6], asked, asked_ms, g_cond[7], W, H, g_cfg.render_scale,
                g_pic_format == VK_FORMAT_R16G16B16A16_SFLOAT ? "16-bit floats, 8 bytes a pixel" : "8 bits, 4 bytes a pixel", g_cfg.aa_mode, g_cfg.aa_level,
                g_cfg.aniso, g_cfg.ao, g_cfg.bloom, g_cfg.bloom_strength, g_cfg.hdr, g_cfg.shadows, g_cfg.shadow_softness, g_cfg.particles, g_cfg.reflections,
                g_cfg.max_detail ? "Maximum" : "Original", g_cfg.draw_distance, g_cfg.frame_rate, g_cfg.pictures, g_cfg.vsync, g_cfg.fov);
        g_pic_ms.clear(), g_gpu_ms.clear();
        memset(g_cond, 0, sizeof g_cond);
        g_cond_cfg = cfg_sum();
        g_cond_asked = g_pipe_asked, g_cond_asked_ms = g_pipe_asked_ms;
    }
    g_fx_copy_bytes = 0, g_sh_px[0] = g_sh_px[1] = 0, g_sh_pics = 0;
    memset(g_rp_sum, 0, sizeof g_rp_sum), memset(g_rp_wait, 0, sizeof g_rp_wait), memset(g_rp_pieces, 0, sizeof g_rp_pieces);
    g_rp_n[0] = g_rp_n[1] = 0;
    g_graph_pics = g_graph_reuse = 0;
    g_s1_pics = g_s1_calls = g_s1_gpu = g_s1_binds = g_s1_ind_calls = g_s1_ind_cmds = g_s1_pull_calls = g_s1_pull_draws = g_s1_pull_runs = 0;
    g_s1_pull_idx = g_s1_pull_short = 0;
    g_graph_all_max = g_graph_rec = 0;
    g_graph_passes = g_graph_bar = g_graph_left = g_graph_copy = g_graph_depth = 0;
    g_fxd_low = g_fxd_whole = g_fxd_skip = g_fxd_joined = 0;
    memset(g_part_worst, 0, sizeof g_part_worst);
    g_part_worst_px = g_part_px_sum = g_part_px_most = 0;
    g_part_worst_all = g_part_all_sum = 0;
    memset(g_part_kind_sum, 0, sizeof g_part_kind_sum), memset(g_part_kind_worst, 0, sizeof g_part_kind_worst);
    g_part_car_sum = g_part_car_worst = 0;
    g_part_px_most_ms = 0;
    g_part_px_full = false;
    memset(g_part_sum, 0, sizeof g_part_sum);
    memset(g_part_cpu, 0, sizeof g_part_cpu);
    g_part_total = g_part_max = g_part_verts = g_part_draws = 0;
    memset(g_view_n, 0, sizeof g_view_n);
    g_part_frames = g_part_cpu_n = 0;
    g_part_t0 = now;
}

static void gpu_mark(int i, bool first = false)
{
    if (!g_qpool && !g_qpool_tried) {
        // and the parts' own (part_mark)
        VkQueryPoolCreateInfo pi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        pi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        pi.queryCount = kPartMarks;
        // the line "gpu by part" every 10 s: off by default 2026-12-02 night (the user: the logging gets in the way), on again since
        // 2026-12-03 23:59 (the user's "Включи": the UHD 630 short of 60 on D3D11 with the calls merged, which part of the card's
        // time it is); HP2_GPUPARTS=0 off
        // Android (2026-12-16): off unless HP2_GPUPARTS=1 (env.txt): the S23 Ultra's measured pictures (1 in 10) took ~100 ms on its
        // Adreno 740, as long as the rest together: a phone draws a pass by tiles, and timestamps and the pixel statistics' queries
        // inside a pass break it into the picture's whole. The frame's own five marks (gpu_mark) stay: they are between passes
#ifdef __ANDROID__
        static const bool parts_on = getenv("HP2_GPUPARTS") && atoi(getenv("HP2_GPUPARTS")) != 0;
#else
        static const bool parts_on = !(getenv("HP2_GPUPARTS") && atoi(getenv("HP2_GPUPARTS")) == 0);
#endif
        if (!parts_on || !g.props.limits.timestampComputeAndGraphics || vkCreateQueryPool(g.dev, &pi, nullptr, &g_part_pool)) g_part_pool = VK_NULL_HANDLE;
        if (g_smoke_query && g_part_pool) {
            VkQueryPoolCreateInfo si = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            si.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS;
            si.queryCount = kSmokeQueries;
            si.pipelineStatistics = VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT;
            if (vkCreateQueryPool(g.dev, &si, nullptr, &g_smoke_pool)) g_smoke_pool = VK_NULL_HANDLE;
        }
        g_qpool_tried = true;
        VkQueryPoolCreateInfo qi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = 5;
        if (!g.props.limits.timestampComputeAndGraphics || vkCreateQueryPool(g.dev, &qi, nullptr, &g_qpool)) g_qpool = VK_NULL_HANDLE;
        // one picture in ten measured (above part_mark); D3D11 every picture
        const char *every = getenv("HP2_PARTEVERY");
        g_part_every = every ? std::max(atoi(every), 1) : native_vk_d3d11() ? 1 : 10;
        fprintf(g_hle_log, "native: stage 1 (2026-12-11): the parts' line measures 1 picture in %d (HP2_PARTEVERY), the others go by the "
                           "frame's written-once pieces: %s; barriers the passes' own dependencies make left out: %s\n",
                g_part_every, !g_reuse_on ? "off (HP2_REUSE=0)" : !g_rec_ok ? "no pools" : "on", g_graph ? "on (HP2_GRAPH=0 off)" : "off");
    }
    if (first) pass_ts_start();
    if (first) {                            // this picture measured? (before reuse_begin, which writes the measured one whole)
        g_part_now = g_part_pool && g_part_pick++ % (uint64_t)g_part_every == 0;
        g_graph_pics++;
        if (g_part_now) g_s1_pics++;
    }
    if (!g_qpool) return;
    if (first) {
        vkCmdResetQueryPool(g.cmd, g_qpool, 0, 5);
        g_qpool_written = false;
    }
    vkCmdWriteTimestamp(g.cmd, first && !g_two ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_qpool, (uint32_t)i);
    if (i == 4) g_qpool_written = true;
    if (g_part_pool) {
        if (first) {
            if (g_part_now) vkCmdResetQueryPool(g.cmd, g_part_pool, 0, kPartMarks);
            g_part_n = 0;
            g_part_written = false;
            if (g_smoke_pool && g_part_now) vkCmdResetQueryPool(g.cmd, g_smoke_pool, 0, kSmokeQueries);
            if (g_deep_kinds && g_part_now)  // (the deep picture's runs: their times and pixels passed)
                vkCmdResetQueryPool(g.cmd, g_kts_pool, 0, 2 * kSmokeQueries), vkCmdResetQueryPool(g.cmd, g_occ_pool, 0, kSmokeQueries);
            g_smoke_n = 0;
            g_smoke_open = -1;
            g_smoke_full = false;
        }
        static const int part_at[5] = {GP_UPLOAD, GP_DRAWS, GP_POST, GP_WINDOW, GP_END};
        part_mark(part_at[i]);
    }
}

static void gpu_times_read()
{
    if (!g_qpool || !g_qpool_written) return;
    uint64_t t[5];
    if (vkGetQueryPoolResults(g.dev, g_qpool, 0, 5, sizeof t, t, sizeof t[0], VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) return;
    for (int i = 1; i < 5; i++)
        if (t[i] < t[i - 1]) return;            // a frame that made its swapchain again in the middle
    const double ns = g.props.limits.timestampPeriod;
    for (int i = 0; i < 4; i++) g_gpu_sum[i] += (double)(t[i + 1] - t[i]) * ns / 1e6;
    const double total = (double)(t[4] - t[0]) * ns / 1e6;
    g_gpu_sum[4] += total;
    if (g_gpu_ms.size() < 100000) g_gpu_ms.push_back((float)total);     // (the spread's line)
    g_ab_scene[g_ab] += (double)(t[2] - t[1]) * ns / 1e6;
    g_ab_total[g_ab] += total;
    g_ab_n[g_ab]++;
    if (total > g_gpu_max_total) g_gpu_max_total = total;
    if (total > g_graph_all_max) g_graph_all_max = total;     // (every picture's, measured or not: graph_line)
    g_gpu_frames++;
    g_can_gpu += total;
    g_can_gpu_n++;
}

// the copy of the vertices and lights into the GPU's memory, timed by itself: by HP2_STAGEAB's variant
static VkQueryPool g_copy_pool;
static bool g_copy_written;
static int g_copy_variant;
static size_t g_fresh_bytes;               // the cache's new vertices, a second's
static double g_copy_sum[2], g_copy_cpu[2];
static int g_copy_n[2];

static void copy_times_read()
{
    if (!g_copy_pool || !g_copy_written) return;
    uint64_t t[2];
    if (vkGetQueryPoolResults(g.dev, g_copy_pool, 0, 2, sizeof t, t, sizeof t[0], VK_QUERY_RESULT_64_BIT) != VK_SUCCESS || t[1] < t[0]) return;
    g_copy_sum[g_copy_variant] += (double)(t[1] - t[0]) * g.props.limits.timestampPeriod / 1e6;
    g_copy_n[g_copy_variant]++;
}

// ---- the deep picture: its pools, its start and end, its numbers (above lazy_vkCmdBindPipeline) -----------------------------------
static std::vector<uint32_t> g_perf_ids;    // the counters chosen
static std::vector<VkPerformanceCounterKHR> g_perf_c;
static std::vector<VkPerformanceCounterDescriptionKHR> g_perf_d;
// deep_setup: 0 not begun, 1 on its own thread, 2 done (what it made is read by the renderer's thread only after that)
static std::atomic<int> g_deep_setup_state{0};
static const char *perf_unit(VkPerformanceCounterUnitKHR u)
{
    switch (u) {
    case VK_PERFORMANCE_COUNTER_UNIT_GENERIC_KHR: return "";
    case VK_PERFORMANCE_COUNTER_UNIT_PERCENTAGE_KHR: return "%";
    case VK_PERFORMANCE_COUNTER_UNIT_NANOSECONDS_KHR: return " ns";
    case VK_PERFORMANCE_COUNTER_UNIT_BYTES_KHR: return " B";
    case VK_PERFORMANCE_COUNTER_UNIT_BYTES_PER_SECOND_KHR: return " B/s";
    case VK_PERFORMANCE_COUNTER_UNIT_KELVIN_KHR: return " K";
    case VK_PERFORMANCE_COUNTER_UNIT_WATTS_KHR: return " W";
    case VK_PERFORMANCE_COUNTER_UNIT_VOLTS_KHR: return " V";
    case VK_PERFORMANCE_COUNTER_UNIT_AMPS_KHR: return " A";
    case VK_PERFORMANCE_COUNTER_UNIT_HERTZ_KHR: return " Hz";
    case VK_PERFORMANCE_COUNTER_UNIT_CYCLES_KHR: return " cycles";
    default: return " (unit?)";
    }
}
static const char *perf_scope(VkPerformanceCounterScopeKHR s)
{
    return s == VK_PERFORMANCE_COUNTER_SCOPE_COMMAND_BUFFER_KHR ? "a command buffer" : s == VK_PERFORMANCE_COUNTER_SCOPE_RENDER_PASS_KHR ? "a render pass"
           : s == VK_PERFORMANCE_COUNTER_SCOPE_COMMAND_KHR                                         ? "a command"
                                                                                                   : "?";
}
static const char *perf_storage(VkPerformanceCounterStorageKHR s)
{
    switch (s) {
    case VK_PERFORMANCE_COUNTER_STORAGE_INT32_KHR: return "int32";
    case VK_PERFORMANCE_COUNTER_STORAGE_INT64_KHR: return "int64";
    case VK_PERFORMANCE_COUNTER_STORAGE_UINT32_KHR: return "uint32";
    case VK_PERFORMANCE_COUNTER_STORAGE_UINT64_KHR: return "uint64";
    case VK_PERFORMANCE_COUNTER_STORAGE_FLOAT32_KHR: return "float32";
    default: return "float64";
    }
}
// the counters of most use first: the card's time and clock, where its units wait (the sampler, the memory, the threads), the pixels
static int perf_score(const VkPerformanceCounterDescriptionKHR &d)
{
    std::string s = std::string(d.name) + " " + d.category + " ";
    for (char &ch : s) ch = (char)tolower((unsigned char)ch);
    static const std::pair<const char *, int> words[] = {
        {"time", 9}, {"elapsed", 9}, {"frequency", 9}, {"clock", 8}, {"busy", 8}, {"stall", 8}, {"bottleneck", 8}, {"sampler", 8}, {"texture", 6},
        {"texel", 6}, {"bandwidth", 7}, {"throughput", 7}, {"gti", 7}, {"memory", 5}, {"read", 4}, {"write", 4}, {"l3", 6}, {"cache", 5}, {"miss", 6},
        {"hit", 3}, {"occupancy", 7}, {"active", 6}, {"idle", 6}, {"thread", 4}, {"eu ", 5}, {"fpu", 4}, {"send", 4}, {"early", 6}, {"depth", 5},
        {"hiz", 6}, {"stencil", 3}, {"pixel", 5}, {"fragment", 5}, {"ps ", 4}, {"rasteri", 4}, {"primitive", 3}, {"vertex", 3}, {"vs ", 3},
        {"blend", 4}, {"render target", 5}, {"kill", 5}};
    int score = 0;
    for (const auto &w : words)
        if (s.find(w.first) != std::string::npos) score += w.second;
    return score;
}
static void deep_setup()
{
    if (g_smoke_pool) {                     // the runs' times and pixels passed (smoke_query)
        VkQueryPoolCreateInfo ti = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        ti.queryType = VK_QUERY_TYPE_TIMESTAMP;
        ti.queryCount = 2 * kSmokeQueries;
        if (vkCreateQueryPool(g.dev, &ti, nullptr, &g_kts_pool)) g_kts_pool = VK_NULL_HANDLE;
        VkQueryPoolCreateInfo oi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        oi.queryType = VK_QUERY_TYPE_OCCLUSION;
        oi.queryCount = kSmokeQueries;
        if (vkCreateQueryPool(g.dev, &oi, nullptr, &g_occ_pool)) g_occ_pool = VK_NULL_HANDLE;
    }
    if (!g_deep_hw) return;
    uint32_t n = 0;
    VkResult r = p_perf_enum(g.phys, g.family, &n, nullptr, nullptr);
    if (r != VK_SUCCESS || !n) {
        fprintf(g_hle_log, "native: deep picture: the card says no counters (%d, %u)\n", (int)r, n);
        g_deep_hw = false;
        return;
    }
    g_perf_c.assign(n, VkPerformanceCounterKHR{VK_STRUCTURE_TYPE_PERFORMANCE_COUNTER_KHR});
    g_perf_d.assign(n, VkPerformanceCounterDescriptionKHR{VK_STRUCTURE_TYPE_PERFORMANCE_COUNTER_DESCRIPTION_KHR});
    r = p_perf_enum(g.phys, g.family, &n, g_perf_c.data(), g_perf_d.data());
    n = std::min(n, (uint32_t)g_perf_c.size());
    g_perf_c.resize(n), g_perf_d.resize(n);
    fprintf(g_hle_log, "native: deep picture: the card has %u counters (%d):\n", n, (int)r);
    for (uint32_t i = 0; i < n && i < 2000; i++)
        fprintf(g_hle_log, "native: deep picture: counter %u: %s [%s] (%s, over %s, %s): %s\n", i, g_perf_d[i].name, g_perf_d[i].category,
                perf_unit(g_perf_c[i].unit)[0] ? perf_unit(g_perf_c[i].unit) : "a count", perf_scope(g_perf_c[i].scope), perf_storage(g_perf_c[i].storage),
                g_perf_d[i].description);
    // as many as one pass of the card takes, those of most use first
    std::vector<std::pair<int, uint32_t>> order;
    for (uint32_t i = 0; i < n; i++) order.push_back({-perf_score(g_perf_d[i]), i});
    std::stable_sort(order.begin(), order.end(), [](const std::pair<int, uint32_t> &a, const std::pair<int, uint32_t> &b) { return a.first < b.first; });
    for (const auto &o : order) {
        if (g_perf_ids.size() >= 64) break;
        g_perf_ids.push_back(o.second);
        VkQueryPoolPerformanceCreateInfoKHR qc = {VK_STRUCTURE_TYPE_QUERY_POOL_PERFORMANCE_CREATE_INFO_KHR, nullptr, g.family, (uint32_t)g_perf_ids.size(),
                                                  g_perf_ids.data()};
        uint32_t passes = 0;
        p_perf_passes(g.phys, &qc, &passes);
        if (passes != 1) g_perf_ids.pop_back();
    }
    if (g_perf_ids.empty()) {
        fprintf(g_hle_log, "native: deep picture: none of the counters goes in one pass of the card\n");
        g_deep_hw = false;
        return;
    }
    VkQueryPoolPerformanceCreateInfoKHR qc = {VK_STRUCTURE_TYPE_QUERY_POOL_PERFORMANCE_CREATE_INFO_KHR, nullptr, g.family, (uint32_t)g_perf_ids.size(),
                                              g_perf_ids.data()};
    VkQueryPoolCreateInfo pi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    pi.pNext = &qc;
    pi.queryType = VK_QUERY_TYPE_PERFORMANCE_QUERY_KHR;
    pi.queryCount = kDeepBufs;
    r = vkCreateQueryPool(g.dev, &pi, nullptr, &g_perf_pool);
    if (r != VK_SUCCESS) g_perf_pool = VK_NULL_HANDLE, g_deep_hw = false;
    std::string names;
    for (uint32_t id : g_perf_ids) names += (names.empty() ? "" : "; ") + std::string(g_perf_d[id].name);
    fprintf(g_hle_log, "native: deep picture: %zu counters in one pass of the card, %s: %s\n", g_perf_ids.size(),
            r == VK_SUCCESS ? "taken" : "THEIR POOL COULD NOT BE MADE", names.c_str());
}
// before the picture's first command buffer is begun (draw_frame): is this the deep one
static void deep_frame_begin()
{
    if (g_deep_now.load()) {                // the last one never reached its submit: what it held let go
        g_deep_now.store(false);
        g_deep_kinds = false;
        g_deep_open = false;
        if (g_deep_lock && !g_deep_pending) p_release_lock(g.dev), g_deep_lock = false;
    }
    if (!g_deep_on || g_d3d11 || !g_part_pool || g_deep_pending || g.frame < 600) return;
    if (g_part_pick % (uint64_t)g_part_every != 0) return;     // (a measured picture: gpu_mark's own choice of it, below)
    const uint64_t now = GetTickCount64();
    if (now - g_deep_last < 10000) return;
    // Its pools and the card's counters (deep_setup) on a thread of their own, once (2026-12-16, the user's "Shadows, stripes,
    // stalls"): made here on the first deep picture they held his 01:57 run's picture 601 for 649 ms (the driver's 195 counters
    // listed and written to the log, their passes asked one at a time). This picture is not the deep one; a later one is, once they
    // are there.
    if (g_deep_setup_state.load() != 2) {
        int none = 0;
        if (g_deep_setup_state.compare_exchange_strong(none, 1))
            std::thread([] {
                cores_thread(CORE_BACKGROUND);
                compile_thread_low();
                deep_setup();
                g_deep_setup_state.store(2);
            }).detach();
        return;
    }
    g_deep_last = now;
    g_deep_frame = g.frame;
    g_deep_bufs = 0;
    g_deep_open = false;
    g_deep_lock = false;
    if (g_perf_pool) {
        p_reset_pool(g.dev, g_perf_pool, 0, kDeepBufs);
        VkAcquireProfilingLockInfoKHR li = {VK_STRUCTURE_TYPE_ACQUIRE_PROFILING_LOCK_INFO_KHR};
        li.timeout = 2000000;               // 2 ms
        const VkResult r = p_acquire_lock(g.dev, &li);
        g_deep_lock = r == VK_SUCCESS;
        static int told;
        if (!g_deep_lock && told++ < 3) fprintf(g_hle_log, "native: deep picture: the card's counters not had this time (%d)\n", (int)r);
    }
    g_deep_kinds = g_kts_pool && g_occ_pool && g_smoke_pool;
    for (auto &v : g_deep_var) v = 0;
    {
        std::lock_guard<std::mutex> hold(g_pipe_mx);
        g_deep_use.clear();
    }
    {
        std::lock_guard<std::mutex> hold(g_deep_bind_mx);
        g_deep_binds.clear();
    }
    memset(g_deep_fs, 0, sizeof g_deep_fs);
    g_deep_parts = true;
    g_deep_parts_got = false;
    g_deep_now.store(true);
}
// after its last submit
static void deep_frame_end()
{
    if (!g_deep_now.load()) return;
    g_deep_now.store(false);
    g_deep_kinds = false;
    g_deep_open = false;
    g_deep_kn = std::min(g_smoke_n, (uint32_t)kSmokeQueries);
    memcpy(g_deep_kind, g_smoke_kind, g_deep_kn);
    g_deep_pending = true;
    g_deep_wait = 0;
}
// the pipelines it used most, not done yet: their statistics asked of cap_thread
static void deep_caps()
{
    if (!g_deep_exec) return;
    {
        std::lock_guard<std::mutex> lock(g_cap_mx);
        if (g_cap_total >= 64) return;
    }
    std::vector<CapJob> add;
    {
        std::lock_guard<std::mutex> hold(g_pipe_mx);
        std::vector<std::pair<uint32_t, uint64_t>> su;
        for (const auto &e : g_deep_use) su.push_back({e.second.n, e.first});
        std::sort(su.begin(), su.end(), [](const std::pair<uint32_t, uint64_t> &a, const std::pair<uint32_t, uint64_t> &b) { return a.first > b.first; });
        for (const auto &s : su) {
            if (add.size() >= 12) break;
            if (g_cap_done.count(s.second)) continue;
            const DeepUse &u = g_deep_use[s.second];
            if (!u.j) continue;
            g_cap_done.insert(s.second);
            CapJob c;
            c.j = u.j;
            c.variant = u.variant;
            memcpy(c.spec, u.spec, sizeof c.spec);
            c.n = u.n;
            char b[400];
            if (u.variant)
                snprintf(b, sizeof b, "pipeline %u (%s, %s) as its variant: textured %d, pass %d, tfx %d, tex_mode 0x%x, 16 bits %d, blend %d, alpha test %d, "
                         "debug %d, one pass %d",
                         u.j->index, pipe_name(u.j->out), u.j->scene == 2 ? "native.frag SOFT" : "native.frag", u.spec[0], u.spec[1], u.spec[2], (unsigned)u.spec[3],
                         u.spec[4], u.spec[5], u.spec[6], u.spec[7], u.spec[8]);
            else
                snprintf(b, sizeof b, "pipeline %u (%s, %s) as it is", u.j->index, pipe_name(u.j->out),
                         u.j->scene == 2 ? "native.frag SOFT" : u.j->scene == 1 ? "native.frag, every way by branches" : "another shader");
            c.what = b;
            add.push_back(std::move(c));
        }
    }
    {
        std::vector<std::pair<uint32_t, uint64_t>> bu;
        {
            std::lock_guard<std::mutex> hold(g_deep_bind_mx);
            for (const auto &e : g_deep_binds) bu.push_back({e.second, e.first});
        }
        std::sort(bu.begin(), bu.end(), [](const std::pair<uint32_t, uint64_t> &a, const std::pair<uint32_t, uint64_t> &b) { return a.first > b.first; });
        std::lock_guard<std::mutex> hold(g_pipe_mx);
        int others = 0;
        for (const auto &s : bu) {
            if (others >= 8) break;
            const auto rt = g_pipe_reals.find(s.second);
            if (rt == g_pipe_reals.end()) continue;
            PipeJob *j = rt->second;
            if (j->scene > 0) continue;     // (the scene's: by variant_of above)
            const uint64_t key = (uint64_t)j->index << 32 | 0xfffffffeu;
            if (g_cap_done.count(key)) continue;
            g_cap_done.insert(key);
            CapJob c;
            c.j = j;
            c.n = s.first;
            char b[200];
            snprintf(b, sizeof b, "pipeline %u (%s) as it is", j->index, pipe_name(j->out));
            c.what = b;
            add.push_back(std::move(c));
            others++;
        }
    }
    if (add.empty()) return;
    std::lock_guard<std::mutex> lock(g_cap_mx);
    for (auto &c : add)
        if (g_cap_total < 64) g_cap_queue.push_back(std::move(c)), g_cap_total++;
    if (!g_cap_running && !g_cap_queue.empty()) {
        g_cap_running = 1;
        std::thread(cap_thread).detach();
    }
}
static const char *const kDeepKind[PK_COUNT] = {"opaque", "alpha-tested", "blended", "the smoke", "the frame's alpha only", "the road's shine", "the sphere map"};
// at a frame's start, its fence waited for: the deep picture's numbers, once the card has them all (8 frames at most)
static void deep_read()
{
    if (!g_deep_pending) return;
    const uint32_t nc = (uint32_t)g_perf_ids.size();
    std::vector<VkPerformanceCounterResultKHR> pr;
    bool ready = true;
    VkResult r_perf = VK_NOT_READY;
    if (g_deep_lock && g_deep_bufs && nc) {
        pr.assign((size_t)g_deep_bufs * nc, VkPerformanceCounterResultKHR{});
        r_perf = vkGetQueryPoolResults(g.dev, g_perf_pool, 0, g_deep_bufs, pr.size() * sizeof pr[0], pr.data(), nc * sizeof pr[0], 0);
        if (r_perf == VK_NOT_READY) ready = false;
    }
    static uint64_t ts[2 * kSmokeQueries], occ[kSmokeQueries];
    VkResult r_k = VK_NOT_READY;
    if (g_kts_pool && g_occ_pool && g_deep_kn) {
        r_k = vkGetQueryPoolResults(g.dev, g_kts_pool, 0, 2 * g_deep_kn, (size_t)2 * g_deep_kn * sizeof ts[0], ts, sizeof ts[0], VK_QUERY_RESULT_64_BIT);
        if (r_k == VK_SUCCESS)
            r_k = vkGetQueryPoolResults(g.dev, g_occ_pool, 0, g_deep_kn, (size_t)g_deep_kn * sizeof occ[0], occ, sizeof occ[0], VK_QUERY_RESULT_64_BIT);
        if (r_k == VK_NOT_READY) ready = false;
    }
    if (!ready && ++g_deep_wait < 8) return;
    g_deep_pending = false;
    g_deep_parts = false;                   // (its parts never read: not the next measured picture's to be taken for them)
    const bool had_lock = g_deep_lock;
    if (g_deep_lock) p_release_lock(g.dev), g_deep_lock = false;
    const double scr = (double)W * (double)H, ns = g.props.limits.timestampPeriod;
    if (g_deep_parts_got) {
        const double *c = g_deep_parts_ms;
        fprintf(g_hle_log, "native: deep picture at frame %u: %.1f ms on the card with its own measures, the measured pictures' mean %.1f (its parts: shadow "
                           "map %.2f, reflections %.2f, scene draws %.2f, car shadows %.2f, ambient occlusion %.2f, fog %.2f, the depth of field %.2f, Bloom "
                           "%.2f, other effects %.2f, the copies %.2f, SMAA %.2f, other post %.2f, window %.2f, uploads %.2f)\n",
                g_deep_frame, g_deep_total, g_deep_mean, c[GP_SHADOW_MAP], c[GP_REFLECT] + c[GP_MIRROR] + c[GP_MIRROR_SMOKE], c[GP_DRAWS] + c[GP_SMOKE],
                c[GP_CAR_SHADOWS] + c[GP_SH_HALF] + c[GP_SH_APPLY] + c[GP_SH_DRAWN], c[GP_AO], c[GP_FOG], c[GP_DOF], c[GP_BLOOM], c[GP_OTHER_FX], c[GP_FX_COPY],
                c[GP_SMAA], c[GP_POST], c[GP_WINDOW], c[GP_UPLOAD] + c[GP_OBJ_UP] + c[GP_OBJ_CULL]);
    }
    // the scene's runs by kind, each timed alone
    if (r_k == VK_SUCCESS && g_deep_kn) {
        double ms[PK_COUNT][2] = {}, fs[PK_COUNT][2] = {}, pass[PK_COUNT][2] = {}, all = 0;
        uint32_t runs[PK_COUNT][2] = {};
        std::vector<std::pair<double, uint32_t>> slow;
        for (uint32_t i = 0; i < g_deep_kn; i++) {
            const int k = g_deep_kind[i] & 7, c = g_deep_kind[i] & PK_CAR ? 1 : 0;
            if (k >= PK_COUNT) continue;
            const double tm = ts[2 * i + 1] >= ts[2 * i] ? (double)(ts[2 * i + 1] - ts[2 * i]) * ns / 1e6 : 0.0;
            ms[k][c] += tm, fs[k][c] += (double)g_deep_fs[i], pass[k][c] += (double)occ[i], runs[k][c]++;
            all += tm;
            slow.push_back({tm, i});
        }
        std::string line;
        char b[600];
        for (int k = 0; k < PK_COUNT; k++) {
            const uint32_t rn = runs[k][0] + runs[k][1];
            if (!rn) continue;
            const double m = ms[k][0] + ms[k][1], f = fs[k][0] + fs[k][1], q = pass[k][0] + pass[k][1];
            snprintf(b, sizeof b, "%s%s %u runs %.2f ms, %.2f / %.2f screens, %.2f ns a pixel shader run (the cars' %u runs %.2f ms, %.2f / %.2f)",
                     line.empty() ? "" : "; ", kDeepKind[k], rn, m, f / scr, q / scr, f > 0 ? m * 1e6 / f : 0.0, runs[k][1], ms[k][1], fs[k][1] / scr, pass[k][1] / scr);
            line += b;
        }
        fprintf(g_hle_log, "native: deep picture, the scene's draws by kind, each run of one kind timed alone (%u runs, %.2f ms; pixel shader runs / pixels "
                           "that passed the depth test%s, in screens of %d x %d): %s\n",
                g_deep_kn, all, g_deep_precise ? "" : " as the card counts them", W, H, line.c_str());
        std::sort(slow.begin(), slow.end(), [](const std::pair<double, uint32_t> &a, const std::pair<double, uint32_t> &b) { return a.first > b.first; });
        line.clear();
        for (size_t s = 0; s < slow.size() && s < 12; s++) {
            const uint32_t i = slow[s].second;
            snprintf(b, sizeof b, "%s#%u %s%s %.2f ms, %.3f M pixel shader runs, %.3f M passed", s ? "; " : "", i, kDeepKind[g_deep_kind[i] & 7],
                     g_deep_kind[i] & PK_CAR ? " (a car's)" : "", slow[s].first, g_deep_fs[i] / 1e6, occ[i] / 1e6);
            line += b;
        }
        fprintf(g_hle_log, "native: deep picture, its slowest runs of the scene (in the picture's order): %s\n", line.c_str());
    } else if (g_deep_kn) {
        fprintf(g_hle_log, "native: deep picture: the runs' times not there (%d)\n", (int)r_k);
    }
    // the scene's draws by their pipeline
    {
        uint32_t v[7];
        for (int i = 0; i < 7; i++) v[i] = g_deep_var[i].load();
        size_t pipes = 0, bound = 0;
        unsigned long long binds = 0;
        {
            std::lock_guard<std::mutex> hold(g_pipe_mx);
            pipes = g_deep_use.size();
        }
        {
            std::lock_guard<std::mutex> hold(g_deep_bind_mx);
            bound = g_deep_binds.size();
            for (const auto &e : g_deep_binds) binds += e.second;
        }
        fprintf(g_hle_log, "native: deep picture, the scene's draws by their pipeline: %u by the variant made for their constants, %u by the shader as it is "
                           "while their variant is being made (%u of them asked for on this picture), %u by the shader as it is with no variant for their "
                           "constants, %u with another shader, %u not of the pipelines made when bound, %u with the variants off; %zu pipelines; all binds "
                           "%llu, of %zu pipelines\n",
                v[5], v[3] + v[4], v[3], v[2], v[1], v[0], v[6], pipes, binds, bound);
    }
    // the card's counters over each command buffer
    if (!pr.empty() && r_perf == VK_SUCCESS) {
        for (uint32_t q = 0; q < g_deep_bufs; q++) {
            std::string line;
            for (uint32_t k = 0; k < nc; k++) {
                const uint32_t id = g_perf_ids[k];
                const VkPerformanceCounterResultKHR &r = pr[(size_t)q * nc + k];
                const char *name = g_perf_d[id].name, *unit = perf_unit(g_perf_c[id].unit);
                char b[300];
                switch (g_perf_c[id].storage) {
                case VK_PERFORMANCE_COUNTER_STORAGE_INT32_KHR: snprintf(b, sizeof b, "%s=%d%s", name, r.int32, unit); break;
                case VK_PERFORMANCE_COUNTER_STORAGE_INT64_KHR: snprintf(b, sizeof b, "%s=%lld%s", name, (long long)r.int64, unit); break;
                case VK_PERFORMANCE_COUNTER_STORAGE_UINT32_KHR: snprintf(b, sizeof b, "%s=%u%s", name, r.uint32, unit); break;
                case VK_PERFORMANCE_COUNTER_STORAGE_UINT64_KHR: snprintf(b, sizeof b, "%s=%llu%s", name, (unsigned long long)r.uint64, unit); break;
                case VK_PERFORMANCE_COUNTER_STORAGE_FLOAT32_KHR: snprintf(b, sizeof b, "%s=%.4g%s", name, (double)r.float32, unit); break;
                default: snprintf(b, sizeof b, "%s=%.4g%s", name, r.float64, unit); break;
                }
                if (k) line += "; ";
                line += b;
            }
            fprintf(g_hle_log, "native: deep picture, the card's counters over its command buffer %u of %u (%s): %s\n", q + 1, g_deep_bufs,
                    g_deep_buf_what[q] ? g_deep_buf_what[q] : "?", line.c_str());
        }
    } else if (g_deep_hw) {
        fprintf(g_hle_log, "native: deep picture: the card's counters not there (%d; %u command buffers; the lock %s)\n", (int)r_perf, g_deep_bufs,
                had_lock ? "had" : "not had");
    }
    deep_caps();
}

// the word in the corner after a save
static std::atomic<int64_t> g_notice_until;


void native_notice_saved()
{
    g_notice_until = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() + 1500;
}

// a pixel of the counter's or the word's, white or black, in the window's format (HDR: half floats, or HDR10's 10 bits; blit_to_window
// sets the two values a frame)
static void fps_put(char *out, size_t i, bool white)
{
    const uint64_t v = white ? g.fps_white : g.fps_black;
    if (g.swap_bpp == 8) memcpy(out + i * 8, &v, 8);
    else {
        const uint32_t v32 = (uint32_t)v;
        memcpy(out + i * 4, &v32, 4);
    }
}

static void draw_notice(VkImage image, int right, int bottom, VkDeviceSize place)
{
    if (std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() >= g_notice_until) return;
    // A to Z, 5 x 7, a row a byte; the word in the language in use (pclang.h), capitals without their accents
    static const uint8_t kLetter[26][7] = {
        {14, 17, 17, 31, 17, 17, 17}, {30, 17, 17, 30, 17, 17, 30}, {14, 17, 16, 16, 16, 17, 14}, {30, 17, 17, 17, 17, 17, 30},
        {31, 16, 16, 30, 16, 16, 31}, {31, 16, 16, 30, 16, 16, 16}, {14, 17, 16, 23, 17, 17, 15}, {17, 17, 17, 31, 17, 17, 17},
        {14, 4, 4, 4, 4, 4, 14},      {7, 2, 2, 2, 2, 18, 12},      {17, 18, 20, 24, 20, 18, 17}, {16, 16, 16, 16, 16, 16, 31},
        {17, 27, 21, 21, 17, 17, 17}, {17, 17, 25, 21, 19, 17, 17}, {14, 17, 17, 17, 17, 17, 14}, {30, 17, 17, 30, 16, 16, 16},
        {14, 17, 17, 17, 21, 18, 13}, {30, 17, 17, 30, 20, 18, 17}, {15, 16, 16, 14, 1, 1, 30},   {31, 4, 4, 4, 4, 4, 4},
        {17, 17, 17, 17, 17, 17, 14}, {17, 17, 17, 17, 17, 10, 4},  {17, 17, 17, 21, 21, 21, 10}, {17, 17, 10, 4, 10, 17, 17},
        {17, 17, 17, 10, 4, 4, 4},    {31, 1, 2, 4, 8, 16, 31}};
    // Latin-1's letters with accents, 0xC0..0xFF, as the letter without
    static const char kPlain[65] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
    std::string word;
    for (unsigned char ch : tr("SAVED")) {
        char c = ch >= 0xc0 ? kPlain[ch - 0xc0] : (char)ch;
        c = (char)toupper((unsigned char)c);
        if ((c >= 'A' && c <= 'Z') || c == ' ') word += c;
    }
    const int n = (int)word.size();
    int scale = std::max(g.swap_h / 270, 1);
    while (scale > 1 && (VkDeviceSize)(n * 6 * scale + 2 * scale) * (9 * scale) * g.swap_bpp > kFpsBytes / 2) scale--;
    const int cell = 6 * scale;
    int w = n * cell + 2 * scale, h = 9 * scale, x = right - w - 8, y = bottom - h - 8;
    if (!n || place + (VkDeviceSize)w * h * g.swap_bpp > kFpsBytes || x < 0 || y < 0) return;
    char *const out = (char *)g.fps_map + place;
    for (int i = 0; i < w * h; i++) fps_put(out, (size_t)i, false);
    for (int d = 0; d < n; d++)
        for (int row = 0; row < 7; row++)
            for (int col = 0; col < 5; col++)
                if (word[(size_t)d] != ' ' && kLetter[word[(size_t)d] - 'A'][row] >> (4 - col) & 1)
                    for (int py = 0; py < scale; py++)
                        for (int px = 0; px < scale; px++)
                            fps_put(out, (size_t)(row * scale + scale + py) * w + (d * cell + col * scale + scale + px), true);
    VkBufferImageCopy c = {};
    c.bufferOffset = place;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageOffset = {x, y, 0};
    c.imageExtent = {(uint32_t)w, (uint32_t)h, 1};
    vkCmdCopyBufferToImage(g.cmd, g.fps_buf, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
}

static void draw_fps(VkImage image, int x, int y)
{
    static const uint8_t kDigit[10][7] = {{14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14},   {14, 17, 1, 2, 4, 8, 31},
                                          {31, 2, 4, 2, 1, 17, 14},     {2, 6, 10, 18, 31, 2, 2},   {31, 16, 30, 1, 1, 17, 14},
                                          {6, 8, 16, 30, 17, 17, 14},   {31, 1, 2, 4, 8, 8, 8},     {14, 17, 17, 14, 17, 17, 14},
                                          {14, 17, 17, 15, 1, 2, 12}};
    static const uint8_t kSlash[7] = {1, 1, 2, 4, 8, 16, 16};
    char text[24];
    // the pictures drawn a second, then the most the renderer could draw (fps_can_read), once it is known
    int digits = g.fps_can > 0 ? snprintf(text, sizeof text, "%d/%d", g.fps_shown, g.fps_can) : snprintf(text, sizeof text, "%d", g.fps_shown);
    int scale = std::max(g.swap_h / 270, 1);
    while (scale > 1 && (VkDeviceSize)(digits * 6 * scale + 2 * scale) * (9 * scale) * g.swap_bpp > kFpsBytes / 2) scale--;     // (draw_notice's half after it)
    const int cell = 6 * scale;
    int w = digits * cell + 2 * scale, h = 9 * scale;
    if ((VkDeviceSize)w * h * g.swap_bpp > kFpsBytes / 2 || x + w > g.swap_w || y + h > g.swap_h) return;
    char *const out = (char *)g.fps_map;
    for (int i = 0; i < w * h; i++) fps_put(out, (size_t)i, false);
    for (int d = 0; d < digits; d++)
        for (int row = 0; row < 7; row++)
            for (int col = 0; col < 5; col++)
                if ((text[d] == '/' ? kSlash[row] : kDigit[text[d] - '0'][row]) >> (4 - col) & 1)
                    for (int py = 0; py < scale; py++)
                        for (int px = 0; px < scale; px++)
                            fps_put(out, (size_t)(row * scale + scale + py) * w + (d * cell + col * scale + scale + px), true);
    VkBufferImageCopy c = {};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageOffset = {x, y, 0};
    c.imageExtent = {(uint32_t)w, (uint32_t)h, 1};
    vkCmdCopyBufferToImage(g.cmd, g.fps_buf, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
}

// the picture onto the window's image: the screen shows 444 of the target's 448 lines (the GS's DISPLAY), the game's frames stop short of the last ones
static void win_targets_drop()
{
    for (VkFramebuffer f : g.swap_fbs)
        if (f) vkDestroyFramebuffer(g.dev, f, nullptr);
    for (VkImageView v : g.swap_views)
        if (v) vkDestroyImageView(g.dev, v, nullptr);
    g.swap_fbs.clear();
    g.swap_views.clear();
}

// The window's one pass (2026-12-04, the user's "Да, делай оба"): its render pass for the window's format, made once (again if the
// format changes), and its pipeline (again after a rebuild, which makes win_layout again).
static bool win_pass_for(VkFormat format)
{
    if (!g.win_layout) return false;
    if (g.win_pass && g.win_format != format) {
        if (g.win_pipeline) vkDestroyPipeline(g.dev, g.win_pipeline, nullptr);
        if (g.hdr_pipeline) vkDestroyPipeline(g.dev, g.hdr_pipeline, nullptr);
        vkDestroyRenderPass(g.dev, g.win_pass, nullptr);
        g.win_pipeline = g.hdr_pipeline = VK_NULL_HANDLE;
        g.win_pass = VK_NULL_HANDLE;
    }
    if (!g.win_pass) {
        VkAttachmentDescription a = {};
        a.format = format;
        a.samples = VK_SAMPLE_COUNT_1_BIT;
        a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        a.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;   // the movie's bars, the counter and the message are copied on after it
        VkAttachmentReference r = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription s = {};
        s.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        s.colorAttachmentCount = 1;
        s.pColorAttachments = &r;
        // In: after the transfer stage, where the frame's submit waits for the image to be acquired (the chain goes on from there, and
        // the frame's other passes do not wait for it). Out: before the copies laid on it.
        const VkSubpassDependency deps[2] = {
            {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
             VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
            {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
             VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, 0}};
        VkRenderPassCreateInfo rp = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount = 1;
        rp.pAttachments = &a;
        rp.subpassCount = 1;
        rp.pSubpasses = &s;
        rp.dependencyCount = 2;
        rp.pDependencies = deps;
        if (vkCreateRenderPass(g.dev, &rp, nullptr, &g.win_pass)) {
            g.win_pass = VK_NULL_HANDLE;
            return false;
        }
        g.win_format = format;
    }
    // the plain pipeline, then HDR's (native_hdr.frag): the window's one pass goes without the second where it is not made
    for (int k = 0; k < 2; k++) {
        VkPipeline &made = k ? g.hdr_pipeline : g.win_pipeline;
        if (made) continue;
        static VkShaderModule vert, frags[2];       // (kept: made once)
        if (!vert) vert = shader(kPostVert, sizeof kPostVert);
        if (!frags[k]) frags[k] = k ? shader(kHdrFrag, sizeof kHdrFrag) : shader(kWindowFrag, sizeof kWindowFrag);
        const VkShaderModule frag = frags[k];
        VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
        st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        st[0].module = vert;
        st[0].pName = "main";
        st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        st[1].module = frag;
        st[1].pName = "main";
        VkPipelineVertexInputStateCreateInfo vin = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkViewport vp = {0, 0, 1, 1, 0, 1};
        VkRect2D sc = {{0, 0}, {1, 1}};
        VkPipelineViewportStateCreateInfo vs = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vs.viewportCount = vs.scissorCount = 1;
        vs.pViewports = &vp;
        vs.pScissors = &sc;
        VkPipelineRasterizationStateCreateInfo ra = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        ra.polygonMode = VK_POLYGON_MODE_FILL;
        ra.cullMode = VK_CULL_MODE_NONE;
        ra.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState ba = {};
        ba.colorWriteMask = 0xf;
        VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1;
        cb.pAttachments = &ba;
        VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dsi = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dsi.dynamicStateCount = 2;
        dsi.pDynamicStates = dyn;
        VkGraphicsPipelineCreateInfo pi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.stageCount = 2;
        pi.pStages = st;
        pi.pVertexInputState = &vin;
        pi.pInputAssemblyState = &ia;
        pi.pViewportState = &vs;
        pi.pRasterizationState = &ra;
        pi.pMultisampleState = &ms;
        pi.pColorBlendState = &cb;
        pi.pDynamicState = &dsi;
        pi.layout = g.win_layout;
        pi.renderPass = g.win_pass;
        if (!vert || !frag || vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &made)) {
            made = VK_NULL_HANDLE;
            if (!k) return false;
        }
    }
    return true;
}

// The picture into the window's image (index in the swapchain), in the box blit_to_window works out; true where it went by the one pass.
// The one pass (2026-12-04): the window's image was cleared, the picture blitted into it, and before both a pass of its own set the
// picture's alpha to 1 (opaque_picture): three passes over the whole picture or window, some 0.5 to 0.7 ms a frame on the UHD 630.
// Where the picture goes into the window pixel for pixel (the box the picture's own size, its usual case) one render pass does all
// three: it clears the window's image to the same opaque black, and a draw over the box writes each pixel its own texel with alpha 1.
// The same values land: the blit at the same size takes each texel at its middle (its linear filter there is the texel itself), an
// 8-bit picture into an 8-bit window, and the alpha is the 1 opaque_picture wrote. Not for a box of another size (the blit scales),
// the half-float picture (Bloom: the blit's own conversion of it), or a window of another format: those go as before, as does all of
// it with HP2_WINDOWPASS=0. The movie's bars, the counter and the message are copied on after it as before. The picture's alpha stays
// the game's in this case: nothing reads it after the window (the shots and the photo are taken before, the next frame clears it).
static bool blit_to_window(uint32_t index, const NativeFrame &frame)
{
    const VkImage image = g.swap_images[index];
    // each write over the last waits for it: the clear, the picture, the counter and the word. Without, AMD's GPUs do them at once, by tiles
    auto after_write = [&] {
        image_barrier(image, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    };
    // a TV picture whatever its size in pixels, 4:3 or the race's: the largest such box in the middle of the window
    float aspect = (4.0f / 3.0f) / (frame.wide ? native_narrow() : 1.0f);
    int bw = g.swap_w, bh = g.swap_h;
    if ((float)bw > (float)bh * aspect) bw = (int)((float)bh * aspect + 0.5f);
    else bh = (int)((float)bw / aspect + 0.5f);
    int from = frame.wide ? 0 : (W - W43) / 2, across = frame.wide ? W : W43;
    // the picture was made for this box: pixel for pixel, where the rounding of the two would leave a pixel between them
    const int rows = H * 444 / 448;
    if (abs(bw - across) <= 2 && across <= g.swap_w) bw = across;
    if (abs(bh - rows) <= 2 && rows <= g.swap_h) bh = rows;
    int bx = (g.swap_w - bw) / 2, by = (g.swap_h - bh) / 2;
    VkImageBlit bl = {};
    bl.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    bl.srcOffsets[0] = {from, 0, 0};
    bl.srcOffsets[1] = {from + across, rows, 1};
    bl.dstSubresource = bl.srcSubresource;
    bl.dstOffsets[0] = {bx, by, 0};
    bl.dstOffsets[1] = {bx + bw, by + bh, 1};
    // The white EA logo on white (the user, 2026-12-04: "оставь белый фон только для интро ролика"): the window is cleared white
    // instead of black in the frames that draw it (movie_hd.h, movie_white_now), so there are no bars to see. The game draws the movie a little
    // narrower than its frame, a dark column at the right (his screenshot of that day), so the frame's outer 2.5 % each side is
    // left out of the copy and stays white.
    const int edge_src = frame.movie_bars ? across * 25 / 1000 : 0, edge = edge_src * bw / std::max(1, across);
    if (edge_src) {
        bl.srcOffsets[0].x += edge_src, bl.srcOffsets[1].x -= edge_src;
        bl.dstOffsets[0].x += edge, bl.dstOffsets[1].x -= edge;
    }
    const float back = frame.movie_bars ? 1.0f : 0.0f;
    const VkImage pic = g_final ? g_final : g.color;
    const VkDescriptorSet pic_set = pic == g.scene ? g.grade_set : pic == g.color ? g.win_color_set : VK_NULL_HANDLE;
    // HDR (native_hdr.frag): the window's one pass the HDR way, whatever the box's size, into a window of HDR's (scRGB or HDR10)
    // (HP2_HDRCOMPARE: the comparison into an 8-bit window, mode 2)
    const bool eight = g.swap_format == VK_FORMAT_B8G8R8A8_UNORM || g.swap_format == VK_FORMAT_R8G8B8A8_UNORM;
    const int hdr_mode = g.swap_hdr == 2 ? 1 : g.swap_hdr == 1 ? 0 : 2;
    const bool hdr_pass = (hdr_active() && g.swap_hdr || hdr_compare() && !g.swap_hdr && eight) && pic_set && index < g.swap_fbs.size() && g.swap_fbs[index] && bx >= 0 && by >= 0 &&
                          win_pass_for(g.swap_format) && g.hdr_pipeline;
    const float paper = hdr_white(), peak = hdr_peak();
    {   // the counter's white at SDR's white, its black opaque
        uint64_t white = 0xFFFFFFFFu, black = 0xFF000000u;
        if (g.swap_hdr == 1) {
            const uint64_t h = half_of(paper / 80.0f), one = 0x3c00;
            white = h | h << 16 | h << 32 | one << 48, black = one << 48;
        } else if (g.swap_hdr == 2) {
            const uint32_t c = (uint32_t)(pq_of(paper) * 1023.0f + 0.5f);
            white = c | c << 10 | c << 20 | 3u << 30, black = 3u << 30;
        }
        g.fps_white = white, g.fps_black = black;
    }
    const bool one = !hdr_pass && g_win_pass_on && !g.hdr && pic_set && index < g.swap_fbs.size() && g.swap_fbs[index] && bw == across && bh == rows &&
                     bx >= 0 && by >= 0 && win_pass_for(g.swap_format);
    // W2 (2026-12-17, the user's approved list): where the one pass would copy the picture pixel for pixel into a window of the
    // picture's own format, the card's own copy does it (vkCmdCopyImage): the one pass's texelFetch draw cost the UHD 630 1.4-1.8 ms
    // a frame, a plain copy of the same 1080p picture 0.46 (work/gpubench copycost_uhd630.txt). The window is cleared to its bars'
    // colour first, the box copied over it. The alpha that lands is the picture's own, not 1: only where nothing reads the window's
    // alpha (Vulkan's OPAQUE composite, DXGI's IGNORE). The same bytes in the box as the one pass writes, otherwise. HP2_WINCOPY=0: the
    // one pass as before.
    static const bool win_copy_on = !(getenv("HP2_WINCOPY") && atoi(getenv("HP2_WINCOPY")) == 0);
    const bool copy = one && win_copy_on && (g_dx.on || g.swap_opaque) && g.swap_format == g_color_format && from + edge_src >= 0;
    if (copy) {
        image_barrier(pic, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        image_barrier(image, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkClearColorValue black = {};
        black.float32[0] = black.float32[1] = black.float32[2] = back;
        black.float32[3] = 1.0f;
        VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(g.cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
        after_write();
        VkImageCopy cp = {};
        cp.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        cp.dstSubresource = cp.srcSubresource;
        cp.srcOffset = {from + edge_src, 0, 0};
        cp.dstOffset = {bx + edge, by, 0};
        cp.extent = {(uint32_t)(across - 2 * edge_src), (uint32_t)rows, 1};
        vkCmdCopyImage(g.cmd, pic, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
        after_write();
    } else if (one || hdr_pass) {
        image_barrier(pic, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        VkClearValue black = {};
        const float lit = !hdr_pass || hdr_mode == 2 ? back : hdr_mode == 0 ? back * paper / 80.0f : pq_of(back * paper);
        black.color.float32[0] = black.color.float32[1] = black.color.float32[2] = lit;
        black.color.float32[3] = 1.0f;      // opaque, as the picture is shown
        VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rb.renderPass = g.win_pass;
        rb.framebuffer = g.swap_fbs[index];
        rb.renderArea.extent = {(uint32_t)g.swap_w, (uint32_t)g.swap_h};
        rb.clearValueCount = 1;
        rb.pClearValues = &black;
        vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
        VkViewport vp = {(float)bx, (float)by, (float)bw, (float)bh, 0, 1};
        VkRect2D sc = {{bx + edge, by}, {(uint32_t)(bw - 2 * edge), (uint32_t)bh}};
        vkCmdSetViewport(g.cmd, 0, 1, &vp);
        vkCmdSetScissor(g.cmd, 0, 1, &sc);
        vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, hdr_pass ? g.hdr_pipeline : g.win_pipeline);
        vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.win_layout, 0, 1, &pic_set, 0, nullptr);
        if (hdr_pass) {
            struct {
                float box[2], box_size[2], src[2], src_size[2], scale, peak;
                int32_t mode;
                float split;
            } hp = {{(float)bx, (float)by}, {(float)bw, (float)bh}, {(float)from, 0.0f}, {(float)across, (float)rows},
                    hdr_mode == 0 ? paper / 80.0f : paper, peak / paper, hdr_mode, (float)W * 0.5f};
            vkCmdPushConstants(g.cmd, g.win_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof hp, &hp);
        } else {
            const int32_t off[2] = {from - bx, -by};
            vkCmdPushConstants(g.cmd, g.win_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof off, off);
        }
        vkCmdDraw(g.cmd, 3, 1, 0, 0);
        end_pass(g.cmd);
        image_barrier(pic, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
                      VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    } else {
        if (!g_opaque_done) opaque_picture();
        image_barrier(image, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkClearColorValue black = {};
        black.float32[0] = black.float32[1] = black.float32[2] = back;
        black.float32[3] = 1.0f;            // opaque, as the picture is (opaque_picture)
        VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(g.cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
        after_write();
        vkCmdBlitImage(g.cmd, pic, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl,
                       VK_FILTER_LINEAR);      // the same size as a rule; another only while the window changes
        after_write();
    }
    if (g_cfg.show_fps) draw_fps(image, bx + 8, by + 8);
    after_write();
    draw_notice(image, bx + bw, by + bh, kFpsBytes / 2);
    if (g_dx.on) {
        // the window by DXGI: the image let go to D3D11 (an external queue's), its writes done; taken back undefined (blit_to_window clears it)
        VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.srcQueueFamilyIndex = g.family;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        b.image = image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    } else {
        image_barrier(image, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT, 0,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    }
    return one || hdr_pass;
}

#ifdef _WIN32
// ---- the window by DXGI (above g_dx): its thread, its making, the renderer's taking and handing of its images ----------------------
// The thread: each image handed (dx_hand) waited for, copied into the swapchain's buffer, presented, given back once copied.
static void dx_thread()
{
    std::unique_lock<std::mutex> lk(g_dx.m);
    for (;;) {
        g_dx.cv.wait(lk, [] { return !g_dx.todo.empty(); });
        const DxJob j = g_dx.todo.front();
        g_dx.todo.pop_front();
        g_dx.busy = true;
        lk.unlock();
        const double t0 = pipe_clock();
        // the picture drawn: the window's part signals the image's fence (draw_frame); a card that takes longer than a second is said
        VkResult fr = VK_TIMEOUT;
        for (int tries = 0; tries < 10 && fr == VK_TIMEOUT; tries++) fr = vkWaitForFences(g.dev, 1, &g_dx.done[j.k], VK_TRUE, 1000000000ull);
        const double t1 = pipe_clock();
        // room in the swapchain's queue: with VSync the screen's pace (the frame latency's object, two pictures)
        if (g_dx.wait) WaitForSingleObjectEx(g_dx.wait, 100, FALSE);
        const double t2 = pipe_clock();
        HRESULT hr = S_OK;
        // the copy's own time on the card (2026-12-16): D3D11's timestamps about it, one picture in ten, read once D3D11 is done with
        // them; against "waited for D3D11's copy", the copy's wait behind the card's other work
        static ID3D11Query *q_dis, *q_t0, *q_t1;
        static bool q_tried, q_out;
        static unsigned q_pic;
        if (!q_tried && g_dx.dev) {
            q_tried = true;
            D3D11_QUERY_DESC qa = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, qb = {D3D11_QUERY_TIMESTAMP, 0};
            if (FAILED(g_dx.dev->CreateQuery(&qa, &q_dis)) || FAILED(g_dx.dev->CreateQuery(&qb, &q_t0)) || FAILED(g_dx.dev->CreateQuery(&qb, &q_t1))) q_dis = nullptr;
        }
        const bool timed = fr == VK_SUCCESS && q_dis && q_t0 && q_t1 && !q_out && q_pic++ % 10 == 0;
        if (fr == VK_SUCCESS) {
            if (timed) g_dx.ctx->Begin(q_dis), g_dx.ctx->End(q_t0);
            g_dx.ctx->CopyResource(g_dx.back, g_dx.tex[j.k]);
            if (timed) g_dx.ctx->End(q_t1), g_dx.ctx->End(q_dis), q_out = true;
            hr = g_dx.sc->Present(j.sync, j.flags);
        } else if (fr == VK_ERROR_DEVICE_LOST) {
            hr = DXGI_ERROR_DEVICE_REMOVED;
        }
        const double t3 = pipe_clock();
        // the copy done on the card: the image Vulkan's to draw into again
        if (g_dx.fence) {
            g_dx.ctx4->Signal(g_dx.fence, ++g_dx.fence_n);
            if (SUCCEEDED(g_dx.fence->SetEventOnCompletion(g_dx.fence_n, g_dx.fence_ev))) WaitForSingleObject(g_dx.fence_ev, 1000);
        } else if (g_dx.query) {
            g_dx.ctx->End(g_dx.query);
            for (int spin = 0; g_dx.ctx->GetData(g_dx.query, nullptr, 0, 0) == S_FALSE && spin < 200000; spin++) SwitchToThread();
        }
        const double t4 = pipe_clock();
        if (q_out) {
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
            UINT64 qa = 0, qb = 0;
            if (g_dx.ctx->GetData(q_dis, &dj, sizeof dj, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
                g_dx.ctx->GetData(q_t0, &qa, sizeof qa, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
                g_dx.ctx->GetData(q_t1, &qb, sizeof qb, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) {
                q_out = false;
                if (!dj.Disjoint && dj.Frequency && qb >= qa) g_dx.c_gpu += (uint64_t)((double)(qb - qa) * 1e6 / (double)dj.Frequency), g_dx.c_n++;
            }
        }
        g_dx.w_pic += (uint64_t)((t1 - t0) * 1000.0), g_dx.w_screen += (uint64_t)((t2 - t1) * 1000.0);
        g_dx.w_present += (uint64_t)((t3 - t2) * 1000.0), g_dx.w_copy += (uint64_t)((t4 - t3) * 1000.0);
        g_dx.shown++;
        if (t1 - t0 > 1000.0) g_dx.late++;
        lk.lock();
        g_dx.busy = false;
        g_dx.free_img[j.k] = true;
        if (FAILED(hr)) g_dx.err = hr;
        g_dx.cv_free.notify_all();
    }
}

// all handed shown and given back (before anything of the window's is made again or let go)
static void dx_drain()
{
    std::unique_lock<std::mutex> lk(g_dx.m);
    g_dx.cv_free.wait(lk, [] { return g_dx.todo.empty() && !g_dx.busy; });
}

// the window's images and their textures (their views and framebuffers: win_targets_drop, first); the thread and the device idle
static void dx_images_drop()
{
    for (int i = 0; i < g_dx.n; i++) {
        if (i < (int)g.swap_images.size() && g.swap_images[i]) vkDestroyImage(g.dev, g.swap_images[i], nullptr);
        if (g_dx.mem[i]) vkFreeMemory(g.dev, g_dx.mem[i], nullptr);
        if (g_dx.tex[i]) g_dx.tex[i]->Release();
        g_dx.mem[i] = VK_NULL_HANDLE;
        g_dx.tex[i] = nullptr;
    }
    g_dx.n = 0;
    g.swap_images.clear();
}

// given up: all of it let go, Vulkan's own swapchain from here on (draw_frame makes it the same frame)
static bool dx_off(const char *why, long hr)
{
    dx_drain();
    vkDeviceWaitIdle(g.dev);
    win_targets_drop();
    dx_images_drop();
    if (g_dx.back) g_dx.back->Release(), g_dx.back = nullptr;
    if (g_dx.wait) CloseHandle(g_dx.wait), g_dx.wait = nullptr;
    if (g_dx.sc) g_dx.sc->Release(), g_dx.sc = nullptr;
    if (g_dx.ctx) g_dx.ctx->ClearState(), g_dx.ctx->Flush();    // (DXGI lets the window go once the swapchain's last reference has gone)
    g_dx.on = false;
    g_dx.broken = true;
    fprintf(g_hle_log, "native: the window by DXGI: off (%s, %08lx), Vulkan's own swapchain as before\n", why, (unsigned long)hr);
    return false;
}

// the D3D11 device on the Vulkan device's card (by its LUID), the copies' fence, the thread: once
static bool dx_device()
{
    if (g_dx.dev) return true;
    IDXGIFactory1 *f1 = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&f1))) return false;
    IDXGIAdapter1 *pick = nullptr;
    for (UINT i = 0; !pick; i++) {
        IDXGIAdapter1 *a = nullptr;
        if (f1->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 d;
        if (SUCCEEDED(a->GetDesc1(&d)) && !memcmp(&d.AdapterLuid, g_dx_luid, 8)) pick = a;
        else a->Release();
    }
    if (pick) {
        const D3D_FEATURE_LEVEL levels[2] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        D3D_FEATURE_LEVEL got;
        HRESULT hr = D3D11CreateDevice(pick, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &g_dx.dev, &got, &g_dx.ctx);
        if (hr == E_INVALIDARG) hr = D3D11CreateDevice(pick, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, levels + 1, 1, D3D11_SDK_VERSION, &g_dx.dev, &got, &g_dx.ctx);
        if (FAILED(hr)) g_dx.dev = nullptr, g_dx.ctx = nullptr;
        pick->Release();
    }
    f1->QueryInterface(__uuidof(IDXGIFactory2), (void **)&g_dx.factory);
    IDXGIFactory5 *f5 = nullptr;
    if (SUCCEEDED(f1->QueryInterface(__uuidof(IDXGIFactory5), (void **)&f5))) {
        BOOL t = FALSE;
        g_dx.tearing = SUCCEEDED(f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &t, sizeof t)) && t;
        f5->Release();
    }
    f1->Release();
    if (!g_dx.dev || !g_dx.factory) return false;
    ID3D11Device5 *d5 = nullptr;
    if (SUCCEEDED(g_dx.dev->QueryInterface(__uuidof(ID3D11Device5), (void **)&d5))) {
        if (SUCCEEDED(g_dx.ctx->QueryInterface(__uuidof(ID3D11DeviceContext4), (void **)&g_dx.ctx4)) &&
            SUCCEEDED(d5->CreateFence(0, D3D11_FENCE_FLAG_NONE, __uuidof(ID3D11Fence), (void **)&g_dx.fence)))
            g_dx.fence_ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        d5->Release();
    }
    if (!g_dx.fence || !g_dx.fence_ev || !g_dx.ctx4) {
        if (g_dx.fence) g_dx.fence->Release(), g_dx.fence = nullptr;
        D3D11_QUERY_DESC qd = {D3D11_QUERY_EVENT, 0};
        if (FAILED(g_dx.dev->CreateQuery(&qd, &g_dx.query))) g_dx.query = nullptr;
    }
    if (!g_dx.thread_on) {
        std::thread(dx_thread).detach();
        g_dx.thread_on = true;
    }
    return true;
}

// The screens and the cards (2026-12-16, once, as the window by DXGI is first made): which card the window's screen is on, the one that
// draws or another (a picture that crosses to another card), and every card's screens
static void dx_topology()
{
    const auto narrow = [](const WCHAR *w) {
        char s[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, w, -1, s, sizeof s - 1, nullptr, nullptr);
        return std::string(s);
    };
    IDXGIOutput *out = nullptr;
    const HRESULT ho = g_dx.sc ? g_dx.sc->GetContainingOutput(&out) : E_FAIL;
    if (SUCCEEDED(ho) && out) {
        DXGI_OUTPUT_DESC od = {};
        out->GetDesc(&od);
        IDXGIAdapter *ad = nullptr;
        DXGI_ADAPTER_DESC adx = {};
        const bool got = SUCCEEDED(out->GetParent(__uuidof(IDXGIAdapter), (void **)&ad)) && ad && SUCCEEDED(ad->GetDesc(&adx));
        fprintf(g_hle_log, "native: the window's screen (2026-12-16): %s (%ld x %ld at %ld,%ld), on %s: %s\n", narrow(od.DeviceName).c_str(),
                od.DesktopCoordinates.right - od.DesktopCoordinates.left, od.DesktopCoordinates.bottom - od.DesktopCoordinates.top, od.DesktopCoordinates.left,
                od.DesktopCoordinates.top, got ? narrow(adx.Description).c_str() : "a card not known",
                !got ? "not known whether it is the one that draws" : !memcmp(&adx.AdapterLuid, g_dx_luid, 8) ? "the card that draws (no copy to another card)"
                                                                     : "ANOTHER CARD than the one that draws: the picture crosses to it");
        if (ad) ad->Release();
        out->Release();
    } else {
        fprintf(g_hle_log, "native: the window's screen (2026-12-16): not known (GetContainingOutput %08lx)\n", (unsigned long)ho);
    }
    IDXGIFactory1 *f1 = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&f1)) || !f1) return;
    for (UINT i = 0;; i++) {
        IDXGIAdapter1 *a = nullptr;
        if (f1->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND || !a) break;
        DXGI_ADAPTER_DESC1 d = {};
        a->GetDesc1(&d);
        std::string outs;
        for (UINT k = 0;; k++) {
            IDXGIOutput *o = nullptr;
            if (a->EnumOutputs(k, &o) == DXGI_ERROR_NOT_FOUND || !o) break;
            DXGI_OUTPUT_DESC od = {};
            o->GetDesc(&od);
            char b[200];
            snprintf(b, sizeof b, "%s%s (%ld x %ld at %ld,%ld)", outs.empty() ? "" : ", ", narrow(od.DeviceName).c_str(),
                     od.DesktopCoordinates.right - od.DesktopCoordinates.left, od.DesktopCoordinates.bottom - od.DesktopCoordinates.top, od.DesktopCoordinates.left,
                     od.DesktopCoordinates.top);
            outs += b;
            o->Release();
        }
        fprintf(g_hle_log, "native: the system's card %u: %s, %llu MB of its own%s; its screens: %s\n", i, narrow(d.Description).c_str(),
                (unsigned long long)(d.DedicatedVideoMemory >> 20), !memcmp(&d.AdapterLuid, g_dx_luid, 8) ? " (the one that draws)" : "",
                outs.empty() ? "none" : outs.c_str());
        a->Release();
    }
    f1->Release();
}

// The window by DXGI made, or made again at another size or with HDR changed: Vulkan's own swapchain let go first (a window is shown
// by one), the swapchain made or its buffers made again, the images Vulkan draws into made of D3D11 textures shared with it, their
// views and framebuffers for the window's one pass as make_swapchain's. False (and Vulkan's own swapchain from here on) where any
// part fails.
static bool dx_make(int cw, int ch, bool want_hdr)
{
    dx_drain();
    vkDeviceWaitIdle(g.dev);
    win_targets_drop();
    if (g.swapchain) vkDestroySwapchainKHR(g.dev, g.swapchain, nullptr), g.swapchain = VK_NULL_HANDLE;
    if (g_dx.n) dx_images_drop();
    g.swap_images.clear();                  // (Vulkan's swapchain's, gone with it)
    g_dx.on = false;
    g.swap_cw = cw, g.swap_ch = ch;
    g.swap_stale = g.swap_check = false;
    g.swap_want_hdr = want_hdr;
    if (!dx_device()) return dx_off("no D3D11 device on the Vulkan device's card", 0);
    if (g_dx.back) g_dx.back->Release(), g_dx.back = nullptr;
    const HWND hwnd = (HWND)window_handle();
    auto make_sc = [&](DXGI_FORMAT f) -> HRESULT {
        g_dx.ctx->ClearState();
        g_dx.ctx->Flush();                  // (no reference to the old buffers left)
        if (g_dx.sc) {
            const HRESULT r = g_dx.sc->ResizeBuffers(0, (UINT)cw, (UINT)ch, f, g_dx.flags);
            if (SUCCEEDED(r)) return r;
            if (g_dx.wait) CloseHandle(g_dx.wait), g_dx.wait = nullptr;
            g_dx.sc->Release(), g_dx.sc = nullptr;
            g_dx.ctx->Flush();
        }
        DXGI_SWAP_CHAIN_DESC1 sd = {};
        sd.Width = (UINT)cw;
        sd.Height = (UINT)ch;
        sd.Format = f;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 3;
        sd.Scaling = DXGI_SCALING_STRETCH;
        sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT | (g_dx.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
        HRESULT r = E_FAIL;
        const DXGI_SWAP_EFFECT effects[2] = {DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL};    // flips only: no copy
        for (int e = 0; e < 2 && !g_dx.sc; e++) {
            sd.SwapEffect = effects[e];
            r = g_dx.factory->CreateSwapChainForHwnd(g_dx.dev, hwnd, &sd, nullptr, nullptr, &g_dx.sc);
            if (FAILED(r)) g_dx.sc = nullptr;
            else g_dx.flip_discard = e == 0;
        }
        if (!g_dx.sc) return r;
        g_dx.factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        g_dx.flags = sd.Flags;
        IDXGISwapChain2 *s2 = nullptr;
        if (SUCCEEDED(g_dx.sc->QueryInterface(__uuidof(IDXGISwapChain2), (void **)&s2))) {
            s2->SetMaximumFrameLatency(2);  // as a swapchain of three images: two pictures may wait to be shown
            g_dx.wait = s2->GetFrameLatencyWaitableObject();
            s2->Release();
        }
        return r;
    };
    auto set_space = [&](bool hdr) -> bool {
        IDXGISwapChain3 *s3 = nullptr;
        bool ok = !hdr;
        if (SUCCEEDED(g_dx.sc->QueryInterface(__uuidof(IDXGISwapChain3), (void **)&s3))) {
            const DXGI_COLOR_SPACE_TYPE space = hdr ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
            UINT can = 0;
            if (SUCCEEDED(s3->CheckColorSpaceSupport(space, &can)) && (can & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT))
                ok = SUCCEEDED(s3->SetColorSpace1(space)) || !hdr;
            s3->Release();
        }
        return ok;
    };
    // HDR: scRGB, half floats linear, as Vulkan's own window (native_hdr.frag writes it); where the window takes none, SDR
    DXGI_FORMAT fmt = want_hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
    HRESULT hr = make_sc(fmt);
    if (FAILED(hr)) return dx_off("no DXGI swapchain on the window", hr);
    g.swap_hdr = 0;
    if (want_hdr) {
        if (set_space(true)) {
            g.swap_hdr = 1;
        } else {
            static int told;
            if (told++ < 3) fprintf(g_hle_log, "native: HDR: the window by DXGI takes no scRGB, shown in SDR\n");
            fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
            hr = make_sc(fmt);
            if (FAILED(hr)) return dx_off("no DXGI swapchain on the window", hr);
        }
    }
    if (!g.swap_hdr) set_space(false);
    hr = g_dx.sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&g_dx.back);
    if (FAILED(hr)) {
        g_dx.back = nullptr;
        return dx_off("no buffer of the swapchain's", hr);
    }
    g_dx.fmt = fmt;
    // the images: can the card take a D3D11 texture of this format as one, to be cleared, copied to and drawn into?
    const VkFormat vf = g.swap_hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_B8G8R8A8_UNORM;
    const VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    {
        auto ifp2 = (PFN_vkGetPhysicalDeviceImageFormatProperties2)gipa(g.instance, "vkGetPhysicalDeviceImageFormatProperties2");
        VkPhysicalDeviceExternalImageFormatInfo ext = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO, nullptr,
                                                       VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT};
        VkPhysicalDeviceImageFormatInfo2 fi = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &ext, vf, VK_IMAGE_TYPE_2D,
                                               VK_IMAGE_TILING_OPTIMAL, usage, 0};
        VkExternalImageFormatProperties ep = {VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 fp = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, &ep};
        if (!ifp2 || ifp2(g.phys, &fi, &fp) != VK_SUCCESS || !(ep.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT))
            return dx_off("the card takes no D3D11 texture as an image", 0);
    }
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = (UINT)cw;
    td.Height = (UINT)ch;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    for (int i = 0; i < kDxImages; i++) {
        g.swap_images.push_back(VK_NULL_HANDLE);
        g_dx.n = i + 1;
        HANDLE h = nullptr;
        IDXGIResource1 *r1 = nullptr;
        hr = g_dx.dev->CreateTexture2D(&td, nullptr, &g_dx.tex[i]);
        if (FAILED(hr)) g_dx.tex[i] = nullptr;
        if (SUCCEEDED(hr)) hr = g_dx.tex[i]->QueryInterface(__uuidof(IDXGIResource1), (void **)&r1);
        if (SUCCEEDED(hr)) hr = r1->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &h);
        if (r1) r1->Release();
        if (FAILED(hr)) return dx_off("no shared D3D11 texture", hr);
        VkExternalMemoryImageCreateInfo emi = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT};
        VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &emi};
        ii.imageType = VK_IMAGE_TYPE_2D;
        ii.format = vf;
        ii.extent = {(uint32_t)cw, (uint32_t)ch, 1};
        ii.mipLevels = 1;
        ii.arrayLayers = 1;
        ii.samples = VK_SAMPLE_COUNT_1_BIT;
        ii.tiling = VK_IMAGE_TILING_OPTIMAL;
        ii.usage = usage;
        ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage img = VK_NULL_HANDLE;
        if (vkCreateImage(g.dev, &ii, nullptr, &img) != VK_SUCCESS) {
            CloseHandle(h);
            return dx_off("no image for the D3D11 texture", 0);
        }
        g.swap_images[i] = img;
        VkMemoryRequirements mr;
        vkGetImageMemoryRequirements(g.dev, img, &mr);
        uint32_t bits = mr.memoryTypeBits;
        VkMemoryWin32HandlePropertiesKHR hp = {VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
        if (g_dx_handle_props(g.dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, h, &hp) == VK_SUCCESS && (bits & hp.memoryTypeBits))
            bits &= hp.memoryTypeBits;
        uint32_t type = UINT32_MAX;
        for (uint32_t t = 0; t < g.mem.memoryTypeCount && type == UINT32_MAX; t++)
            if ((bits >> t & 1) && (g.mem.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) type = t;
        for (uint32_t t = 0; t < g.mem.memoryTypeCount && type == UINT32_MAX; t++)
            if (bits >> t & 1) type = t;
        VkMemoryDedicatedAllocateInfo dai = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, nullptr, img, VK_NULL_HANDLE};
        VkImportMemoryWin32HandleInfoKHR imp = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR, &dai, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, h, nullptr};
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &imp, mr.size, type};
        const VkResult vr = type == UINT32_MAX ? VK_ERROR_FEATURE_NOT_PRESENT : vkAllocateMemory(g.dev, &ai, nullptr, &g_dx.mem[i]);
        CloseHandle(h);                     // (Vulkan does not take an NT handle's ownership)
        if (vr != VK_SUCCESS) {
            g_dx.mem[i] = VK_NULL_HANDLE;
            return dx_off("the D3D11 texture not taken as Vulkan's memory", vr);
        }
        if (vkBindImageMemory(g.dev, img, g_dx.mem[i], 0) != VK_SUCCESS) return dx_off("the D3D11 texture's memory not bound", 0);
        if (!g_dx.done[i]) {
            VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            if (vkCreateFence(g.dev, &fci, nullptr, &g_dx.done[i]) != VK_SUCCESS) {
                g_dx.done[i] = VK_NULL_HANDLE;
                return dx_off("no fence", 0);
            }
        }
    }
    g.swap_w = cw, g.swap_h = ch;
    g.swap_format = vf;
    g.swap_bpp = g.swap_hdr == 1 ? 8 : 4;
    g.swap_vsync = g_cfg.vsync != 0;
    g.swap_transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    // the one pass's targets, as make_swapchain's
    if (win_pass_for(vf)) {
        g.swap_views.assign(g_dx.n, VK_NULL_HANDLE);
        g.swap_fbs.assign(g_dx.n, VK_NULL_HANDLE);
        for (int i = 0; i < g_dx.n; i++) {
            VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = g.swap_images[i];
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vi.format = vf;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (vkCreateImageView(g.dev, &vi, nullptr, &g.swap_views[i])) {
                g.swap_views[i] = VK_NULL_HANDLE;
                break;
            }
            VkFramebufferCreateInfo fbi = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fbi.renderPass = g.win_pass;
            fbi.attachmentCount = 1;
            fbi.pAttachments = &g.swap_views[i];
            fbi.width = (uint32_t)cw;
            fbi.height = (uint32_t)ch;
            fbi.layers = 1;
            if (vkCreateFramebuffer(g.dev, &fbi, nullptr, &g.swap_fbs[i])) {
                g.swap_fbs[i] = VK_NULL_HANDLE;
                break;
            }
        }
        if (std::find(g.swap_fbs.begin(), g.swap_fbs.end(), VK_NULL_HANDLE) != g.swap_fbs.end()) win_targets_drop();
    }
    {
        std::lock_guard<std::mutex> hold(g_dx.m);
        for (int i = 0; i < g_dx.n; i++) g_dx.free_img[i] = true;
        g_dx.err = S_OK;
    }
    g_dx.on = true;
    static bool topology;
    if (!topology) topology = true, dx_topology();
    static unsigned made_n;
    if (++made_n <= 20 || made_n % 100 == 0)
        fprintf(g_hle_log, "native: the window by DXGI %u: %d x %d, %s, %s, %d images of Vulkan's made of D3D11's textures, the window's one pass %s, "
                           "latency 2, D3D11's copies known done by %s, tearing for VSync off %s, at frame %u\n",
                made_n, cw, ch, g.swap_hdr ? "scRGB (HDR)" : "8 bits", g_dx.flip_discard ? "flip discard" : "flip sequential", g_dx.n,
                g.swap_fbs.empty() ? "off (blits)" : "on", g_dx.fence ? "a fence" : g_dx.query ? "a query" : "nothing (no wait)",
                g_dx.tearing ? "allowed" : "not this system's", g.frame);
    return true;
}

// an image given back by the thread, waited for up to ns (none: VK_NOT_READY at once); VK_TIMEOUT where none came
static VkResult dx_acquire(uint64_t ns, uint32_t *index)
{
    std::unique_lock<std::mutex> lk(g_dx.m);
    auto any = [] {
        for (int i = 0; i < g_dx.n; i++)
            if (g_dx.free_img[i]) return true;
        return false;
    };
    if (!any()) {
        if (!ns) return VK_NOT_READY;
        if (!g_dx.cv_free.wait_for(lk, std::chrono::nanoseconds(ns), any)) return VK_TIMEOUT;
    }
    for (int i = 0; i < g_dx.n; i++)
        if (g_dx.free_img[i]) {
            g_dx.free_img[i] = false;
            *index = (uint32_t)i;
            break;
        }
    lk.unlock();
    vkResetFences(g.dev, 1, &g_dx.done[*index]);    // (its thread waited for it before giving it back)
    return VK_SUCCESS;
}

// the image handed to the thread, to be shown: VSync on, once a refresh; off, at once, tearing where the system allows it
static void dx_hand(uint32_t k)
{
    DxJob j;
    j.k = (int)k;
    j.sync = g_cfg.vsync ? 1 : 0;
    j.flags = !g_cfg.vsync && (g_dx.flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) ? DXGI_PRESENT_ALLOW_TEARING : 0;
    {
        std::lock_guard<std::mutex> hold(g_dx.m);
        g_dx.todo.push_back(j);
    }
    g_dx.cv.notify_one();
}
// W1: whether the window's screen is on another card than the one that draws (by the screen's monitor among DXGI's outputs)
static bool dx_cross()
{
    static int known = -1;                  // -1 not yet, 0 the same card, 1 another
    if (known >= 0) return known == 1;
    if (g_dx_always) return (known = 1) == 1;
    const HWND hwnd = (HWND)window_handle();
    if (!hwnd) return false;                // no window yet: asked again
    const HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    IDXGIFactory1 *f1 = nullptr;
    int found = -1;
    std::string on = "not found";
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&f1)) && f1) {
        IDXGIAdapter1 *a = nullptr;
        for (UINT i = 0; found < 0 && f1->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
            DXGI_ADAPTER_DESC1 ad = {};
            a->GetDesc1(&ad);
            IDXGIOutput *o = nullptr;
            for (UINT k = 0; found < 0 && a->EnumOutputs(k, &o) != DXGI_ERROR_NOT_FOUND; k++) {
                DXGI_OUTPUT_DESC od = {};
                if (SUCCEEDED(o->GetDesc(&od)) && od.Monitor == mon) {
                    found = memcmp(&ad.AdapterLuid, g_dx_luid, 8) ? 1 : 0;
                    char nm[256] = {};
                    WideCharToMultiByte(CP_UTF8, 0, ad.Description, -1, nm, sizeof nm - 1, nullptr, nullptr);
                    on = nm;
                }
                o->Release();
            }
            a->Release();
        }
        f1->Release();
    }
    // a screen not found among the outputs (a card's driver that lists none): DXGI, as before W1
    known = found == 0 ? 0 : 1;
    fprintf(g_hle_log, "native: the window's way (W1, 2026-12-17): the window's screen is on %s: %s\n", on.c_str(),
            found == 0 ? "the card that draws, Vulkan's own swapchain (no D3D11 copy; HP2_DXGIPRESENT=1: DXGI)"
            : found == 1 ? "another card than the one that draws, the window by DXGI (Windows carries the picture across)"
                         : "a screen not found, the window by DXGI as before");
    return known == 1;
}
#else
// no DXGI (Android): Vulkan's own swapchain, always
static bool dx_cross() { return false; }
static bool dx_off(const char *, long) { return false; }
static bool dx_make(int, int, bool) { return false; }
static VkResult dx_acquire(uint64_t, uint32_t *) { return VK_ERROR_OUT_OF_DATE_KHR; }
static void dx_hand(uint32_t) {}
#endif

// ---- the sun's depth at the frame's own place (g_sun_pass, above) ------------------------------------------------------------------
static void sun_free()
{
    if (g_sun_fb) vkDestroyFramebuffer(g.dev, g_sun_fb, nullptr);
    if (g_sun_view) vkDestroyImageView(g.dev, g_sun_view, nullptr);
    if (g_sun_img) vkDestroyImage(g.dev, g_sun_img, nullptr);
    if (g_sun_mem) vkFreeMemory(g.dev, g_sun_mem, nullptr);
    if (g_sun_ms_view) vkDestroyImageView(g.dev, g_sun_ms_view, nullptr);
    if (g_sun_ms) vkDestroyImage(g.dev, g_sun_ms, nullptr);
    if (g_sun_ms_mem) vkFreeMemory(g.dev, g_sun_ms_mem, nullptr);
    g_sun_fb = VK_NULL_HANDLE, g_sun_view = VK_NULL_HANDLE, g_sun_img = VK_NULL_HANDLE, g_sun_mem = VK_NULL_HANDLE;
    g_sun_ms_view = VK_NULL_HANDLE, g_sun_ms = VK_NULL_HANDLE, g_sun_ms_mem = VK_NULL_HANDLE;
}

// a W x H depth image of its own memory, in so many samples
static bool sun_image(VkImage &img, VkDeviceMemory &mem, VkImageView &view, VkSampleCountFlagBits samples, VkImageUsageFlags usage)
{
    VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_D32_SFLOAT;
    ii.extent = {(uint32_t)W, (uint32_t)H, 1};
    ii.mipLevels = ii.arrayLayers = 1;
    ii.samples = samples;
    ii.usage = usage;
    if (vkCreateImage(g.dev, &ii, nullptr, &img)) {
        img = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(g.dev, img, &r);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = r.size;
    ai.memoryTypeIndex = mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g.dev, &ai, nullptr, &mem)) {
        mem = VK_NULL_HANDLE;
        return false;
    }
    if (vkBindImageMemory(g.dev, img, mem, 0)) return false;
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = VK_FORMAT_D32_SFLOAT;
    vi.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(g.dev, &vi, nullptr, &view)) {
        view = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

static bool sun_make()
{
    if (g_sun_fb) return true;
    if (!g_sun_pass) return false;
    static int failed;
    if (failed >= 3) return false;
    const bool in_samples = g.samples != VK_SAMPLE_COUNT_1_BIT;
    // (as g.depth: D3D11 makes it typeless; the samples' image is read by D3D11's resolve of sample 0, so sampled too)
    bool ok = sun_image(g_sun_img, g_sun_mem, g_sun_view, VK_SAMPLE_COUNT_1_BIT,
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (ok && in_samples)
        ok = sun_image(g_sun_ms, g_sun_ms_mem, g_sun_ms_view, g.samples, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (ok) {
        const VkImageView views[2] = {in_samples ? g_sun_ms_view : g_sun_view, g_sun_view};
        VkFramebufferCreateInfo fi = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = g_sun_pass;
        fi.attachmentCount = in_samples ? 2 : 1;
        fi.pAttachments = views;
        fi.width = (uint32_t)W;
        fi.height = (uint32_t)H;
        fi.layers = 1;
        ok = !vkCreateFramebuffer(g.dev, &fi, nullptr, &g_sun_fb);
        if (!ok) g_sun_fb = VK_NULL_HANDLE;
    }
    if (!ok) {
        sun_free();
        failed++;
        fprintf(g_hle_log, "native: the sun's own depth: no room for its image; the flare reads the last picture's depth\n");
    }
    return ok;
}

// The frame's last picture is one between (above 60): the depth round the sun as the frame itself has it, drawn into g_sun_img by
// every draw of the picture's that writes depth, at the frame's own matrices and vertices, cut to the rects the game reads. True:
// the rects are to be read from it (copy_depth_rects). Each draw as draw_target's first pass of it draws it at the frame itself
// (a picture at 1): its push constants, its set (pick's, which 0, target 1) and its depth test or none, in the game's order, so
// the depth is the picture's to the bit. The passes after a draw's first write no depth, nor do the soft sprites, the effects or
// the smoke's image.
static bool sun_depth_own(const NativeFrame &frame)
{
    if (!g_between || frame.depth_rects.empty() || !g_sun_pass) return false;
    for (int a = 0; a < 2; a++)
        for (int t = 0; t < 2; t++)
            if (!g_sun_pipe[a][t]) return false;
    if (!sun_make()) return false;
    float ox, sx, sy;
    active_region(frame, ox, sx, sy);
    int bx0 = W, by0 = H, bx1 = 0, by1 = 0;    // the rects' box, as copy_depth_rects places them
    for (const NativeDepthRect &r : frame.depth_rects) {
        const int x0 = std::clamp((int)(ox + r.x * sx), 0, W - 1), y0 = std::clamp((int)(r.y * sy), 0, H - 1);
        const int w = std::clamp((int)std::ceil(r.w * sx), 1, W - x0), h = std::clamp((int)std::ceil(r.h * sy), 1, H - y0);
        bx0 = std::min(bx0, x0), by0 = std::min(by0, y0), bx1 = std::max(bx1, x0 + w), by1 = std::max(by1, y0 + h);
    }
    if (bx1 <= bx0 || by1 <= by0) return false;
    VkClearValue clear[2] = {};
    clear[0].depthStencil.depth = clear[1].depthStencil.depth = 0;     // as the picture's pass clears it
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g_sun_pass;
    rb.framebuffer = g_sun_fb;
    rb.renderArea = {{bx0, by0}, {(uint32_t)(bx1 - bx0), (uint32_t)(by1 - by0)}};
    rb.clearValueCount = 2;
    rb.pClearValues = clear;
    vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    const VkBuffer both[2] = {g.vb, g.vb};
    const VkDeviceSize zeros[2] = {0, 0};
    vkCmdBindVertexBuffers(g.cmd, 0, 2, both, zeros);       // (the second, the place halfway, is not read at 1)
    vkCmdBindIndexBuffer(g.cmd, g.vb, frame.geo_indexed ? 0 : g.draw_idx_off, VK_INDEX_TYPE_UINT32);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 1, 1, &g.light_set, 0, nullptr);
    if (g.bindless) vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 3, 1, &g.array_set, 0, nullptr);
    // pick's (draw_target) for a draw's first pass in the picture, target 1
    static const bool af_old = getenv("HP2_AFOLD") != nullptr, af_flip = getenv("HP2_AFFLIP") != nullptr;
    static const bool card_off = getenv("HP2_NATIVEEXACT") != nullptr || (getenv("HP2_CARDSAMPLE") && atoi(getenv("HP2_CARDSAMPLE")) == 0);
    const bool af_every = af_flip ? (g.frame / 120 & 1) != 0 : !af_old;
    VkDescriptorSet cur_win[kWin] = {};     // the window of textures (g_texwin), as draw_target's win_place fills it
    uint32_t cur_n = 0;
    VkPipeline bound_pipeline = VK_NULL_HANDLE;
    VkDescriptorSet bound_set = VK_NULL_HANDLE;
    float last_view[4] = {-1, -1, -1, -1};
    bool view_empty = false;
    for (const NativeDraw &d : frame.draws) {
        const bool mine = d.target <= 4 || (d.target == 6 && !frame.env_override);     // the picture's pass (draw_target's target 1)
        if (!mine || !d.count || !d.depth_write) continue;
        if (memcmp(d.view, last_view, sizeof last_view)) {
            memcpy(last_view, d.view, sizeof last_view);
            const VkViewport dv = {ox + d.view[0] * sx, d.view[1] * sy, d.view[2] * sx, d.view[3] * sy, 0, 1};
            // the picture's scissor is the view's own (draw_target); here that and the box
            const int x0 = std::max((int)dv.x, bx0), y0 = std::max((int)dv.y, by0);
            const int x1 = std::min((int)dv.x + (int)(uint32_t)dv.width, bx1), y1 = std::min((int)dv.y + (int)(uint32_t)dv.height, by1);
            view_empty = x1 <= x0 || y1 <= y0;
            if (!view_empty) {
                const VkRect2D sc = {{x0, y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}};
                vkCmdSetViewport(g.cmd, 0, 1, &dv);
                vkCmdSetScissor(g.cmd, 0, 1, &sc);
            }
        }
        if (view_empty) continue;
        VkTex *t = d.tex ? (VkTex *)d.tex->vk : nullptr;
        if (d.tex && !t) continue;          // not in the GPU yet: not in the picture either
        if (d.rt == NATIVE_RT_MIRROR && !g.rvm_ready) continue;
        if (d.rt == NATIVE_RT_PREVIOUS && !g.prev_ready) continue;
        VkDescriptorSet set = d.rt == NATIVE_RT_MIRROR ? g.rvm_set : d.rt == NATIVE_RT_PREVIOUS ? g.prev_set : t ? t->set : g.sphere_set;
        const bool textured = d.tex != nullptr || d.rt >= 0;
        // pick, which 0
        int mode = d.rt >= 0 || !d.tex ? 4 | 8 : d.tex_mode;
        if (d.rt == NATIVE_RT_MIRROR && (d.tex_mode & 128)) mode |= 128;
        if (d.q_one) mode |= kTexQOne;
        if (d.tex && d.rt < 0 && (d.tex_upscaled || (g.smooth && (af_every || d.tex_min_linear) && d.snap_x != 0))) mode |= 32;
        const VkTex *st = d.rt < 0 && d.tex ? t : nullptr;
        {
            auto log2_of = [](int n) { int l = 0; while ((1 << l) < n) l++; return (1 << l) == n && l < 16 ? l : -1; };
            const int lw = st ? log2_of(st->w) : -1, lh = st ? log2_of(st->h) : -1;
            if (lw >= 0 && lh >= 0) mode |= 0x1000000 | lw << 16 | lh << 20;
            if (!card_off && textured && st && st->exact_set && (mode & 0x1000000) && !(mode & (32 | 128 | 0x8000))) {
                mode |= 0x2000000;
                set = st->exact_set;
            }
        }
        const uint32_t layer = st && st->page && set && (set == st->set || set == st->exact_set) ? st->layer : 0;
        // pass, which 0, at a picture of 1
        Push p = {};
        p.merged = 0;
        memcpy(p.clip, d.clip, sizeof p.clip);      // (picture_clip at 1: the frame's own, the wheels' too)
        p.scroll[0] = d.scroll_s;
        p.scroll[1] = d.scroll_t;
        p.alpha_test = d.alpha_test ? 1.0f : 0.0f;
        p.blend_alpha = d.blend == NB_OPAQUE ? -2.0f : d.blend == NB_KEEP ? -4.0f : d.blend == NB_DEST || d.blend == NB_LERP_DEST ? -3.0f : d.blend_fix;
        p.textured = textured ? 1.0f : 0.0f;
        p.light = d.light;
        p.flags = d.flags;
        p.pass = 0;
        p.tfx = d.tfx;
        p.lod_l = (float)d.lod_l;
        p.bits16 = 0;
        p.snap[0] = d.snap_x;
        p.snap[1] = d.snap_y;
        p.between = 1.0f;
        p.tex_mode = mode;
        if (g.bindless) {
            p.bits16 |= (int)slot_of(set) << 1;
        } else if (g_texwin && set) {
            uint32_t place = kWin;
            for (uint32_t i = 0; i < cur_n; i++)
                if (cur_win[i] == set) place = i;
            if (place == kWin) {
                if (cur_n >= kWin) cur_n = 0;
                cur_win[cur_n] = set;
                vk_d3d11_cmd_window(g.cmd, cur_n, &cur_win[cur_n], 1);
                place = cur_n++;
            }
            p.bits16 |= (int)(place | layer << 4) << 1;
        }
        VkPipeline pipeline = g_sun_pipe[d.alpha_test ? 1 : 0][d.depth_test ? 1 : 0];
        // the world's objects by the card: a bin's draws (draw_target's), the camera at 1 and the jobs' DrawData of the catalog's set
        const NativeObjBin *bin = d.obj && d.obj - 1 < frame.obj_bins.size() ? &frame.obj_bins[d.obj - 1] : nullptr;
        if (d.obj) {
            if (!g_obj_ok || !g.bindless || !g.cat_set || !bin || bin->out0 == UINT32_MAX || !bin->strips || !frame.geo_indexed || !t || !d.cam ||
                d.cam > frame.cams.size())
                continue;
            obj_data(frame, *bin, d.obj - 1, d, (int)slot_of(set), mode & kTexHi, 1);
            const NativeCam &c = frame.cams[d.cam - 1];
            memcpy(p.clip, c.v, sizeof p.clip);
            if (d.snap_x != 0.0f && c.target >= 1 && c.target <= 2) {      // (cam_clip's shift)
                const float sh = frame.view_shift[c.target];
                if (sh != 0.0f)
                    for (int k = 0; k < 4; k++) p.clip[k * 4] += sh * p.clip[k * 4 + 3];
            }
            p.merged = 1 | 2;
            if (g_obj_lists) {              // (the bin's index lists: the pipeline's PULL twin)
                pipeline = g_sun_pull[d.alpha_test ? 1 : 0][d.depth_test ? 1 : 0];
                if (!pipeline) {
                    g_obj_no_twin++;
                    continue;
                }
                p.merged |= 4 | (int)g_obj_bits << 8;
            }
        }
        if (pipeline != bound_pipeline) vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        if (set != bound_set && !g.bindless && !g_texwin) vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &set, 0, nullptr);
        bound_pipeline = pipeline;
        bound_set = set;
        if (t) t->used = g.frame;
        vkCmdPushConstants(g.cmd, g.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
        if (d.obj) {
            vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 1, 1, &g.cat_set, 0, nullptr);
            if (g_obj_lists) {
                vkCmdBindIndexBuffer(g.cmd, g_obj_idx, 0, VK_INDEX_TYPE_UINT32);
                g_obj_calls++;
                draw_cmds(g.cmd, g_obj_cmd, (VkDeviceSize)bin->part0 * sizeof(MergeCmd), bin->parts, true);
                vkCmdBindIndexBuffer(g.cmd, g.vb, frame.geo_indexed ? 0 : g.draw_idx_off, VK_INDEX_TYPE_UINT32);
            } else {
                obj_draw(g.cmd, bin->out0, bin->cmds, bin->gpu);
            }
            vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 1, 1, &g.light_set, 0, nullptr);
        } else if (d.ranges) {
            const NativeRange *r = frame.ranges.data() + d.first;
            if (frame.geo_indexed)
                for (uint32_t i = 0; i < d.ranges; i++) vkCmdDrawIndexed(g.cmd, r[i].count, 1, r[i].first, 0, 0);
            else
                for (uint32_t i = 0; i < d.ranges; i++) vkCmdDraw(g.cmd, r[i].count, 1, r[i].first, 0);
        } else if (d.indexed) {
            vkCmdDrawIndexed(g.cmd, d.count, 1, d.first, 0, 0);
        } else {
            vkCmdDraw(g.cmd, d.count, 1, g.draw_dyn_first + d.first, 0);
        }
    }
    end_pass(g.cmd);                        // (TRANSFER_SRC: the pass's final layout; sample 0 resolved into it with samples)
    return true;
}

// the frame's rects of the depth buffer, for the next frame's FetchVRAM
static void copy_depth_rects(const NativeFrame &frame)
{
    g.depth_rects = frame.depth_rects;
    g.depth_places.clear();
    if (frame.depth_rects.empty()) return;
    const bool own = sun_depth_own(frame);  // the frame's own depth round the sun where this picture is one between
    const VkImage from = own ? g_sun_img : g.depth;
    if (!own) depth_barrier(VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    float ox, sx, sy;
    active_region(frame, ox, sx, sy);
    g.depth_ox = ox, g.depth_sx = sx;
    VkDeviceSize place = 0;
    for (const NativeDepthRect &r : frame.depth_rects) {
        int x0 = std::clamp((int)(ox + r.x * sx), 0, W - 1), y0 = std::clamp((int)(r.y * sy), 0, H - 1);
        int w = std::clamp((int)std::ceil(r.w * sx), 1, W - x0), h = std::clamp((int)std::ceil(r.h * sy), 1, H - y0);
        VkDeviceSize bytes = (VkDeviceSize)w * h * 4;
        if (place + bytes > g.depth_cap) break;
        VkBufferImageCopy c = {};
        c.bufferOffset = place;
        c.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
        c.imageOffset = {x0, y0, 0};
        c.imageExtent = {(uint32_t)w, (uint32_t)h, 1};
        vkCmdCopyImageToBuffer(g.cmd, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.depth_rb, 1, &c);
        g.depth_places.push_back(place);
        place += bytes;
    }
    g.depth_bytes = place;
    g.depth_new = true;
    if (!own) depth_barrier(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
}

// The frame in two parts (2026-11-26): what is recorded so far, the scene and the copy of its depth rects, goes to the GPU now on a
// fence of its own, and the rest (SMAA, the grading, the window) is recorded into the other command buffer and goes at the end as
// before. The game's thread wants those rects in StuffSun (native.cpp, depth_settle) and no longer waits for the last passes, nor
// for this thread to record them. The two parts are one queue's, in order: the frame's own fence, at the end, is past both. The
// depth is final here: nothing after the copy draws into it. HP2_DEPTHEARLY=0: all of the frame at the end, as it was.
// The working build (2026-12-02, the user's "давай многоядерность"; his log of 21:04: at 49 frames a second the card was busy 17.9
// ms a frame of 20.4, the cores idle): the frame's start, the uploads, the shadow map, the reflections and the sphere map, goes to
// the card at once, and the card draws it while this thread writes the scene, instead of waiting for all of that to be written.
// Everything the host writes for those passes is written by then (the vertices, the lights, the textures, the palettes, the fold);
// what is written after it is for the later passes, in other parts of the buffers. The barriers hold across the submits of one
// queue, and the frame's fence covers them all, so the three buffers are free again at the next frame. HP2_KICK=0: one submit as before.
static void kick_early(const VkCommandBufferBeginInfo &bi)
{
    static const bool off = getenv("HP2_KICK") && atoi(getenv("HP2_KICK")) == 0;
    if (off || !g.cmd_c) return;
    part_mark(GP_FEED);                     // (the card idle from here till the next buffer, written meanwhile, comes)
    pull_seal();                            // (S2: the point's list, before its pass is sent; and a point in the next)
    deep_cb_end();
    vkEndCommandBuffer(g.cmd);
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &g.cmd;
    const VkResult sent = vkQueueSubmit(g.queue, 1, &si, VK_NULL_HANDLE);
    std::swap(g.cmd, g.cmd_c);
    vkResetCommandBuffer(g.cmd, 0);
    vkBeginCommandBuffer(g.cmd, &bi);
    deep_cb_begin("the scene and its effects");
    part_mark(GP_DRAWS);                    // (the scene's own part from here, its S2 point too)
    pull_point();
    static int told;
    if (sent != VK_SUCCESS && told++ < 5) fprintf(g_hle_log, "native: the frame's start could not be sent early (%d)\n", (int)sent);
    if (sent == VK_ERROR_DEVICE_LOST) crumb_told(), g_pass_lost = true;
}

static void depth_send_early(const NativeFrame &frame, const VkCommandBufferBeginInfo &bi)
{
    static const bool off = getenv("HP2_DEPTHEARLY") && atoi(getenv("HP2_DEPTHEARLY")) == 0;
    if (off || !g.cmd_b || !g.depth_fence) return;
    VkMemoryBarrier b = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};     // the copies, for the host to read
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
    part_mark(GP_FEED);                     // (as kick_early: till draw_frame's next mark, GP_SMAA, in the next buffer)
    pull_seal();                            // (S2, as kick_early)
    deep_cb_end();
    vkEndCommandBuffer(g.cmd);
    vkResetFences(g.dev, 1, &g.depth_fence);
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &g.cmd;
    const VkResult sent = vkQueueSubmit(g.queue, 1, &si, g.depth_fence);
    std::swap(g.cmd, g.cmd_b);
    vkResetCommandBuffer(g.cmd, 0);
    vkBeginCommandBuffer(g.cmd, &bi);
    deep_cb_begin("after the scene's depth sent: the effects left, SMAA, the post");
    pull_point();
    if (sent != VK_SUCCESS) return;         // (the frame's own submit says what the device said)
    g.depth_early = true;
    native_depth_sent(frame.handed);
}

// The picture sent before the window's image is waited for (2026-12-12, HP2_SENDFIRST=0 off). The waited acquire of 00:36 waits with
// all of the frame written and none of it sent: on the user's UHD 630 (his run of 00:47) the card sat idle 2.1-2.9 ms a frame
// waiting for this thread ("the card idle waiting for this thread's commands", 0.0-0.3 before it). So the picture's work goes to the
// card here, and only the window's own part (the picture into the window's image, the counter, the message) is written after the
// image is had, in a buffer of its own (cmd_d), sent with the frame's fence as before. The time from here till the window's part
// reaches the card is the card waiting for the window's image (the screen's pace with VSync): GP_SCREEN, not the frame's work.
// Called only where the acquire waits (ns > 0).
static void send_first(const VkCommandBufferBeginInfo &bi)
{
    static const bool off = getenv("HP2_SENDFIRST") && atoi(getenv("HP2_SENDFIRST")) == 0;
    static bool said;
    if (!said) {
        said = true;
        fprintf(g_hle_log, "native: the picture sent before the window's image is waited for (2026-12-12): %s\n",
                off ? "off (HP2_SENDFIRST=0)" : !g.cmd_d ? "off (no buffer for it)" : "on (HP2_SENDFIRST=0 off)");
    }
    if (off || !g.cmd_d) return;
    part_mark(GP_SCREEN);                   // (the card waiting from here till the window's part comes)
    pull_seal();                            // (S2: the last point's list; nothing after it is pulled)
    deep_cb_end();
    vkEndCommandBuffer(g.cmd);
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &g.cmd;
    const VkResult sent = vkQueueSubmit(g.queue, 1, &si, VK_NULL_HANDLE);
    std::swap(g.cmd, g.cmd_d);
    vkResetCommandBuffer(g.cmd, 0);
    vkBeginCommandBuffer(g.cmd, &bi);
    deep_cb_begin("the window's part");
    part_mark(GP_WINDOW);
    static int told;
    if (sent != VK_SUCCESS && told++ < 5) fprintf(g_hle_log, "native: the picture could not be sent before the window's image (%d)\n", (int)sent);
}

// The last frame's rects kept apart, for a game's thread that does not wait for the renderer (native.cpp's queue of one): taken on
// the renderer's thread once the card is done with that frame (draw_frame, after its wait for the fence), read under the mutex.
static std::mutex g_depth_kept_mutex;
static struct {
    std::vector<NativeDepthRect> rects;
    std::vector<VkDeviceSize> places;
    std::vector<char> bytes;
    float ox = 0, sx = 0;
    int w = 0, h = 0;                       // the picture's size they were taken at
} g_depth_kept;
// (of g's set, or of the other's, Slot: by the depth's own thread since 2026-12-11, below draw_frame's sets)
template <typename S> static void depth_keep_of(S &s, int w, int h)
{
    if (!s.depth_new) return;
    s.depth_new = false;
    std::lock_guard<std::mutex> hold(g_depth_kept_mutex);
    g_depth_kept.rects.clear();
    g_depth_kept.places.clear();
    if (!s.depth_rb_map || s.depth_bytes > s.depth_cap) return;
    g_depth_kept.rects = s.depth_rects;
    g_depth_kept.places = s.depth_places;
    g_depth_kept.bytes.assign((const char *)s.depth_rb_map, (const char *)s.depth_rb_map + s.depth_bytes);
    g_depth_kept.ox = s.depth_ox, g_depth_kept.sx = s.depth_sx;
    g_depth_kept.w = w, g_depth_kept.h = h;
}
static void depth_keep()
{
    depth_keep_of(g, W, H);
}

static void depth_words(const NativeDepthRect &r, uint32_t *out, const float *depth, float ox, float sx, int pw, int ph)
{
    const float sy = ph / 448.0f;
    int x0 = std::clamp((int)(ox + r.x * sx), 0, pw - 1), y0 = std::clamp((int)(r.y * sy), 0, ph - 1);
    int w = std::clamp((int)std::ceil(r.w * sx), 1, pw - x0), h = std::clamp((int)std::ceil(r.h * sy), 1, ph - y0);
    for (int y = 0; y < r.h; y++)
        for (int x = 0; x < r.w; x++) {
            int px = std::clamp((int)(ox + (r.x + x + 0.5f) * sx) - x0, 0, w - 1), py = std::clamp((int)((r.y + y + 0.5f) * sy) - y0, 0, h - 1);
            out[(size_t)y * r.w + x] = (uint32_t)(depth[(size_t)py * w + px] * 16777216.0f);
        }
}

bool native_vk_depth(const NativeDepthRect &r, uint32_t *out, bool idle)
{
    if (!g.ready) return false;
    if (!idle) {
        // The renderer may be at work: what it kept. The rect asked for is the last frame's, and what is kept may be the frame
        // before that one's, with the rect a little elsewhere: the same rect by its size then (the sun's, a frame earlier).
        std::lock_guard<std::mutex> hold(g_depth_kept_mutex);
        int at = -1;
        for (size_t i = 0; i < g_depth_kept.rects.size() && i < g_depth_kept.places.size() && at < 0; i++) {
            const NativeDepthRect &have = g_depth_kept.rects[i];
            if (have.x == r.x && have.y == r.y && have.w == r.w && have.h == r.h) at = (int)i;
        }
        for (size_t i = 0; i < g_depth_kept.rects.size() && i < g_depth_kept.places.size() && at < 0; i++)
            if (g_depth_kept.rects[i].w == r.w && g_depth_kept.rects[i].h == r.h) at = (int)i;
        if (at < 0) return false;
        const NativeDepthRect &have = g_depth_kept.rects[(size_t)at];
        // (the copy is as long as the rects' places say: depth_keep took all of them)
        depth_words(have, out, (const float *)(g_depth_kept.bytes.data() + g_depth_kept.places[(size_t)at]), g_depth_kept.ox, g_depth_kept.sx,
                    g_depth_kept.w, g_depth_kept.h);
        return true;
    }
    for (size_t i = 0; i < g.depth_rects.size() && i < g.depth_places.size(); i++) {
        const NativeDepthRect &have = g.depth_rects[i];
        if (have.x != r.x || have.y != r.y || have.w != r.w || have.h != r.h) continue;
        // (the renderer's thread may be recording the frame's last passes now: the rects and their fence are the frame's first part's)
        vkWaitForFences(g.dev, 1, g.depth_early ? &g.depth_fence : &g.fence, VK_TRUE, UINT64_MAX);
        depth_words(r, out, (const float *)((const char *)g.depth_rb_map + g.depth_places[i]), g.depth_ox, g.depth_sx, W, H);
        return true;
    }
    return false;
}

// the picture so far into the scene image, with its levels down
// levels false: the first level alone, for a pass that reads no other (the others keep what an earlier copy left in them, and
// their layout: so only once a whole copy has been made)
static void copy_scene(bool levels)
{
    g_graph_copy++;
    all_barrier();
    VkImageBlit bl = {};
    bl.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    bl.srcOffsets[1] = {W, H, 1};
    bl.dstSubresource = bl.srcSubresource;
    bl.dstOffsets[1] = {W, H, 1};
    if (!levels && g_post_merge && g.scene_ready) {
        image_barrier(g.scene, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        vkCmdBlitImage(g.cmd, g.color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.scene, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_NEAREST);
        image_barrier(g.scene, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        copy_count(2.0 * W * H);
        return;
    }
    image_barrier(g.scene, 0, g.scene_levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    vkCmdBlitImage(g.cmd, g.color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.scene, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_NEAREST);
    int mw = W, mh = H;
    double px = 2.0 * W * H;               // (the pixels read and written: the line "inside the parts")
    for (int l = 1; l < g.scene_levels; l++) {
        image_barrier(g.scene, l - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        bl.srcSubresource.mipLevel = l - 1;
        bl.srcOffsets[1] = {mw, mh, 1};
        mw = std::max(mw / 2, 1);
        mh = std::max(mh / 2, 1);
        bl.dstSubresource.mipLevel = l;
        bl.dstOffsets[1] = {mw, mh, 1};
        px += (double)bl.srcOffsets[1].x * bl.srcOffsets[1].y + (double)mw * mh;
        vkCmdBlitImage(g.cmd, g.scene, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.scene, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
        image_barrier(g.scene, l - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                      VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    }
    image_barrier(g.scene, g.scene_levels - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    copy_count(px);
    g.scene_ready = true;
}

// Stage D (2.): the levels 1 to `top` of the copy, the first straight from the picture; the first level and those past `top` are not
// written (in the layout the sets say all the same)
static void copy_scene_low(int top)
{
    g_graph_copy++;
    all_barrier();
    image_barrier(g.scene, 0, g.scene_levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkImageBlit bl = {};
    bl.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    bl.srcOffsets[1] = {W, H, 1};
    int mw = std::max(W / 2, 1), mh = std::max(H / 2, 1);
    double px = (double)W * H + (double)mw * mh;     // (as copy_scene)
    bl.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1};
    bl.dstOffsets[1] = {mw, mh, 1};
    vkCmdBlitImage(g.cmd, g.color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.scene, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
    for (int l = 2; l <= top; l++) {
        image_barrier(g.scene, l - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        bl.srcSubresource.mipLevel = l - 1;
        bl.srcOffsets[1] = {mw, mh, 1};
        mw = std::max(mw / 2, 1);
        mh = std::max(mh / 2, 1);
        bl.dstSubresource.mipLevel = l;
        bl.dstOffsets[1] = {mw, mh, 1};
        px += (double)bl.srcOffsets[1].x * bl.srcOffsets[1].y + (double)mw * mh;
        vkCmdBlitImage(g.cmd, g.scene, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.scene, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
        image_barrier(g.scene, l - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                      VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    }
    image_barrier(g.scene, top, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    image_barrier(g.scene, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, VK_ACCESS_SHADER_READ_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    if (top + 1 < g.scene_levels)
        image_barrier(g.scene, (uint32_t)top + 1, (uint32_t)(g.scene_levels - top - 1), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    copy_count(px);
    g.scene_ready = true;
}
// the top level the depth of field reads, for copy_scene_low; 0: the whole copy, as before
static int dof_copy_top(const NativeFrame &frame, const NativeFx &f)
{
    if (!g_dof_levels || g_d3d11 || f.kind != FX_DOF || g.scene_levels < 3) return 0;
    float ox, sx, sy;
    active_region(frame, ox, sx, sy);
    const float lod = std::max(std::log2(sy), 0.0f);    // as draw_fx gives it to native_post.frag (p.lod)
    if (lod < 1.0f) return 0;               // it reads the first level too
    return std::min((int)lod + 1, g.scene_levels - 1);
}

// Particles: High, the soft sprites: the picture's depth as it is now, for the sprites to read (between two of the picture's passes)
static void copy_depth_soft()
{
    // the copy's own changes of layout, each waiting for what wrote it last and holding back what reads or writes it next
    const auto copy_layout = [](VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst) {
        VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = src;
        b.dstAccessMask = dst;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = g.depth_copy;
        b.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    };
    pass_barrier();
    depth_barrier(VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    // (the last picture's sprites read the copy: this waits for them, and the old contents go)
    copy_layout(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy c = {};
    c.srcSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
    c.dstSubresource = c.srcSubresource;
    c.extent = {(uint32_t)W, (uint32_t)H, 1};
    vkCmdCopyImage(g.cmd, g.depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.depth_copy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    g_graph_depth++;
    copy_layout(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    depth_barrier(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    pass_barrier();
}

// Ambient Occlusion's world (FX_AO_WORLD, ПОРА111): the view's depth before its first car is drawn, into depth_world, the view's
// rectangle only (on a split screen the other view's part stays as its own copy made it)
static void copy_depth_world(const NativeFrame &frame, const NativeFx &f)
{
    float ox, sx, sy;
    active_region(frame, ox, sx, sy);
    const int32_t x0 = std::max((int32_t)(ox + f.rect[0] * sx), 0), y0 = std::max((int32_t)(f.rect[1] * sy), 0);
    const int32_t x1 = std::min((int32_t)(ox + (f.rect[0] + f.rect[2]) * sx + 0.999f), W);
    const int32_t y1 = std::min((int32_t)((f.rect[1] + f.rect[3]) * sy + 0.999f), H);
    if (x1 <= x0 || y1 <= y0) return;
    const auto world_layout = [](VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst) {
        VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = src;
        b.dstAccessMask = dst;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = g.depth_world;
        b.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    };
    pass_barrier();
    depth_barrier(VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    world_layout(g.world_ready ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                 VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy c = {};
    c.srcSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
    c.dstSubresource = c.srcSubresource;
    c.srcOffset = c.dstOffset = {x0, y0, 0};
    c.extent = {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0), 1};
    vkCmdCopyImage(g.cmd, g.depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.depth_world, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    g_graph_depth++;
    world_layout(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    g.world_ready = true;
    depth_barrier(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    pass_barrier();
}

// Shadows with multisampling: a view's shadows over the picture's samples, between two of the picture's passes
static void draw_shadows_samples(const NativeFrame &frame, const NativeFx &f)
{
    pass_barrier();
    depth_image_barrier(g.depth_ms, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g.ms_read_pass;
    rb.framebuffer = g.ms_read_fb;
    rb.renderArea.extent = {(uint32_t)W, (uint32_t)H};
    vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    draw_shadows(frame, f.target, false, true);
    end_pass(g.cmd);
    pass_barrier();
    depth_image_barrier(g.depth_ms, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
}

// Bloom (Options > Graphics > Advanced; the user, 2026-12-04: NFS ProStreet's, one to one): at the end of a view's 3D, before
// the 2D over it (native.cpp, bloom_end), as ProStreet's visual treatment comes before its HUD. Its chain (FUN_004b0630): the
// picture's copy (draw_fx) into the half image (DownScaleForBloom), then TwoPassBlur across into a quarter, down into the other,
// across back; the picture then made from its copy and that last image (visualtreatment.fx), over the view alone.
struct BloomPush {
    float src[2];                           // 1 / the size of the image read
    float dst[2];                           // 1 / the size of the image written
    int32_t mode;                           // 0 DownScaleForBloom, 1 across, 2 down, 3 onto the picture (4 with HDR, 5 HDR alone) (native_bloom.frag)
    float scale;                            // cfBloomScale
    float peak, knee;                       // HDR's scene: the display's peak over SDR's white; where Expanded starts (Hookshot's 0.6)
    float split;                            // HDR's scene: SDR left of this texel (HP2_HDRCOMPARE: the picture's middle)
    float sky;                              // HDR's scene: the top of Expanded, over SDR's white (the peak if lower)
};
static void bloom_step(int dst, int read, int mode, float sw, float sh, float scale)
{
    VkClearValue none = {};
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g.bloom_pass;
    rb.framebuffer = g.bloom_fb[dst];
    rb.renderArea.extent = {(uint32_t)g.bloom_w[dst], (uint32_t)g.bloom_h[dst]};
    rb.clearValueCount = 1;
    rb.pClearValues = &none;
    vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport vp = {0, 0, (float)g.bloom_w[dst], (float)g.bloom_h[dst], 0, 1};
    const VkRect2D sc = {{0, 0}, {(uint32_t)g.bloom_w[dst], (uint32_t)g.bloom_h[dst]}};
    vkCmdSetViewport(g.cmd, 0, 1, &vp);
    vkCmdSetScissor(g.cmd, 0, 1, &sc);
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.bloom_pipeline);
    const VkDescriptorSet sets[2] = {g.post_set, g.bloom_set[read]};      // (mode 0 reads the picture; set 1 is one not written)
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.bloom_layout, 0, 2, sets, 0, nullptr);
    BloomPush p = {};
    p.src[0] = 1.0f / sw, p.src[1] = 1.0f / sh;
    p.dst[0] = 1.0f / (float)g.bloom_w[dst], p.dst[1] = 1.0f / (float)g.bloom_h[dst];
    p.mode = mode;
    p.scale = scale;
    vkCmdPushConstants(g.cmd, g.bloom_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
    vkCmdDraw(g.cmd, 3, 1, 0, 0);
    end_pass(g.cmd);
    pass_barrier();
}
static void draw_bloom(const NativeFrame &frame, const NativeFx &f)
{
    if (!g.bloom_ok) return;
    if (!g.bloom_fresh) {                   // never written yet: in the layout their sets say before any pass binds them
        for (int i = 0; i < 3; i++)
            image_barrier(g.bloom_img[i], 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, VK_ACCESS_SHADER_READ_BIT,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        g.bloom_fresh = true;
    }
    const float scale = (float)g_cfg.bloom_strength * 0.01f;
    // (HDR with Bloom off: its last pass alone, HDR's scene on the view, mode 5)
    static const char *bloom_env = getenv("HP2_BLOOM");
    const bool bloom = bloom_env ? atoi(bloom_env) != 0 : g_cfg.bloom != 0;
    if (!bloom && !hdr_scene_on()) return;     // (queued for HDR a frame before the display left it)
    if (bloom) {
        bloom_step(0, 2, 0, (float)W, (float)H, scale);                                // DownScaleForBloom: the picture's texels
        bloom_step(1, 0, 1, (float)g.bloom_w[0], (float)g.bloom_h[0], scale);          // TwoPassBlur: across, half -> quarter
        bloom_step(2, 1, 2, (float)g.bloom_w[1], (float)g.bloom_h[1], scale);          // down
        bloom_step(1, 2, 1, (float)g.bloom_w[2], (float)g.bloom_h[2], scale);          // across again: the bloom
    }
    float ox, sx, sy;
    active_region(frame, ox, sx, sy);
    const int32_t x0 = std::max((int32_t)(ox + f.rect[0] * sx), 0), y0 = std::max((int32_t)(f.rect[1] * sy), 0);
    const int32_t x1 = std::min((int32_t)(ox + (f.rect[0] + f.rect[2]) * sx + 0.5f), W), y1 = std::min((int32_t)((f.rect[1] + f.rect[3]) * sy + 0.5f), H);
    if (x1 <= x0 || y1 <= y0) return;
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g.post_pass;
    rb.framebuffer = g.post_fb;
    rb.renderArea.extent = {(uint32_t)W, (uint32_t)H};
    vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport whole = {0, 0, (float)W, (float)H, 0, 1};
    const VkRect2D view = {{x0, y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}};
    vkCmdSetViewport(g.cmd, 0, 1, &whole);
    vkCmdSetScissor(g.cmd, 0, 1, &view);
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.bloom_mix_pipeline);
    const VkDescriptorSet sets[2] = {g.post_set, g.bloom_set[1]};
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.bloom_layout, 0, 2, sets, 0, nullptr);
    BloomPush p = {};
    p.src[0] = 1.0f / (float)g.bloom_w[1], p.src[1] = 1.0f / (float)g.bloom_h[1];
    p.dst[0] = 1.0f / (float)W, p.dst[1] = 1.0f / (float)H;
    const bool hdr = hdr_scene_on();
    p.split = hdr_compare() ? (float)W * 0.5f : 0.0f;
    p.mode = hdr ? (bloom ? 4 : 5) : 3;      // HDR: then HDR's scene, Hookshot's Expanded held low (native_bloom.frag)
    p.peak = hdr_peak() / hdr_white();
    p.knee = 0.6f;
    p.sky = 2.25f;                          // (the user, 2026-12-11: the sun's glow and the sky no brighter than this)
    p.scale = scale;
    vkCmdPushConstants(g.cmd, g.bloom_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
    vkCmdDraw(g.cmd, 3, 1, 0, 0);
    end_pass(g.cmd);
    pass_barrier();
}

// The depth of field at the picture's size (2026-12-16, the user's «DoF на полном разрешении сделай только на Maximum пресете
// детализации - хочу сравнить сам есть ли разница или нет»): with Options' Detail at Maximum the port's blur (native_post.frag's mode
// 3: a Gaussian of sigma 1.41 GS pixels, by the depth's amounts) is made from the picture's own first level, not from its level of a GS
// pixel a texel (about 800 x 450 at 1080 lines): across into an image of its own (mode 6, every pixel of the view), then down onto the
// picture by the depth's amounts (mode 7). Detail at Original keeps it as it was; so does Direct3D 11 (none of its own image there).
// HP2_DOFFULL=0: never.
static bool dof_full_now(const NativeFx &f)
{
    static const bool off = getenv("HP2_DOFFULL") && atoi(getenv("HP2_DOFFULL")) == 0;
    static const bool other = getenv("HP2_NATIVEEXACT") != nullptr || getenv("HP2_DOFSPLIT") != nullptr;     // the GS's half buffer, or both
    return f.kind == FX_DOF && !off && !other && g_cfg.max_detail && g.dof_set && g.dof_read_set && g.dof_fb;
}
static unsigned g_dof_full;                 // pictures with it, for the log's line
// across: the scene's copy's first level into dof_img, in the view only (the pass down reads in it alone)
// D1 (2026-12-17, the user's «Да, всё вместе»): the across pass went over every pixel of the view (13 reads each), while the pass down
// leaves the pixels the depth keeps sharp as they are. First a pass at an eighth each way marks the 8 x 8 tiles with a pixel the depth
// blurs (mode 8: the down pass's own amount, a > 0); the across pass then works only where a tile within the down pass's reach (and
// its bilinear row, 2 more) in its column is marked. Every row the down pass reads with a weight is made as before: the same picture.
// HP2_DOFMASK=0: every pixel, as before.
// T1 (2026-12-17): the across pass reads the picture itself, so the whole copy of it before (copy_scene, 0.8 ms at 1920x1080 on the
// UHD 630) is left out: g.color goes to SHADER_READ_ONLY for the pass and back to TRANSFER_SRC, its resting layout between passes.
// The same texels by the same sampler: the same picture. HP2_DOFDIRECT=0: the copy as before (and D1's mask, which reads it, off).
static bool dof_direct_on() { static const bool off = getenv("HP2_DOFDIRECT") && atoi(getenv("HP2_DOFDIRECT")) == 0; return !off && g.dof_color_set; }
static bool dof_mask_on() { static const bool off = getenv("HP2_DOFMASK") && atoi(getenv("HP2_DOFMASK")) == 0; return !off && dof_direct_on() && g.dof_mask_set && g.dof_mask_fb; }
static void dof_across(const NativeFrame &frame, const NativeFx &f, int row)
{
    float ox, sx, sy;
    active_region(frame, ox, sx, sy);
    const VkViewport vp = {ox + f.rect[0] * sx, f.rect[1] * sy, f.rect[2] * sx, f.rect[3] * sy, 0, 1};
    const VkRect2D sc = {{(int32_t)vp.x, (int32_t)vp.y}, {(uint32_t)vp.width, (uint32_t)vp.height}};
    const bool masked = dof_mask_on();
    if (masked) {
        image_barrier(g.dof_mask, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0,
                      VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
        VkRenderPassBeginInfo mb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        mb.renderPass = g.post_pass;
        mb.framebuffer = g.dof_mask_fb;
        mb.renderArea.extent = {(uint32_t)g.dof_mw, (uint32_t)g.dof_mh};
        vkCmdBeginRenderPass(g.cmd, &mb, VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport mv = {0, 0, (float)g.dof_mw, (float)g.dof_mh, 0, 1};
        const int32_t tx0 = std::max((int32_t)vp.x, 0) / 8, ty0 = std::max((int32_t)vp.y, 0) / 8;
        const int32_t tx1 = std::min(((int32_t)(vp.x + vp.width) + 7) / 8, g.dof_mw), ty1 = std::min(((int32_t)(vp.y + vp.height) + 7) / 8, g.dof_mh);
        const VkRect2D ms = {{tx0, ty0}, {(uint32_t)std::max(tx1 - tx0, 1), (uint32_t)std::max(ty1 - ty0, 1)}};
        vkCmdSetViewport(g.cmd, 0, 1, &mv);
        vkCmdSetScissor(g.cmd, 0, 1, &ms);
        PostPush m = {};
        m.mode = 8;
        m.row = row;
        m.size[0] = (float)W, m.size[1] = (float)H;
        m.rect[0] = vp.x, m.rect[1] = vp.y, m.rect[2] = vp.x + vp.width, m.rect[3] = vp.y + vp.height;
        vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.post_pipeline[2]);
        vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.post_layout, 0, 1, &g.dof_read_set, 0, nullptr);
        vkCmdPushConstants(g.cmd, g.post_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof m, &m);
        vkCmdDraw(g.cmd, 3, 1, 0, 0);
        end_pass(g.cmd);
        image_barrier(g.dof_mask, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    }
    // T1: the picture itself read by the pass, its writes done (the scene's pass, the effects before)
    const bool direct = dof_direct_on();
    if (direct)
        image_barrier(g.color, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    // what the picture before read of it, done (its layout as the pass begins it)
    image_barrier(g.dof_img, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0,
                  VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g.post_pass;
    rb.framebuffer = g.dof_fb;
    rb.renderArea.extent = {(uint32_t)W, (uint32_t)H};
    vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport whole = {0, 0, (float)W, (float)H, 0, 1};
    vkCmdSetViewport(g.cmd, 0, 1, &whole);
    vkCmdSetScissor(g.cmd, 0, 1, &sc);
    PostPush p = {};
    p.mode = masked ? 6 | 64 : 6;
    p.size[0] = (float)W;
    p.size[1] = (float)H;
    p.lod = 0.0f;
    p.scale[0] = sx;
    p.scale[1] = sy;
    p.origin[0] = ox;
    p.rect[0] = vp.x;
    p.rect[1] = vp.y;
    p.rect[2] = vp.x + vp.width;
    p.rect[3] = vp.y + vp.height;
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.post_pipeline[2]);       // (written as it is: no blend)
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.post_layout, 0, 1,
                            masked ? &g.dof_mask_set : direct ? &g.dof_color_set : &g.dof_read_set, 0, nullptr);
    vkCmdPushConstants(g.cmd, g.post_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
    vkCmdDraw(g.cmd, 3, 1, 0, 0);
    end_pass(g.cmd);
    image_barrier(g.dof_img, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    if (direct)                             // (T1: back to its resting layout; the pass down writes it next)
        image_barrier(g.color, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0,
                      VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT,
                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT);
    if (!g_dof_full++) fprintf(g_hle_log, "native: the depth of field at the picture's size: first picture (sigma %.2f x %.2f pixels)\n", 1.41421f * sx, 1.41421f * sy);
}

// the render pass of the picture is over: lay this on it
static void draw_fx(const NativeFrame &frame, const NativeFx &f, int row)
{
    static bool said;
    if (!said) {
        said = true;
        fprintf(g_hle_log, "native: stage D (2026-12-15), the effects after the scene: %s; %s; %s\n",
                g_fx_skip ? "the fog and the depth of field skip the pixels they leave as they are (HP2_FXSKIP=0 off)"
                          : "the fog and the depth of field over every pixel of the view (HP2_FXSKIP=0)",
                g_d3d11        ? "the depth of field's copy of the picture whole (Direct3D 11)"
                : g_dof_levels ? "the depth of field's copy of the picture only the levels it reads, where it reads none of the first (HP2_DOFLEVELS=0 off)"
                               : "the depth of field's copy of the picture whole (HP2_DOFLEVELS=0)",
                g_fx_chain ? "effects one after another at a draw in one stop of the scene's pass (HP2_FXCHAIN=0 off)"
                           : "each effect a stop of the scene's pass of its own (HP2_FXCHAIN=0)");
    }
    if (f.kind == FX_BLOOM) {
        part_mark(GP_FX_COPY);
        copy_scene(false);                  // Bloom reads the first level alone
        g_fxd_whole++;
        part_mark(part_of_fx(f.kind));
    } else if (f.kind != FX_FOG && f.kind != FX_SHADOW && f.kind != FX_AO) {
        part_mark(GP_FX_COPY);
        if (dof_full_now(f)) {
            if (!dof_direct_on()) copy_scene(false), g_fxd_whole++;       // the first level alone (dof_across reads it); T1: none
        }
        else if (const int top = dof_copy_top(frame, f)) copy_scene_low(top), g_fxd_low++;      // (stage D, 2.)
        else copy_scene(), g_fxd_whole++;
        part_mark(part_of_fx(f.kind));
    } else {
        pass_barrier();
        // the fog does not read the scene image, but its pipeline has it bound: it must not be in no layout at all
        if (!g.scene_ready) {
            image_barrier(g.scene, 0, g.scene_levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkClearColorValue black = {};
            VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)g.scene_levels, 0, 1};
            vkCmdClearColorImage(g.cmd, g.scene, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
            image_barrier(g.scene, 0, g.scene_levels, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
            g.scene_ready = true;
        }
    }
    if (!g_fxd_in) depth_barrier(VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);     // (3.)
    if (f.kind == FX_BLOOM) {
        draw_bloom(frame, f);
        if (!g_fxd_keep) depth_barrier(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        return;
    }
    // Ambient Occlusion: first into its own image, at every second pixel of the view
    ShadowPush ao = {};
    VkViewport ao_vp = {};
    if (f.kind == FX_AO) {
        float ox, sx, sy;
        active_region(frame, ox, sx, sy);
        ao_vp = {ox + f.rect[0] * sx, f.rect[1] * sy, f.rect[2] * sx, f.rect[3] * sy, 0, 1};
        memcpy(ao.to, f.m, sizeof ao.to);
        ao.view[0] = ao_vp.x, ao.view[1] = ao_vp.y, ao.view[2] = ao_vp.width, ao.view[3] = ao_vp.height;
        // it reaches 7 m (the user, 2026-11-25, after 0.8, 1.5 and 3 m were all "no wow"; Off / Low / High for a day, On / Off again)
        ao.rect[0] = 7.0f;                  // the reach in metres
        ao.rect[1] = (float)g_cfg.ao_strength * 0.01f;      // the strength
        ao.rect[2] = 2.0f;                  // the image is half the picture each way
        ao.mode = f.world && g.world_ready ? 1.0f : 0.0f;   // 1: the view's world depth is in depth_world (FX_AO_WORLD)
        ao.texel = g_shadow_debug ? 1.0f : 0.0f;          // HP2_SHADOWDEBUG: native_ao_apply.frag lays it on blue
        if (!g.world_ready) {               // never copied into: bound all the same, so in the layout the set says, with nothing in it
            VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = g.depth_world;
            b.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            g.world_ready = true;
        }
        // the depth pyramid its far taps read (aopyr_make), the world's layer when this view goes by it
        const bool pyr = g_aopyr_on && g_aopyr_ao && g_aopyr_pipe;
        if (pyr) aopyr_build(ao.mode > 0.5f);
        VkClearValue none = {};
        VkRenderPassBeginInfo ab = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        ab.renderPass = g.ao_pass;
        ab.framebuffer = g.ao_fb;
        ab.renderArea.extent = {(uint32_t)g.ao_w, (uint32_t)g.ao_h};
        ab.clearValueCount = 1;
        ab.pClearValues = &none;
        vkCmdBeginRenderPass(g.cmd, &ab, VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport hv = {ao_vp.x * 0.5f, ao_vp.y * 0.5f, ao_vp.width * 0.5f, ao_vp.height * 0.5f, 0, 1};
        const int32_t hx0 = std::max((int32_t)hv.x, 0), hy0 = std::max((int32_t)hv.y, 0);
        const int32_t hx1 = std::min((int32_t)(hv.x + hv.width + 0.999f), g.ao_w), hy1 = std::min((int32_t)(hv.y + hv.height + 0.999f), g.ao_h);
        if (hv.width >= 1 && hv.height >= 1 && hx1 > hx0 && hy1 > hy0) {
            const VkRect2D hs = {{hx0, hy0}, {(uint32_t)(hx1 - hx0), (uint32_t)(hy1 - hy0)}};
            vkCmdSetViewport(g.cmd, 0, 1, &hv);
            vkCmdSetScissor(g.cmd, 0, 1, &hs);
            const VkDescriptorSet with_world[2] = {g.post_set, g.ao_world_set};
            vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pyr ? g_aopyr_ao : g.ao_pipeline);
            vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_layout, 0, 2, with_world, 0, nullptr);
            if (pyr) vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_layout, 3, 1, &g_aopyr_read, 0, nullptr);
            vkCmdPushConstants(g.cmd, g.shadow_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof ao, &ao);
            vkCmdDraw(g.cmd, 3, 1, 0, 0);
        }
        end_pass(g.cmd);
        pass_barrier();
    }
    // Shadows: Optimized (the working build, 2026-12-02, the user's "Тени: оба способа", the picture's change his choice): the sun's
    // shadows at every second pixel each way, into the AO's image (done with by now: the AO lays itself on in its own effect)
    ShadowSpan half = {};
    const bool nr_half_off = false;
    if (f.kind == FX_SHADOW && frame.shadow_level == 4 && !g_shadow_debug && g.shadow_half_pipeline && !nr_half_off) {
        VkClearValue none = {};
        VkRenderPassBeginInfo hb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        hb.renderPass = g.ao_pass;
        hb.framebuffer = g.ao_fb;
        hb.renderArea.extent = {(uint32_t)g.ao_w, (uint32_t)g.ao_h};
        hb.clearValueCount = 1;
        hb.pClearValues = &none;
        part_mark(GP_SH_HALF);
        vkCmdBeginRenderPass(g.cmd, &hb, VK_SUBPASS_CONTENTS_INLINE);
        half = draw_shadows(frame, f.target, false, false, SH_HALF);
        end_pass(g.cmd);
        pass_barrier();
        part_mark(GP_CAR_SHADOWS);
    }
    const bool dof_full = dof_full_now(f);
    if (dof_full) dof_across(frame, f, row);     // (the depth of field at the picture's size: across first, into its own image)
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g.post_pass;
    rb.framebuffer = g.post_fb;
    rb.renderArea.extent = {(uint32_t)W, (uint32_t)H};
    vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    if (f.kind == FX_AO) {                  // and from that image over the view
        const int32_t x0 = std::max((int32_t)ao_vp.x, 0), y0 = std::max((int32_t)ao_vp.y, 0);
        const int32_t x1 = std::min((int32_t)(ao_vp.x + ao_vp.width), W), y1 = std::min((int32_t)(ao_vp.y + ao_vp.height), H);
        if (ao_vp.width >= 1 && ao_vp.height >= 1 && x1 > x0 && y1 > y0) {
            const VkRect2D as = {{x0, y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}};
            const VkDescriptorSet both[2] = {g.post_set, g.ao_set};
            vkCmdSetViewport(g.cmd, 0, 1, &ao_vp);
            vkCmdSetScissor(g.cmd, 0, 1, &as);
            vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.ao_apply_pipeline);
            vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_layout, 0, 2, both, 0, nullptr);
            vkCmdPushConstants(g.cmd, g.shadow_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof ao, &ao);
            vkCmdDraw(g.cmd, 3, 1, 0, 0);
        }
        end_pass(g.cmd);
        pass_barrier();
        if (!g_fxd_keep) depth_barrier(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        return;
    }
    if (f.kind == FX_SHADOW) {              // Shadows: High: the view's shadows, by the depth just read
        if (half.any) {                     // Optimized: the half image over the view, four taps by the depth (native_ao_apply.frag)
            const int32_t x0 = std::max(half.x0, 0), y0 = std::max(half.y0, 0), x1 = std::min(half.x1, W), y1 = std::min(half.y1, H);
            if (x1 > x0 && y1 > y0) {
                part_mark(GP_SH_APPLY);
                ShadowPush ap = {};
                ap.rect[1] = 1.0f;          // as strong as it is
                ap.rect[2] = 2.0f;          // the image is half the picture each way
                ap.low = 1.0f;              // the four of the image about the pixel, not sixteen (2026-12-02, the user's word)
                ap.view[0] = half.vp.x, ap.view[1] = half.vp.y, ap.view[2] = half.vp.width, ap.view[3] = half.vp.height;
                const VkDescriptorSet both[2] = {g.post_set, g.ao_set};
                vkCmdSetViewport(g.cmd, 0, 1, &half.vp);
                vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.ao_apply_pipeline);
                vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.shadow_layout, 0, 2, both, 0, nullptr);
                vkCmdPushConstants(g.cmd, g.shadow_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof ap, &ap);
                // 2026-12-16 (the user's «делай сразу 1-3», his 3: the car shadows' 2.7 ms on the UHD 630): laid on by each car's own box,
                // 4 pixels wider each way (a pixel's four taps reach 2 of the picture's past its box's half image) and those that overlap as
                // one, not over the boxes' common box: there a pixel outside every widened box had its four taps 0 and was dropped by
                // native_ao_apply.frag before any depth, so the picture is the same to the pixel; what runs is what lies near a car. One
                // pass, as said, would be the 16 taps of the soft edge at the picture's size for every shadow: more, not less. HP2_SHBOXES=0:
                // the common box, as before
                int32_t r[16][4];
                int nr = 0;
                if (shboxes_on() && !half.many) {
                    for (int i = 0; i < half.n; i++) {
                        const int32_t a0 = std::max(half.box[i][0] - 4, x0), b0 = std::max(half.box[i][1] - 4, y0);
                        const int32_t a1 = std::min(half.box[i][2] + 4, x1), b1 = std::min(half.box[i][3] + 4, y1);
                        if (a1 > a0 && b1 > b0) r[nr][0] = a0, r[nr][1] = b0, r[nr][2] = a1, r[nr][3] = b1, nr++;
                    }
                    for (bool again = true; again;) {     // (no pixel laid on twice)
                        again = false;
                        for (int a = 0; a < nr && !again; a++)
                            for (int b = a + 1; b < nr && !again; b++)
                                if (r[a][0] < r[b][2] && r[b][0] < r[a][2] && r[a][1] < r[b][3] && r[b][1] < r[a][3]) {
                                    r[a][0] = std::min(r[a][0], r[b][0]), r[a][1] = std::min(r[a][1], r[b][1]);
                                    r[a][2] = std::max(r[a][2], r[b][2]), r[a][3] = std::max(r[a][3], r[b][3]);
                                    memcpy(r[b], r[nr - 1], sizeof r[b]);
                                    nr--;
                                    again = true;
                                }
                    }
                } else {
                    r[0][0] = x0, r[0][1] = y0, r[0][2] = x1, r[0][3] = y1, nr = 1;
                }
                double px = 0;
                for (int i = 0; i < nr; i++) {
                    const VkRect2D as = {{r[i][0], r[i][1]}, {(uint32_t)(r[i][2] - r[i][0]), (uint32_t)(r[i][3] - r[i][1])}};
                    vkCmdSetScissor(g.cmd, 0, 1, &as);
                    vkCmdDraw(g.cmd, 3, 1, 0, 0);
                    px += (double)as.extent.width * (double)as.extent.height;
                }
                if (g_part_now && !g_deep_now.load(std::memory_order_relaxed)) g_sh_px[0] += (double)(x1 - x0) * (double)(y1 - y0), g_sh_px[1] += px, g_sh_pics++;
            }
        }
        part_mark(GP_SH_DRAWN);
        draw_shadows(frame, f.target, false, false, half.any ? SH_REST : SH_ALL);
        part_mark(GP_CAR_SHADOWS);
        end_pass(g.cmd);
        pass_barrier();
        if (!g_fxd_keep) depth_barrier(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        return;
    }
    float ox, sx, sy;
    active_region(frame, ox, sx, sy);
    VkViewport vp = {ox + f.rect[0] * sx, f.rect[1] * sy, f.rect[2] * sx, f.rect[3] * sy, 0, 1};
    VkRect2D sc = {{(int32_t)vp.x, (int32_t)vp.y}, {(uint32_t)vp.width, (uint32_t)vp.height}};
    vkCmdSetViewport(g.cmd, 0, 1, &vp);
    vkCmdSetScissor(g.cmd, 0, 1, &sc);
    PostPush p = {};
    // The depth of field: the port's own blur, the GS's amounts by depth (native_post.frag). HP2_NATIVEEXACT keeps the GS's half buffer;
    // HP2_DOFSPLIT draws the left half of the picture the GS's way and the right half the port's, for comparing
    static const bool dof_exact = getenv("HP2_NATIVEEXACT") != nullptr, dof_split = getenv("HP2_DOFSPLIT") != nullptr;
    p.mode = f.kind == FX_FOG ? 0 : f.kind == FX_GREY ? 1 : dof_exact ? 2 : dof_split ? 4 : dof_full ? 7 : 3;
#ifdef HP2_DEBUGCAM
    if (f.kind == FX_GREY && f.photo) p.mode = 5;       // Photo Mode's filter, its number in row (native_post.frag, PHOTO)
#endif
    p.rect[0] = vp.x;
    p.rect[1] = vp.y;
    p.rect[2] = vp.x + vp.width;
    p.rect[3] = vp.y + vp.height;
    p.row = row;
#ifdef HP2_DEBUGCAM
    if (p.mode == 5) {
        static uint32_t frames;
        p.row = f.photo == 255 ? 0 : f.photo;
        p.photo[0] = (float)f.photo_fx;
        p.photo[1] = (float)(++frames % 4096u);
        {   // the PC's date and time, for VHS's stamp: day + 32 month + 512 (year - 2000), minutes of the day
            const time_t now = time(nullptr);
            struct tm t = {};
#ifdef _WIN32
            localtime_s(&t, &now);
#else
            localtime_r(&now, &t);
#endif
            p.photo[2] = (float)(t.tm_mday + 32 * (t.tm_mon + 1) + 512 * (t.tm_year + 1900 - 2000));
            p.photo[3] = (float)(t.tm_hour * 60 + t.tm_min);
        }
    }
#endif
    p.size[0] = (float)W;
    p.size[1] = (float)H;
    p.lod = std::max(std::log2(sy), 0.0f);
    p.scale[0] = sx;
    p.scale[1] = sy;
    p.origin[0] = ox;
    // (stage D, 1.) the pixels it leaves as they are not touched: bit 16, and 32 for the darkening fog's blend (native_post.frag)
    if (g_fx_skip && (f.kind == FX_FOG || f.kind == FX_DOF)) p.mode |= 16 | (f.darken ? 32 : 0), g_fxd_skip++;
    if (dof_full && dof_mask_on()) p.mode |= 64;     // (D1: the down pass leaves the pixels at a 0, as its blend would)
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.post_pipeline[f.kind == FX_GREY ? 2 : f.darken ? 1 : 0]);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.post_layout, 0, 1, dof_full ? &g.dof_set : &g.post_set, 0, nullptr);
    vkCmdPushConstants(g.cmd, g.post_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
    vkCmdDraw(g.cmd, 3, 1, 0, 0);
    end_pass(g.cmd);
    pass_barrier();
    if (!g_fxd_keep) depth_barrier(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
}

// this frame's palettes, a row each
static void upload_palettes(const NativeFrame &frame, VkDeviceSize &at)
{
    g.palette_rows = 0;
    if (frame.fx.empty()) return;
    {
        uint64_t wanted = 0;
        for (const NativeFx &f : frame.fx) wanted += fx_palette(f.kind);
        native_limit(NL_PALETTES, wanted, kPaletteRows);
    }
    image_barrier(g.palette, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    for (size_t i = 0; i < frame.fx.size(); i++) {
        if (!fx_palette(frame.fx[i].kind)) continue;        // it reads no palette
        if (g.palette_rows >= kPaletteRows || at + sizeof frame.fx[i].palette > g.staging_cap) break;
        memcpy((char *)g.staging_map + at, frame.fx[i].palette, sizeof frame.fx[i].palette);
        VkBufferImageCopy c = {};
        c.bufferOffset = at;
        c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        c.imageOffset = {0, g.palette_rows++, 0};
        c.imageExtent = {256, 1, 1};
        vkCmdCopyBufferToImage(g.cmd, g.staging, g.palette, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        at += sizeof frame.fx[i].palette;
    }
    image_barrier(g.palette, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
}

// where the CPU's frame goes, for HP2_NATIVELOG's "cpu" line: the game between two frames, the wait for the GPU, the copy of the vertices,
// the recording, the submit and present
static double g_cpu_sum[6];
static int g_cpu_n;
static LARGE_INTEGER g_cpu_mark, g_cpu_freq;
static double cpu_lap()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    if (!g_cpu_freq.QuadPart) QueryPerformanceFrequency(&g_cpu_freq);
    const double ms = g_cpu_mark.QuadPart ? (double)(t.QuadPart - g_cpu_mark.QuadPart) * 1000.0 / (double)g_cpu_freq.QuadPart : 0;
    g_cpu_mark = t;
    return ms;
}

static bool draw_frame(const NativeFrame &frame, bool &uploaded);

// Each second: the pictures drawn, those that reached the screen (a picture that finds no image of the window's free is not shown),
// the refreshes counted (vblank_counter) and the rate Windows says. Said when any of it moves (by 3 or more), so a steady run is a
// line, not a line a second.
static uint64_t g_shown_sec;
static void vblank_counter();
extern std::atomic<int> g_vblank_hz;
bool pc_racing();
static void pace_log(int drawn, int shown)
{
    static bool started;
    if (!started) {
        started = true;
        std::thread(vblank_counter).detach();
    }
    static int was_drawn = -100, was_shown = -100, was_vb = -100, was_hz = -1, was_vsync = -1, told;
    const int vb = g_vblank_hz.load(), hz = native_vk_screen_hz(), vsync = g.swap_vsync ? 1 : 0;
    if (abs(drawn - was_drawn) < 3 && abs(shown - was_shown) < 3 && abs(vb - was_vb) < 3 && hz == was_hz && vsync == was_vsync) return;
    was_drawn = drawn, was_shown = shown, was_vb = vb, was_hz = hz, was_vsync = vsync;
    if (told++ >= 1000) return;
    char counted[48];
    if (vb > 0) snprintf(counted, sizeof counted, "%d", vb);
    else snprintf(counted, sizeof counted, "%s", vb < 0 ? "not yet" : "not countable");
    fprintf(g_hle_log, "native: the screen: %d Hz by Windows, refreshes counted %s a second; VSync %s; pictures a second: %d drawn, %d shown (%s)\n",
            hz, counted, vsync ? "on" : "off", drawn, shown, pc_racing() ? "a race" : "menus");
}

// ---- two frames in flight (g_two): the other frame's set, swapped with g's at each frame's start ----
struct Slot {
    VkCommandBuffer cmd = VK_NULL_HANDLE, cmd_b = VK_NULL_HANDLE, cmd_c = VK_NULL_HANDLE, cmd_d = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE, depth_fence = VK_NULL_HANDLE;
    bool depth_early = false;
    VkSemaphore acquired = VK_NULL_HANDLE;
    VkBuffer vb_stage = VK_NULL_HANDLE;
    VkDeviceMemory vb_stage_mem = VK_NULL_HANDLE;
    void *vb_map = nullptr;
    VkDeviceSize vb_cap = 0;
    VkBuffer staging = VK_NULL_HANDLE;
    void *staging_map = nullptr;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    VkDeviceSize staging_cap = 0;
    VkBuffer fold_vb = VK_NULL_HANDLE;      // (the lights, their set and the merged draws' buffers: the frame's data, FrameSet)
    void *fold_map = nullptr;
    VkBuffer fps_buf = VK_NULL_HANDLE;
    void *fps_map = nullptr;
    VkBuffer depth_rb = VK_NULL_HANDLE;
    void *depth_rb_map = nullptr;
    VkDeviceMemory depth_rb_mem = VK_NULL_HANDLE;
    VkDeviceSize depth_cap = 0;
    std::vector<NativeDepthRect> depth_rects;
    std::vector<VkDeviceSize> depth_places;
    float depth_ox = 0, depth_sx = 0;
    VkDeviceSize depth_bytes = 0;
    bool depth_new = false;
    // the GPU's timestamps and counts, and what the frame that wrote them had of them
    VkQueryPool qpool = VK_NULL_HANDLE, part_pool = VK_NULL_HANDLE, smoke_pool = VK_NULL_HANDLE, copy_pool = VK_NULL_HANDLE;
    bool qpool_tried = false, qpool_written = false, part_written = false, smoke_full = false, copy_written = false;
    uint8_t part_of[kPartMarks] = {};
    uint8_t smoke_kind[kSmokeQueries] = {};
    uint32_t part_n = 0, smoke_n = 0;
    int copy_variant = 0;
};
static Slot g_other;

static void slot_swap()
{
    Slot &o = g_other;
    std::swap(g.cmd, o.cmd), std::swap(g.cmd_b, o.cmd_b), std::swap(g.cmd_c, o.cmd_c), std::swap(g.cmd_d, o.cmd_d);
    std::swap(g.fence, o.fence), std::swap(g.depth_fence, o.depth_fence), std::swap(g.depth_early, o.depth_early);
    std::swap(g.acquired, o.acquired);
    std::swap(g.vb_stage, o.vb_stage), std::swap(g.vb_stage_mem, o.vb_stage_mem), std::swap(g.vb_map, o.vb_map), std::swap(g.vb_cap, o.vb_cap);
    std::swap(g.staging, o.staging), std::swap(g.staging_map, o.staging_map), std::swap(g.staging_mem, o.staging_mem), std::swap(g.staging_cap, o.staging_cap);
    std::swap(g.fold_vb, o.fold_vb), std::swap(g.fold_map, o.fold_map);
    std::swap(g.fps_buf, o.fps_buf), std::swap(g.fps_map, o.fps_map);
    std::swap(g.depth_rb, o.depth_rb), std::swap(g.depth_rb_map, o.depth_rb_map), std::swap(g.depth_rb_mem, o.depth_rb_mem), std::swap(g.depth_cap, o.depth_cap);
    std::swap(g.depth_rects, o.depth_rects), std::swap(g.depth_places, o.depth_places);
    std::swap(g.depth_ox, o.depth_ox), std::swap(g.depth_sx, o.depth_sx), std::swap(g.depth_bytes, o.depth_bytes), std::swap(g.depth_new, o.depth_new);
    std::swap(g_qpool, o.qpool), std::swap(g_part_pool, o.part_pool), std::swap(g_smoke_pool, o.smoke_pool), std::swap(g_copy_pool, o.copy_pool);
    std::swap(g_qpool_tried, o.qpool_tried), std::swap(g_qpool_written, o.qpool_written), std::swap(g_part_written, o.part_written);
    std::swap(g_smoke_full, o.smoke_full), std::swap(g_copy_written, o.copy_written);
    std::swap(g_part_of, o.part_of), std::swap(g_smoke_kind, o.smoke_kind);
    std::swap(g_part_n, o.part_n), std::swap(g_smoke_n, o.smoke_n), std::swap(g_copy_variant, o.copy_variant);
    g_set_i ^= 1;
}
// the frame's data (FrameSet): with the set as before HP2_FRAMEPIECES, else by the game's frame (draw_frame)
static void fs_swap()
{
    FrameSet &o = g_fs_other;
    std::swap(g.lights, o.lights), std::swap(g.lights_stage, o.lights_stage), std::swap(g.lights_map, o.lights_map);
    std::swap(g.lights_mem, o.lights_mem), std::swap(g.lights_stage_mem, o.lights_stage_mem), std::swap(g.light_cap, o.light_cap);
    std::swap(g.light_set, o.light_set);
    std::swap(g.draws_buf, o.draws_buf), std::swap(g.cmds_buf, o.cmds_buf), std::swap(g.draws_map, o.draws_map), std::swap(g.cmds_map, o.cmds_map);
    std::swap(g.draws_cap, o.draws_cap), std::swap(g.cmds_cap, o.cmds_cap), std::swap(g.draws_mem, o.draws_mem), std::swap(g.cmds_mem, o.cmds_mem);
    std::swap(g_rc, o.rc);
    std::swap(g_fs_frame, o.frame);
    std::swap(g.cat_set, o.cat_set), std::swap(g.cat_half, o.cat_half);
}

static void slot_wait_other()
{
    if (g_two && g_other.fence) vkWaitForFences(g.dev, 1, &g_other.fence, VK_TRUE, UINT64_MAX);
}

// The frame before's depth, waited for by a thread of its own (2026-12-11, the user's "1 и 2 делай"). With two frames in flight
// this thread waited at each frame's start for the card to be done with the frame before's scene, only to keep that frame's rects
// of the depth for the game's thread (depth_keep), which does not wait for them itself (native_vk_depth: what is kept). In his log
// of 13:30, where a picture was 12 ms of writing, that was 3.7 ms more a picture of this thread's: the card and this thread took
// turns. Now a thread of its own waits and keeps them, at the same moment as before (when the card is done with them), and this one
// goes on writing; before the sets swap again (and before rebuild) it waits for that thread to be done with the other set. The same
// rects, at the same time, for the game. HP2_DEPTHWAIT=0: here, as before. Vulkan only: on D3D11 (vk_d3d11.cpp) a fence is the
// immediate context's, one thread's. (The mutex and its condition are never destroyed: the thread is not joined at the exit.)
static std::mutex &g_dk_mutex = *new std::mutex;
static std::condition_variable &g_dk_cv = *new std::condition_variable;
static bool g_dk_busy, g_dk_started;
static VkFence g_dk_fence = VK_NULL_HANDLE;
static int g_dk_w, g_dk_h;
static bool depth_thread_on()
{
    static const bool off = getenv("HP2_DEPTHWAIT") && atoi(getenv("HP2_DEPTHWAIT")) == 0;
    const bool on = !off && g_two && !native_vk_d3d11();
    static bool told;
    if (!told) {
        told = true;
        fprintf(g_hle_log, "native: the frame before's depth (2026-12-11): waited for by a thread of its own while this one writes the picture: %s\n",
                on ? "on (HP2_DEPTHWAIT=0 off)" : off ? "off (HP2_DEPTHWAIT=0)" : native_vk_d3d11() ? "off (D3D11)" : "off (one frame in flight)");
    }
    return on;
}
static void depth_thread()
{
    cores_thread(CORE_RENDER);
    std::unique_lock<std::mutex> hold(g_dk_mutex);
    for (;;) {
        g_dk_cv.wait(hold, [] { return g_dk_fence != VK_NULL_HANDLE; });
        const VkFence fence = g_dk_fence;
        const int w = g_dk_w, h = g_dk_h;
        hold.unlock();
        vkWaitForFences(g.dev, 1, &fence, VK_TRUE, UINT64_MAX);
        depth_keep_of(g_other, w, h);       // (the other set's: draw_frame touches it no more till depth_join)
        hold.lock();
        g_dk_fence = VK_NULL_HANDLE;
        g_dk_busy = false;
        g_dk_cv.notify_all();
    }
}
static void depth_async(VkFence fence)
{
    if (!g_dk_started) {
        g_dk_started = true;
        std::thread(depth_thread).detach();
    }
    std::lock_guard<std::mutex> hold(g_dk_mutex);
    g_dk_fence = fence, g_dk_w = W, g_dk_h = H, g_dk_busy = true;
    g_dk_cv.notify_all();
}
static void depth_join()
{
    if (!g_dk_started) return;
    std::unique_lock<std::mutex> hold(g_dk_mutex);
    g_dk_cv.wait(hold, [] { return !g_dk_busy; });
}

// The other frame's set, with the renderer and with each rebuild() (what is made here is written down and undone with the rest):
// its command buffers, fences, semaphore, the counter's and the fold's buffers, its set of the lights and the merged draws. The
// buffers that grow are kept through rebuild() as g's are, made here the first time. Nothing here can stop the renderer: without
// them, one frame in flight.
static bool slots_make()
{
    if (!g_two) return true;
    slot_swap();
    fs_swap();
    g.cmd = g.cmd_b = g.cmd_c = g.cmd_d = VK_NULL_HANDLE;
    g.fence = g.depth_fence = VK_NULL_HANDLE;
    g.acquired = VK_NULL_HANDLE;
    g.fps_buf = g.fold_vb = VK_NULL_HANDLE;
    g.fps_map = g.fold_map = nullptr;
    g.light_set = VK_NULL_HANDLE;
    g.depth_early = g.depth_new = false;
    g.depth_rects.clear();
    g.depth_places.clear();
    bool ok = true;
    VkCommandPoolCreateInfo cp = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cp.queueFamilyIndex = g.family;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cb[4] = {};
    if (vkCreateCommandPool(g.dev, &cp, nullptr, &pool)) ok = false;
    if (ok) {
        VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ca.commandPool = pool;
        ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ca.commandBufferCount = 4;
        if (vkAllocateCommandBuffers(g.dev, &ca, cb)) ok = false;
        else g.cmd = cb[0], g.cmd_b = cb[1], g.cmd_c = cb[2], g.cmd_d = cb[3];
    }
    VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    if (ok && (vkCreateFence(g.dev, &fi, nullptr, &g.fence) || vkCreateFence(g.dev, &fi, nullptr, &g.depth_fence) ||
               vkCreateSemaphore(g.dev, &si, nullptr, &g.acquired)))
        ok = false;
    if (ok && (!make_buffer(g.fps_buf, &g.fps_map, kFpsBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) ||
               !make_buffer(g.fold_vb, &g.fold_map, kFoldBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)))
        ok = false;
    if (ok) {
        VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3};     // (3: S2's binding 2)
        VkDescriptorPoolCreateInfo pc = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pc.maxSets = 1;
        pc.poolSizeCount = 1;
        pc.pPoolSizes = &ps;
        VkDescriptorPool dp = VK_NULL_HANDLE;
        VkDescriptorSetAllocateInfo la = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        la.descriptorSetCount = 1;
        la.pSetLayouts = &g.light_layout;
        if (vkCreateDescriptorPool(g.dev, &pc, nullptr, &dp)) ok = false;
        else {
            la.descriptorPool = dp;
            if (vkAllocateDescriptorSets(g.dev, &la, &g.light_set)) ok = false;
        }
    }
    if (ok && (!staging_room(kStagingStart) || !lights_room(kLightStart) || !merge_room(kMergeDrawsStart, kMergeCmdsStart) || !depth_room(kDepthStart)))
        ok = false;
    if (ok) bind_frame_buffers();
    fs_swap();
    slot_swap();
    if (!ok) {
        g_two = false;
        fprintf(g_hle_log, "native: no second frame's set: one frame in flight\n");
    } else {
        static bool told;
        if (!told) fprintf(g_hle_log, "native: two frames in flight (HP2_TWOFRAMES=0: one)\n");
        told = true;
    }
    return true;
}
std::atomic<uint32_t> g_native_epoch{0};
static std::vector<NativeTexUpload> g_tex_pending;      // decoded and not yet on the GPU, in order

void native_vk_gpus(std::vector<std::string> &names, std::string &now)
{
    std::lock_guard<std::mutex> hold(g_gpu_mutex);
    names = g_gpu_names;
    now = g_gpu_now;
}

// the screen the window is on: its refresh rate, 0: not known
int native_vk_screen_hz()
{
    // HP2_FAKEHZ=<n>: a test's, the screen taken to have that rate (the queue of one and its catch-up on a 60 Hz screen)
    static const int fake = getenv("HP2_FAKEHZ") ? atoi(getenv("HP2_FAKEHZ")) : 0;
    if (fake > 0) return fake;
    static std::mutex hold;                 // asked by the game's thread, the renderer's and the refresh counter's
    std::lock_guard<std::mutex> lock(hold);
    static ULONGLONG looked;
    static int hz;
    const ULONGLONG now = GetTickCount64();
    if (now - looked < 1000 && looked) return hz;
    looked = now ? now : 1;
    hz = 0;
#ifdef _WIN32
    MONITORINFOEXA mi = {};
    mi.cbSize = sizeof mi;
    DEVMODEA dm = {};
    dm.dmSize = sizeof dm;
    if (window_handle() && GetMonitorInfoA(MonitorFromWindow((HWND)window_handle(), MONITOR_DEFAULTTONEAREST), &mi) &&
        EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm))
        hz = (int)dm.dmDisplayFrequency;
#else
    // the panel's rate now (Android: what the frame rate asked of the window, window_android.inc, has set it to)
    if (const SDL_DisplayMode *m = SDL_GetCurrentDisplayMode(SDL_GetPrimaryDisplay())) hz = (int)(m->refresh_rate + 0.5f);
#endif
    if (hz <= 1) hz = 0;                    // 0 or 1: the screen's default
    return hz;
}

// ---- the screen's real pace (the user, 2026-12-03: "VSync still locks to 60", on a virtual screen that Windows has at 120 Hz) ----
// What Windows says a screen's rate is and how often the screen really takes a picture can differ: a virtual screen (one that streams
// to a phone) has the rates its driver lists, and refreshes as its driver does. A thread of its own waits for the refreshes of the
// screen the window is on (D3DKMTWaitForVerticalBlankEvent, gdi32's) for a second, every other second, and counts them; speed.log
// has it beside the pictures drawn and the pictures shown each second (native_vk_draw's end: "native: the screen ...").
static std::atomic<int> g_vblank_for{0};   // the rate Windows had the screen at all through that count
std::atomic<int> g_vblank_hz{-1};          // refreshes a second as counted; 0: could not be counted, -1: not yet
// A refresh's length as counted, seconds, under the rate g_vblank_for (0: none yet). The count is whole refreshes a second; this is
// the time they took over the count's refreshes, kept over several counts: 144 Hz is 143.9x or 144.0x by the screen, and pictures
// spaced by a 144th fell behind the screen or ran ahead of it by a refresh every several seconds (the picture held twice).
static std::atomic<double> g_vblank_period{0.0};
#ifdef _WIN32
namespace {
struct KmtOpenFromHdc { HDC hDc; UINT hAdapter; LUID AdapterLuid; UINT VidPnSourceId; };
struct KmtWaitVblank { UINT hAdapter; UINT hDevice; UINT VidPnSourceId; };
struct KmtClose { UINT hAdapter; };
typedef LONG(APIENTRY *KmtOpenFn)(KmtOpenFromHdc *);
typedef LONG(APIENTRY *KmtWaitFn)(const KmtWaitVblank *);
typedef LONG(APIENTRY *KmtCloseFn)(const KmtClose *);
}
static void vblank_counter()
{
    HMODULE gdi = GetModuleHandleA("gdi32.dll");
    if (!gdi) gdi = LoadLibraryA("gdi32.dll");
    const auto open = gdi ? (KmtOpenFn)(void *)GetProcAddress(gdi, "D3DKMTOpenAdapterFromHdc") : nullptr;
    const auto wait = gdi ? (KmtWaitFn)(void *)GetProcAddress(gdi, "D3DKMTWaitForVerticalBlankEvent") : nullptr;
    const auto close = gdi ? (KmtCloseFn)(void *)GetProcAddress(gdi, "D3DKMTCloseAdapter") : nullptr;
    if (!open || !wait || !close) {
        g_vblank_hz = 0;
        return;
    }
    char dev[CCHDEVICENAME] = {};
    KmtWaitVblank w = {};
    bool have = false;
    for (;;) {
        MONITORINFOEXA mi = {};
        mi.cbSize = sizeof mi;
        if (!window_handle() || !GetMonitorInfoA(MonitorFromWindow((HWND)window_handle(), MONITOR_DEFAULTTONEAREST), &mi)) {
            Sleep(1000);
            continue;
        }
        if (!have || strcmp(dev, mi.szDevice)) {
            if (have) {
                KmtClose c = {w.hAdapter};
                close(&c);
                have = false;
            }
            memcpy(dev, mi.szDevice, sizeof dev);
            KmtOpenFromHdc o = {};
            o.hDc = CreateDCA(mi.szDevice, mi.szDevice, nullptr, nullptr);
            if (o.hDc) {
                have = open(&o) == 0;
                DeleteDC(o.hDc);
            }
            if (!have) {
                g_vblank_hz = 0;
                Sleep(2000);
                continue;
            }
            w.hAdapter = o.hAdapter, w.hDevice = 0, w.VidPnSourceId = o.VidPnSourceId;
        }
        const int hz_before = native_vk_screen_hz();
        const double t0 = native_vk_clock();
        int n = 0;
        bool failed = false;
        double first = 0, last = 0;         // the first refresh's time and the last's (the count's start is anywhere in a refresh)
        while (native_vk_clock() - t0 < 1.0) {
            if (wait(&w) != 0) {
                failed = true;
                break;
            }
            last = native_vk_clock();
            if (!n) first = last;
            n++;
        }
        const double took = native_vk_clock() - t0;
        if (failed) {                       // a mode change takes the adapter's handle away: opened again
            KmtClose c = {w.hAdapter};
            close(&c);
            have = false;
            Sleep(200);
            continue;
        }
        // a count across a change of the screen's rate is of neither rate
        const int hz_after = native_vk_screen_hz();
        g_vblank_for = hz_before == hz_after ? hz_after : 0;
        g_vblank_hz = took > 0.5 ? (int)(n / took + 0.5) : 0;
        if (hz_before == hz_after && took > 0.5 && n > 10) {
            const double one = (last - first) / (n - 1), was = g_vblank_period.load();
            g_vblank_period = was > 0 && fabs(one - was) < 0.01 * was ? 0.8 * was + 0.2 * one : one;
        } else {
            g_vblank_period = 0.0;
        }
        Sleep(1000);
    }
}
#else
// Android: no vertical blank to wait for here; the rate is the panel's (above): not counted
static void vblank_counter() { g_vblank_hz = 0; }
#endif

// The pictures a second to draw for a frame that asks for `asked` of them (above the game's 60), 0: the frame alone. With VSync a
// picture waits for the screen, so more pictures than the screen has refreshes would hold the game back: no more than those.
double native_vk_clock()
{
    LARGE_INTEGER t, f;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)f.QuadPart;
}

double ps2_field_s();

// The refreshes a second the screen really takes (the user, 2026-12-03, "by the count"): the rate Windows has it at, or the
// refreshes counted where they are fewer (vblank_counter). His virtual screen, streaming to a phone, counted 60 at "72" and "90",
// 89 to 120 at "120", 89 at "144" and 240 at "240": with VSync, pictures above what the screen takes are drawn and never shown.
// The count is taken where it was made under the rate Windows has now, and below 90 % of it (a real screen counts within a few of
// its rate); it moves the pace only by more than 5, so a count that wavers does not change the pictures' rate every other second.
int native_vk_screen_pace()
{
    const int hz = native_vk_screen_hz();
    const int vb = g_vblank_hz.load(), under = g_vblank_for.load();
    static std::atomic<int> pace{0};
    if (hz <= 0 || vb <= 0 || under != hz || vb >= hz * 9 / 10) {
        pace = hz;
        return hz;
    }
    const int now = pace.load();
    if (now <= 0 || now >= hz * 9 / 10 || abs(vb - now) > 5) {
        pace = vb;
        return vb;
    }
    return now;
}

// Without VSync every picture is shown at once, torn or not, whatever the screen.
static int picture_rate(int asked)
{
    int rate = asked;
    const int hz = native_vk_screen_hz(), pace = native_vk_screen_pace();
    if (g_cfg.vsync && pace && rate > pace) rate = pace;
    if (rate <= 60) rate = 0;
    static int told = -1;
    if (told != rate) {
        told = rate;
        fprintf(g_hle_log, "native: frame rate %d asked: the screen has %d Hz, takes %d pictures a second by the count, VSync is %s: %d pictures a second%s\n",
                asked, hz, pace, g_cfg.vsync ? "on" : "off", rate ? rate : 60,
                rate ? ", the game's 60 frames with pictures between them" : " (the game's frames alone)");
    }
    return rate;
}

bool native_vk_draw(NativeFrame &frame)
{
    native_frame_clips(frame);              // the clip matrices the game's thread left to this one
    tie_line();                             // (the cars' blended layers by the GS's depth test: the log's line)
    g_frame_serial++;                      // a frame of its own for its pictures ("written once")
    cat_keys(frame);                        // the scene's catalog: what each still draw is, and its record (on the workers)
    obj_layout(frame);                      // the world's objects by the card: the bins drawn, their jobs' order and commands' places
    // the textures first, whatever comes of the frame: the game's thread counts them as loaded
    for (NativeTexUpload &u : frame.uploads) g_tex_pending.push_back(std::move(u));
    frame.uploads.clear();
    g_frame_dumping = frame.dumping;
    bool uploaded = false, ok = false;
    static double next_f;                   // where the next picture is, in frames from the frame before the one it is drawn from
    // a frame made before the game's thread heard of the cache's loss draws from places that hold something else
    if (frame.epoch == g_native_epoch.load()) {
        const int rate = frame.doubled ? picture_rate(frame.pictures) : 0;
        // the trail's ring (trail_begin): a frame back is rate / 60 pictures, and two more; past its room, the old way
        g_trail_need = rate > 60 && (rate + 59) / 60 + 2 <= kTrailMax ? (rate + 59) / 60 + 2 : 0;
        if (!g_trail_need)
            for (TrailPic &t : g_trail) t.ok = false;
        // (Unlimited, as many pictures as the card makes, was here until 2026-12-03: Frame Rate has the monitor's rates now)
        if (rate && g_cfg.vsync) {
            // With VSync: the pictures are 60 / rate of a frame apart, whatever the frame they fall in: this frame has those at
            // next_f, next_f + that, ... up to 1, the frame itself (at 120: the half and 1; at 144 two or three, 1 only now and
            // then). They are shown 1 / rate s apart, and the screen's refresh spaces them. (Without VSync it is done by the
            // clock, below; on a model of both, work/nshots/t5/sim_rate.py, this one keeps the game at its 60 frames on a 75 or
            // 100 Hz screen, where the other holds it at a whole number of refreshes a frame.)
            // The step by what the screen and the game really are (2026-12-10, the user's 144 Hz screen): a picture is a refresh
            // long, as counted (g_vblank_period: 144 Hz is 143.9x or 144.0x by the screen), where the rate is the screen's own; a
            // frame is a field, 16683 us (ps2_field_s: 59.94 frames a second). It was 60 / rate on both nominal rates: the pictures
            // went 0.1 % slower than the game's frames at every rate, the game's thread waited for the renderer (owed, below, then
            // left a picture out) or the screen held a picture for two refreshes, a hitch every several seconds.
            static LONGLONG due;
            static int rate_was;
            LARGE_INTEGER t, f;
            QueryPerformanceFrequency(&f);
            double pic_s = 1.0 / (double)rate;
            {
                const double counted = g_vblank_period.load();
                if (rate == native_vk_screen_pace() && counted > 0 && fabs(counted - pic_s) < 0.02 * pic_s) pic_s = counted;
            }
            const double step = pic_s / ps2_field_s();
            const LONGLONG pic_ticks = (LONGLONG)(pic_s * (double)f.QuadPart + 0.5);
            if (rate != rate_was || next_f <= 0 || next_f > step * 1.01) next_f = step, rate_was = rate, due = 0;
            int n = 0;
            while (next_f + n * step <= 1.0 + 1e-6) n++;
            // The queue of one (native.cpp, hand_over): a frame that has waited for this thread more than 12.5 ms says the screen
            // shows fewer pictures a second than the game's frames ask for (a screen is never exactly its nominal rate). One
            // picture between the frames is then left out, of this frame or of the next that has more than one, and the
            // renderer is ahead again by a refresh: on the model once in five to ten seconds, in place of the game waiting
            // for the renderer in four frames of ten.
            static bool owed;
            QueryPerformanceCounter(&t);
            if (frame.queued && frame.made_s > 0 && native_vk_clock() - frame.made_s > 0.0125) owed = true;
            if (!frame.queued) owed = false;
            for (int i = 0; i < n; i++) {
                double at = next_f + i * step;
                if (at > 1.0 - 1e-6) at = 1.0;
                if (owed && i == 0 && n > 1) {
                    owed = false;
                    continue;
                }
                QueryPerformanceCounter(&t);
                // A picture between two frames that is already more than a picture late is left out (2026-11-17, with the rates up
                // to 500): a card that cannot make so many would otherwise take longer over a frame than the game does, and hold
                // the game back. The frame itself, the last, is always drawn.
                if (i < n - 1 && due && t.QuadPart > due + pic_ticks) {
                    due += pic_ticks;
                    continue;
                }
                if (due > t.QuadPart && due - t.QuadPart < f.QuadPart / 20) {
                    for (;;) {
                        QueryPerformanceCounter(&t);
                        const LONGLONG left = due - t.QuadPart;
                        if (left <= 0) break;
                        if (left > f.QuadPart * 3 / 2000) Sleep(1);     // more than 1.5 ms: a sleep (the timer's resolution is 1 ms, iop_kernel.cpp)
                    }
                } else {
                    due = t.QuadPart;       // late, or the first: from now
                }
                due += pic_ticks;
                g_pic_f = (float)at;
                g_between = at < 1.0;
                g_pic_last = i == n - 1;
                bool first = false;
                const bool drawn = draw_frame(frame, g_pic_last ? uploaded : first);
                if (g_pic_last) ok = drawn;
            }
            next_f += n * step - 1.0;
            g_pic_f = 1.0f, g_between = false, g_pic_last = true;
        } else if (rate) {
            // A set rate without VSync, by the clock (the user, 2026-11-18). The pictures are 1 / rate s apart on
            // the clock, and each shows the place between the two frames that the clock is at when it is started: this frame's
            // pictures have the time from `begin` on, for as long as the game says the frame is (NativeFrame::step_s, its own
            // real time step), and a picture started `off` into that is at off / length + lead of the way. In step it is the grid
            // it always was (at 120 the half and the frame itself; at 144 two or three a frame, the frame itself now and then):
            // lead, 1 / p where rate / 60 is p / q in lowest terms, is what makes the grid meet the frame itself.
            // What is new is what happens when the card does not make that many. It was: the pictures of a frame were all drawn,
            // and the game's thread waited for them, so the game itself ran slower (a tester: 120 asked at 3840 x 2160, "the
            // world lags behind me sometimes"; on the model, work/nshots/t5/sim_rate.py, 12 ms a picture at 120 held the game at
            // 42 frames a second). Now a frame's pictures have a sixtieth of a second from when the frame is taken, the time the
            // game needs for the next one: a picture between that would not leave the last one room in it is left out, the last
            // one starts early enough to end with it, and a picture started late shows where the clock is, not where the grid
            // had it. The game keeps its 60 frames, and the pictures are as many as the card makes.
            static double begin, next_off, took = 0.004;
            static int rate_was;
            LARGE_INTEGER t, f;
            QueryPerformanceFrequency(&f);
            const auto clock = [&] {
                QueryPerformanceCounter(&t);
                return (double)t.QuadPart / (double)f.QuadPart;
            };
            const double gap = 1.0 / (double)rate;
            double len = frame.step_s;
            if (!(len > 1.0 / 240.0 && len < 1.0 / 15.0)) len = 1.0 / 60.0;
            int common = rate;
            for (int other = 60; other;) {
                const int rest = common % other;
                common = other, other = rest;
            }
            const double lead = (double)common / (double)rate;
            double now = clock();
            // The frames' own clock (2026-12-10): `begin` goes on by the game's step, which is exactly 1/60 s, while the frames really
            // come every 16683 us (ps2.cpp's field); begin then fell behind by 1 ms a second, the pictures counted as late were left
            // out, and within some seconds a frame had one picture, 60 a second at any rate, until the reset below about 54 s on. So
            // begin is held to when the frames are made (made_s, hand_over's): the lag of begin behind made_s as it was at the start
            // is kept, a twentieth of the difference taken back each frame (the game's own jitter of a few ms reaches it as a tenth
            // of a millisecond; the 16 us a frame drift leaves a third of a millisecond).
            static double made_lag;
            const bool made = frame.made_s > 0 && frame.made_s <= now && now - frame.made_s < 0.25;
            // the first, or out of step by more than a frame: from now
            if (rate != rate_was || begin == 0 || now - begin > 2.0 * len + 0.02 || begin - now > len) {
                begin = now, next_off = 0;
                made_lag = made ? begin - frame.made_s : 0.0;
            } else if (made) {
                begin -= 0.05 * ((begin - frame.made_s) - made_lag);
            }
            rate_was = rate;
            const double limit = len * (1.0 - lead) + 0.02 * len;       // (the game's step is in ticks of a quarter millisecond)
            const double end = now + 1.0 / 60.0;                        // the game has its next frame by then
            for (int made = 0; made < 64; made++) {
                const bool last = next_off + gap > limit;       // nothing of this frame's after it
                double due = begin + next_off;
                now = clock();
                if (!last && (now > due + gap || (now > due ? now : due) + 2.0 * took > end + 0.0005)) {
                    next_off += gap;
                    continue;
                }
                if (last && due > end - took) due = end - took;
                if (due > now && due - now < 0.05) {
                    for (;;) {
                        now = clock();
                        const double left = due - now;
                        if (left <= 0) break;
                        if (left > 0.0015) Sleep(1);    // more than 1.5 ms: a sleep (the timer's resolution is 1 ms, iop_kernel.cpp)
                    }
                }
                now = clock();
                double at = (now - begin) / len + lead;
                if (at > 0.98) at = 1.0;
                if (at < 0.01) at = 0.01;
                g_pic_f = (float)at;
                g_between = at < 1.0;
                g_pic_last = last;
                bool first = false;
                const bool drawn = draw_frame(frame, last ? uploaded : first);
                took = took * 0.9 + 0.1 * (clock() - now);
                if (took < 0.0002) took = 0.0002;
                next_off += gap;
                if (last) {
                    ok = drawn;
                    break;
                }
            }
            begin += len;
            next_off -= len;
            next_f = 0;
            g_pic_f = 1.0f, g_between = false, g_pic_last = true;
        } else {
            next_f = 0;
            ok = draw_frame(frame, uploaded);
        }
        if (!uploaded) g_native_epoch++;
    }
    g_cache_cap_pub.store(cache_verts_now());
    return ok;
}

// ---- the trail between pictures (g_trail, above) -------------------------------------------------------------------------------
// the ring's pictures go (rebuild, the device idle): made at a frame, so not among what rebuild's g_undo takes apart
static void trail_free()
{
    for (TrailPic &t : g_trail) {
        if (t.view) vkDestroyImageView(g.dev, t.view, nullptr);
        if (t.img) vkDestroyImage(g.dev, t.img, nullptr);
        if (t.mem) vkFreeMemory(g.dev, t.mem, nullptr);
        t.view = VK_NULL_HANDLE, t.img = VK_NULL_HANDLE, t.mem = VK_NULL_HANDLE, t.ok = false;
    }
    g_trail_made = 0;
}

// the ring has `need` pictures (made when first asked for: some 33 MB each at 3840 x 2160, only while a trail is drawn above 60)
static bool trail_make(int need)
{
    if (need > kTrailMax) return false;
    while (g_trail_made < need) {
        TrailPic &t = g_trail[g_trail_made];
        if (!t.set) return false;
        VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ii.imageType = VK_IMAGE_TYPE_2D;
        ii.format = g_color_format;
        ii.extent = {(uint32_t)W, (uint32_t)H, 1};
        ii.mipLevels = ii.arrayLayers = 1;
        ii.samples = VK_SAMPLE_COUNT_1_BIT;
        ii.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (vkCreateImage(g.dev, &ii, nullptr, &t.img)) {
            t.img = VK_NULL_HANDLE;
            return false;
        }
        VkMemoryRequirements r;
        vkGetImageMemoryRequirements(g.dev, t.img, &r);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = r.size;
        ai.memoryTypeIndex = mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = t.img;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = g_color_format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g.dev, &ai, nullptr, &t.mem)) t.mem = VK_NULL_HANDLE;
        if (!t.mem || vkBindImageMemory(g.dev, t.img, t.mem, 0) || vkCreateImageView(g.dev, &vi, nullptr, &t.view)) {
            if (t.mem) vkFreeMemory(g.dev, t.mem, nullptr);
            vkDestroyImage(g.dev, t.img, nullptr);
            t.img = VK_NULL_HANDLE, t.mem = VK_NULL_HANDLE, t.view = VK_NULL_HANDLE;
            fprintf(g_hle_log, "native: the trail's ring: no room for its picture %d; the trail as before\n", g_trail_made);
            return false;
        }
        bind_view(t.set, t.view, g.sampler[4 | 8]);
        image_barrier(t.img, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, VK_ACCESS_SHADER_READ_BIT,
                      VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        t.ok = false;
        g_trail_made++;
    }
    return true;
}

// the mix's pipeline: a picture of the ring over g.prev, `w` 256ths of it (the blend's constant; D3D11 has it fixed per state too)
static VkPipeline trail_pipe(int w)
{
    for (const auto &tp : g_trail_pipes)
        if (tp.first == w) return tp.second;
    static VkShaderModule vert, frag;       // (kept: made once)
    if (!vert) vert = shader(kPostVert, sizeof kPostVert);
    if (!frag) frag = shader(kRestoreFrag, sizeof kRestoreFrag);
    if (!vert || !frag || !g_trail_pass || !g_trail_layout) return VK_NULL_HANDLE;
    VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = vert;
    st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = frag;
    st[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vin = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkViewport vp = {0, 0, 1, 1, 0, 1};
    VkRect2D sc = {{0, 0}, {1, 1}};
    VkPipelineViewportStateCreateInfo vs = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vs.viewportCount = vs.scissorCount = 1;
    vs.pViewports = &vp;
    vs.pScissors = &sc;
    VkPipelineRasterizationStateCreateInfo ra = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    ra.polygonMode = VK_POLYGON_MODE_FILL;
    ra.cullMode = VK_CULL_MODE_NONE;
    ra.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState ba = {};
    ba.blendEnable = VK_TRUE;
    ba.srcColorBlendFactor = ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_CONSTANT_COLOR;
    ba.dstColorBlendFactor = ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    ba.colorBlendOp = ba.alphaBlendOp = VK_BLEND_OP_ADD;
    ba.colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &ba;
    for (int i = 0; i < 4; i++) cb.blendConstants[i] = (float)w / 256.0f;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dsi = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dsi.dynamicStateCount = 2;
    dsi.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo pi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.stageCount = 2;
    pi.pStages = st;
    pi.pVertexInputState = &vin;
    pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vs;
    pi.pRasterizationState = &ra;
    pi.pMultisampleState = &ms;
    pi.pColorBlendState = &cb;
    pi.pDynamicState = &dsi;
    pi.layout = g_trail_layout;
    pi.renderPass = g_trail_pass;
    VkPipeline made = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(g.dev, VK_NULL_HANDLE, 1, &pi, nullptr, &made)) made = VK_NULL_HANDLE;
    g_trail_pipes.push_back({w, made});
    return made;
}

// g.prev (just written from the ring's picture `a`, TRANSFER_DST) gets `w` 256ths of the ring's picture `b` laid over it
static bool trail_mix(int b, int w)
{
    const VkPipeline pipe = trail_pipe(w);
    if (!pipe || !g_trail_fb) return false;
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g_trail_pass;
    rb.framebuffer = g_trail_fb;
    rb.renderArea.extent = {(uint32_t)W, (uint32_t)H};
    vkCmdBeginRenderPass(g.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport vp = {0, 0, (float)W, (float)H, 0, 1};
    const VkRect2D sc = {{0, 0}, {(uint32_t)W, (uint32_t)H}};
    vkCmdSetViewport(g.cmd, 0, 1, &vp);
    vkCmdSetScissor(g.cmd, 0, 1, &sc);
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_trail_layout, 0, 1, &g_trail[b].set, 0, nullptr);
    vkCmdDraw(g.cmd, 3, 1, 0, 0);
    end_pass(g.cmd);
    return true;
}

static void trail_blit(VkImage from, VkImage to)
{
    VkImageBlit bl = {};
    bl.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    bl.srcOffsets[1] = {W, H, 1};
    bl.dstSubresource = bl.srcSubresource;
    bl.dstOffsets[1] = {W, H, 1};
    vkCmdBlitImage(g.cmd, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_NEAREST);
}

static bool frame_wants_prev(const NativeFrame &frame)
{
    for (const NativeDraw &d : frame.draws)
        if (d.rt == NATIVE_RT_PREVIOUS) return true;
    return false;
}

// A picture's start, above 60 pictures a second (g_trail_need): g.prev is the picture one frame before this one (g_pic_at - 1), from
// the ring, the two nearest that time mixed where no picture of the ring is at it. None that early: no trail in this picture, as a
// frame had none at the trail's first frame.
// Whatever the hole round that time (2026-12-10, the user's 144 Hz screen: the nitro's blur and the HUD in it blinked). A picture
// between that the card is late with is left out (native_vk_draw) and never reaches the ring: one left out is a hole of 0.83 of a
// frame, two of 1.25. A picture whose time a frame back fell more than half a frame past the older side of such a hole had no
// trail at all, the next one had it again (his speed.log of 22:30: 31 race seconds of 39 under 140 pictures). On a PS2 the blend
// takes the last picture shown, however old: so here the two round that time, however far apart, and the older alone with none after.
static void trail_begin(const NativeFrame &frame)
{
    if (!g_trail_need) return;              // one picture a frame: as before (draw_frame's copy at the frame's end)
    if (!frame_wants_prev(frame) || !g_trail_pass || !g_trail_fb || !g_trail_layout || !trail_make(g_trail_need)) {
        for (TrailPic &t : g_trail) t.ok = false;
        g.prev_ready = false;
        return;
    }
    const double want = g_pic_at - 1.0;
    int a = -1, b = -1;
    for (int i = 0; i < g_trail_made; i++) {
        const TrailPic &t = g_trail[i];
        if (!t.ok) continue;
        if (t.at <= want + 1e-3 && (a < 0 || t.at > g_trail[a].at)) a = i;
        if (t.at >= want - 1e-3 && (b < 0 || t.at < g_trail[b].at)) b = i;
    }
    g.prev_ready = false;
    if (a < 0) return;
    int w = 0;
    if (b >= 0 && g_trail[b].at - g_trail[a].at > 1e-3) {
        w = (int)lround((want - g_trail[a].at) / (g_trail[b].at - g_trail[a].at) * 256.0);
        if (w >= 256) a = b, w = 0;
        if (w < 0) w = 0;
    }
    image_barrier(g_trail[a].img, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
                  VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    image_barrier(g.prev, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    trail_blit(g_trail[a].img, g.prev);
    image_barrier(g_trail[a].img, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    if (!(w > 0 && trail_mix(b, w)))
        image_barrier(g.prev, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    g.prev_ready = true;
}

// A picture's end, above 60 (g.color as the next frame's DisplayBlendPrevious would read it, TRANSFER_SRC): into the ring with its
// time, over the ring's oldest
static void trail_end(const NativeFrame &frame)
{
    if (!g_trail_need || g_trail_made < g_trail_need || !frame_wants_prev(frame)) return;
    int slot = 0;
    for (int i = 0; i < g_trail_made; i++)
        if (!g_trail[i].ok || (g_trail[slot].ok && g_trail[i].at < g_trail[slot].at)) {
            slot = i;
            if (!g_trail[i].ok) break;
        }
    TrailPic &t = g_trail[slot];
    image_barrier(t.img, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    trail_blit(g.color, t.img);
    image_barrier(t.img, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    t.at = g_pic_at;
    t.ok = true;
}

// The copy the next frame's DisplayBlendPrevious reads (g.color, TRANSFER_SRC): above 60 this picture into the trail's ring, else
// at the frame's last picture into g.prev. Made where the frame's FX_PREV stands, after the views' 3D and before the 2D (native.cpp,
// prev_end: the release repo's issue #69, the HUD laid over itself under the trail), else at the frame's end as it always was.
static bool g_prev_taken;                   // this picture's copy is made already (FX_PREV)
static void prev_take(const NativeFrame &frame, bool wants_prev)
{
    g_prev_taken = true;
    if (g_trail_need) {
        trail_end(frame);                   // above 60: every picture into the trail's ring, g.prev made from it (trail_begin)
        return;
    }
    if (!g_pic_last) return;
    g.prev_ready = wants_prev;
    if (!wants_prev) return;
    // (g.prev was read by this frame's trail, in the pass just ended)
    image_barrier(g.prev, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkImageBlit bl = {};
    bl.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    bl.srcOffsets[1] = {W, H, 1};
    bl.dstSubresource = bl.srcSubresource;
    bl.dstOffsets[1] = {W, H, 1};
    vkCmdBlitImage(g.cmd, g.color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.prev, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_NEAREST);
    g_graph_copy++;
    image_barrier(g.prev, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
}

static bool draw_frame(const NativeFrame &frame, bool &uploaded)
{
    if (g.failed) return false;
    g_pic_serial++;
    g_env_own = !frame.mid_views;           // the mirror and the reflections once a frame: at the frame's own place (env_own)
    g_pic_at = (double)frame.number - 1.0 + (double)g_pic_f;   // this picture's time, for the trail's ring (trail_begin)
    g_reuse = false;                        // (reuse_begin says, once the picture's set and uploads are there)
    slots_recycle();                        // the textures' places let go three frames ago (the textures in one array)
    const double game_ms = cpu_lap();
    if (!g.ready) {
        if (!window_handle()) return false;     // not there yet
        window_dpi_thread();
#ifdef _WIN32
        static bool first = true;
        if (first) {
            g_d3d11 = g_cfg.renderer == 1, first = false;
            if (g_d3d11) vk_check_start();      // is Vulkan there to be offered (Resolution > Renderer)
        }
#endif
        bool made = setup();
#ifdef _WIN32
        if (made && !g_d3d11) g_vk_works = 1;
        // Vulkan does not start: D3D11 from now on, written to hp2.ini (the user, 2026-12-03), and not offered in Renderer's list
        // at this start. With nothing of Vulkan's made yet (no loader, no instance) it starts here and now; else the game starts
        // again, so nothing of the Vulkan that half started stays, and that start knows it by HP2_VKFAILED.
        if (!made && !g_d3d11) {
            fprintf(g_hle_log, "native: Vulkan could not start: the D3D11 renderer from now on (hp2.ini renderer=d3d11)\n");
            g_cfg.renderer = 1;
            pc_config_save();
            g_vk_works = 0;
            if (g.instance) {       // the first frame: the profile is still the one this start came with, if any
                const char *profile = getenv("HP2_PROFILE");
                SetEnvironmentVariableA("HP2_VKFAILED", "1");
                window_relaunch(profile ? profile : "", false);
                SetEnvironmentVariableA("HP2_VKFAILED", nullptr);
            }
            g_d3d11 = true;
            made = setup();
        }
#endif
        if (!made) {
            g.failed = true;
            fprintf(g_hle_log, "native: no %s device\n", g_d3d11 ? "Direct3D 11" : "Vulkan");
#ifdef _WIN32
            MessageBoxA((HWND)window_handle(), "This game needs a graphics card with Vulkan or DirectX 11 (feature level 11_0).", "Need for Speed: Hot Pursuit 2",
                        MB_ICONERROR);
#endif
            return false;
        }
        g.ready = true;
    }
    // the settings or the window's size changed: this frame's textures are gone with the rest, so it is not drawn
    track_lines();
    if (g.key != settings_key() || g.lines != g_lines) {
        native_rebuild_mark(true);          // the game's thread need not wait meanwhile (native.cpp, hand_over)
        const bool made = rebuild();
        native_rebuild_mark(false);
        if (!made) {
            g.failed = true;
            fprintf(g_hle_log, "native: the renderer could not be made again\n");
            return false;
        }
        return true;
    }
    device_vertices();
    const size_t bytes = frame.vertices.size() * sizeof(NativeVertex), fresh_bytes = frame.fresh.size() * sizeof(NativeVertex),
                 index_bytes = frame.indices.size() * sizeof(uint32_t);
    // made for a cache of another size (the first frame, or the GPU's buffer has grown since): not drawn, the window keeps the
    // last picture while the game goes on (and native.cpp empties its cache)
    if (frame.dyn_base != cache_verts_now()) return false;
    cpu_lap();                              // (the wait from here: for the depth's own thread too)
    double w_at = pipe_clock(), w_join = 0;
    if (g_two) {
        depth_join();                       // the depth's own thread done with the other set (below), before the sets swap
        w_join = pipe_clock() - w_at;
        slot_swap();                        // this frame's set: its last frame is the one before the frame in flight
        if (!fs_on()) fs_swap();            // (and the frame's data with it, as before HP2_FRAMEPIECES)
    }
    w_at = pipe_clock();
    vkWaitForFences(g.dev, 1, &g.fence, VK_TRUE, UINT64_MAX);
    g_rp_wnow[0] = pipe_clock() - w_at;
    // the frame's data (FrameSet, FRAMEPIECES): kept while the pictures are of one frame; a new frame takes the other's, which no
    // picture on the card has now (the one in flight, the other set's, is of g's, and this set's last is done)
    fs_tell();
    if (fs_on() && g_fs_frame != g_frame_serial) {
        fs_swap();
        g_fs_frame = g_frame_serial;
        g_fs_fresh = true;
    }
    w_at = pipe_clock();
    if (frame.queued && !g_two) depth_keep();   // the card is done with the frame before: its rects of the depth, for the game's thread
    // Two frames in flight: the frame before is the one still on the card, and its depth is what one frame in flight kept here.
    // Its first part (depth_send_early's fence: the scene and the depth's copy) is waited for, not all of it: the card goes on
    // with that frame's effects while this one is written. (Its set is g_other's: swapped in for the keep, and back.)
    // Since 2026-12-11 by a thread of its own (depth_thread), which keeps them as soon as the card is done, as here before.
    const bool dk_on = depth_thread_on();   // (says once in the log how it goes)
    if (frame.queued && g_two && g_other.depth_new && g_other.fence) {
        if (dk_on) {
            depth_async(g_other.depth_early ? g_other.depth_fence : g_other.fence);
        } else {
            slot_swap();
            vkWaitForFences(g.dev, 1, g.depth_early ? &g.depth_fence : &g.fence, VK_TRUE, UINT64_MAX);
            depth_keep();
            slot_swap();
        }
    }
    g_rp_wnow[1] = w_join + (pipe_clock() - w_at);
    w_at = pipe_clock();
    free_dead_textures();
    g_rp_wnow[2] = pipe_clock() - w_at;
    const double wait_ms = cpu_lap();
    // The buffers that grow, now that the GPU is done with the last frame. The vertices first: if their buffer is another now,
    // this frame was made for the old one and is not drawn.
    native_limit(NL_OWN_VERTS, bytes + index_bytes, g.vb_in_vram ? g.vb_side : kMaxBytes);
    if (g.vb_in_vram && vertices_grow(frame, bytes + index_bytes)) return false;
    if (!g.vb_in_vram && bytes + index_bytes > kMaxBytes) {
        static int told;
        if (told++ < 5) fprintf(g_hle_log, "native: %zu vertices, %zu indices are more than a frame can take; not drawn\n", frame.vertices.size(), frame.indices.size());
        return false;
    }
    if (g.staging_want > g.staging_cap && !staging_room(g.staging_want)) {
        if (!g.staging_refused || g.staging_want < g.staging_refused) g.staging_refused = g.staging_want;
        fprintf(g_hle_log, "native: no memory to upload a texture of %llu KB through: it stays as it is\n", (unsigned long long)(g.staging_want >> 10));
    }
    g.staging_want = 0;
    // ("written once": the first half of the buffers is the pieces', with room for the frame's view cut otherwise in some pictures,
    // the second the picture's own)
    if (g.can_merge) {
        const uint32_t k = fs_on() ? 4 : g_reuse_on ? 3 : 1, kc = fs_on() ? 4 : g_reuse_on ? 2 : 1;      // (FRAMEPIECES: a quarter each set's own)
        // and the shadow map's casters in runs (cast_merge): a DrawData each and their commands, in the picture's own half
        uint32_t cast_d = 0, cast_c = 0;
        if (cast_merge() && frame.shadow_level)
            for (const NativeShadowCaster &c : frame.casters)
                if (c.draw < frame.draws.size()) cast_d++, cast_c += c.ranges ? c.ranges : frame.draws[c.draw].ranges ? frame.draws[c.draw].ranges : 1;
        merge_room((uint32_t)frame.draws.size() * k + cast_d * kc, (uint32_t)(frame.ranges.size() + frame.draws.size()) * k + cast_c * kc);
    }
    if (g_pic_last) {
        const VkDeviceSize depth_bytes = depth_rects_bytes(frame);
        native_limit(NL_DEPTH, depth_bytes, g.depth_cap);
        depth_room(depth_bytes);
    }
    vkResetFences(g.dev, 1, &g.fence);
    gpu_times_read();
    pass_ts_read();
    parts_read();
    deep_read();
    copy_times_read();
    dp_read();
    compare_pictures();
    if (!vertex_room(bytes + fresh_bytes + index_bytes + 4)) {
        g.failed = true;
        fprintf(g_hle_log, "native: no memory for the vertices\n");
        return false;
    }
    LARGE_INTEGER c0, c1, cf;
    QueryPerformanceCounter(&c0);
    // The frame's vertices are in the GPU's buffer already (both sets share it) when a picture of this frame before put them there
    // ("once a frame" above): not copied again
    static VkBuffer vb_of;
    const bool vb_have = g_frame_once && g.vb_in_vram && g_vb_serial == g_frame_serial && vb_of == g.vb_dev;
    // the host's copy: the frame's own vertices, the cache's new ones, the indices
    if (bytes && !vb_have) memcpy(g.vb_map, frame.vertices.data(), bytes);
    if (fresh_bytes && !vb_have) memcpy((char *)g.vb_map + bytes, frame.fresh.data(), fresh_bytes);
    if (index_bytes && !vb_have) memcpy((char *)g.vb_map + bytes + fresh_bytes, frame.indices.data(), index_bytes);
    QueryPerformanceCounter(&c1);
    QueryPerformanceFrequency(&cf);
    g_copy_cpu[0] += (double)(c1.QuadPart - c0.QuadPart) * 1000.0 / (double)cf.QuadPart;
    if (!vb_have) g_fresh_bytes += fresh_bytes;
    uploaded = true;
    g.vb = g.vb_in_vram ? g.vb_dev : g.vb_stage;
    // in the GPU's buffer: right after the frame's own vertices (with no indices, anywhere inside the buffer will do)
    g.draw_idx_off = g.vb_in_vram ? g.dyn_off + (index_bytes ? bytes : 0) : bytes + fresh_bytes;
    g.draw_dyn_first = g.vb_in_vram ? g.cache_verts : 0;
    size_t light_bytes = frame.lights.size() * sizeof(NativeLight);
    native_limit(NL_LIGHTS, frame.lights.size(), g.light_cap / sizeof(NativeLight));
    if (!lights_room(light_bytes)) {
        static int told;
        if (told++ < 5) fprintf(g_hle_log, "native: %zu lights are more than a frame can have: none of them this frame\n", frame.lights.size());
        light_bytes = 0;
    }
    // and the set's copy of the lights, the same for all the frame's pictures: once a frame for each set
    RecCache &lrc = *g_rc;
    const bool lights_have = g_frame_once && light_bytes && lrc.lights_serial == g_frame_serial && lrc.lights_of == g.lights && lrc.lights_bytes == light_bytes;
    if (light_bytes && !lights_have) memcpy(g.lights_map, frame.lights.data(), light_bytes);
    const double copy_ms = cpu_lap();
    g_rp_at = pipe_clock();                 // (the recording's phases from here: the renderer's thread's line)
    memset(g_rp_now, 0, sizeof g_rp_now);
    g_rp_seg_ms = 0;
    g_rp_seg_written = g_rp_seg_found = g_rp_seg_run = 0;
    g_rp_seg_us = 0;
    g_rp_seg_slots = 0;
    deep_frame_begin();                     // (2026-12-16: this picture the deep one?)
    vkResetCommandBuffer(g.cmd, 0);
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    vkBeginCommandBuffer(g.cmd, &bi);
    deep_cb_begin("the frame's start: the uploads, the shadow map, the mirror and the reflections");
    if (g_two) {
        // the frame before may still be on the card: all of it done, its writes seen, before anything of this one (its images,
        // the vertex cache, the GPU's copy of the vertices are this frame's too)
        VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    }
    gpu_mark(0, true);
    // the host's copies into the GPU's memory, before anything is drawn from them
    {
        bool copied = false;
        if (!g_copy_pool) {
            VkQueryPoolCreateInfo qi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qi.queryCount = 2;
            vkCreateQueryPool(g.dev, &qi, nullptr, &g_copy_pool);
        }
        g_copy_written = false;
        if (g_copy_pool) {
            vkCmdResetQueryPool(g.cmd, g_copy_pool, 0, 2);
            vkCmdWriteTimestamp(g.cmd, g_two ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_copy_pool, 0);
        }
        if (g.vb_in_vram && !vb_have) {
            g_vb_serial = g_frame_serial;
            vb_of = g.vb_dev;
            std::vector<VkBufferCopy> regions;
            if (bytes) regions.push_back({0, g.dyn_off, bytes});
            for (const NativeFreshRun &r : frame.fresh_runs)
                if (r.count)
                    regions.push_back({bytes + (VkDeviceSize)r.src * sizeof(NativeVertex), (VkDeviceSize)r.dst * sizeof(NativeVertex),
                                       (VkDeviceSize)r.count * sizeof(NativeVertex)});
            if (index_bytes) regions.push_back({bytes + fresh_bytes, g.dyn_off + bytes, index_bytes});
            if (!regions.empty()) {
                vkCmdCopyBuffer(g.cmd, g.vb_stage, g.vb_dev, (uint32_t)regions.size(), regions.data());
                copied = true;
            }
        }
        if (light_bytes) lrc.lights_serial = g_frame_serial, lrc.lights_of = g.lights, lrc.lights_bytes = light_bytes;
        if (light_bytes && g.lights != g.lights_stage && !lights_have) {
            VkBufferCopy c = {0, 0, light_bytes};
            vkCmdCopyBuffer(g.cmd, g.lights_stage, g.lights, 1, &c);
            copied = true;
        }
        if (copied) {
            VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            mb.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, 0, 1, &mb,
                                 0, nullptr, 0, nullptr);
        }
        if (g_copy_pool) {
            vkCmdWriteTimestamp(g.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_copy_pool, 1);
            g_copy_written = true;
            g_copy_variant = 0;
        }
    }
    part_mark(GP_OBJ_UP);                   // (2026-12-16: inside "uploads", the line "inside the parts")
    obj_upload(frame);                      // the world's objects by the card: the registry's new strips, the jobs, the strips picked
    part_mark(GP_OBJ_CULL);
    obj_cull(frame);                        // (stage 7: with occluders, each picture's draws behind their depth)
    part_mark(GP_UPLOAD);
    obj_cat_bind();                         // (as index lists: the catalog's set's vertex buffer for PULL)
    g.frame++;
    native_limit(NL_MERGE_DRAWS, g_merge_seen_d, g.draws_cap);      // the picture before's
    native_limit(NL_MERGE_CMDS, g_merge_seen_c, g.cmds_cap);
    own_room(false);                        // (reuse_begin: by pieces, the second half)
    pull_begin();                           // S2: the set's buffers for the runs drawn as one draw, and the picture's first point
    pull_point();
    g_ab = g_ab_on ? (int)(g.frame & 1) : 0;
    g_dp_now = false;
    if (g_dp_on && g.frame % (uint32_t)g_dp_period == 0) {
        if (!g_dp_pool) {
            VkQueryPoolCreateInfo qi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qi.queryCount = kDpMax;
            vkCreateQueryPool(g.dev, &qi, nullptr, &g_dp_pool);
            if (g_stats_query && vkCmdBeginQuery && vkCmdEndQuery) {
                qi.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS;
                qi.pipelineStatistics = VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT;
                if (vkCreateQueryPool(g.dev, &qi, nullptr, &g_dp_stat_pool)) g_dp_stat_pool = VK_NULL_HANDLE;
            }
        }
        if (g_dp_pool) {
            vkCmdResetQueryPool(g.cmd, g_dp_pool, 0, kDpMax);
            if (g_dp_stat_pool) vkCmdResetQueryPool(g.cmd, g_dp_stat_pool, 0, kDpMax);
            g_dp_now = true;
            g_dp_pending = true;
            g_dp_open = false;
            g_dp_fresh = true;
            g_dp_frame = g.frame;
            g_dp_n = 0;
        }
    }
    VkDeviceSize staged = 0;
    {   // the textures decoded for this frame, and what an earlier one had no room for, in the order they were decoded
        // Frames that were not drawn (a change of settings, the cache emptied) leave their uploads here, and a texture that changes every
        // frame (a menu's animation, a movie) is then here several times: only its newest is the texture now
        // The levels the setting's filter needs (more_levels) made first for all of them at once, on the workers (2026-12-03, "no
        // drops": a track's start or a car's skins came with a picture held up by them). The same levels: each texture's own sums,
        // in the same rounding (the workers' and this thread's are the EE's, cores.cpp); upload_texture then finds them made.
        // HP2_TEXJOBS=0: there, one after another, as before.
        static const bool tex_jobs = !(getenv("HP2_TEXJOBS") && atoi(getenv("HP2_TEXJOBS")) == 0);
        if (tex_jobs && g.smooth && g_tex_pending.size() > 1) {
            static std::vector<NativeTexUpload *> want;
            want.clear();
            for (size_t i = 0; i < g_tex_pending.size(); i++) {
                NativeTexUpload &u = g_tex_pending[i];
                bool newer = false;
                for (size_t later = i + 1; later < g_tex_pending.size() && !newer; later++) newer = g_tex_pending[later].tex == u.tex;
                const VkTex *was = (const VkTex *)u.tex->vk;
                if (!newer && !(was && g.frame - was->born < 120)) want.push_back(&u);
            }
            if (want.size() > 1) jobs_each((int)want.size(), [&](int i, int) { more_levels(*want[(size_t)i]); });
        }
        size_t done = 0;
        for (; done < g_tex_pending.size(); done++) {
            bool newer = false;
            for (size_t later = done + 1; later < g_tex_pending.size() && !newer; later++) newer = g_tex_pending[later].tex == g_tex_pending[done].tex;
            if (!newer && !upload_texture(g_tex_pending[done], staged)) break;
        }
        g_tex_pending.erase(g_tex_pending.begin(), g_tex_pending.begin() + (ptrdiff_t)done);
    }
    for (const NativeDraw &d : frame.draws)
        if (d.tex && d.count && d.tex->vk) ((VkTex *)d.tex->vk)->used = g.frame;
    // what has not been drawn for a quarter of a minute goes, and is decoded again if it comes back. A few a frame: freed all at once every
    // 300 frames, they cost that frame 5 to 16 ms (a vkFreeMemory each), a stutter
    {
        static size_t cursor;
        int freed = 0;
        for (int looked = 0; looked < 64 && !g.textures.empty() && freed < 2; looked++) {
            if (cursor >= g.textures.size()) cursor = 0;
            VkTex *const old = g.textures[cursor];
            bool go = g.frame - old->used > 900;
            if (go && old->owner) {
                // and not one the game's thread has asked for since: its frames run ahead of these, and what it asked for it counts on
                std::lock_guard<std::mutex> hold(g_native_tex_mutex);
                go = frame.number >= old->owner->frame && frame.number - old->owner->frame > 900;
                if (go) {
                    old->owner->vk = nullptr;
                    old->owner->loaded = false;
                    old->owner = nullptr;
                }
            }
            if (go) {
                g_tex_gen++;
                free_texture(old);
                g.textures[cursor] = g.textures.back();
                g.textures.pop_back();
                freed++;
            } else {
                cursor++;
            }
        }
    }
    {   // (build 49) the shared pictures no texture has: 900 frames after the last let go, or the least used first past 96 MB of them
        VkDeviceSize idle = 0;
        for (auto &e : g_shared) idle += e.second.refs ? 0 : e.second.bytes;
        for (;;) {
            auto oldest = g_shared.end();
            for (auto it = g_shared.begin(); it != g_shared.end(); ++it)
                if (!it->second.refs && (oldest == g_shared.end() || g.frame - it->second.idle_since > g.frame - oldest->second.idle_since)) oldest = it;
            if (oldest == g_shared.end() || !(g.frame - oldest->second.idle_since > 900 || idle > 96ull * 1024 * 1024)) break;
            idle -= oldest->second.bytes;
            shared_destroy(oldest->second);
            g_shared.erase(oldest);
        }
        static uint32_t told_at;
        if (g.frame - told_at >= 3600 && (g_shared_made || g_shared_taken)) {
            told_at = g.frame;
            VkDeviceSize all = 0;
            for (auto &e : g_shared) all += e.second.bytes;
            fprintf(g_hle_log, "native: the larger pictures one image each on the GPU (build 49): %llu made, %llu taken with no upload (%.1f MB not "
                               "uploaded), %zu there now (%.1f MB)\n", (unsigned long long)g_shared_made, (unsigned long long)g_shared_taken,
                    g_shared_mb_saved / 1048576.0, g_shared.size(), all / 1048576.0);
        }
    }
    if (frame.road_specular && frame.road_specular->vk) ((VkTex *)frame.road_specular->vk)->used = g.frame;
    if (frame.env_override && frame.env_override->vk) ((VkTex *)frame.env_override->vk)->used = g.frame;
    upload_palettes(frame, staged);
    reuse_begin(frame);                     // "written once": by the frame's pieces? and the picture's own numbers for them
    rec_phase(RP_SETUP);
    native_limit(NL_STAGING, staged, g.staging_cap);
    native_limit(NL_TEXTURES, g.textures.size() * (g.smooth ? 2 : 1), (uint64_t)kTexSets * (1 + g.tex_pools.size()));       // (sets: with g.smooth two a texture, VkTex::exact_set)
    VkDeviceSize zero_vb = 0;
    // the picture between two frames (120) has the mirror and the reflections as the frame before left them: once a frame, not twice.
    // With Reflections at High they are drawn for it too, each draw halfway as the picture's own are (NativeFrame::mid_views).
    trail_begin(frame);                     // above 60: g.prev is the picture one frame before this one
    part_mark(GP_SHADOW_MAP);
    draw_shadow_map(frame);                 // Shadows: High
    part_mark(GP_REFLECT);
    if (g_pic_last || frame.mid_views) {
        draw_env_views(frame, zero_vb);
        all_barrier();
        fold_sphere_map(frame);
        all_barrier();
    }
    gpu_mark(1);
    rec_phase(RP_FIRST);
    kick_early(bi);                         // the working build: the card on it while the scene is written
    rec_phase(RP_KICK);
    static const bool pixab = getenv("HP2_PIXAB") != nullptr;
    const bool compare_now = pixab && g.clip_far && g.frame % 120 == 0;
    for (int round = compare_now ? 0 : 1; round < 2; round++) {
    if (compare_now) g_ab = round == 0 ? 1 : 0;
    VkClearValue clear[2] = {};
    clear[0].color.float32[3] = 128 / 255.0f;   // the frame's alpha on the GS: rgba 00000080
    clear[1].depthStencil.depth = 0;
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = g.pass;
    rb.framebuffer = g.fb;
    rb.renderArea.extent = {(uint32_t)W, (uint32_t)H};
    rb.clearValueCount = 2;
    rb.pClearValues = clear;
    vkCmdBeginRenderPass(g.cmd, &rb, pass_contents());
    // The view, cut at what is laid over it: the frame's effects, each at its draw, and before the first of the port's own
    // particles the copy of the depth they read (fx -1). An effect and the copy at one draw: the effect first.
    struct Cut {
        size_t at;
        int fx;                             // -1 the soft sprites' copy of the depth, -2 the working build's low smoke up to `end`
        size_t end;
        int box[4];                         // -2: the run's sprites on the picture, x0 y0 x1 y1 in pixels (the whole of it: not known)
        bool live;                          // -1: not made, the depth read in place (the depth's own cuts below); -3: the depth written again
    };
    static std::vector<Cut> cuts;
    cuts.clear();
    for (size_t i = 0; i < frame.fx.size(); i++) cuts.push_back({frame.fx[i].at, (int)i, 0, {}});
    g_soft_now = false;
    // The copy is made before the first such particle of EACH view. One copy a frame, before the frame's first, was before
    // player 1's: on a split screen player 2's world was not drawn yet, so player 2's smoke had nothing behind it in the copy
    // and was cut hard by the road, except in the frames where player 1's view had no particle and the first was player 2's:
    // its look went back and forth with what the other view showed (the user, 2026-11-23: "the particles flicker for player 2").
    // Particles: Optimized's dropped sprites (kSoftDropFlag): the last draw of the players' picture that blends by the frame's alpha
    g_ad_last = -1;
    for (size_t i = 0; i < frame.draws.size(); i++) {
        const NativeDraw &d = frame.draws[i];
        if (d.count && (d.target <= 4 || d.target == 6) && (d.blend == NB_DEST || d.blend == NB_LERP_DEST)) g_ad_last = (int64_t)i;
    }
    if (g.soft_ok) {
        uint32_t views = 0;                 // by the target's number: its copy is asked for
        for (size_t i = 0; i < frame.draws.size(); i++) {
            const NativeDraw &d = frame.draws[i];
            if (!d.count || !(d.flags & kSoftKinds) || d.target > 4 || d.depth_write || d.blend == NB_OPAQUE) continue;
            if (views >> d.target & 1) continue;
            views |= 1u << d.target;
            size_t where = 0;
            while (where < cuts.size() && cuts[where].at <= i) where++;
            cuts.insert(cuts.begin() + where, Cut{i, -1, 0, {}});
        }
    }
    // the working build's Optimized (2026-12-02, the user's trial): each run of the picture's soft sprites one after another
    // (the smoke's two blends, nothing else of the picture's drawn between them, no cut inside) goes into the smoke's image at 1 / 2
    // or 1 / 4 of the picture, and that is laid over the picture where the run ends: the picture's order kept, run by run. Not
    // with multisampling.
    const int smoke_s = g.smoke_ok && g.soft_ok ? native_smoke_scale() : 1;
    unsigned smoke_runs = 0;
    unsigned smoke_full_runs = 0;           // runs small enough to be drawn in the picture itself
    if (smoke_s > 1) {
        size_t from = SIZE_MAX;
        for (const Cut &c : cuts)
            if (c.fx == -1) from = std::min(from, c.at);
        static std::vector<Cut> runs;
        runs.clear();
        // Where a run's sprites are on the picture and how many pixels they cover, all of them (2026-12-02, the user's "further"):
        // his log had the smoke at 1.8 ms in frames with almost none of it (3.9 runs, 0.07 M pixels of the image) - each run costs
        // two passes' ends and the laying over of the whole picture, about 0.45 ms on the UHD 630 whatever it holds. A run of few
        // pixels (smoke far off) is drawn in the picture itself, as Advanced draws it: cheaper, and its small puffs as sharp as there
        // (they were what shimmered most at 1 / 4). Over the rest the laying over is cut to the run's own rectangle.
        float rox, rsx, rsy;
        active_region(frame, rox, rsx, rsy);
        static const double small_px = getenv("HP2_SMOKEFULL") ? atof(getenv("HP2_SMOKEFULL")) : 500000.0;
        float bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
        double area = 0;
        bool known = true, boxed = false;
        // a sprite of the port's (kSoft2dFlag, its own vertices, a 2D matrix): its triangles' corners as native.vert places them
        auto add_draw = [&](const NativeDraw &d) {
            if (!(d.flags & kSoft2dFlag) || (d.flags & kParticleFlag) || d.indexed || d.ranges || d.clip_local || d.count % 3 ||
                (size_t)d.first + d.count > frame.vertices.size() || (d.mid_verts && (size_t)d.mid_first + d.count > frame.vertices.size())) {
                known = false;
                return;
            }
            float c[16];
            picture_clip(c, d);
            if (c[3] != 0.0f || c[7] != 0.0f || c[11] != 0.0f || c[15] != 1.0f) {
                known = false;
                return;
            }
            const float vx = rox + d.view[0] * rsx, vy = d.view[1] * rsy, vw = d.view[2] * rsx, vh = d.view[3] * rsy;
            // the frame's place, the halfway copy's, and this picture's own (native.vert: before halfway the line goes past the copy)
            const bool here = g_between && g_pic_f < 1.0f && d.mid_verts;
            const float t = 2.0f * g_pic_f - 1.0f;
            for (int pass = 0; pass < (d.mid_verts ? (here ? 3 : 2) : 1); pass++) {
                const NativeVertex *v = &frame.vertices[pass == 1 ? d.mid_first : d.first], *h = &frame.vertices[d.mid_first];
                for (uint32_t i = 0; i < d.count; i += 3) {
                    float px[3], py[3];
                    for (int j = 0; j < 3; j++) {
                        NativeVertex q = v[i + j];
                        if (pass == 2) {            // MID_W's line in the clip space, else the straight one on the screen
                            const NativeVertex &m = h[i + j];
                            const float den = (d.flags & kMidWFlag) ? 1.0f + t * (m.w - 1.0f) : 1.0f, k = (d.flags & kMidWFlag) ? m.w : 1.0f;
                            if (den <= 1.0e-4f) continue;
                            q.x = (m.x + t * (k * q.x - m.x)) / den, q.y = (m.y + t * (k * q.y - m.y)) / den, q.z = (m.z + t * (k * q.z - m.z)) / den;
                        }
                        px[j] = vx + (c[0] * q.x + c[4] * q.y + c[8] * q.z + c[12] + 1.0f) * 0.5f * vw;
                        py[j] = vy + (c[1] * q.x + c[5] * q.y + c[9] * q.z + c[13] + 1.0f) * 0.5f * vh;
                        if (!boxed) bx0 = bx1 = px[j], by0 = by1 = py[j], boxed = true;
                        bx0 = std::min(bx0, px[j]), bx1 = std::max(bx1, px[j]);
                        by0 = std::min(by0, py[j]), by1 = std::max(by1, py[j]);
                    }
                    if (pass == 0) area += 0.5 * fabs((double)(px[1] - px[0]) * (py[2] - py[0]) - (double)(px[2] - px[0]) * (py[1] - py[0]));
                }
            }
        };
        size_t start = SIZE_MAX, end = 0, ci = 0;
        auto close = [&] {
            if (start != SIZE_MAX && (!known || area >= small_px)) {
                Cut r{start, -2, end, {-2, -2, -2, -2}};
                if (known && boxed) {       // a texel of the image is S pixels, and the laying over reads one round: two of margin
                    const float m = 2.0f * (float)smoke_s + 2.0f;
                    r.box[0] = (int)std::max(floorf(bx0 - m), 0.0f), r.box[1] = (int)std::max(floorf(by0 - m), 0.0f);
                    r.box[2] = (int)std::min(ceilf(bx1 + m), (float)W), r.box[3] = (int)std::min(ceilf(by1 + m), (float)H);
                }
                runs.push_back(r);
            } else if (start != SIZE_MAX) {
                smoke_full_runs++;
            }
            start = SIZE_MAX;
            known = true, boxed = false, area = 0;
        };
        for (size_t i = from; i < frame.draws.size(); i++) {
            while (ci < cuts.size() && cuts[ci].at < i) ci++;
            if (ci < cuts.size() && cuts[ci].at == i) close();
            const NativeDraw &d = frame.draws[i];
            const bool mine = d.target <= 4 || (d.target == 6 && !frame.env_override);
            if (!d.count || !mine) continue;
            const bool low = d.target <= 4 && (d.flags & kSoftKinds) && !d.depth_write && (d.blend == NB_ALPHA || d.blend == NB_ADD) &&
                             !(d.flags & (0x40 | 0x100));
            if (!low) {
                close();
                continue;
            }
            add_draw(d);
            if (start == SIZE_MAX) start = i;
            end = i + 1;
        }
        close();
        for (const Cut &r : runs) {
            size_t where = 0;
            while (where < cuts.size() && cuts[where].at <= r.at) where++;
            cuts.insert(cuts.begin() + where, r);
        }
        smoke_runs = (unsigned)runs.size();
    }
    {   // how many runs a frame on the mean, in the log now and then
        static unsigned long long frames, all, full;
        frames++, all += smoke_runs, full += smoke_full_runs;
        if (smoke_s > 1 && frames >= 600) {
            fprintf(g_hle_log, "native: smoke at 1/%d: %.1f runs a frame on the mean, %.1f more small enough for the picture itself\n", smoke_s,
                    (double)all / (double)frames, (double)full / (double)frames);
            frames = all = full = 0;
        }
    }
    // The soft sprites' depth with no copy (2026-12-03): when the frame's last cut is the copy for the soft sprites and no draw from
    // there on writes the depth, the depth stays as it was at the copy till the picture's pass ends, so the sprites read the depth
    // itself, held read-only in the pass (pass_ro), and the copy (0.92 ms at 1920x1080 on the UHD 630, 3.40 at 3840x2160) is not
    // made: the same depth read, the same picture. Else the copy as before. One sample only (soft_live_set); HP2_SOFTLIVE=0: off.
    // Since 2026-12-04 (the user's "Да, делай оба": in his D3D11 log 600 copies in 600 frames, none read in place) also when other
    // cuts follow the copy: the game's effects (the fog, the shadows laid on, AO, Bloom ...) only read the depth, by its own view
    // between the passes (draw_fx), and the low smoke's runs (Optimized) read it as their sprites and their laying over do; so from
    // the first copy on, with no draw there writing the depth, the depth is what it was at the copy to the picture's end, every
    // pass of the picture after it is pass_ro, and the low smoke reads the depth itself (its pass: the layout moved to read-only
    // and back). The same depth read, the same picture.
    // Since 2026-12-04 later (the user's "Да, делай для всех режимов", for the split screen: player 1's copy stayed, as player 2's
    // world writes the depth after player 1's smoke) by each copy on its own: a copy's sprites are those up to the next copy (the
    // next view's), and the copy is left out when no draw of the picture writes the depth from the copy to the last of them that
    // reads it (a soft sprite: kSoftKinds; the low smoke's runs are such sprites, and their laying over is at their run's end). The
    // depth is then what it was at the copy for every one of them. From the copy on the picture's passes are pass_ro, up to the
    // first draw after those sprites that writes the depth (the next view's world): there a cut of its own (-3) ends the pass and
    // the picture goes on writing the depth (pass_load). Nothing reads the copy from there to the next copy, which is again left out
    // or made by the same rule. Exact by the draws' order alone, whatever the views' places on the picture.
    g_soft_live = false;
    g_soft_live_now = false;
    for (Cut &c : cuts) c.live = false;
    if (g.soft_live_set) {
        const auto mine = [&](const NativeDraw &d) { return d.count && (d.target <= 4 || (d.target == 6 && !frame.env_override)); };
        static std::vector<size_t> writes_again;
        writes_again.clear();
        for (size_t k = 0; k < cuts.size(); k++) {
            if (cuts[k].fx != -1) continue;
            size_t seg_end = frame.draws.size();
            for (size_t n = k + 1; n < cuts.size(); n++)
                if (cuts[n].fx == -1) {
                    seg_end = cuts[n].at;
                    break;
                }
            const size_t from = cuts[k].at;
            size_t last = SIZE_MAX;         // the last draw that reads this copy
            for (size_t i = from; i < seg_end; i++) {
                const NativeDraw &d = frame.draws[i];
                if (mine(d) && (d.flags & kSoftKinds) && !d.depth_write) last = i;
            }
            bool live = true;
            if (last != SIZE_MAX)
                for (size_t i = from; i <= last; i++)
                    if (mine(frame.draws[i]) && frame.draws[i].depth_write) {
                        live = false;
                        break;
                    }
            if (!live) continue;
            cuts[k].live = true;
            g_soft_live = true;
            // the first draw after those that writes the depth: back to writing it there (in this view's stretch; past it the next copy decides)
            for (size_t i = last == SIZE_MAX ? from : last + 1; i < seg_end; i++)
                if (mine(frame.draws[i]) && frame.draws[i].depth_write) {
                    writes_again.push_back(i);
                    break;
                }
        }
        for (size_t at : writes_again) {    // (before any other cut at that draw: the pass that follows it writes the depth)
            size_t where = 0;
            while (where < cuts.size() && cuts[where].at < at) where++;
            cuts.insert(cuts.begin() + where, Cut{at, -3, 0, {}, false});
        }
    }
    {   // how often, in the log now and then
        static unsigned long long frames, copies, lives;
        frames++;
        for (const Cut &c : cuts) copies += c.fx == -1, lives += c.fx == -1 && c.live;
        if (frames >= 600) {
            if (copies) fprintf(g_hle_log, "native: soft sprites' depth: %llu copies in 600 frames, %llu of them not made (read in place)\n", copies, lives);
            frames = copies = lives = 0;
        }
    }
    // "Written once": the pieces of the views below that the set has not written yet this frame, all of them at once on the
    // workers, by the same way through the cuts as the loop below goes (with the copy of the depth the soft sprites go as balls)
    if (g_reuse) {
        static std::vector<SegKey> plan;
        plan.clear();
        size_t p_at = 0;
        bool p_soft = g_soft_now, p_live = false;
        for (const Cut &cut : cuts) {
            const NativeFx *f = cut.fx >= 0 ? &frame.fx[cut.fx] : nullptr;
            if (f && fx_palette(f->kind) && fx_row(frame, (size_t)cut.fx) >= g.palette_rows) continue;
            if (cut.at < p_at) continue;
            seg_pieces(plan, g.pass, 1, W, H, p_at, std::min(cut.at, frame.draws.size()), seg_state(p_soft, g_soft_rvm, 0, p_live));
            p_at = cut.at;
            if (cut.fx == -2) {
                const int lw = std::max(W / smoke_s, 1), lh = std::max(H / smoke_s, 1);
                seg_pieces(plan, g.smoke_pass, 1, lw, lh, cut.at, std::min(cut.end, frame.draws.size()), seg_state(p_soft, g_soft_rvm, smoke_s, p_live));
                p_at = cut.end;
                continue;
            }
            if (cut.fx == -3) {             // the depth written again (above)
                p_live = false;
                continue;
            }
            if (!f) p_soft = true;
            if (!f) p_live = cut.live;
        }
        seg_pieces(plan, g.pass, 1, W, H, p_at, frame.draws.size(), seg_state(p_soft, g_soft_rvm, 0, p_live));
        segs_prepare(frame, plan);
    }
    size_t at = 0;
    g_prev_taken = false;
    // (stage D, 3.) an effect draw_fx alone draws, its palette's row had: one that may follow the one before in its stop of the scene
    const auto fx_plain = [&](const Cut &c) {
        if (c.fx < 0) return false;
        const NativeFx &e = frame.fx[(size_t)c.fx];
        if (fx_palette(e.kind) && fx_row(frame, (size_t)c.fx) >= g.palette_rows) return false;
        if (e.kind == FX_PREV || e.kind == FX_AO_WORLD) return false;
        return !(e.kind == FX_SHADOW && g.samples != VK_SAMPLE_COUNT_1_BIT && g.shadow_ms_pipeline);
    };
    bool fx_open = false;                   // the last effect left the scene's pass ended and the depth turned to be read
    for (size_t ci = 0; ci < cuts.size(); ci++) {
        const Cut &cut = cuts[ci];
        const NativeFx *f = cut.fx >= 0 ? &frame.fx[cut.fx] : nullptr;
        const int row = f ? fx_row(frame, (size_t)cut.fx) : -1;
        if (f && fx_palette(f->kind) && row >= g.palette_rows) continue;        // no row of the palette image for it
        if (cut.at < at) continue;          // out of order: not this way
        if (!fx_open) seg_draw(frame, g.pass, 1, W, H, at, cut.at);            // (open: at the same draw, nothing between)
        at = cut.at;
        if (cut.fx == -2) {                 // the working build's low smoke: the run into the smoke's image, then that over the picture
            part_mark(GP_SMOKE);
            end_pass(g.cmd);
            pass_barrier();
            VkClearValue none = {};
            none.color.float32[3] = 1.0f;   // all of the picture behind still shows
            // the depth read in place: its sprites read it by soft_live_set, in its read-only layout
            if (g_soft_live_now) depth_barrier(VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
            VkRenderPassBeginInfo kb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            kb.renderPass = g.smoke_pass;
            kb.framebuffer = g.smoke_fb;
            const uint32_t lw = (uint32_t)std::max(W / smoke_s, 1), lh = (uint32_t)std::max(H / smoke_s, 1);
            kb.renderArea.extent = {lw, lh};
            kb.clearValueCount = 1;
            kb.pClearValues = &none;
            vkCmdBeginRenderPass(g.cmd, &kb, pass_contents());
            g_smoke_low = smoke_s;
            seg_draw(frame, g.smoke_pass, 1, (int)lw, (int)lh, cut.at, cut.end);
            g_smoke_low = 0;
            end_pass(g.cmd);
            pass_barrier();
            if (g_soft_live_now) depth_barrier(VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
            rb.renderPass = g_soft_live_now ? g.pass_ro : g.pass_load;
            vkCmdBeginRenderPass(g.cmd, &rb, pass_contents());
            in_pass(g.pass_load, [&] {
            VkViewport whole = {0, 0, (float)W, (float)H, 0, 1};
            VkRect2D all = {{0, 0}, {(uint32_t)W, (uint32_t)H}};
            if (cut.box[0] != -2) {         // the run's own rectangle (above): past it the image is clear, nothing to lay over
                if (cut.box[2] <= cut.box[0] || cut.box[3] <= cut.box[1]) all.extent = {0, 0};      // (then not drawn: below)
                else all = {{cut.box[0], cut.box[1]}, {(uint32_t)(cut.box[2] - cut.box[0]), (uint32_t)(cut.box[3] - cut.box[1])}};
            }
            vkCmdSetViewport(g.cmd, 0, 1, &whole);
            vkCmdSetScissor(g.cmd, 0, 1, &all);
            vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.smoke_mix_pipeline);
            const VkDescriptorSet mix_sets[2] = {g.smoke_set, g_soft_live_now ? g.soft_live_set : g.soft_set};
            vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.smoke_mix_layout, 0, 2, mix_sets, 0, nullptr);
            // a pixel of the picture at x reads the image at x / scale; never past what the run drew (the last texel's middle)
            const float k[8] = {1.0f / ((float)smoke_s * (float)g.smoke_w), 1.0f / ((float)smoke_s * (float)g.smoke_h),
                                ((float)lw - 0.5f) / (float)g.smoke_w, ((float)lh - 0.5f) / (float)g.smoke_h,
                                (float)smoke_s, (float)lw, (float)lh, 0.0f};
            vkCmdPushConstants(g.cmd, g.smoke_mix_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof k, k);
            if (all.extent.width && all.extent.height) vkCmdDraw(g.cmd, 3, 1, 0, 0);
            });
            at = cut.end;
            g_dp_fresh = true;
            continue;
        }
        if (cut.fx == -3) {                 // past the sprites that read the depth in place: the picture writes the depth again
            end_pass(g.cmd);
            pass_barrier();
            g_soft_live_now = false;
            rb.renderPass = g.pass_load;
            vkCmdBeginRenderPass(g.cmd, &rb, pass_contents());
            g_dp_fresh = true;
            continue;
        }
        dp_mark((uint32_t)cut.at, DP_FX, f ? (uint32_t)f->kind : (uint32_t)DP_FX_SOFT_DEPTH, false);      // (HP2_DRAWPROF: what follows is the effect's)
        part_mark(f ? part_of_fx(f->kind) : GP_SOFT_DEPTH);
        if (!fx_open) end_pass(g.cmd);
        bool resolved = false;              // the effect went over the resolved picture: it has to go back into the samples
        const bool live = !f && cut.live;
        if (live) {                         // no copy: the pass below holds the depth read-only, and the sprites read it
            pass_barrier();
            g_soft_now = true;
            g_soft_live_now = true;
        } else if (!f) {
            copy_depth_soft();
            g_soft_now = true;
            g_soft_live_now = false;        // (this view's sprites read the copy, the passes write the depth)
        } else if (f->kind == FX_PREV) {
            pass_barrier();
            if (round == 1) prev_take(frame, true);         // (HP2's A/B picture's first round: the copy at the second's)
        } else if (f->kind == FX_AO_WORLD) {
            copy_depth_world(frame, *f);
        } else if (f->kind == FX_SHADOW && g.samples != VK_SAMPLE_COUNT_1_BIT && g.shadow_ms_pipeline) {
            draw_shadows_samples(frame, *f);
        } else {
            // (stage D, 3.) the next effect at this same draw follows at once: no pass of the scene between, the depth left to be read
            const bool join = g_fx_chain && g.samples == VK_SAMPLE_COUNT_1_BIT && ci + 1 < cuts.size() && cuts[ci + 1].at == cut.at &&
                              fx_plain(cuts[ci + 1]);
            g_fxd_in = fx_open;
            g_fxd_keep = join;
            draw_fx(frame, *f, row);
            g_fxd_in = g_fxd_keep = false;
            if (g.samples != VK_SAMPLE_COUNT_1_BIT) copy_scene(), resolved = true;
            if (join) {
                fx_open = true;
                g_fxd_joined++;
                continue;
            }
        }
        fx_open = false;
        rb.renderPass = g_soft_live_now ? g.pass_ro : g.pass_load;     // (from the depth read in place on, every pass of the picture)
        vkCmdBeginRenderPass(g.cmd, &rb, pass_contents());
        if (resolved) in_pass(g.pass_load, [&] {
            // the effect went on the resolved picture: back into every sample. The edges drawn so far stay as they were resolved
            VkViewport whole = {0, 0, (float)W, (float)H, 0, 1};
            VkRect2D all = {{0, 0}, {(uint32_t)W, (uint32_t)H}};
            vkCmdSetViewport(g.cmd, 0, 1, &whole);
            vkCmdSetScissor(g.cmd, 0, 1, &all);
            vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.restore_pipeline);
            vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.restore_layout, 0, 1, &g.restore_set, 0, nullptr);
            vkCmdDraw(g.cmd, 3, 1, 0, 0);
        });
        g_dp_fresh = true;
        part_mark(GP_DRAWS);
    }
    seg_draw(frame, g.pass, 1, W, H, at);
    g_soft_now = false;
    g_soft_live_now = false;
    g_merge_seen_d = g_reuse ? g_rc->merge_draws + (g.merge_draws - g_own_draws_at) : g.merge_draws - g_own_draws_at;     // (the limits' log)
    g_merge_seen_c = g_reuse ? g_rc->merge_cmds + (g.merge_cmds - g_own_cmds_at) : g.merge_cmds - g_own_cmds_at;
    if (native_vk_d3d11()) merge_why(frame);
    if (g_merge_stat && ++g_ms.frames >= 600) {
        const double n = (double)g_ms.frames;
        fprintf(g_hle_log, "mergestat: a frame's main picture: %.0f draws (%.0f of one pass, %.0f opaque), %.0f passes with %.0f changes of pipeline and %.0f of "
                           "texture, %.0f draw calls; in runs alike but for the matrix and the light: %.0f\n",
                g_ms.draws / n, g_ms.singles / n, g_ms.opaque / n, g_ms.passes / n, g_ms.pipelines / n, g_ms.sets / n, g_ms.calls / n, g_ms.runs / n);
        fprintf(g_hle_log, "mergestat: why not merged, a frame: %.0f could go into runs; not: the road's second pass %.0f, the sphere map %.0f, "
                           "laid on twice (DEST) %.0f, a blend whose alpha is read %.0f, indexed with no ranges %.0f, a picture between with own "
                           "vertices %.0f, no room %.0f, merging off %.0f. The runs: %.0f (draw calls for those %.0f draws), each begun after a draw "
                           "not merged or a new view %.0f, by another pipeline %.0f, another texture %.0f, another view %.0f, other state (flags, "
                           "TFX, LOD, mode, alpha test) %.0f (flags %.0f, TFX %.0f, LOD %.0f, mode %.0f, alpha test %.0f), the rest (factor, scroll, snap, "
                           "filter, indices) %.0f; the game's own flags each draw's: %s\n",
                g_ms.elig / n, g_ms.n_road / n, g_ms.n_sphere / n, g_ms.n_dest / n, g_ms.n_alpha / n, g_ms.n_indexed / n, g_ms.n_mid / n,
                g_ms.n_room / n, g_ms.n_off / n, g_ms.m_runs / n, g_ms.elig / n, g_ms.b_start / n, g_ms.b_pipe / n, g_ms.b_set / n, g_ms.b_view / n,
                g_ms.b_state / n, g_ms.b_flags / n, g_ms.b_tfx / n, g_ms.b_lod / n, g_ms.b_mode / n, g_ms.b_atest / n, g_ms.b_rest / n,
                g_merge_flags ? "yes" : "no (HP2_MERGEFLAGS=0)");
        memset(&g_ms, 0, sizeof g_ms);
    }
    dp_mark((uint32_t)frame.draws.size(), DP_END, 0, false);
    end_pass(g.cmd);
    pass_barrier();
    if (compare_now) copy_color_to(round == 0 ? 1 : 0);
    }
    if (compare_now) g_cmp_pending = true;
    gpu_mark(2);
    rec_phase(RP_SCENE);
    g_fx_count += frame.fx.size();
    // what the next frame's DisplayBlendPrevious reads, if this one asked for it, where FX_PREV did not take it already (prev_take)
    if (!g_prev_taken) prev_take(frame, frame_wants_prev(frame));
    g_prev_taken = false;
    if (g_pic_last) {
        copy_depth_rects(frame);
        g.depth_early = false;
        if (!g.depth_places.empty()) depth_send_early(frame, bi);
    }
    g_opaque_done = false;
    g_final = g.color;
    rec_phase(RP_DEPTH);
    part_mark(GP_SMAA);
    smaa_picture();
    part_mark(GP_POST);
    grade_picture(frame);
    gpu_mark(3);
    // HP2_MIDSHOTS=1: the pictures taken are those drawn between (for looking at them), not the frames' own
    static const bool shots_asked = getenv("HP2_NATIVESHOT") != nullptr, mid_shots = getenv("HP2_MIDSHOTS") != nullptr;
    const bool shots = shots_asked && (!frame.doubled || g_pic_last != mid_shots);
#ifdef HP2_DEBUGCAM
    const bool photo = g_photo_state == 1 && g_pic_last;
    if (photo) {
        g_photo_from = frame.wide ? 0 : (W - W43) / 2;
        g_photo_across = frame.wide ? W : W43;
        g_photo_rows = H * 444 / 448;
        g_photo_state = 2;
    }
    if (shots || photo) {
#else
    if (shots) {
#endif
        VkBufferImageCopy copy = {};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {(uint32_t)W, (uint32_t)H, 1};
        all_barrier();                      // after the passes that wrote the picture
        VkImage from = g_final ? g_final : g.color;
        if (g.shot8) {                      // half floats (Bloom): to 8 bits by a blit, which clamps as the window's does
            image_barrier(g.shot8, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkImageBlit bl = {};
            bl.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            bl.srcOffsets[1] = {W, H, 1};
            bl.dstSubresource = bl.srcSubresource;
            bl.dstOffsets[1] = {W, H, 1};
            vkCmdBlitImage(g.cmd, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.shot8, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_NEAREST);
            image_barrier(g.shot8, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            from = g.shot8;
        }
        vkCmdCopyImageToBuffer(g.cmd, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.readback, 1, &copy);
    }
    // the window: its size, then an image if one is free (a frame that finds none is simply not shown)
    g_acq_now = 0;
#ifndef _WIN32
    // Android: the app behind another has no window (window_surface_lost): its swapchain is let go at once, nothing is shown till it
    // is in front again, and then the surface is made on the new window (make_swapchain, g.surface_lost)
    {
        static bool gone;
        const bool now_gone = window_surface_lost();
        if (now_gone != gone) {
            gone = now_gone;
            if (gone && g.swapchain) {
                vkDeviceWaitIdle(g.dev);
                win_targets_drop();
                vkDestroySwapchainKHR(g.dev, g.swapchain, nullptr);
                g.swapchain = VK_NULL_HANDLE;
                g.swap_images.clear();
            }
            g.surface_lost = true;
            fprintf(g_hle_log, "native: the app %s\n", gone ? "went behind another: the swapchain let go" : "is in front again: the surface and the swapchain made again");
        }
    }
#endif
    RECT client = {};
    GetClientRect((HWND)window_handle(), &client);
    int cw = client.right, ch = client.bottom;
    bool on_screen = false;
    uint32_t image = 0;
    // what the driver said of the swapchain, by acquire or present: out of date (or lost) and it is made again; suboptimal and its size is
    // looked at first; "nothing free now" is no news
    auto swap_said = [](VkResult r, const char *where) {
        if (r == VK_SUCCESS || r == VK_NOT_READY || r == VK_TIMEOUT) return;
        if (r == VK_SUBOPTIMAL_KHR) {
            g.swap_check = true;
            return;
        }
        g.swap_stale = true;
        if (r == VK_ERROR_SURFACE_LOST_KHR) g.surface_lost = true;
        static int told;
        if (r != VK_ERROR_OUT_OF_DATE_KHR && told++ < 20) fprintf(g_hle_log, "native: %s: %d at frame %u\n", where, (int)r, g.frame);
    };
    if (cw > 0 && ch > 0) {
        // the window by DXGI (dx_make, 2026-12-12): made at another size, with HDR changed, or after a present of its thread's that
        // failed; where any part of it fails, Vulkan's own swapchain below, this same frame
#ifdef _WIN32
        if (dx_wanted()) {
            HRESULT said = S_OK;
            {
                std::lock_guard<std::mutex> hold(g_dx.m);
                said = g_dx.err;
                g_dx.err = S_OK;
            }
            if (said == DXGI_ERROR_DEVICE_REMOVED || said == DXGI_ERROR_DEVICE_RESET) {
                dx_off("its present said the device is gone", said);
            } else {
                if (FAILED(said)) {
                    g.swap_stale = true;
                    static int told;
                    if (told++ < 20) fprintf(g_hle_log, "native: the window by DXGI: a present failed (%08lx) at frame %u, made again\n", (unsigned long)said, g.frame);
                }
                display_hdr_check();        // (once a second at most)
                const bool want_hdr = hdr_active() && !hdr_compare();
                if (!g_dx.on || g.swap_stale || cw != g.swap_cw || ch != g.swap_ch || g.swap_want_hdr != want_hdr) {
                    pull_seal();            // (S2: no point after it: nothing more is drawn so)
                    deep_cb_end();
                    vkEndCommandBuffer(g.cmd);      // nothing is waiting on it: dx_make waits for the device
                    VkSubmitInfo before = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
                    before.commandBufferCount = 1;
                    before.pCommandBuffers = &g.cmd;
                    vkQueueSubmit(g.queue, 1, &before, VK_NULL_HANDLE);
                    dx_make(cw, ch, want_hdr);
                    vkResetCommandBuffer(g.cmd, 0);
                    vkBeginCommandBuffer(g.cmd, &bi);
                    deep_cb_begin("the rest, after the window was made again");
                }
            }
        }
#endif
        if (!g_dx.on) {
            // The surface's size is what counts, and the window's client size only says when to look: the two are read at different moments
            // of a window that is changing, and where Windows scales a window they are not the same numbers at all. A swapchain the surface's
            // size still fits stays, whatever the client size has become.
            bool resized = cw != g.swap_cw || ch != g.swap_ch;
            display_hdr_check();                // (once a second at most)
            bool again = !g.swapchain || g.swap_stale || g.swap_vsync != (g_cfg.vsync != 0) || g.swap_want_hdr != (hdr_active() && !hdr_compare());
            if (!again && (resized || g.swap_check)) {
                g.swap_check = false;
                VkSurfaceCapabilitiesKHR caps;
                const VkResult cr = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g.phys, g.surface, &caps);
                if (cr == VK_SUCCESS && caps.currentExtent.width != UINT32_MAX) {
                    again = caps.currentTransform != g.swap_transform || (int)caps.currentExtent.width != g.swap_w || (int)caps.currentExtent.height != g.swap_h;
                    if (!again) g.swap_cw = cw, g.swap_ch = ch;
                } else {
                    again = resized || cr != VK_SUCCESS;        // a surface with no size of its own takes the window's
                }
                resized = again;
            }
            // made on each of several frames in a row, it does not hold (a driver's state, a window in between two sizes): it is left alone for
            // half a second at a time, and the frames go to the one there is, or to none, rather than the device waiting on every frame
            if (again && !resized && g.frame < g.swap_rest_until) again = false;
            if (again) {
                g.swap_streak = g.frame - g.swap_made_frame <= 1 ? g.swap_streak + 1 : 1;
                g.swap_made_frame = g.frame;
                if (g.swap_streak >= 4) {
                    static int told;
                    if (told++ < 10) fprintf(g_hle_log, "native: the swapchain was made on %d frames in a row, left alone for 30 frames\n", g.swap_streak);
                    g.swap_rest_until = g.frame + 30;
                    g.swap_streak = 0;
                }
                pull_seal();                        // (S2: no point after it: nothing more is drawn so)
                deep_cb_end();
                vkEndCommandBuffer(g.cmd);          // nothing is waiting on it: make_swapchain waits for the device
                VkSubmitInfo before = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
                before.commandBufferCount = 1;
                before.pCommandBuffers = &g.cmd;
                vkQueueSubmit(g.queue, 1, &before, VK_NULL_HANDLE);
                make_swapchain(cw, ch);
                vkResetCommandBuffer(g.cmd, 0);
                vkBeginCommandBuffer(g.cmd, &bi);
                deep_cb_begin("the rest, after the window was made again");
            }
        }
        if (g.swapchain || g_dx.on) {
            uint64_t ns = 0;
            if (g_acq_wait_on && !g_d3d11 && g.frame >= g_acq_rest_until) {
                const int hz = native_vk_screen_hz();
                ns = (uint64_t)((hz > 0 ? std::clamp(2000.0 / hz, 8.0, 50.0) : 34.0) * 1e6);      // two refreshes
            }
            static bool said;
            if (!said) {
                said = true;
                fprintf(g_hle_log, "native: the window's image (2026-12-12): waited for, up to two refreshes, so that a picture the card draws is "
                                   "one shown: %s\n",
                        g_d3d11 ? "D3D11's own wait (vk_d3d11.cpp)" : g_acq_wait_on ? "on (HP2_ACQWAIT=0 off)" : "off (HP2_ACQWAIT=0)");
            }
            if (ns) send_first(bi);         // the picture's work on the card while this thread waits (2026-12-12)
            const double a0 = pipe_clock();
            VkResult r = g_dx.on ? dx_acquire(ns, &image) : vkAcquireNextImageKHR(g.dev, g.swapchain, ns, g.acquired, VK_NULL_HANDLE, &image);
            if (ns) {
                g_acq_now = std::max(0.0, pipe_clock() - a0);
                g_acq_sum += g_acq_now, g_acq_most = std::max(g_acq_most, g_acq_now), g_acq_asked++;
                if (r == VK_TIMEOUT || r == VK_NOT_READY) {
                    g_acq_none++;
                    if (++g_acq_streak >= 3) g_acq_streak = 0, g_acq_rests++, g_acq_rest_until = g.frame + 60;
                } else {
                    g_acq_streak = 0;
                }
                g_rp_at += g_acq_now;       // (the recording's last phase without it)
            }
            if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) on_screen = true;
            swap_said(r, "no image of the window's");
        }
    }
    if (on_screen) blit_to_window(image, frame);
    if (g_final == g.scene) {               // the picture ended in the scene's first level: back to its rest, once all have read it
        all_barrier();
        image_barrier(g.scene, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                      VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    }
    g_final = g.color;
    // the semaphore the present waits on: the image's own
    VkSemaphore present_wait = g.rendered;
    if (on_screen && !g_dx.on) {
        while (g.present_sems.size() <= image) {
            VkSemaphoreCreateInfo sci = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            VkSemaphore sem = VK_NULL_HANDLE;
            vkCreateSemaphore(g.dev, &sci, nullptr, &sem);
            g.present_sems.push_back(sem);
        }
        if (g.present_sems[image]) present_wait = g.present_sems[image];
    }
    gpu_mark(4);
    pull_seal();                            // (S2: the last point's list)
    deep_cb_end();
    vkEndCommandBuffer(g.cmd);
    rec_phase(RP_REST);
    const double record_ms = std::max(0.0, cpu_lap() - g_acq_now);      // (the window's image waited for: with the present's below)
    double present_ms = 0;                  // (the present's own time: with VSync it waits for the screen, not counted in fps_can)
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &g.cmd;
    if (on_screen && !g_dx.on) {
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &g.acquired;
        si.pWaitDstStageMask = &wait_stage;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &present_wait;
    }
    {   // a device that is lost draws nothing more: said once, where it was a silent still picture
        // the window by DXGI: the image's own fence, which its thread waits for (dx_thread); the frame's after it, by an empty submit
        const VkFence end = on_screen && g_dx.on ? g_dx.done[image] : g.fence;
        const VkResult submitted = vkQueueSubmit(g.queue, 1, &si, end);
        if (end != g.fence) vkQueueSubmit(g.queue, 0, nullptr, g.fence);
        static bool told;
        if (submitted != VK_SUCCESS && !told) {
            told = true;
            fprintf(g_hle_log, "native: the frame was not taken by the graphics device (%d%s) at frame %u\n", (int)submitted,
                    submitted == VK_ERROR_DEVICE_LOST ? ", the device is lost" : "", g.frame);
        }
        if (submitted == VK_ERROR_DEVICE_LOST) crumb_told(), g_pass_lost = true;
    }
    deep_frame_end();                       // (the deep picture sent: read at a later frame's start)
    if (on_screen && g_dx.on) {
        dx_hand(image);                     // (shown by its thread: dx_thread)
        g.presented++, g_shown_sec++, stall_frame();
    } else if (on_screen) {
        VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &present_wait;
        pi.swapchainCount = 1;
        pi.pSwapchains = &g.swapchain;
        pi.pImageIndices = &image;
        LARGE_INTEGER p0, p1, pf;
        QueryPerformanceCounter(&p0);
        VkResult r = vkQueuePresentKHR(g.queue, &pi);
        QueryPerformanceCounter(&p1);
        QueryPerformanceFrequency(&pf);
        present_ms = (double)(p1.QuadPart - p0.QuadPart) * 1000.0 / (double)pf.QuadPart;
        if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) g.presented++, g_shown_sec++, stall_frame();
        swap_said(r, "the frame was not shown");
    }
    // The picture standing while the game goes on: a frame that found no image of the window's free is not shown (the acquire above does
    // not wait), and a run of such frames is a still picture that nothing else here knows of. Said when it ends, with what the last
    // acquire answered, for a run of a tenth of a second or more (the stall catcher's third part, stall.h).
    {
        static LARGE_INTEGER freq, shown_at;
        static unsigned missed;
        static int told;
        LARGE_INTEGER now;
        if (!freq.QuadPart) QueryPerformanceFrequency(&freq), QueryPerformanceCounter(&shown_at);
        QueryPerformanceCounter(&now);
        if (on_screen) {
            const double ms = (now.QuadPart - shown_at.QuadPart) * 1000.0 / freq.QuadPart;
            if (missed >= 3 && ms >= 100.0 && g.frame > 300 && told++ < 300)
                fprintf(g_hle_log, "native: the picture stood for %.0f ms at frame %u: %u frames in a row found no image of the window's free (%d images)\n",
                        ms, g.frame, missed, (int)g.swap_images.size());
            missed = 0, shown_at = now;
        } else if (g.swapchain || g_dx.on) missed++;
    }
    g.waiting = true;
    const double submit_ms = cpu_lap() + g_acq_now;
    present_ms += g_acq_now;
    // the renderer's thread (2026-12-11): this picture into the 10 s sums, and a line of a picture of more than 12 ms of its own
    {
        const int k = g_reuse ? 0 : 1;
        const uint32_t slots = g_rp_seg_slots.load();
        int threads = 0;
        for (uint32_t b = slots; b; b &= b - 1) threads++;
        const double all_us = (double)g_rp_seg_us.load();
        for (int i = 0; i < RP_COUNT; i++) g_rp_sum[k][i] += g_rp_now[i];
        for (int i = 0; i < 3; i++) g_rp_wait[k][i] += g_rp_wnow[i];
        g_rp_pieces[k][0] += g_rp_seg_written, g_rp_pieces[k][1] += g_rp_seg_ms, g_rp_pieces[k][2] += all_us / 1000.0;
        g_rp_pieces[k][3] += threads, g_rp_pieces[k][4] += g_rp_seg_found, g_rp_pieces[k][5] += g_rp_seg_run;
        g_rp_n[k]++;
        const double own = wait_ms + copy_ms + record_ms + std::max(0.0, submit_ms - present_ms);
        static uint64_t last_told;
        static int told_slow;
        const uint64_t tick = GetTickCount64();
        if (own > 12.0 && g.frame > 300 && told_slow < 120 && tick - last_told >= 1000) {
            told_slow++;
            last_told = tick;
            fprintf(g_hle_log, "native: slow picture %u (%s, %zu draws): this thread %.1f ms = wait for the card %.1f (the frame in flight %.1f, the frame "
                               "before's depth %.1f, textures freed %.1f), copy %.1f, recording %.1f (setup and uploads %.1f, shadow map, mirror and "
                               "reflections %.1f, their early send %.1f, the scene and its effects %.1f, the depth sent %.1f, the rest %.1f; pieces written %u "
                               "in %.1f ms here, %.1f ms of all threads on %d threads, run %u, of them written for an earlier picture %u), submit %.1f\n",
                    g.frame, k ? "written whole" : "by pieces", frame.draws.size(), own, wait_ms, g_rp_wnow[0], g_rp_wnow[1], g_rp_wnow[2], copy_ms,
                    record_ms, g_rp_now[RP_SETUP], g_rp_now[RP_FIRST], g_rp_now[RP_KICK], g_rp_now[RP_SCENE], g_rp_now[RP_DEPTH], g_rp_now[RP_REST],
                    g_rp_seg_written, g_rp_seg_ms, all_us / 1000.0, threads, g_rp_seg_run, g_rp_seg_found, std::max(0.0, submit_ms - present_ms));
        }
    }
    // a long frame, end to end: where it went (HP2_NATIVELOG)
    {
        static const bool log = getenv("HP2_NATIVELOG") != nullptr || getenv("HP2_LONGFRAMES") != nullptr;
        const double total = game_ms + wait_ms + copy_ms + record_ms + submit_ms;
        static int told;
        // (always for a frame of more than a tenth of a second, the stall catcher's other half: stall.h)
        const int cd_us = g_stall_cd_us.exchange(0), rpc_us = g_stall_rpc_us.exchange(0);
        if (((log && total > 21.0) || total > 100.0) && g.frame > 300 && told < 2000) {
            told++;
            fprintf(g_hle_log, "native: long frame %u: %.1f ms = game %.1f (lists %.1f, textures %.1f for %u, the disc %.1f, the IOP %.1f), wait for the gpu %.1f, "
                               "copy %.1f, recording %.1f, submit and present %.1f; %.2f MB new vertices, %.2f MB of textures, %zu vertices\n",
                    g.frame, total, game_ms, frame.list_ms, frame.tex_ms, frame.tex_decoded, cd_us / 1000.0, rpc_us / 1000.0, wait_ms, copy_ms, record_ms,
                    submit_ms, fresh_bytes / 1048576.0, staged / 1048576.0, frame.strip_vertices + frame.vertices.size());
        }
    }
    uint32_t picture_draws = 0;
    for (const NativeDraw &d : frame.draws) {
        const int v = d.target <= 4 ? 0 : d.target == 7 ? 1 : d.target >= 8 && d.target <= 13 ? 2 : -1;
        if (v >= 0 && d.count) g_view_n[v][0] += 1.0, g_view_n[v][1] += (double)d.count;
        if (v == 0 && d.count) picture_draws++;
    }
    // The trap (2026-12-04, the user: twice in all his sessions half the objects gone for half a second on D3D11): the game's own lists
    // for the picture watched as vk_d3d11.cpp watches what it draws. A run of frames whose picture has under 55 % of the draws of the
    // frames before is told at its end; with the layer's line of the same time (the tick) or without it, the game's or the renderer's.
    {
        static double mean;
        static uint32_t run_n, run_first, run_min, told;
        static uint64_t run_t;
        if (mean >= 1000.0 && (double)picture_draws < 0.55 * mean) {
            if (!run_n) run_first = g.frame, run_min = picture_draws, run_t = GetTickCount64();
            run_n++;
            run_min = std::min(run_min, picture_draws);
        } else {
            if (run_n && told < 60) {
                told++;
                fprintf(g_hle_log, "native: trap: the game's lists: frames %u-%u (%u, from tick %.1f s) gave the picture %u draws at the least, %.0f on the mean before\n",
                        run_first, g.frame - 1, run_n, run_t / 1000.0, run_min, mean);
            }
            run_n = 0;
            if (picture_draws) mean = mean > 0.0 ? mean + ((double)picture_draws - mean) / 30.0 : (double)picture_draws;
        }
    }
    g_graph_rec += record_ms;
    cond_frame(frame);                      // (2026-12-16: the spread and what was on, with the line below)
    parts_frame(game_ms, wait_ms, frame.strip_vertices + frame.vertices.size(), frame.draws.size());
    g_cpu_sum[0] += game_ms;
    g_cpu_sum[1] += wait_ms;
    g_cpu_sum[2] += copy_ms;
    g_cpu_sum[3] += record_ms;
    g_cpu_sum[4] += submit_ms;
    g_cpu_sum[5] += frame.list_ms;
    g_cpu_n++;
    g_can_cpu += copy_ms + record_ms + std::max(0.0, submit_ms - present_ms);
    g_can_cpu_n++;
    // the game's own frames, whatever the window got to see
    uint64_t now = GetTickCount64();
    if (!g.fps_t0) g.fps_t0 = now;
    g.fps_frames++;
    // the longest frame of the second, end to end, by the precise clock: a hitch shows here before it shows in the count
    static LARGE_INTEGER freq, last;
    static double worst_ms;
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    if (last.QuadPart) {
        const double ms = (double)(t.QuadPart - last.QuadPart) * 1000.0 / (double)freq.QuadPart;
        if (ms > worst_ms) worst_ms = ms;
    }
    last = t;
    if (now - g.fps_t0 >= 1000) {
        static const bool log = getenv("HP2_NATIVELOG") != nullptr;
        if (log) {
            fprintf(g_hle_log, "native: %d frames in the last second, %d shown, window %dx%d, worst %.1f ms, t %llu", g.fps_frames, g.presented, g.swap_w,
                    g.swap_h, worst_ms, (unsigned long long)(now / 1000));
            if (g_gpu_frames)
                fprintf(g_hle_log, " | gpu %.2f ms (max %.2f): env %.2f scene %.2f post %.2f window %.2f, fx %.1f a frame, %zu vertices, %zu draws",
                        g_gpu_sum[4] / g_gpu_frames, g_gpu_max_total, g_gpu_sum[0] / g_gpu_frames, g_gpu_sum[1] / g_gpu_frames, g_gpu_sum[2] / g_gpu_frames,
                        g_gpu_sum[3] / g_gpu_frames, (double)g_fx_count / g_gpu_frames, frame.strip_vertices + frame.vertices.size(), frame.draws.size());
            fprintf(g_hle_log, "\n");
            if (g_cpu_n)
                fprintf(g_hle_log, "native: cpu a frame: game %.2f ms (lists %.2f), wait for the gpu %.2f, vertices %.2f, recording %.2f, submit and present %.2f\n",
                        g_cpu_sum[0] / g_cpu_n, g_cpu_sum[5] / g_cpu_n, g_cpu_sum[1] / g_cpu_n, g_cpu_sum[2] / g_cpu_n, g_cpu_sum[3] / g_cpu_n, g_cpu_sum[4] / g_cpu_n);
            memset(g_cpu_sum, 0, sizeof g_cpu_sum);
            g_cpu_n = 0;
            if (g_copy_n[0])
                fprintf(g_hle_log, "native: copy: gpu %.2f ms, cpu %.2f ms; %zu indices, %zu of the frame's own vertices, %.2f MB new to the cache a frame\n",
                        g_copy_sum[0] / g_copy_n[0], g_copy_cpu[0] / g_copy_n[0], frame.indices.size(), frame.vertices.size(),
                        (double)g_fresh_bytes / g_copy_n[0] / 1048576.0);
            g_fresh_bytes = 0;
            memset(g_copy_sum, 0, sizeof g_copy_sum);
            memset(g_copy_cpu, 0, sizeof g_copy_cpu);
            memset(g_copy_n, 0, sizeof g_copy_n);
            if (g_ab_on && g_ab_n[0] && g_ab_n[1])
                fprintf(g_hle_log, "native: ab scene new %.3f old %.3f, gpu new %.3f old %.3f, %zu draws\n", g_ab_scene[0] / g_ab_n[0],
                        g_ab_scene[1] / g_ab_n[1], g_ab_total[0] / g_ab_n[0], g_ab_total[1] / g_ab_n[1], frame.draws.size());
            memset(g_ab_scene, 0, sizeof g_ab_scene);
            memset(g_ab_total, 0, sizeof g_ab_total);
            memset(g_ab_n, 0, sizeof g_ab_n);
            memset(g_gpu_sum, 0, sizeof g_gpu_sum);
            g_gpu_max_total = 0;
            g_gpu_frames = 0;
            g_fx_count = 0;
            worst_ms = 0;
            g.presented = 0;
        }
        g.fps_shown = (int)(g.fps_frames * 1000 / (now - g.fps_t0));
        g.fps_can = fps_can_read();
        pace_log(g.fps_shown, (int)(g_shown_sec * 1000 / (now - g.fps_t0)));
        g_shown_sec = 0;
        g.fps_frames = 0;
        g.fps_t0 = now;
    }
    shot_this_frame();
#ifdef HP2_DEBUGCAM
    photo_write();
#endif
    return true;
}
