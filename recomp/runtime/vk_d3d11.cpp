// The D3D11 renderer (Options > Graphics > Resolution > Renderer, hp2.ini renderer=d3d11; and by itself where Vulkan cannot start).
// The user, 2026-12-03: "make a D3D11 renderer a separate choice in the settings"; one piece with all Vulkan has, Vulkan the default.
//
// Not a second renderer beside native_vk.cpp: the same native_vk.cpp draws, and the part of Vulkan it uses (some 100 functions) is
// answered here by Direct3D 11 at feature level 11_0. setup() takes this file's vkGetInstanceProcAddr in place of vulkan-1.dll's, so
// every effect, setting and fix of the Vulkan renderer is the D3D11 one's too, with nothing written twice.
//
// How the Vulkan of native_vk.cpp maps:
//  - the shaders: each SPIR-V is found by its hash in d3d_shaders.h (tools/recomp/spv2d3d.py at build: SPIRV-Cross's HLSL, fxc's
//    DXBC); the specialization constants are macros of that HLSL, a variant compiled here once (D3DCompile) and kept in the
//    pipeline cache's file (shaders_d3d11.bin beside the exe, one for every card: DXBC is the same bytes on any)
//  - set s, binding b -> register t/s (s*4+b); push constants -> constant buffer 0, written before a draw that follows a change
//  - gl_InstanceIndex -> SV_InstanceID + hp2_base, the draw's first instance in constant buffer 12 (D3D11's instance number does not
//    count the first instance): a window of 256 bytes a number in one buffer, bound by offset (D3D11.1), else written when it changes.
//    Before 2026-12-03 (the user's "Делай 1 и 2") an instanced attribute from a buffer of 0, 1, 2... in slot 15, which Intel's guide
//    says their vertex cache does not keep
//  - command buffers are recorded here and played on the immediate context at vkQueueSubmit (one lock for all use of the context);
//    barriers and semaphores are nothing (D3D11 keeps the order itself); a fence is the submit's number, signalled by an
//    ID3D11Fence where there is one, else by event queries
//  - memory the CPU sees is the process's own (VirtualAlloc with write watch): copies from it are UpdateSubresource; a buffer of it
//    the GPU reads (the merged draws' matrices, the fold's vertices) has a copy on the card that gets the pages written since the
//    last submit; what the GPU copies back goes through a staging texture, read when the fence is waited for
//  - render passes: targets set, cleared by their load op, multisampled colour resolved and depth resolved by its sample 0 at the end
//  - blits that scale or filter, a depth copy of part of an image, and depth cleared in rects are small passes of this file's own
//  - the swapchain: DXGI's flip model, one image (the current back buffer); an image is free when the frame latency's object says
//  - queries: timestamps (D3D11 timestamp queries in a disjoint query a submit, in nanoseconds) and pipeline statistics (2026-12-04)
#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <vulkan/vulkan.h>
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

extern FILE *g_hle_log;

struct D3DShaderEntry {
    uint64_t hash;
    int ps;
    const unsigned char *dxbc;
    size_t dxbc_size;
    const char *hlsl;
    const char *name;
};
#include "d3d_shaders.h"

#define VKD(ret) static VKAPI_ATTR ret VKAPI_CALL

static uint64_t fnv64(const void *data, size_t n, uint64_t h = 0xcbf29ce484222325ull)
{
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

template <class T> static void rel(T *&p)
{
    if (p) p->Release();
    p = nullptr;
}

// ---- the device and its context ---------------------------------------------------------------------------------------------------
static ID3D11Device *D;
static ID3D11DeviceContext *X;
static ID3D11DeviceContext1 *X1;          // ClearView (rects of a colour attachment)
static ID3D11DeviceContext4 *X4;          // fences
static ID3D11Fence *g_fence;
static HANDLE g_fence_event;
static void q_drain();                     // the submits' thread's queue played (vkQueueSubmit)
static std::recursive_mutex CTX;           // every use of the immediate context
static D3D_FEATURE_LEVEL g_level;
static IDXGIFactory1 *g_factory;
static bool g_tearing;
static pD3DCompile g_compile;

// ---- the trap (2026-12-04, the user: twice in all his sessions half the objects gone from the screen for half a second on D3D11) ---
// Always on, a few counters a picture. A line when a draw command is not drawn (and why), when the commands drawn fall under 55 % of
// the race's mean for a run of pictures (at its end: how long, the least), and when something of the layer grows or falls back
// (each such once, with the picture's number). native_vk.cpp has the same watch on the game's own lists ("native: trap: the game's
// lists"): the two lines' times (the tick, GetTickCount64) tell the game's from the layer's.
static struct Trap {
    uint64_t pictures;                      // presents played
    uint64_t cmds, drawn;                   // this picture's draw commands (an indirect one's each), and those drawn
    uint32_t no_pipe, no_prep, no_pull, no_host, no_base;     // not drawn: no pipeline; prep failed; a merged run's prep; card memory; base
    uint32_t ix_lost;                       // index passes not run (their indices as the last ones left them)
    double mean;                            // drawn commands a picture, the mean of the pictures before (1/30 each)
    uint64_t run_first, run_min, run_n, run_t;      // a run of pictures under 55 % of it
    uint32_t compiled_at_run;               // variants compiled when the run began
    int told;
} g_trap;
static std::atomic<uint32_t> g_trap_compiled;   // variants (and other shaders) compiled here, from any thread

static void trap_event(const char *what)
{
    static int told;
    if (told++ < 60)
        fprintf(g_hle_log, "native: d3d11: trap: picture %llu (tick %.1f s): %s\n", (unsigned long long)g_trap.pictures, GetTickCount64() / 1000.0, what);
}

// at a present: this picture's counts looked at, then cleared
static void trap_picture()
{
    Trap &t = g_trap;
    const uint32_t lost = t.no_pipe + t.no_prep + t.no_pull + t.no_host + t.no_base;
    if ((lost || t.ix_lost) && t.told < 60) {
        t.told++;
        fprintf(g_hle_log, "native: d3d11: trap: picture %llu (tick %.1f s): %u of %llu draw commands not drawn (no pipeline %u, prep %u, a merged run's prep %u, "
                           "from the card's memory %u, the first instance %u); index passes not run %u\n",
                (unsigned long long)t.pictures, GetTickCount64() / 1000.0, lost, (unsigned long long)t.cmds, t.no_pipe, t.no_prep, t.no_pull, t.no_host,
                t.no_base, t.ix_lost);
    }
    const bool low = t.mean >= 1000.0 && (double)t.drawn < 0.55 * t.mean;
    if (low) {
        if (!t.run_n) t.run_first = t.pictures, t.run_min = t.drawn, t.run_t = GetTickCount64(), t.compiled_at_run = g_trap_compiled.load();
        t.run_n++;
        t.run_min = std::min(t.run_min, t.drawn);
    } else {
        if (t.run_n && t.told < 60) {
            t.told++;
            fprintf(g_hle_log, "native: d3d11: trap: pictures %llu-%llu (%llu, from tick %.1f s): %llu draw commands drawn at the least, %.0f on the mean before; "
                               "variants compiled meanwhile %u\n",
                    (unsigned long long)t.run_first, (unsigned long long)(t.pictures - 1), (unsigned long long)t.run_n, t.run_t / 1000.0,
                    (unsigned long long)t.run_min, t.mean, g_trap_compiled.load() - t.compiled_at_run);
        }
        t.run_n = 0;
        if (t.drawn) t.mean = t.mean > 0.0 ? t.mean + ((double)t.drawn - t.mean) / 30.0 : (double)t.drawn;
    }
    t.pictures++;
    t.cmds = t.drawn = 0;
    t.no_pipe = t.no_prep = t.no_pull = t.no_host = t.no_base = t.ix_lost = 0;
}
typedef HRESULT(WINAPI *ReflectFn)(LPCVOID, SIZE_T, REFIID, void **);
static ReflectFn g_reflect;
static std::atomic<uint64_t> g_serial;      // submits so far (given at vkQueueSubmit, also with the submits' thread)
static std::atomic<uint64_t> g_done{0};     // the submits the GPU is through with, as far as seen
struct EventQ {
    uint64_t serial;
    ID3D11Query *q;
};
static std::deque<EventQ> g_events;         // without ID3D11Fence: an event query per submit

// ---- objects --------------------------------------------------------------------------------------------------------------------
struct VkInstance_T {
    int unused;
};
struct VkPhysicalDevice_T {
    IDXGIAdapter1 *adapter;
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceMemoryProperties mem;
};
struct VkDevice_T {
    VkPhysicalDevice_T *phys;
};
struct VkQueue_T {
    int unused;
};
struct VkSemaphore_T {
    int unused;
};
// a submit's disjoint query: the clock's frequency for the timestamps played in it, kept while one of them is
struct Disjoint {
    ID3D11Query *q;
    int refs;
};
struct VkQueryPool_T {
    std::vector<ID3D11Query *> q;           // timestamps, or pipeline statistics (stats)
    std::vector<Disjoint *> dj;             // a timestamp's as last played; null: not written since its reset
    uint32_t stats;                         // a statistics pool: the VkQueryPipelineStatisticFlags asked for; 0: timestamps
    std::vector<uint8_t> ended;             // a statistics query ended since its reset
};
struct VkDeviceMemory_T {
    VkDeviceSize size;
    uint32_t type;
    uint8_t *host;                          // the CPU's memory (types 1 and 2), else null
};
struct VkBuffer_T {
    VkDeviceSize size;
    VkBufferUsageFlags usage;
    VkDeviceMemory_T *mem = nullptr;
    VkDeviceSize off = 0;
    ID3D11Buffer *buf = nullptr;            // the card's: the buffer itself, or the copy of host memory the GPU reads
    bool mirror = false;
    std::map<std::pair<VkDeviceSize, VkDeviceSize>, ID3D11ShaderResourceView *> srvs;
    uint8_t *host() const { return mem && mem->host ? mem->host + off : nullptr; }
};
struct VkImage_T {
    VkFormat format;
    DXGI_FORMAT tex_fmt, typed;             // the texture's (typeless for depth) and the views'
    uint32_t w, h, levels, layers, samples, bpp;
    bool depth, swap;
    UINT bind;
    ID3D11Texture2D *tex = nullptr;
    uint64_t gen = 0;                       // written so often (a readback of it can be shared until it changes)
    std::vector<ID3D11RenderTargetView *> rtv;      // by level
    std::vector<ID3D11ShaderResourceView *> srv;    // by level, one level each
    std::vector<ID3D11DepthStencilView *> dsv;      // by level
    ID3D11ShaderResourceView *srv_all = nullptr;
    void views_free()
    {
        for (auto &v : rtv) rel(v);
        for (auto &v : srv) rel(v);
        for (auto &v : dsv) rel(v);
        rel(srv_all);
    }
};
struct VkImageView_T {
    VkImage_T *img;
    DXGI_FORMAT fmt;
    uint32_t level, levels, layer;
    ID3D11ShaderResourceView *srv = nullptr;
    ID3D11ShaderResourceView *srv_arr = nullptr;    // the window's (arr_srv): a one-layer array of an image that is not one
    ID3D11RenderTargetView *rtv = nullptr;
    ID3D11DepthStencilView *dsv[2] = {};    // [read only]
};
struct VkSampler_T {
    ID3D11SamplerState *s;
};
struct SpecConst {
    uint32_t id;
    std::string type, def;
};
struct VkShaderModule_T {
    const D3DShaderEntry *e;
    bool inst;                              // reads gl_InstanceIndex (hp2_base)
    uint64_t text_key = 0;                  // its HLSL text's hash: a variant's key in the cache's file (0: not taken yet)
    std::vector<SpecConst> spec;
    ID3D11VertexShader *vs = nullptr;
    ID3D11PixelShader *ps = nullptr;        // the shader as built (the constants' defaults)
    std::mutex mx;
};
struct VkDescriptorSetLayout_T {
    VkDescriptorType type[4];
};
// a module's key in the cache's file: its SPIR-V's and its HLSL text's (shader variants, the merged calls' vertex shaders)
static uint64_t text_key(VkShaderModule_T *m)
{
    std::lock_guard<std::mutex> hold(m->mx);
    if (!m->text_key) m->text_key = fnv64(m->e->hlsl, strlen(m->e->hlsl), m->e->hash) | 1;
    return m->text_key;
}
struct VkPipelineLayout_T {
    std::vector<VkDescriptorSetLayout_T *> sets;
};
struct Desc {
    VkDescriptorType type = VK_DESCRIPTOR_TYPE_MAX_ENUM;
    VkImageView_T *view = nullptr;
    VkSampler_T *sampler = nullptr;
    VkBuffer_T *buf = nullptr;
    VkDeviceSize off = 0, range = 0;
};
struct VkDescriptorPool_T;
struct VkDescriptorSet_T {
    VkDescriptorSetLayout_T *layout;
    VkDescriptorPool_T *pool;
    Desc d[4];
};
struct VkDescriptorPool_T {
    std::mutex mx;
    std::set<VkDescriptorSet_T *> sets;
};
struct Att {
    VkFormat format;
    uint32_t samples;
    VkAttachmentLoadOp load;
};
struct VkRenderPass_T {
    std::vector<Att> att;
    std::vector<int> color, resolve;
    int depth = -1, depth_resolve = -1;
    bool depth_ro = false;
};
struct VkFramebuffer_T {
    std::vector<VkImageView_T *> views;
    uint32_t w, h;
};
struct VkPipeline_T {
    VkPipelineLayout_T *layout;
    ID3D11VertexShader *vs = nullptr;
    ID3D11PixelShader *ps = nullptr;
    ID3D11InputLayout *il = nullptr;
    ID3D11RasterizerState *rs = nullptr;
    ID3D11DepthStencilState *dss = nullptr;
    ID3D11BlendState *bs = nullptr;
    float blend_k[4];
    D3D11_PRIMITIVE_TOPOLOGY topo;
    UINT stride[2] = {};
    bool inst = false;
    // a merged run's draws as a few calls (pull_plan): the same vertex shader reading its vertices by loads of its own, and its
    // input layout of the instance's number alone; null where the vertex input is not one pull_source can read
    ID3D11VertexShader *vs_pull = nullptr;
    ID3D11InputLayout *il_pull = nullptr;
    uint32_t vs_srv = ~0u;                  // the slots below 32 its vertex shader reads (bind_sets binds only those to the VS)
    bool win = false;                       // its pixel shader is a w_ one: its textures are the window's (t32-t47, s0-s15)
};
struct VkPipelineCache_T {
    std::mutex mx;
    std::unordered_map<uint64_t, std::vector<uint8_t>> blobs;
};
struct VkFence_T {
    uint64_t serial = 0;
    bool signaled = false;
};
struct VkCommandBuffer_T;
struct VkCommandPool_T {
    std::vector<VkCommandBuffer_T *> cbs;
};
struct VkSurfaceKHR_T {
    HWND hwnd;
    IDXGISwapChain1 *sc = nullptr;
    HANDLE wait = nullptr;
    UINT flags = 0;
    bool flip = false;
    bool scrgb = false;                     // its buffers half floats in scRGB (HDR, native_vk.cpp make_swapchain), else 8 bits in sRGB
    struct VkSwapchainKHR_T *live = nullptr;
};
struct VkSwapchainKHR_T {
    VkSurfaceKHR_T *surf;
    VkImage_T *img = nullptr;
    VkPresentModeKHR mode;
    uint32_t w, h;
};

static void forget(const void *gone);       // what the player keeps of an object let go of (below)

// ---- formats --------------------------------------------------------------------------------------------------------------------
static DXGI_FORMAT dxgi_of(VkFormat f, uint32_t *bpp = nullptr)
{
    uint32_t b = 4;
    DXGI_FORMAT d = DXGI_FORMAT_UNKNOWN;
    switch (f) {
    case VK_FORMAT_B8G8R8A8_UNORM: d = DXGI_FORMAT_B8G8R8A8_UNORM; break;
    case VK_FORMAT_R8G8B8A8_UNORM: d = DXGI_FORMAT_R8G8B8A8_UNORM; break;
    case VK_FORMAT_R8G8B8A8_SNORM: d = DXGI_FORMAT_R8G8B8A8_SNORM; break;
    case VK_FORMAT_R16G16B16A16_SFLOAT: d = DXGI_FORMAT_R16G16B16A16_FLOAT, b = 8; break;
    case VK_FORMAT_R32G32B32A32_SFLOAT: d = DXGI_FORMAT_R32G32B32A32_FLOAT, b = 16; break;
    case VK_FORMAT_R32G32B32_SFLOAT: d = DXGI_FORMAT_R32G32B32_FLOAT, b = 12; break;
    case VK_FORMAT_R32G32_SFLOAT: d = DXGI_FORMAT_R32G32_FLOAT, b = 8; break;
    case VK_FORMAT_R32_SFLOAT: d = DXGI_FORMAT_R32_FLOAT; break;
    case VK_FORMAT_R32_UINT: d = DXGI_FORMAT_R32_UINT; break;
    case VK_FORMAT_R8G8_UNORM: d = DXGI_FORMAT_R8G8_UNORM, b = 2; break;
    case VK_FORMAT_R8_UNORM: d = DXGI_FORMAT_R8_UNORM, b = 1; break;
    case VK_FORMAT_D32_SFLOAT: d = DXGI_FORMAT_R32_FLOAT; break;      // its views'; the texture is R32_TYPELESS
    default: break;
    }
    if (bpp) *bpp = b;
    return d;
}

// ---- the internal passes: blits, depth resolves and copies, depth cleared in rects -----------------------------------------------
static ID3D11Buffer *g_push_cb, *g_int_cb;
static ID3D11Buffer *g_base, *g_base_dyn;   // the first instance's numbers (b12): 256 bytes each, n at n * 256; one written when it changes
static uint32_t g_base_n;
static bool g_base_offsets;                 // g_base bound by offset (D3D11.1's constant buffer offsets), else g_base_dyn
static ID3D11VertexShader *g_vs_full;
static ID3D11PixelShader *g_ps_blit, *g_ps_resolve, *g_ps_copy;
static ID3D11RasterizerState *g_rs_int;
static ID3D11DepthStencilState *g_dss_off, *g_dss_write;
static ID3D11BlendState *g_bs_all, *g_bs_none;
static ID3D11SamplerState *g_smp_point, *g_smp_linear;
static const char kInternal[] = R"(
cbuffer I : register(b1) { float4 a; float4 b; };
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID)
{
    O o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.p = float4(t * float2(2, -2) + float2(-1, 1), b.x, 1);
    o.uv = lerp(a.xy, a.zw, t);
    return o;
}
Texture2D<float4> T : register(t0);
SamplerState S : register(s0);
float4 blit(O i) : SV_Target { return T.SampleLevel(S, i.uv, 0); }
Texture2DMS<float> M : register(t0);
float resolve(O i) : SV_Depth { return M.Load(int2(i.p.xy), 0); }
Texture2D<float> Z : register(t0);
float copy(O i) : SV_Depth { return Z.Load(int3(int2(i.p.xy) + int2(b.yz), 0)); }
)";

static ID3DBlob *compile(const char *src, size_t len, const char *name, const D3D_SHADER_MACRO *macros, const char *entry, const char *target)
{
    if (!g_compile) return nullptr;
    ID3DBlob *code = nullptr, *err = nullptr;
    const HRESULT hr = g_compile(src, len, name, macros, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    g_trap_compiled++;
    if (FAILED(hr)) {
        fprintf(g_hle_log, "native: d3d11: %s (%s) does not compile: %s\n", name, entry, err ? (const char *)err->GetBufferPointer() : "no reason given");
        rel(code);
    }
    rel(err);
    return code;
}

static bool internal_make()
{
    ID3DBlob *b[4] = {compile(kInternal, sizeof kInternal - 1, "internal", nullptr, "vs", "vs_5_0"),
                      compile(kInternal, sizeof kInternal - 1, "internal", nullptr, "blit", "ps_5_0"),
                      compile(kInternal, sizeof kInternal - 1, "internal", nullptr, "resolve", "ps_5_0"),
                      compile(kInternal, sizeof kInternal - 1, "internal", nullptr, "copy", "ps_5_0")};
    bool ok = b[0] && b[1] && b[2] && b[3] &&
              SUCCEEDED(D->CreateVertexShader(b[0]->GetBufferPointer(), b[0]->GetBufferSize(), nullptr, &g_vs_full)) &&
              SUCCEEDED(D->CreatePixelShader(b[1]->GetBufferPointer(), b[1]->GetBufferSize(), nullptr, &g_ps_blit)) &&
              SUCCEEDED(D->CreatePixelShader(b[2]->GetBufferPointer(), b[2]->GetBufferSize(), nullptr, &g_ps_resolve)) &&
              SUCCEEDED(D->CreatePixelShader(b[3]->GetBufferPointer(), b[3]->GetBufferSize(), nullptr, &g_ps_copy));
    for (auto &x : b) rel(x);
    if (!ok) return false;
    D3D11_BUFFER_DESC cd = {256, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    if (FAILED(D->CreateBuffer(&cd, nullptr, &g_push_cb))) return false;
    cd.ByteWidth = 32;
    if (FAILED(D->CreateBuffer(&cd, nullptr, &g_int_cb))) return false;
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    rd.ScissorEnable = TRUE;
    if (FAILED(D->CreateRasterizerState(&rd, &g_rs_int))) return false;
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    if (FAILED(D->CreateDepthStencilState(&dd, &g_dss_off))) return false;
    dd.DepthEnable = TRUE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    if (FAILED(D->CreateDepthStencilState(&dd, &g_dss_write))) return false;
    D3D11_BLEND_DESC bd = {};
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(D->CreateBlendState(&bd, &g_bs_all))) return false;
    bd.RenderTarget[0].RenderTargetWriteMask = 0;
    if (FAILED(D->CreateBlendState(&bd, &g_bs_none))) return false;
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(D->CreateSamplerState(&sd, &g_smp_point))) return false;
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    if (FAILED(D->CreateSamplerState(&sd, &g_smp_linear))) return false;
    ID3D11Buffer *cbs[2] = {g_push_cb, g_int_cb};
    X->VSSetConstantBuffers(0, 2, cbs);
    X->PSSetConstantBuffers(0, 2, cbs);
    return true;
}

// the first instance's numbers 0 to n - 1, each the first of a window of 16 constants (a binding by offset is 16 constants at least,
// at a multiple of 16), to be bound as constant buffer 12 (hp2_base, tools/recomp/spv2d3d.py); 65536 of them are 16 MB
static bool base_room(uint32_t n)
{
    if (n <= g_base_n) return true;
    if (n > (1u << 18)) return false;       // (past 64 MB: written instead)
    uint32_t cap = g_base_n ? g_base_n : 1u << 12;
    while (cap < n) cap *= 2;
    std::vector<uint32_t> v((size_t)cap * 64);
    for (uint32_t i = 0; i < cap; i++) v[(size_t)i * 64] = i;
    D3D11_BUFFER_DESC bd = {cap * 256, D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA init = {v.data(), 0, 0};
    ID3D11Buffer *b = nullptr;
    if (FAILED(D->CreateBuffer(&bd, &init, &b))) return false;
    rel(g_base);
    g_base = b;
    if (g_base_n) {
        char t[96];
        snprintf(t, sizeof t, "the first instances' buffer grew to %u", cap);
        trap_event(t);
    }
    g_base_n = cap;
    return true;
}

// ---- fewer calls: what Vulkan does in one call and D3D11 did in thousands (the user, 2026-12-03: "D3D11 is twice as slow on Intel") --
// A run of merged draws is one vkCmdDrawIndexedIndirect of hundreds of commands; D3D11 has no such call, and one DrawIndexedInstanced a
// command (10 000 and more a frame) kept the driver's thread at 30 frames on the UHD 630. Here a run goes out as one call for up to
// 2^(32 - vbits) draws: a compute pass writes the run's indices one after another, each with the number of its draw within the call in
// its top bits (o.w), and the vertex shader reads its vertex by loads of its own (pull_source) and adds that number to its instance.
// And the push constants: every block of a submit written at once into one buffer (g_ring), each draw's taken by its offset
// (D3D11.1's constant buffer offsets). HP2_D3D11PULL=0 and HP2_D3D11RING=0 turn the two off.
static bool g_pull_on, g_ring_on;
static ID3D11ComputeShader *g_cs_ix;
static ID3D11Buffer *g_cs_cb, *g_pull_cb;
static const char kIndexPass[] = R"(
ByteAddressBuffer src : register(t0);
StructuredBuffer<uint4> jobs : register(t1);
RWByteAddressBuffer dst : register(u0);
cbuffer C : register(b0) { uint job0; uint n; uint w; uint pad; };
[numthreads(64, 1, 1)]
void main(uint3 g : SV_GroupID, uint t : SV_GroupIndex)
{
    uint j = g.y * w + g.x;
    if (j >= n) return;
    uint4 o = jobs[job0 + j];       // x: where its indices go, y: where they are read, z: how many, w: its number, shifted
    // z's top bit: a draw without indices (vkCmdDrawIndirect), its vertices y, y + 1, ... in their order
    if (o.z & 0x80000000u) {
        uint c = o.z & 0x7fffffffu;
        for (uint k = t; k < c; k += 64) dst.Store((o.x + k) * 4, (o.y + k) | o.w);
    } else {
        for (uint k = t; k < o.z; k += 64) dst.Store((o.x + k) * 4, src.Load((o.y + k) * 4) | o.w);
    }
}
)";

static void fewer_calls_make()
{
    D3D11_FEATURE_DATA_D3D11_OPTIONS opt = {};
    const bool offsets = X1 && SUCCEEDED(D->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &opt, sizeof opt)) && opt.ConstantBufferOffsetting;
    g_ring_on = offsets && !(getenv("HP2_D3D11RING") && atoi(getenv("HP2_D3D11RING")) == 0);
    g_pull_on = false;
    if (!(getenv("HP2_D3D11PULL") && atoi(getenv("HP2_D3D11PULL")) == 0)) {
        ID3DBlob *b = compile(kIndexPass, sizeof kIndexPass - 1, "index pass", nullptr, "main", "cs_5_0");
        D3D11_BUFFER_DESC cd = {16, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
        g_pull_on = b && SUCCEEDED(D->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_cs_ix)) &&
                    SUCCEEDED(D->CreateBuffer(&cd, nullptr, &g_cs_cb)) && SUCCEEDED(D->CreateBuffer(&cd, nullptr, &g_pull_cb));
        rel(b);
        if (g_pull_on) X->VSSetConstantBuffers(13, 1, &g_pull_cb);
    }
    fprintf(g_hle_log, "native: d3d11: merged draws in few calls %s, push constants by offsets %s\n", g_pull_on ? "on" : "off",
            g_ring_on ? "on" : offsets ? "off" : "not on this card");
}

// ---- adapters ---------------------------------------------------------------------------------------------------------------------
static std::vector<VkPhysicalDevice_T *> g_phys;

static HRESULT make_device(IDXGIAdapter1 *a, ID3D11Device **dev, ID3D11DeviceContext **ctx, D3D_FEATURE_LEVEL *got)
{
    static const bool debug = getenv("HP2_D3D11DEBUG") && atoi(getenv("HP2_D3D11DEBUG")) != 0;
    const D3D_FEATURE_LEVEL levels[2] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    const UINT flags = debug ? D3D11_CREATE_DEVICE_DEBUG : 0;
    HRESULT hr = D3D11CreateDevice(a, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels, 2, D3D11_SDK_VERSION, dev, got, ctx);
    if (hr == E_INVALIDARG) hr = D3D11CreateDevice(a, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels + 1, 1, D3D11_SDK_VERSION, dev, got, ctx);
    return hr;
}

static void list_adapters()
{
    if (!g_phys.empty() || !g_factory) return;
    IDXGIAdapter1 *a = nullptr;
    for (UINT i = 0; g_factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
        DXGI_ADAPTER_DESC1 ad;
        if (FAILED(a->GetDesc1(&ad)) || (ad.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            rel(a);
            continue;
        }
        ID3D11Device *dev = nullptr;
        ID3D11DeviceContext *ctx = nullptr;
        D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_9_1;
        if (FAILED(make_device(a, &dev, &ctx, &fl)) || fl < D3D_FEATURE_LEVEL_11_0) {
            char name[256] = {};
            WideCharToMultiByte(CP_UTF8, 0, ad.Description, -1, name, sizeof name - 1, nullptr, nullptr);
            fprintf(g_hle_log, "native: d3d11: %s has no feature level 11_0, passed over\n", name);
            rel(ctx);
            rel(dev);
            rel(a);
            continue;
        }
        auto *p = new VkPhysicalDevice_T{};
        p->adapter = a;
        VkPhysicalDeviceProperties &pr = p->props;
        pr.apiVersion = VK_API_VERSION_1_2;
        LARGE_INTEGER umd = {};
        if (SUCCEEDED(a->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd)))
            pr.driverVersion = VK_MAKE_API_VERSION(0, HIWORD(umd.HighPart) & 0x3ff, LOWORD(umd.HighPart) & 0x3ff, umd.LowPart & 0xffff);
        pr.vendorID = ad.VendorId;
        pr.deviceID = ad.DeviceId;
        WideCharToMultiByte(CP_UTF8, 0, ad.Description, -1, pr.deviceName, VK_MAX_PHYSICAL_DEVICE_NAME_SIZE - 1, nullptr, nullptr);
        // a built-in GPU shares the processor's memory (D3D11.3's answer; without it, by the little memory of its own)
        bool uma = ad.DedicatedVideoMemory < ((SIZE_T)512 << 20);
        D3D11_FEATURE_DATA_D3D11_OPTIONS2 o2 = {};
        if (SUCCEEDED(dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2, &o2, sizeof o2))) uma = o2.UnifiedMemoryArchitecture != FALSE;
        pr.deviceType = uma ? VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU : VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
        memcpy(pr.pipelineCacheUUID, "HP2-D3D11-0001\0\0", VK_UUID_SIZE);
        VkPhysicalDeviceLimits &l = pr.limits;
        l.maxImageDimension1D = l.maxImageDimension2D = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
        l.maxImageDimension3D = 2048;
        l.maxImageDimensionCube = 16384;
        l.maxImageArrayLayers = 2048;
        l.maxTexelBufferElements = 1u << 27;
        l.maxUniformBufferRange = 65536;
        l.maxStorageBufferRange = 1u << 30;
        l.maxPushConstantsSize = 256;
        l.maxMemoryAllocationCount = 1u << 20;
        l.maxSamplerAllocationCount = 4000;
        l.bufferImageGranularity = 1;
        l.maxBoundDescriptorSets = 8;
        l.maxPerStageDescriptorSamplers = 16;
        l.maxPerStageDescriptorStorageBuffers = 32;
        l.maxPerStageDescriptorSampledImages = 32;
        l.maxPerStageResources = 64;
        l.maxVertexInputAttributes = 16;
        l.maxVertexInputBindings = 15;
        l.maxVertexInputAttributeOffset = 2047;
        l.maxVertexInputBindingStride = 2048;
        l.maxVertexOutputComponents = 128;
        l.maxFragmentInputComponents = 128;
        l.maxFragmentOutputAttachments = 8;
        l.maxColorAttachments = 8;
        l.maxDrawIndexedIndexValue = UINT32_MAX;
        l.maxDrawIndirectCount = UINT32_MAX;
        l.maxSamplerLodBias = 15.99f;
        l.maxSamplerAnisotropy = 16;
        l.maxViewports = 1;
        l.maxViewportDimensions[0] = l.maxViewportDimensions[1] = 16384;
        l.viewportBoundsRange[0] = -32768, l.viewportBoundsRange[1] = 32767;
        l.minMemoryMapAlignment = 64;
        l.minUniformBufferOffsetAlignment = 256;
        l.minStorageBufferOffsetAlignment = 16;
        l.minTexelBufferOffsetAlignment = 16;
        l.maxFramebufferWidth = l.maxFramebufferHeight = 16384;
        l.maxFramebufferLayers = 1;
        l.timestampComputeAndGraphics = VK_TRUE;      // (timestamps in nanoseconds: the disjoint query's frequency, vkGetQueryPoolResults)
        l.timestampPeriod = 1;
        l.maxClipDistances = 8;
        l.maxCullDistances = 8;
        l.maxCombinedClipAndCullDistances = 8;
        l.optimalBufferCopyOffsetAlignment = 16;
        l.optimalBufferCopyRowPitchAlignment = 1;
        l.nonCoherentAtomSize = 64;
        VkSampleCountFlags color = VK_SAMPLE_COUNT_1_BIT, depth = VK_SAMPLE_COUNT_1_BIT;
        for (UINT s = 2; s <= 8; s *= 2) {
            UINT qc = 0, qd = 0, qz = 0;
            if (SUCCEEDED(dev->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, s, &qc)) && qc) color |= s;
            if (SUCCEEDED(dev->CheckMultisampleQualityLevels(DXGI_FORMAT_D32_FLOAT, s, &qd)) && qd &&
                SUCCEEDED(dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R32_FLOAT, s, &qz)) && qz)
                depth |= s;
        }
        l.framebufferColorSampleCounts = l.sampledImageColorSampleCounts = color;
        l.framebufferDepthSampleCounts = l.sampledImageDepthSampleCounts = depth;
        l.framebufferNoAttachmentsSampleCounts = color;
        l.storageImageSampleCounts = VK_SAMPLE_COUNT_1_BIT;
        pr.sparseProperties = {};
        VkPhysicalDeviceMemoryProperties &m = p->mem;
        m.memoryHeapCount = 2;
        m.memoryHeaps[0].size = uma ? (VkDeviceSize)ad.SharedSystemMemory + ad.DedicatedVideoMemory : (VkDeviceSize)ad.DedicatedVideoMemory;
        m.memoryHeaps[0].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
        m.memoryHeaps[1].size = ad.SharedSystemMemory;
        m.memoryTypeCount = 3;
        m.memoryTypes[0] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0};
        m.memoryTypes[1] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 1};
        m.memoryTypes[2] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 1};
        rel(ctx);
        rel(dev);
        g_phys.push_back(p);
    }
}

// ---- instance-level functions ----------------------------------------------------------------------------------------------------
VKD(VkResult) d_vkCreateInstance(const VkInstanceCreateInfo *, const VkAllocationCallbacks *, VkInstance *out)
{
    if (!g_factory && FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&g_factory))) return VK_ERROR_INITIALIZATION_FAILED;
    IDXGIFactory5 *f5 = nullptr;
    if (SUCCEEDED(g_factory->QueryInterface(__uuidof(IDXGIFactory5), (void **)&f5))) {
        BOOL can = FALSE;
        g_tearing = SUCCEEDED(f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &can, sizeof can)) && can;
        rel(f5);
    }
    if (!g_compile)
        if (HMODULE c = LoadLibraryA("d3dcompiler_47.dll")) {
            g_compile = (pD3DCompile)(void *)GetProcAddress(c, "D3DCompile");
            g_reflect = (ReflectFn)(void *)GetProcAddress(c, "D3DReflect");
        }
    if (!g_compile) fprintf(g_hle_log, "native: d3d11: no d3dcompiler_47.dll: the shaders' variants cannot be made\n");
    *out = new VkInstance_T{};
    return VK_SUCCESS;
}

VKD(VkResult) d_vkEnumerateInstanceExtensionProperties(const char *, uint32_t *n, VkExtensionProperties *p)
{
    static const char *names[2] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    if (!p) {
        *n = 2;
        return VK_SUCCESS;
    }
    const uint32_t k = std::min(*n, 2u);
    for (uint32_t i = 0; i < k; i++) {
        memset(&p[i], 0, sizeof p[i]);
        strcpy(p[i].extensionName, names[i]);
        p[i].specVersion = 1;
    }
    *n = k;
    return k < 2 ? VK_INCOMPLETE : VK_SUCCESS;
}

VKD(VkResult) d_vkEnumerateDeviceExtensionProperties(VkPhysicalDevice, const char *, uint32_t *n, VkExtensionProperties *p)
{
    if (!p) {
        *n = 1;
        return VK_SUCCESS;
    }
    if (*n < 1) return VK_INCOMPLETE;
    memset(p, 0, sizeof *p);
    strcpy(p->extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    p->specVersion = 70;
    *n = 1;
    return VK_SUCCESS;
}

VKD(VkResult) d_vkEnumeratePhysicalDevices(VkInstance, uint32_t *n, VkPhysicalDevice *out)
{
    list_adapters();
    const uint32_t have = (uint32_t)g_phys.size();
    if (!out) {
        *n = have;
        return VK_SUCCESS;
    }
    const uint32_t k = std::min(*n, have);
    for (uint32_t i = 0; i < k; i++) out[i] = g_phys[i];
    *n = k;
    return k < have ? VK_INCOMPLETE : VK_SUCCESS;
}

VKD(void) d_vkGetPhysicalDeviceProperties(VkPhysicalDevice p, VkPhysicalDeviceProperties *out) { *out = p->props; }
VKD(void) d_vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice p, VkPhysicalDeviceMemoryProperties *out) { *out = p->mem; }

VKD(void) d_vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice, uint32_t *n, VkQueueFamilyProperties *out)
{
    if (!out) {
        *n = 1;
        return;
    }
    if (!*n) return;
    out[0] = {};
    out[0].queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
    out[0].queueCount = 1;
    out[0].timestampValidBits = 64;
    out[0].minImageTransferGranularity = {1, 1, 1};
    *n = 1;
}

VKD(void) d_vkGetPhysicalDeviceFeatures(VkPhysicalDevice, VkPhysicalDeviceFeatures *f)
{
    *f = {};
    f->fullDrawIndexUint32 = VK_TRUE;
    f->independentBlend = VK_TRUE;
    f->sampleRateShading = VK_TRUE;
    f->multiDrawIndirect = VK_TRUE;
    f->drawIndirectFirstInstance = VK_TRUE;
    f->depthClamp = VK_TRUE;
    f->samplerAnisotropy = VK_TRUE;
    f->shaderClipDistance = VK_TRUE;
    f->pipelineStatisticsQuery = VK_TRUE;      // D3D11's pipeline statistics query (the log's pixel shader runs a frame)
}

VKD(void) d_vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat f, VkFormatProperties *out)
{
    *out = {};
    if (dxgi_of(f) == DXGI_FORMAT_UNKNOWN) return;
    VkFormatFeatureFlags t = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
                             VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT;
    if (f == VK_FORMAT_D32_SFLOAT) t |= VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
    else if (f != VK_FORMAT_R32G32B32_SFLOAT) t |= VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
    out->optimalTilingFeatures = t;
    out->bufferFeatures = VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT;
}

VKD(VkResult) d_vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice p, VkFormat f, VkImageType, VkImageTiling, VkImageUsageFlags, VkImageCreateFlags,
                                                        VkImageFormatProperties *out)
{
    if (dxgi_of(f) == DXGI_FORMAT_UNKNOWN) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    *out = {};
    out->maxExtent = {16384, 16384, 1};
    out->maxMipLevels = 15;
    out->maxArrayLayers = 2048;
    out->sampleCounts = f == VK_FORMAT_D32_SFLOAT ? p->props.limits.framebufferDepthSampleCounts : p->props.limits.framebufferColorSampleCounts;
    out->maxResourceSize = (VkDeviceSize)2 << 30;
    return VK_SUCCESS;
}

// ---- the window's surface ---------------------------------------------------------------------------------------------------------
VKD(VkResult) d_vkCreateWin32SurfaceKHR(VkInstance, const VkWin32SurfaceCreateInfoKHR *ci, const VkAllocationCallbacks *, VkSurfaceKHR *out)
{
    if (!ci->hwnd) return VK_ERROR_SURFACE_LOST_KHR;
    auto *s = new VkSurfaceKHR_T{};
    s->hwnd = ci->hwnd;
    *out = s;
    return VK_SUCCESS;
}

VKD(void) d_vkDestroySurfaceKHR(VkInstance, VkSurfaceKHR s, const VkAllocationCallbacks *)
{
    q_drain();                              // (a present of it may be in the queue)
    if (!s) return;
    std::lock_guard<std::recursive_mutex> hold(CTX);
    if (s->wait) CloseHandle(s->wait);
    rel(s->sc);
    delete s;
}

VKD(VkResult) d_vkGetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice, uint32_t, VkSurfaceKHR, VkBool32 *yes)
{
    *yes = VK_TRUE;
    return VK_SUCCESS;
}

VKD(VkResult) d_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice, VkSurfaceKHR s, VkSurfaceCapabilitiesKHR *c)
{
    if (!IsWindow(s->hwnd)) return VK_ERROR_SURFACE_LOST_KHR;
    RECT r = {};
    GetClientRect(s->hwnd, &r);
    *c = {};
    c->minImageCount = 2;
    c->maxImageCount = 3;
    c->currentExtent = {(uint32_t)std::max(0L, r.right), (uint32_t)std::max(0L, r.bottom)};
    c->minImageExtent = {1, 1};
    c->maxImageExtent = {16384, 16384};
    c->maxImageArrayLayers = 1;
    c->supportedTransforms = c->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    c->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    c->supportedUsageFlags = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    return VK_SUCCESS;
}

VKD(VkResult) d_vkGetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice, VkSurfaceKHR, uint32_t *n, VkSurfaceFormatKHR *out)
{
    if (!out) {
        *n = 2;
        return VK_SUCCESS;
    }
    // and scRGB, half floats linear (HDR: Windows composes in it; on a display not in HDR it shows the picture clamped)
    if (!*n) return VK_INCOMPLETE;
    out[0] = {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    if (*n >= 2) {
        out[1] = {VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT};
        *n = 2;
        return VK_SUCCESS;
    }
    *n = 1;
    return VK_INCOMPLETE;
}

VKD(VkResult) d_vkGetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice, VkSurfaceKHR, uint32_t *n, VkPresentModeKHR *out)
{
    VkPresentModeKHR modes[3] = {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR};
    const uint32_t have = g_tearing ? 3 : 2;
    if (!out) {
        *n = have;
        return VK_SUCCESS;
    }
    const uint32_t k = std::min(*n, have);
    for (uint32_t i = 0; i < k; i++) out[i] = modes[i];
    *n = k;
    return k < have ? VK_INCOMPLETE : VK_SUCCESS;
}

// ---- the device -----------------------------------------------------------------------------------------------------------------
static VkQueue_T g_queue_obj;
static VkPhysicalDevice_T *g_dev_phys;      // the device's adapter (the pipeline cache's header)

VKD(VkResult) d_vkCreateDevice(VkPhysicalDevice p, const VkDeviceCreateInfo *, const VkAllocationCallbacks *, VkDevice *out)
{
    if (D) return VK_ERROR_INITIALIZATION_FAILED;     // one device in the process's life: the renderer's rebuilds keep it
    if (FAILED(make_device(p->adapter, &D, &X, &g_level)) || g_level < D3D_FEATURE_LEVEL_11_0) {
        rel(X);
        rel(D);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    X->QueryInterface(__uuidof(ID3D11DeviceContext1), (void **)&X1);
    ID3D11Device5 *d5 = nullptr;
    if (SUCCEEDED(D->QueryInterface(__uuidof(ID3D11Device5), (void **)&d5)) &&
        SUCCEEDED(X->QueryInterface(__uuidof(ID3D11DeviceContext4), (void **)&X4)) &&
        SUCCEEDED(d5->CreateFence(0, D3D11_FENCE_FLAG_NONE, __uuidof(ID3D11Fence), (void **)&g_fence)))
        g_fence_event = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    rel(d5);
    if (!g_fence) rel(X4);
    if (!internal_make()) {
        fprintf(g_hle_log, "native: d3d11: the renderer's own passes could not be made\n");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    fewer_calls_make();
    {
        D3D11_FEATURE_DATA_D3D11_OPTIONS opt = {};
        g_base_offsets = X1 && SUCCEEDED(D->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &opt, sizeof opt)) && opt.ConstantBufferOffsetting &&
                         base_room(1u << 16);
        D3D11_BUFFER_DESC cd = {16, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
        if (FAILED(D->CreateBuffer(&cd, nullptr, &g_base_dyn))) g_base_dyn = nullptr;
    }
    fprintf(g_hle_log, "native: Direct3D 11 (the D3D11 renderer), %s, feature level %x, fences %s, ClearView %s, tearing %s\n", p->props.deviceName,
            (unsigned)g_level, g_fence ? "ID3D11Fence" : "event queries", X1 ? "yes" : "no", g_tearing ? "yes" : "no");
    g_dev_phys = p;
    *out = new VkDevice_T{p};
    return VK_SUCCESS;
}

VKD(void) d_vkGetDeviceQueue(VkDevice, uint32_t, uint32_t, VkQueue *q) { *q = &g_queue_obj; }

// ---- memory and buffers ---------------------------------------------------------------------------------------------------------
VKD(VkResult) d_vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo *ai, const VkAllocationCallbacks *, VkDeviceMemory *out)
{
    auto *m = new VkDeviceMemory_T{ai->allocationSize, ai->memoryTypeIndex, nullptr};
    if (ai->memoryTypeIndex) {
        // the pages written are what goes to the card's copy of a buffer in it (update_mirrors)
        m->host = (uint8_t *)VirtualAlloc(nullptr, (SIZE_T)ai->allocationSize, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
        if (!m->host) {
            delete m;
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }
    }
    *out = m;
    return VK_SUCCESS;
}

VKD(void) d_vkFreeMemory(VkDevice, VkDeviceMemory m, const VkAllocationCallbacks *)
{
    if (!m) return;
    if (m->host) VirtualFree(m->host, 0, MEM_RELEASE);
    delete m;
}

VKD(VkResult) d_vkMapMemory(VkDevice, VkDeviceMemory m, VkDeviceSize off, VkDeviceSize, VkMemoryMapFlags, void **out)
{
    if (!m->host) return VK_ERROR_MEMORY_MAP_FAILED;
    *out = m->host + off;
    return VK_SUCCESS;
}

VKD(VkResult) d_vkCreateBuffer(VkDevice, const VkBufferCreateInfo *ci, const VkAllocationCallbacks *, VkBuffer *out)
{
    auto *b = new VkBuffer_T{};
    b->size = ci->size;
    b->usage = ci->usage;
    *out = b;
    return VK_SUCCESS;
}

VKD(void) d_vkGetBufferMemoryRequirements(VkDevice, VkBuffer b, VkMemoryRequirements *r)
{
    r->size = (b->size + 255) & ~(VkDeviceSize)255;
    r->alignment = 256;
    r->memoryTypeBits = 7;
}

static ID3D11Buffer *make_d3d_buffer(VkBufferUsageFlags usage, VkDeviceSize size, const void *init)
{
    if (size > ((VkDeviceSize)2 << 30) - 16) return nullptr;
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (UINT)((size + 15) & ~(VkDeviceSize)15);
    bd.Usage = D3D11_USAGE_DEFAULT;
    if (usage & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) bd.BindFlags |= D3D11_BIND_VERTEX_BUFFER;
    if (usage & VK_BUFFER_USAGE_INDEX_BUFFER_BIT) bd.BindFlags |= D3D11_BIND_INDEX_BUFFER;
    // vertices and indices read by shaders too: the merged draws' vertex shader and index pass (pull_plan)
    if ((usage & (VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) || !bd.BindFlags) {
        bd.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags |= D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    }
    std::vector<uint8_t> pad;
    D3D11_SUBRESOURCE_DATA sd = {init, 0, 0};
    if (init && bd.ByteWidth != size) {
        pad.assign(bd.ByteWidth, 0);
        memcpy(pad.data(), init, (size_t)size);
        sd.pSysMem = pad.data();
    }
    ID3D11Buffer *b = nullptr;
    if (FAILED(D->CreateBuffer(&bd, init ? &sd : nullptr, &b))) return nullptr;
    return b;
}

VKD(VkResult) d_vkBindBufferMemory(VkDevice, VkBuffer b, VkDeviceMemory m, VkDeviceSize off)
{
    b->mem = m;
    b->off = off;
    if (!m->host) {
        b->buf = make_d3d_buffer(b->usage, b->size, nullptr);
        if (!b->buf) {
            fprintf(g_hle_log, "native: d3d11: no buffer of %llu MB on the card\n", (unsigned long long)(b->size >> 20));
            return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        }
    }
    return VK_SUCCESS;
}

static std::set<VkBuffer_T *> g_mirrors;    // host buffers the GPU reads (under CTX)

// ---- the upload ring ----------------------------------------------------------------------------------------------------------------
// What goes from the CPU's memory into a buffer of the card's (vkCmdCopyBuffer from host memory: the frame's vertices, indices and
// lights; the mirrors' written pages: the merged draws' matrices) is written into a dynamic buffer the GPU does not wait for
// (MAP_WRITE_NO_OVERWRITE; DISCARD when the ring begins again, the driver giving a fresh one while the old is still copied from)
// and copied from there by the GPU. UpdateSubresource did it in one call, but into a buffer the card is still drawing from
// (the frame before) the driver copies the data a second time to keep it apart, and pays for each piece (the vertex cache's
// fresh runs are many). HP2_D3D11UPRING=0: UpdateSubresource as before.
struct UpPiece {
    UINT dst, size;
    const uint8_t *src;
};
static ID3D11Buffer *g_up;
static UINT g_up_cap, g_up_at;
static int g_up_on = -1;

static void upload(ID3D11Buffer *dst, const UpPiece *p, size_t n)
{
    if (!dst || !n) return;
    if (g_up_on < 0) {
        const char *e = getenv("HP2_D3D11UPRING");
        g_up_on = !(e && atoi(e) == 0);
    }
    uint64_t total = 0;
    for (size_t i = 0; i < n; i++) total += (p[i].size + 15u) & ~15u;
    bool discard = false;
    if (g_up_on && total && total <= (256u << 20)) {
        if (!g_up || g_up_cap < total) {
            UINT cap = std::max<UINT>(g_up_cap, 16u << 20);
            while (cap < 2 * total) cap *= 2;
            rel(g_up);
            D3D11_BUFFER_DESC bd = {cap, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
            g_up_cap = SUCCEEDED(D->CreateBuffer(&bd, nullptr, &g_up)) ? cap : 0;
            {
                char t[96];
                snprintf(t, sizeof t, "the upload ring made at %u MB (%llu KB at once)", cap >> 20, (unsigned long long)(total >> 10));
                trap_event(t);
            }
            if (!g_up_cap) g_up = nullptr, g_up_on = 0;     // (none could be made: UpdateSubresource from now on)
            g_up_at = 0;
            discard = true;
        } else if (g_up_at + total > g_up_cap) {
            g_up_at = 0;
            discard = true;
        }
    }
    D3D11_MAPPED_SUBRESOURCE m;
    if (!g_up_on || !g_up || !total || total > g_up_cap ||
        FAILED(X->Map(g_up, 0, discard ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m))) {
        for (size_t i = 0; i < n; i++) {
            const D3D11_BOX box = {p[i].dst, 0, 0, p[i].dst + p[i].size, 1, 1};
            X->UpdateSubresource(dst, 0, &box, p[i].src, 0, 0);
        }
        return;
    }
    UINT at = g_up_at;
    for (size_t i = 0; i < n; i++) {
        memcpy((uint8_t *)m.pData + at, p[i].src, p[i].size);
        at += (p[i].size + 15u) & ~15u;
    }
    X->Unmap(g_up, 0);
    at = g_up_at;
    for (size_t i = 0; i < n; i++) {
        const D3D11_BOX box = {at, 0, 0, at + p[i].size, 1, 1};
        X->CopySubresourceRegion(dst, 0, p[i].dst, 0, 0, g_up, 0, &box);
        at += (p[i].size + 15u) & ~15u;
    }
    g_up_at = at;
}

VKD(void) d_vkDestroyBuffer(VkDevice, VkBuffer b, const VkAllocationCallbacks *)
{
    if (!b) return;
    std::lock_guard<std::recursive_mutex> hold(CTX);
    g_mirrors.erase(b);
    for (auto &kv : b->srvs) kv.second->Release();
    rel(b->buf);
    delete b;
}

// the buffer the card reads: a host buffer's copy is made the first time it is drawn from, and gets its written pages at every submit
static ID3D11Buffer *gpu_buf(VkBuffer_T *b)
{
    if (!b) return nullptr;
    if (b->buf || !b->host()) return b->buf;
    b->buf = make_d3d_buffer(b->usage, b->size, b->host());
    if (!b->buf) return nullptr;
    b->mirror = true;
    ResetWriteWatch(b->host(), (SIZE_T)b->size);
    g_mirrors.insert(b);
    return b->buf;
}

static void update_mirrors()
{
    static std::vector<void *> pages;
    static std::vector<UpPiece> pieces;
    for (VkBuffer_T *b : g_mirrors) {
        uint8_t *base = b->host();
        const uintptr_t page0 = (uintptr_t)base & ~(uintptr_t)4095;
        const SIZE_T span = (SIZE_T)((uintptr_t)base + b->size - page0);
        pages.resize(span / 4096 + 2);
        ULONG_PTR n = pages.size();
        DWORD gran = 4096;
        if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, (void *)page0, span, pages.data(), &n, &gran) != 0 || !n) continue;
        pieces.clear();
        for (ULONG_PTR i = 0; i < n;) {
            uintptr_t lo = (uintptr_t)pages[i], hi = lo + gran;
            for (i++; i < n && (uintptr_t)pages[i] == hi; i++) hi += gran;
            const uintptr_t s = std::max(lo, (uintptr_t)base), e = std::min(hi, (uintptr_t)base + (uintptr_t)b->size);
            if (e <= s) continue;
            pieces.push_back({(UINT)(s - (uintptr_t)base), (UINT)(e - s), (const uint8_t *)s});
        }
        upload(b->buf, pieces.data(), pieces.size());
    }
}

static ID3D11ShaderResourceView *buffer_srv(VkBuffer_T *b, VkDeviceSize off, VkDeviceSize range)
{
    ID3D11Buffer *buf = gpu_buf(b);
    if (!buf) return nullptr;
    if (range == VK_WHOLE_SIZE || off + range > b->size) range = b->size - off;
    auto key = std::make_pair(off, range);
    auto it = b->srvs.find(key);
    if (it != b->srvs.end()) return it->second;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = DXGI_FORMAT_R32_TYPELESS;
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    sd.BufferEx.FirstElement = (UINT)(off / 4);
    sd.BufferEx.NumElements = (UINT)(range / 4);
    sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    ID3D11ShaderResourceView *v = nullptr;
    if (FAILED(D->CreateShaderResourceView(buf, &sd, &v))) return nullptr;
    b->srvs[key] = v;
    return v;
}

// ---- images and views -------------------------------------------------------------------------------------------------------------
VKD(VkResult) d_vkCreateImage(VkDevice, const VkImageCreateInfo *ci, const VkAllocationCallbacks *, VkImage *out)
{
    auto *im = new VkImage_T{};
    im->format = ci->format;
    im->typed = dxgi_of(ci->format, &im->bpp);
    im->depth = ci->format == VK_FORMAT_D32_SFLOAT;
    im->tex_fmt = im->depth ? DXGI_FORMAT_R32_TYPELESS : im->typed;
    im->w = ci->extent.width, im->h = ci->extent.height;
    im->levels = ci->mipLevels, im->layers = ci->arrayLayers, im->samples = ci->samples;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = im->w;
    td.Height = im->h;
    td.MipLevels = im->levels;
    td.ArraySize = im->layers;
    td.Format = im->tex_fmt;
    td.SampleDesc.Count = im->samples;
    td.Usage = D3D11_USAGE_DEFAULT;
    if (im->depth) td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    else {
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        // a blit or a clear lands in it by a target of its own
        if ((ci->usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) && ci->format != VK_FORMAT_R32G32B32_SFLOAT)
            td.BindFlags |= D3D11_BIND_RENDER_TARGET;
    }
    im->bind = td.BindFlags;
    if (im->typed == DXGI_FORMAT_UNKNOWN || FAILED(D->CreateTexture2D(&td, nullptr, &im->tex))) {
        fprintf(g_hle_log, "native: d3d11: no image of %u x %u, format %d, %u samples\n", im->w, im->h, (int)ci->format, im->samples);
        delete im;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    im->rtv.assign(im->levels, nullptr);
    im->srv.assign(im->levels, nullptr);
    im->dsv.assign(im->levels, nullptr);
    *out = im;
    return VK_SUCCESS;
}

VKD(void) d_vkGetImageMemoryRequirements(VkDevice, VkImage im, VkMemoryRequirements *r)
{
    VkDeviceSize s = (VkDeviceSize)im->w * im->h * im->bpp * im->layers * im->samples;
    s += s / 3;
    r->size = (s + 65535) & ~(VkDeviceSize)65535;
    r->alignment = 65536;
    r->memoryTypeBits = 1;
}

VKD(VkResult) d_vkBindImageMemory(VkDevice, VkImage, VkDeviceMemory, VkDeviceSize) { return VK_SUCCESS; }

VKD(void) d_vkDestroyImage(VkDevice, VkImage im, const VkAllocationCallbacks *)
{
    if (!im) return;
    std::lock_guard<std::recursive_mutex> hold(CTX);
    forget(im);
    im->views_free();
    rel(im->tex);
    delete im;
}

static D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc(VkImage_T *im, uint32_t level, uint32_t levels)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = im->typed;
    if (im->samples > 1) sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
    else if (im->layers > 1) {
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        sd.Texture2DArray = {level, levels, 0, im->layers};
    } else {
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D = {level, levels};
    }
    return sd;
}

VKD(VkResult) d_vkCreateImageView(VkDevice, const VkImageViewCreateInfo *ci, const VkAllocationCallbacks *, VkImageView *out)
{
    VkImage_T *im = ci->image;
    auto *v = new VkImageView_T{};
    v->img = im;
    v->fmt = dxgi_of(ci->format);
    v->level = ci->subresourceRange.baseMipLevel;
    v->levels = ci->subresourceRange.levelCount == VK_REMAINING_MIP_LEVELS ? im->levels - v->level : ci->subresourceRange.levelCount;
    v->layer = ci->subresourceRange.baseArrayLayer;
    if (im->bind & D3D11_BIND_SHADER_RESOURCE) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = srv_desc(im, v->level, v->levels);
        sd.Format = v->fmt;
        if (FAILED(D->CreateShaderResourceView(im->tex, &sd, &v->srv))) v->srv = nullptr;
    }
    *out = v;
    return VK_SUCCESS;
}

// The view as the window's shaders read it (native.frag's TEXWIN: sampler2DArray, the layer the draw's own): an array image's
// view is its whole array already (srv_desc); any other image is made an array of its one layer here, once.
static ID3D11ShaderResourceView *arr_srv(VkImageView_T *v)
{
    if (!v || !v->srv || v->img->layers > 1 || v->img->samples > 1) return v ? v->srv : nullptr;
    if (!v->srv_arr) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = v->fmt;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        sd.Texture2DArray = {v->level, v->levels, 0, 1};
        if (FAILED(D->CreateShaderResourceView(v->img->tex, &sd, &v->srv_arr))) v->srv_arr = nullptr;
    }
    return v->srv_arr;
}

VKD(void) d_vkDestroyImageView(VkDevice, VkImageView v, const VkAllocationCallbacks *)
{
    if (!v) return;
    std::lock_guard<std::recursive_mutex> hold(CTX);
    rel(v->srv);
    rel(v->srv_arr);
    rel(v->rtv);
    rel(v->dsv[0]);
    rel(v->dsv[1]);
    delete v;
}

static ID3D11RenderTargetView *level_rtv(VkImage_T *im, uint32_t level)
{
    if (level >= im->levels || !(im->bind & D3D11_BIND_RENDER_TARGET)) return nullptr;
    if (!im->rtv[level]) {
        D3D11_RENDER_TARGET_VIEW_DESC rd = {};
        rd.Format = im->typed;
        if (im->samples > 1) rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
        else if (im->layers > 1) {
            rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            rd.Texture2DArray = {level, 0, 1};
        } else {
            rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            rd.Texture2D.MipSlice = level;
        }
        D->CreateRenderTargetView(im->tex, &rd, &im->rtv[level]);
    }
    return im->rtv[level];
}

static ID3D11ShaderResourceView *level_srv(VkImage_T *im, uint32_t level)
{
    if (level >= im->levels || !(im->bind & D3D11_BIND_SHADER_RESOURCE)) return nullptr;
    if (!im->srv[level]) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = srv_desc(im, level, 1);
        D->CreateShaderResourceView(im->tex, &sd, &im->srv[level]);
    }
    return im->srv[level];
}

static ID3D11DepthStencilView *make_dsv(VkImage_T *im, uint32_t level, bool ro)
{
    D3D11_DEPTH_STENCIL_VIEW_DESC dd = {};
    dd.Format = DXGI_FORMAT_D32_FLOAT;
    dd.Flags = ro ? D3D11_DSV_READ_ONLY_DEPTH : 0;
    if (im->samples > 1) dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
    else {
        dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        dd.Texture2D.MipSlice = level;
    }
    ID3D11DepthStencilView *v = nullptr;
    D->CreateDepthStencilView(im->tex, &dd, &v);
    return v;
}

static ID3D11DepthStencilView *level_dsv(VkImage_T *im, uint32_t level)
{
    if (!im->depth || level >= im->levels) return nullptr;
    if (!im->dsv[level]) im->dsv[level] = make_dsv(im, level, false);
    return im->dsv[level];
}

static ID3D11RenderTargetView *view_rtv(VkImageView_T *v)
{
    if (!v->rtv) {
        if (ID3D11RenderTargetView *r = level_rtv(v->img, v->level)) r->AddRef(), v->rtv = r;
    }
    return v->rtv;
}

static ID3D11DepthStencilView *view_dsv(VkImageView_T *v, bool ro)
{
    if (!v->img->depth) return nullptr;
    if (!v->dsv[ro]) v->dsv[ro] = make_dsv(v->img, v->level, ro);
    return v->dsv[ro];
}

// ---- samplers, shaders, layouts, sets --------------------------------------------------------------------------------------------
static D3D11_TEXTURE_ADDRESS_MODE address_of(VkSamplerAddressMode m)
{
    switch (m) {
    case VK_SAMPLER_ADDRESS_MODE_REPEAT: return D3D11_TEXTURE_ADDRESS_WRAP;
    case VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT: return D3D11_TEXTURE_ADDRESS_MIRROR;
    case VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER: return D3D11_TEXTURE_ADDRESS_BORDER;
    case VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE: return D3D11_TEXTURE_ADDRESS_MIRROR_ONCE;
    default: return D3D11_TEXTURE_ADDRESS_CLAMP;
    }
}

VKD(VkResult) d_vkCreateSampler(VkDevice, const VkSamplerCreateInfo *ci, const VkAllocationCallbacks *, VkSampler *out)
{
    D3D11_SAMPLER_DESC sd = {};
    if (ci->anisotropyEnable) {
        sd.Filter = D3D11_FILTER_ANISOTROPIC;
        sd.MaxAnisotropy = (UINT)std::clamp(ci->maxAnisotropy, 1.0f, 16.0f);
    } else {
        sd.Filter = D3D11_ENCODE_BASIC_FILTER(ci->minFilter == VK_FILTER_LINEAR ? D3D11_FILTER_TYPE_LINEAR : D3D11_FILTER_TYPE_POINT,
                                              ci->magFilter == VK_FILTER_LINEAR ? D3D11_FILTER_TYPE_LINEAR : D3D11_FILTER_TYPE_POINT,
                                              ci->mipmapMode == VK_SAMPLER_MIPMAP_MODE_LINEAR ? D3D11_FILTER_TYPE_LINEAR : D3D11_FILTER_TYPE_POINT,
                                              D3D11_FILTER_REDUCTION_TYPE_STANDARD);
        sd.MaxAnisotropy = 1;
    }
    sd.AddressU = address_of(ci->addressModeU);
    sd.AddressV = address_of(ci->addressModeV);
    sd.AddressW = address_of(ci->addressModeW);
    sd.MipLODBias = ci->mipLodBias;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MinLOD = ci->minLod;
    sd.MaxLOD = ci->maxLod >= VK_LOD_CLAMP_NONE ? D3D11_FLOAT32_MAX : ci->maxLod;
    if (ci->borderColor == VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE || ci->borderColor == VK_BORDER_COLOR_INT_OPAQUE_WHITE)
        sd.BorderColor[0] = sd.BorderColor[1] = sd.BorderColor[2] = sd.BorderColor[3] = 1;
    else if (ci->borderColor == VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK || ci->borderColor == VK_BORDER_COLOR_INT_OPAQUE_BLACK)
        sd.BorderColor[3] = 1;
    auto *s = new VkSampler_T{};
    if (FAILED(D->CreateSamplerState(&sd, &s->s))) {
        delete s;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    *out = s;
    return VK_SUCCESS;
}

VKD(void) d_vkDestroySampler(VkDevice, VkSampler s, const VkAllocationCallbacks *)
{
    if (!s) return;
    rel(s->s);
    delete s;
}

static std::unordered_map<uint64_t, const D3DShaderEntry *> g_shader_map;

VKD(VkResult) d_vkCreateShaderModule(VkDevice, const VkShaderModuleCreateInfo *ci, const VkAllocationCallbacks *, VkShaderModule *out)
{
    static std::once_flag once;
    std::call_once(once, [] {
        for (const D3DShaderEntry &e : kD3DShaders) g_shader_map[e.hash] = &e;
    });
    const uint64_t h = fnv64(ci->pCode, ci->codeSize);
    auto it = g_shader_map.find(h);
    if (it == g_shader_map.end()) {
        fprintf(g_hle_log, "native: d3d11: a shader of %zu bytes not built for D3D11 (%016llx)\n", ci->codeSize, (unsigned long long)h);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    auto *m = new VkShaderModule_T{};
    m->e = it->second;
    m->inst = strstr(m->e->hlsl, "hp2_base") != nullptr;
    // the specialization constants, from SPIRV-Cross's "static const <type> x = SPIRV_CROSS_CONSTANT_ID_<n>;" and their defaults
    const std::string text = m->e->hlsl;
    for (size_t at = text.find("static const "); at != std::string::npos; at = text.find("static const ", at + 1)) {
        const size_t eol = text.find('\n', at);
        const std::string line = text.substr(at, eol - at);
        const size_t id_at = line.find("= SPIRV_CROSS_CONSTANT_ID_");
        if (id_at == std::string::npos) continue;
        SpecConst c;
        c.type = line.substr(13, line.find(' ', 13) - 13);
        c.id = (uint32_t)atoi(line.c_str() + id_at + 26);
        const std::string def = "#define SPIRV_CROSS_CONSTANT_ID_" + std::to_string(c.id) + " ";
        const size_t d = text.find(def);
        if (d != std::string::npos) c.def = text.substr(d + def.size(), text.find('\n', d) - d - def.size());
        m->spec.push_back(c);
    }
    *out = m;
    return VK_SUCCESS;
}

VKD(void) d_vkDestroyShaderModule(VkDevice, VkShaderModule m, const VkAllocationCallbacks *)
{
    if (!m) return;
    rel(m->vs);
    rel(m->ps);
    delete m;
}

VKD(VkResult) d_vkCreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo *ci, const VkAllocationCallbacks *, VkDescriptorSetLayout *out)
{
    auto *l = new VkDescriptorSetLayout_T{};
    for (auto &t : l->type) t = VK_DESCRIPTOR_TYPE_MAX_ENUM;
    for (uint32_t i = 0; i < ci->bindingCount; i++) {
        const VkDescriptorSetLayoutBinding &b = ci->pBindings[i];
        if (b.binding >= 4 || b.descriptorCount != 1) {
            fprintf(g_hle_log, "native: d3d11: a set's binding %u (%u of them) does not fit\n", b.binding, b.descriptorCount);
            delete l;
            return VK_ERROR_INITIALIZATION_FAILED;
        }
        l->type[b.binding] = b.descriptorType;
    }
    *out = l;
    return VK_SUCCESS;
}

VKD(void) d_vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout l, const VkAllocationCallbacks *) { delete l; }

VKD(VkResult) d_vkCreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo *ci, const VkAllocationCallbacks *, VkPipelineLayout *out)
{
    auto *l = new VkPipelineLayout_T{};
    l->sets.assign(ci->pSetLayouts, ci->pSetLayouts + ci->setLayoutCount);
    *out = l;
    return VK_SUCCESS;
}

VKD(void) d_vkDestroyPipelineLayout(VkDevice, VkPipelineLayout l, const VkAllocationCallbacks *) { delete l; }

VKD(VkResult) d_vkCreateDescriptorPool(VkDevice, const VkDescriptorPoolCreateInfo *, const VkAllocationCallbacks *, VkDescriptorPool *out)
{
    *out = new VkDescriptorPool_T{};
    return VK_SUCCESS;
}

VKD(void) d_vkDestroyDescriptorPool(VkDevice, VkDescriptorPool p, const VkAllocationCallbacks *)
{
    if (!p) return;
    for (VkDescriptorSet_T *s : p->sets) delete s;
    delete p;
}

VKD(VkResult) d_vkAllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo *ai, VkDescriptorSet *out)
{
    VkDescriptorPool_T *p = ai->descriptorPool;
    std::lock_guard<std::mutex> hold(p->mx);
    for (uint32_t i = 0; i < ai->descriptorSetCount; i++) {
        auto *s = new VkDescriptorSet_T{};
        s->layout = ai->pSetLayouts[i];
        s->pool = p;
        for (int b = 0; b < 4; b++) s->d[b].type = s->layout->type[b];
        p->sets.insert(s);
        out[i] = s;
    }
    return VK_SUCCESS;
}

VKD(VkResult) d_vkFreeDescriptorSets(VkDevice, VkDescriptorPool p, uint32_t n, const VkDescriptorSet *sets)
{
    std::lock_guard<std::mutex> hold(p->mx);
    for (uint32_t i = 0; i < n; i++)
        if (sets[i] && p->sets.erase(sets[i])) delete sets[i];
    return VK_SUCCESS;
}

VKD(void) d_vkUpdateDescriptorSets(VkDevice, uint32_t n, const VkWriteDescriptorSet *w, uint32_t, const VkCopyDescriptorSet *)
{
    for (uint32_t i = 0; i < n; i++) {
        for (uint32_t k = 0; k < w[i].descriptorCount; k++) {
            const uint32_t b = w[i].dstBinding + w[i].dstArrayElement + k;
            if (b >= 4) continue;
            Desc &d = w[i].dstSet->d[b];
            d.type = w[i].descriptorType;
            if (d.type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
                d.view = w[i].pImageInfo[k].imageView;
                d.sampler = w[i].pImageInfo[k].sampler;
            } else if (d.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) {
                d.buf = w[i].pBufferInfo[k].buffer;
                d.off = w[i].pBufferInfo[k].offset;
                d.range = w[i].pBufferInfo[k].range;
            }
        }
    }
}

// ---- render passes and framebuffers ----------------------------------------------------------------------------------------------
static bool read_only_layout(VkImageLayout l)
{
    return l == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL || l == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL ||
           l == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL || l == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

VKD(VkResult) d_vkCreateRenderPass(VkDevice, const VkRenderPassCreateInfo *ci, const VkAllocationCallbacks *, VkRenderPass *out)
{
    auto *rp = new VkRenderPass_T{};
    for (uint32_t i = 0; i < ci->attachmentCount; i++)
        rp->att.push_back({ci->pAttachments[i].format, (uint32_t)ci->pAttachments[i].samples, ci->pAttachments[i].loadOp});
    const VkSubpassDescription &s = ci->pSubpasses[0];
    for (uint32_t i = 0; i < s.colorAttachmentCount; i++) {
        rp->color.push_back((int)s.pColorAttachments[i].attachment);
        rp->resolve.push_back(s.pResolveAttachments && s.pResolveAttachments[i].attachment != VK_ATTACHMENT_UNUSED ? (int)s.pResolveAttachments[i].attachment : -1);
    }
    if (s.pDepthStencilAttachment && s.pDepthStencilAttachment->attachment != VK_ATTACHMENT_UNUSED) {
        rp->depth = (int)s.pDepthStencilAttachment->attachment;
        rp->depth_ro = read_only_layout(s.pDepthStencilAttachment->layout);
    }
    *out = rp;
    return VK_SUCCESS;
}

VKD(VkResult) d_vkCreateRenderPass2(VkDevice, const VkRenderPassCreateInfo2 *ci, const VkAllocationCallbacks *, VkRenderPass *out)
{
    auto *rp = new VkRenderPass_T{};
    for (uint32_t i = 0; i < ci->attachmentCount; i++)
        rp->att.push_back({ci->pAttachments[i].format, (uint32_t)ci->pAttachments[i].samples, ci->pAttachments[i].loadOp});
    const VkSubpassDescription2 &s = ci->pSubpasses[0];
    for (uint32_t i = 0; i < s.colorAttachmentCount; i++) {
        rp->color.push_back((int)s.pColorAttachments[i].attachment);
        rp->resolve.push_back(s.pResolveAttachments && s.pResolveAttachments[i].attachment != VK_ATTACHMENT_UNUSED ? (int)s.pResolveAttachments[i].attachment : -1);
    }
    if (s.pDepthStencilAttachment && s.pDepthStencilAttachment->attachment != VK_ATTACHMENT_UNUSED) {
        rp->depth = (int)s.pDepthStencilAttachment->attachment;
        rp->depth_ro = read_only_layout(s.pDepthStencilAttachment->layout);
    }
    for (const VkBaseInStructure *n = (const VkBaseInStructure *)s.pNext; n; n = n->pNext)
        if (n->sType == VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE) {
            auto *r = (const VkSubpassDescriptionDepthStencilResolve *)n;
            if (r->pDepthStencilResolveAttachment && r->pDepthStencilResolveAttachment->attachment != VK_ATTACHMENT_UNUSED)
                rp->depth_resolve = (int)r->pDepthStencilResolveAttachment->attachment;
        }
    *out = rp;
    return VK_SUCCESS;
}

VKD(void) d_vkDestroyRenderPass(VkDevice, VkRenderPass rp, const VkAllocationCallbacks *) { delete rp; }

VKD(VkResult) d_vkCreateFramebuffer(VkDevice, const VkFramebufferCreateInfo *ci, const VkAllocationCallbacks *, VkFramebuffer *out)
{
    auto *fb = new VkFramebuffer_T{};
    fb->views.assign(ci->pAttachments, ci->pAttachments + ci->attachmentCount);
    fb->w = ci->width, fb->h = ci->height;
    *out = fb;
    return VK_SUCCESS;
}

VKD(void) d_vkDestroyFramebuffer(VkDevice, VkFramebuffer fb, const VkAllocationCallbacks *) { delete fb; }

// ---- pipelines --------------------------------------------------------------------------------------------------------------------
static std::mutex g_ps_mx;
static std::unordered_map<uint64_t, ID3D11PixelShader *> g_ps_variants;   // by the shader and its constants' values

VKD(VkResult) d_vkCreatePipelineCache(VkDevice, const VkPipelineCacheCreateInfo *ci, const VkAllocationCallbacks *, VkPipelineCache *out)
{
    auto *c = new VkPipelineCache_T{};
    // Vulkan's header (32 bytes, as native_vk.cpp checks it), then entries: key (8), size (4), the DXBC
    const uint8_t *p = (const uint8_t *)ci->pInitialData, *end = p + ci->initialDataSize;
    if (p && ci->initialDataSize > 32) {
        for (p += 32; end - p >= 12;) {
            uint64_t key;
            uint32_t n;
            memcpy(&key, p, 8);
            memcpy(&n, p + 8, 4);
            p += 12;
            if ((size_t)(end - p) < n) break;
            c->blobs[key].assign(p, p + n);
            p += n;
        }
    }
    *out = c;
    return VK_SUCCESS;
}

VKD(void) d_vkDestroyPipelineCache(VkDevice, VkPipelineCache c, const VkAllocationCallbacks *) { delete c; }

VKD(VkResult) d_vkGetPipelineCacheData(VkDevice, VkPipelineCache c, size_t *size, void *data)
{
    std::lock_guard<std::mutex> hold(c->mx);
    size_t n = 32;
    for (auto &kv : c->blobs) n += 12 + kv.second.size();
    if (!data) {
        *size = n;
        return VK_SUCCESS;
    }
    if (*size < n) return VK_INCOMPLETE;
    uint8_t *p = (uint8_t *)data;
    const uint32_t head[4] = {32, (uint32_t)VK_PIPELINE_CACHE_HEADER_VERSION_ONE, g_dev_phys ? g_dev_phys->props.vendorID : 0,
                              g_dev_phys ? g_dev_phys->props.deviceID : 0};
    memcpy(p, head, 16);
    memcpy(p + 16, g_dev_phys ? g_dev_phys->props.pipelineCacheUUID : (const uint8_t *)"HP2-D3D11-0001\0\0", 16);
    p += 32;
    for (auto &kv : c->blobs) {
        const uint32_t k = (uint32_t)kv.second.size();
        memcpy(p, &kv.first, 8);
        memcpy(p + 8, &k, 4);
        memcpy(p + 12, kv.second.data(), k);
        p += 12 + k;
    }
    *size = n;
    return VK_SUCCESS;
}

// the pixel shader of a module with these constants: the one built when they are the defaults, else a variant compiled from the HLSL
static ID3D11PixelShader *pixel_shader(VkShaderModule_T *m, const VkSpecializationInfo *spec, VkPipelineCache_T *cache)
{
    std::vector<std::pair<std::string, std::string>> defs;
    bool other = false;
    if (spec)
        for (const SpecConst &c : m->spec)
            for (uint32_t i = 0; i < spec->mapEntryCount; i++) {
                const VkSpecializationMapEntry &e = spec->pMapEntries[i];
                if (e.constantID != c.id) continue;
                uint32_t raw = 0;
                memcpy(&raw, (const uint8_t *)spec->pData + e.offset, std::min<size_t>(e.size, 4));
                char v[48];
                if (c.type == "bool") snprintf(v, sizeof v, "%s", raw ? "true" : "false");
                else if (c.type == "int") snprintf(v, sizeof v, "%d", (int)raw);
                else if (c.type == "uint") snprintf(v, sizeof v, "%uu", raw);
                else {
                    float f;
                    memcpy(&f, &raw, 4);
                    snprintf(v, sizeof v, "%.9g", f);
                }
                if (c.def != v) other = true;
                defs.push_back({"SPIRV_CROSS_CONSTANT_ID_" + std::to_string(c.id), v});
            }
    if (!other) {
        std::lock_guard<std::mutex> hold(m->mx);
        if (!m->ps && FAILED(D->CreatePixelShader(m->e->dxbc, m->e->dxbc_size, nullptr, &m->ps))) m->ps = nullptr;
        if (m->ps) m->ps->AddRef();
        return m->ps;
    }
    // by the HLSL text, not only the SPIR-V: what spv2d3d.py makes of the same SPIR-V may change (2026-12-04: native_shadow.frag's
    // set 3, the same SPIR-V, another register), and a variant kept in the cache's file must not outlive it
    uint64_t key = text_key(m);
    for (auto &d : defs) key = fnv64(d.second.c_str(), d.second.size() + 1, fnv64(d.first.c_str(), d.first.size() + 1, key));
    {
        std::lock_guard<std::mutex> hold(g_ps_mx);
        auto it = g_ps_variants.find(key);
        if (it != g_ps_variants.end()) {
            it->second->AddRef();
            return it->second;
        }
    }
    std::vector<uint8_t> code;
    if (cache) {
        std::lock_guard<std::mutex> hold(cache->mx);
        auto it = cache->blobs.find(key);
        if (it != cache->blobs.end()) code = it->second;
    }
    if (code.empty()) {
        std::vector<D3D_SHADER_MACRO> mac;
        for (auto &d : defs) mac.push_back({d.first.c_str(), d.second.c_str()});
        mac.push_back({nullptr, nullptr});
        ID3DBlob *b = compile(m->e->hlsl, strlen(m->e->hlsl), m->e->name, mac.data(), "main", "ps_5_0");
        if (!b) return nullptr;
        code.assign((const uint8_t *)b->GetBufferPointer(), (const uint8_t *)b->GetBufferPointer() + b->GetBufferSize());
        b->Release();
        if (cache) {
            std::lock_guard<std::mutex> hold(cache->mx);
            cache->blobs[key] = code;
        }
    }
    ID3D11PixelShader *ps = nullptr;
    if (FAILED(D->CreatePixelShader(code.data(), code.size(), nullptr, &ps))) return nullptr;
    std::lock_guard<std::mutex> hold(g_ps_mx);
    auto it = g_ps_variants.find(key);
    if (it != g_ps_variants.end()) {
        ps->Release();
        ps = it->second;
    } else g_ps_variants[key] = ps;
    ps->AddRef();
    return ps;
}

static D3D11_BLEND blend_of(VkBlendFactor f, bool alpha)
{
    switch (f) {
    case VK_BLEND_FACTOR_ZERO: return D3D11_BLEND_ZERO;
    case VK_BLEND_FACTOR_ONE: return D3D11_BLEND_ONE;
    case VK_BLEND_FACTOR_SRC_COLOR: return alpha ? D3D11_BLEND_SRC_ALPHA : D3D11_BLEND_SRC_COLOR;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR: return alpha ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_INV_SRC_COLOR;
    case VK_BLEND_FACTOR_DST_COLOR: return alpha ? D3D11_BLEND_DEST_ALPHA : D3D11_BLEND_DEST_COLOR;
    case VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR: return alpha ? D3D11_BLEND_INV_DEST_ALPHA : D3D11_BLEND_INV_DEST_COLOR;
    case VK_BLEND_FACTOR_SRC_ALPHA: return D3D11_BLEND_SRC_ALPHA;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA: return D3D11_BLEND_INV_SRC_ALPHA;
    case VK_BLEND_FACTOR_DST_ALPHA: return D3D11_BLEND_DEST_ALPHA;
    case VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA: return D3D11_BLEND_INV_DEST_ALPHA;
    case VK_BLEND_FACTOR_CONSTANT_COLOR:
    case VK_BLEND_FACTOR_CONSTANT_ALPHA: return D3D11_BLEND_BLEND_FACTOR;
    case VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR:
    case VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA: return D3D11_BLEND_INV_BLEND_FACTOR;
    case VK_BLEND_FACTOR_SRC_ALPHA_SATURATE: return D3D11_BLEND_SRC_ALPHA_SAT;
    default: return D3D11_BLEND_ONE;
    }
}

static D3D11_BLEND_OP blend_op_of(VkBlendOp o)
{
    switch (o) {
    case VK_BLEND_OP_SUBTRACT: return D3D11_BLEND_OP_SUBTRACT;
    case VK_BLEND_OP_REVERSE_SUBTRACT: return D3D11_BLEND_OP_REV_SUBTRACT;
    case VK_BLEND_OP_MIN: return D3D11_BLEND_OP_MIN;
    case VK_BLEND_OP_MAX: return D3D11_BLEND_OP_MAX;
    default: return D3D11_BLEND_OP_ADD;
    }
}

static D3D11_PRIMITIVE_TOPOLOGY topology_of(VkPrimitiveTopology t)
{
    switch (t) {
    case VK_PRIMITIVE_TOPOLOGY_POINT_LIST: return D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST: return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP: return D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP;
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    default: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    }
}

// The vertex shader of a merged call: SPIRV-Cross's main as it is, called by an entry that fills its input as the input assembler
// would, from the vertex buffers as byte buffers (t126, t127: bindings 0 and 1, at the offsets the pull constants give). The vertex's
// number is the index's low vbits; its draw within the call, the index's top bits, is added to the instance's number.
// Empty: a vertex input this does not read (an instanced binding, a format not below, an array).
static std::string pull_source(const char *hlsl, const VkPipelineVertexInputStateCreateInfo *vi)
{
    static const char kIn[] = "struct SPIRV_Cross_Input\n{\n";
    const char *s = strstr(hlsl, kIn);
    if (!s || !strstr(hlsl, "SPIRV_Cross_Output main(SPIRV_Cross_Input stage_input)")) return {};
    s += sizeof kIn - 1;
    const char *e = strstr(s, "\n};");
    if (!e) return {};
    const std::string members(s, e);
    std::string body;
    for (size_t pos = 0; pos < members.size();) {
        size_t eol = members.find('\n', pos);
        if (eol == std::string::npos) eol = members.size();
        const std::string line = members.substr(pos, eol - pos);
        pos = eol + 1;
        const size_t colon = line.find(':'), semi = line.find(';');
        if (colon == std::string::npos || semi == std::string::npos || semi < colon) return {};
        std::vector<std::string> words;
        for (size_t w = 0; w < colon;) {
            while (w < colon && line[w] == ' ') w++;
            size_t we = w;
            while (we < colon && line[we] != ' ') we++;
            if (we > w) words.push_back(line.substr(w, we - w));
            w = we;
        }
        std::string sem = line.substr(colon + 1, semi - colon - 1);
        sem.erase(0, sem.find_first_not_of(' '));
        sem.erase(sem.find_last_not_of(' ') + 1);
        if (words.size() < 2 || words.back().find('[') != std::string::npos) return {};
        const std::string &type = words[words.size() - 2], &name = words.back();
        if (sem == "SV_InstanceID") {     // (main adds hp2_base, the draw's first instance: the call's base)
            body += "    i." + name + " = hp2_vid >> hp2_vbits;\n";
            continue;
        }
        if (sem == "SV_VertexID") {
            body += "    i." + name + " = v;\n";
            continue;
        }
        if (sem.compare(0, 8, "TEXCOORD") != 0 || !vi) return {};
        const uint32_t loc = (uint32_t)atoi(sem.c_str() + 8);
        const VkVertexInputAttributeDescription *a = nullptr;
        for (uint32_t k = 0; k < vi->vertexAttributeDescriptionCount; k++)
            if (vi->pVertexAttributeDescriptions[k].location == loc) a = &vi->pVertexAttributeDescriptions[k];
        if (!a || a->binding > 1) return {};
        uint32_t stride = 0;
        bool by_instance = true;
        for (uint32_t k = 0; k < vi->vertexBindingDescriptionCount; k++)
            if (vi->pVertexBindingDescriptions[k].binding == a->binding)
                stride = vi->pVertexBindingDescriptions[k].stride, by_instance = vi->pVertexBindingDescriptions[k].inputRate == VK_VERTEX_INPUT_RATE_INSTANCE;
        if (by_instance || (stride & 3) || (a->offset & 3)) return {};
        char addr[96];
        snprintf(addr, sizeof addr, "hp2_o%u + v * %uu + %uu", a->binding, stride, a->offset);
        const std::string buf = "hp2_v" + std::to_string(a->binding), at = std::string("(") + addr + ")";
        std::string val;
        bool fl = true;
        switch (a->format) {
        case VK_FORMAT_R32G32B32A32_SFLOAT: val = "asfloat(" + buf + ".Load4" + at + ")"; break;
        case VK_FORMAT_R32G32B32_SFLOAT: val = "float4(asfloat(" + buf + ".Load3" + at + "), 1.0)"; break;
        case VK_FORMAT_R32G32_SFLOAT: val = "float4(asfloat(" + buf + ".Load2" + at + "), 0.0, 1.0)"; break;
        case VK_FORMAT_R32_SFLOAT: val = "float4(asfloat(" + buf + ".Load" + at + "), 0.0, 0.0, 1.0)"; break;
        case VK_FORMAT_R8G8B8A8_UNORM: val = "hp2_un8(" + buf + ".Load" + at + ")"; break;
        case VK_FORMAT_R8G8B8A8_SNORM: val = "hp2_sn8(" + buf + ".Load" + at + ")"; break;
        case VK_FORMAT_R32G32B32A32_UINT: val = buf + ".Load4" + at, fl = false; break;
        case VK_FORMAT_R32_UINT: val = "uint4(" + buf + ".Load" + at + ", 0u, 0u, 1u)", fl = false; break;
        default: return {};
        }
        const bool member_float = type.compare(0, 5, "float") == 0, member_uint = type.compare(0, 4, "uint") == 0;
        if (!(member_float && fl) && !(member_uint && !fl)) return {};
        const char last = type.back();
        const int n = last >= '2' && last <= '4' ? last - '0' : 1;
        static const char *const kPart[5] = {"", ".x", ".xy", ".xyz", ""};
        body += "    i." + name + " = (" + val + ")" + kPart[n] + ";\n";
    }
    return std::string(hlsl) + R"(
ByteAddressBuffer hp2_v0 : register(t126);
ByteAddressBuffer hp2_v1 : register(t127);
cbuffer hp2_pull : register(b13) { uint hp2_vbits; uint hp2_o0; uint hp2_o1; uint hp2_pad; };
float4 hp2_un8(uint u) { return float4(u & 255u, (u >> 8) & 255u, (u >> 16) & 255u, u >> 24) / 255.0; }
float4 hp2_sn8(uint u) { int4 i = int4(u << 24, u << 16, u << 8, u) >> 24; return max(float4(i) / 127.0, -1.0); }
SPIRV_Cross_Output hp2_pull_main(uint hp2_vid : SV_VertexID)
{
    uint v = hp2_vid & ((1u << hp2_vbits) - 1u);
    SPIRV_Cross_Input i;
)" + body + "    return main(i);\n}\n";
}

struct PullVs {
    ID3D11VertexShader *vs = nullptr;
    std::vector<uint8_t> code;
};
static std::mutex g_pull_vs_mx;
static std::unordered_map<uint64_t, PullVs> g_pull_vs;      // by the shader and its vertex input; a null vs: not to be read so

static void pull_vs(VkPipeline_T *p, VkShaderModule_T *vsm, const VkPipelineVertexInputStateCreateInfo *vi, VkPipelineCache_T *cache)
{
    if (!g_pull_on || !vi || !p->inst || p->topo != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST) return;
    uint64_t key = fnv64("pull-b12", 8, text_key(vsm));    // (-b12: the draw number by hp2_base since 2026-12-03, not an attribute)
    key = fnv64(vi->pVertexBindingDescriptions, sizeof(VkVertexInputBindingDescription) * vi->vertexBindingDescriptionCount, key);
    key = fnv64(vi->pVertexAttributeDescriptions, sizeof(VkVertexInputAttributeDescription) * vi->vertexAttributeDescriptionCount, key);
    PullVs got;
    bool known;
    {
        std::lock_guard<std::mutex> hold(g_pull_vs_mx);
        auto it = g_pull_vs.find(key);
        known = it != g_pull_vs.end();
        if (known) got = it->second;
    }
    if (!known) {
        std::vector<uint8_t> code;
        if (cache) {
            std::lock_guard<std::mutex> hold(cache->mx);
            auto it = cache->blobs.find(key);
            if (it != cache->blobs.end()) code = it->second;
        }
        if (code.empty()) {
            const std::string src = pull_source(vsm->e->hlsl, vi);
            ID3DBlob *b = src.empty() ? nullptr : compile(src.data(), src.size(), vsm->e->name, nullptr, "hp2_pull_main", "vs_5_0");
            if (b) {
                code.assign((const uint8_t *)b->GetBufferPointer(), (const uint8_t *)b->GetBufferPointer() + b->GetBufferSize());
                b->Release();
                if (cache) {
                    std::lock_guard<std::mutex> hold(cache->mx);
                    cache->blobs[key] = code;
                }
            } else {
                fprintf(g_hle_log, "native: d3d11: %s's merged draws one by one (%s)\n", vsm->e->name, src.empty() ? "its vertex input is not read by loads" : "no shader");
            }
        }
        if (!code.empty() && FAILED(D->CreateVertexShader(code.data(), code.size(), nullptr, &got.vs))) got.vs = nullptr;
        got.code = std::move(code);
        std::lock_guard<std::mutex> hold(g_pull_vs_mx);
        auto it = g_pull_vs.find(key);
        if (it != g_pull_vs.end()) {
            rel(got.vs);
            got = it->second;
        } else g_pull_vs[key] = got;
    }
    if (!got.vs) return;
    p->il_pull = nullptr;                   // it reads no attribute: its vertices by loads, its draw by SV_VertexID and hp2_base
    got.vs->AddRef();
    p->vs_pull = got.vs;
}

static void pipeline_free(VkPipeline_T *p)
{
    rel(p->vs_pull);
    rel(p->il_pull);
    rel(p->vs);
    rel(p->ps);
    rel(p->il);
    rel(p->rs);
    rel(p->dss);
    rel(p->bs);
    delete p;
}

// the shader resource slots below 32 a shader's code reads, by d3dcompiler's reflection; all of them where it cannot tell
static uint32_t srv_slots(const void *dxbc, size_t size)
{
    // ID3D11ShaderReflection of d3dcompiler_47
    static const GUID kReflection = {0x8d536ca1, 0x0cca, 0x4956, {0xa8, 0x37, 0x78, 0x69, 0x63, 0x75, 0x55, 0x84}};
    if (!g_reflect || !dxbc || !size) return ~0u;
    ID3D11ShaderReflection *r = nullptr;
    if (FAILED(g_reflect(dxbc, size, kReflection, (void **)&r)) || !r) return ~0u;
    uint32_t mask = 0;
    D3D11_SHADER_DESC sd = {};
    bool ok = SUCCEEDED(r->GetDesc(&sd));
    for (UINT i = 0; ok && i < sd.BoundResources; i++) {
        D3D11_SHADER_INPUT_BIND_DESC bd = {};
        if (FAILED(r->GetResourceBindingDesc(i, &bd))) {
            ok = false;
            break;
        }
        if (bd.Type == D3D_SIT_CBUFFER || bd.Type == D3D_SIT_SAMPLER || bd.Type == D3D_SIT_UAV_RWTYPED || bd.Type == D3D_SIT_UAV_RWSTRUCTURED ||
            bd.Type == D3D_SIT_UAV_RWBYTEADDRESS || bd.Type == D3D_SIT_UAV_APPEND_STRUCTURED || bd.Type == D3D_SIT_UAV_CONSUME_STRUCTURED ||
            bd.Type == D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER)
            continue;
        for (UINT k = 0; k < std::max(1u, bd.BindCount); k++)
            if (bd.BindPoint + k < 32) mask |= 1u << (bd.BindPoint + k);
    }
    r->Release();
    return ok ? mask : ~0u;
}

static VkPipeline_T *make_pipeline(VkPipelineCache_T *cache, const VkGraphicsPipelineCreateInfo &ci)
{
    auto *p = new VkPipeline_T{};
    p->layout = ci.layout;
    VkShaderModule_T *vsm = nullptr;
    for (uint32_t i = 0; i < ci.stageCount; i++) {
        const VkPipelineShaderStageCreateInfo &st = ci.pStages[i];
        if (st.stage == VK_SHADER_STAGE_VERTEX_BIT) {
            vsm = st.module;
            std::lock_guard<std::mutex> hold(vsm->mx);
            if (!vsm->vs && FAILED(D->CreateVertexShader(vsm->e->dxbc, vsm->e->dxbc_size, nullptr, &vsm->vs))) vsm->vs = nullptr;
            if (vsm->vs) vsm->vs->AddRef(), p->vs = vsm->vs;
            p->inst = vsm->inst;
            p->vs_srv = srv_slots(vsm->e->dxbc, vsm->e->dxbc_size);
        } else if (st.stage == VK_SHADER_STAGE_FRAGMENT_BIT) {
            p->ps = pixel_shader(st.module, st.pSpecializationInfo, cache);
            p->win = st.module->e && st.module->e->name && !strncmp(st.module->e->name, "w_", 2);
            if (!p->ps) {
                pipeline_free(p);
                return nullptr;
            }
        }
    }
    if (!p->vs) {
        pipeline_free(p);
        return nullptr;
    }
    // the vertices: TEXCOORD<location> as SPIRV-Cross names them, and the instance's number
    std::vector<D3D11_INPUT_ELEMENT_DESC> el;
    if (const VkPipelineVertexInputStateCreateInfo *vi = ci.pVertexInputState) {
        for (uint32_t i = 0; i < vi->vertexBindingDescriptionCount; i++) {
            const VkVertexInputBindingDescription &b = vi->pVertexBindingDescriptions[i];
            if (b.binding < 2) p->stride[b.binding] = b.stride;
        }
        for (uint32_t i = 0; i < vi->vertexAttributeDescriptionCount; i++) {
            const VkVertexInputAttributeDescription &a = vi->pVertexAttributeDescriptions[i];
            bool instanced = false;
            for (uint32_t k = 0; k < vi->vertexBindingDescriptionCount; k++)
                if (vi->pVertexBindingDescriptions[k].binding == a.binding) instanced = vi->pVertexBindingDescriptions[k].inputRate == VK_VERTEX_INPUT_RATE_INSTANCE;
            el.push_back({"TEXCOORD", a.location, dxgi_of(a.format), a.binding, a.offset,
                          instanced ? D3D11_INPUT_PER_INSTANCE_DATA : D3D11_INPUT_PER_VERTEX_DATA, instanced ? 1u : 0u});
        }
    }
    if (!el.empty() && FAILED(D->CreateInputLayout(el.data(), (UINT)el.size(), vsm->e->dxbc, vsm->e->dxbc_size, &p->il))) {
        fprintf(g_hle_log, "native: d3d11: no input layout for %s\n", vsm->e->name);
        pipeline_free(p);
        return nullptr;
    }
    p->topo = topology_of(ci.pInputAssemblyState ? ci.pInputAssemblyState->topology : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.ScissorEnable = TRUE;
    rd.DepthClipEnable = TRUE;
    if (const VkPipelineRasterizationStateCreateInfo *r = ci.pRasterizationState) {
        rd.CullMode = r->cullMode == VK_CULL_MODE_FRONT_BIT ? D3D11_CULL_FRONT : r->cullMode == VK_CULL_MODE_BACK_BIT ? D3D11_CULL_BACK : D3D11_CULL_NONE;
        rd.FrontCounterClockwise = r->frontFace == VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rd.DepthClipEnable = !r->depthClampEnable;
    }
    const bool ms = ci.pMultisampleState && ci.pMultisampleState->rasterizationSamples > VK_SAMPLE_COUNT_1_BIT;
    rd.MultisampleEnable = ms;
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    if (const VkPipelineDepthStencilStateCreateInfo *z = ci.pDepthStencilState) {
        dd.DepthEnable = z->depthTestEnable;
        dd.DepthWriteMask = z->depthWriteEnable ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        dd.DepthFunc = (D3D11_COMPARISON_FUNC)(z->depthCompareOp + 1);
    }
    D3D11_BLEND_DESC bd = {};
    bd.AlphaToCoverageEnable = ci.pMultisampleState && ci.pMultisampleState->alphaToCoverageEnable;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (const VkPipelineColorBlendStateCreateInfo *c = ci.pColorBlendState) {
        bd.IndependentBlendEnable = c->attachmentCount > 1;
        for (uint32_t i = 0; i < c->attachmentCount && i < 8; i++) {
            const VkPipelineColorBlendAttachmentState &a = c->pAttachments[i];
            D3D11_RENDER_TARGET_BLEND_DESC &t = bd.RenderTarget[i];
            t.BlendEnable = a.blendEnable;
            t.SrcBlend = blend_of(a.srcColorBlendFactor, false);
            t.DestBlend = blend_of(a.dstColorBlendFactor, false);
            t.BlendOp = blend_op_of(a.colorBlendOp);
            t.SrcBlendAlpha = blend_of(a.srcAlphaBlendFactor, true);
            t.DestBlendAlpha = blend_of(a.dstAlphaBlendFactor, true);
            t.BlendOpAlpha = blend_op_of(a.alphaBlendOp);
            t.RenderTargetWriteMask = (UINT8)a.colorWriteMask;
        }
        memcpy(p->blend_k, c->blendConstants, sizeof p->blend_k);
    }
    if (FAILED(D->CreateRasterizerState(&rd, &p->rs)) || FAILED(D->CreateDepthStencilState(&dd, &p->dss)) || FAILED(D->CreateBlendState(&bd, &p->bs))) {
        pipeline_free(p);
        return nullptr;
    }
    pull_vs(p, vsm, ci.pVertexInputState, cache);
    return p;
}

VKD(VkResult) d_vkCreateGraphicsPipelines(VkDevice, VkPipelineCache cache, uint32_t n, const VkGraphicsPipelineCreateInfo *ci, const VkAllocationCallbacks *,
                                         VkPipeline *out)
{
    VkResult r = VK_SUCCESS;
    for (uint32_t i = 0; i < n; i++) {
        out[i] = make_pipeline(cache, ci[i]);
        if (!out[i]) r = VK_ERROR_INITIALIZATION_FAILED;
    }
    return r;
}

VKD(void) d_vkDestroyPipeline(VkDevice, VkPipeline p, const VkAllocationCallbacks *)
{
    if (!p) return;
    std::lock_guard<std::recursive_mutex> hold(CTX);
    forget(p);
    pipeline_free(p);
}

// ---- command buffers: recorded here, played at the submit ------------------------------------------------------------------------
enum Op : uint8_t {
    O_BEGIN_PASS, O_END_PASS, O_PIPELINE, O_VB, O_IB, O_SETS, O_PUSH, O_VIEWPORT, O_SCISSOR, O_DRAW, O_DRAW_INDEXED, O_DRAW_INDIRECT,
    O_DRAW_INDEXED_INDIRECT, O_COPY_BUFFER, O_COPY_TO_IMAGE, O_COPY_TO_BUFFER, O_COPY_IMAGE, O_BLIT, O_CLEAR_COLOR, O_CLEAR_ATT, O_EXEC,
    O_QUERY,                                // p the pool; c 0: reset a .. a + b - 1, 1: a timestamp into a, 2: begin a, 3: end a
    O_WINDOW                                // the window of textures (vk_d3d11_cmd_window): a sets from its bytes into places b on
};
struct Cmd {
    Op op;
    uint32_t a, b, c, d, e;
    void *p, *q;
    size_t data;                            // where its own bytes start in the buffer's bytes
};
struct VkCommandBuffer_T {
    std::vector<Cmd> cmds;
    std::vector<uint8_t> bytes;
    template <class T> size_t put(const T *v, size_t n)
    {
        const size_t at = bytes.size();
        bytes.resize(at + sizeof(T) * n);
        if (n) memcpy(bytes.data() + at, v, sizeof(T) * n);
        return at;
    }
    Cmd &add(Op op)
    {
        cmds.push_back({});
        cmds.back().op = op;
        return cmds.back();
    }
    void reset()
    {
        cmds.clear();
        bytes.clear();
    }
};

VKD(VkResult) d_vkCreateCommandPool(VkDevice, const VkCommandPoolCreateInfo *, const VkAllocationCallbacks *, VkCommandPool *out)
{
    *out = new VkCommandPool_T{};
    return VK_SUCCESS;
}

VKD(void) d_vkDestroyCommandPool(VkDevice, VkCommandPool p, const VkAllocationCallbacks *)
{
    if (!p) return;
    for (VkCommandBuffer_T *c : p->cbs) delete c;
    delete p;
}

VKD(VkResult) d_vkResetCommandPool(VkDevice, VkCommandPool p, VkCommandPoolResetFlags)
{
    for (VkCommandBuffer_T *c : p->cbs) c->reset();
    return VK_SUCCESS;
}

VKD(VkResult) d_vkAllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo *ai, VkCommandBuffer *out)
{
    for (uint32_t i = 0; i < ai->commandBufferCount; i++) {
        out[i] = new VkCommandBuffer_T{};
        ai->commandPool->cbs.push_back(out[i]);
    }
    return VK_SUCCESS;
}

VKD(VkResult) d_vkBeginCommandBuffer(VkCommandBuffer c, const VkCommandBufferBeginInfo *)
{
    c->reset();
    return VK_SUCCESS;
}
VKD(VkResult) d_vkEndCommandBuffer(VkCommandBuffer) { return VK_SUCCESS; }
VKD(VkResult) d_vkResetCommandBuffer(VkCommandBuffer c, VkCommandBufferResetFlags)
{
    c->reset();
    return VK_SUCCESS;
}

VKD(void) d_vkCmdBeginRenderPass(VkCommandBuffer c, const VkRenderPassBeginInfo *bi, VkSubpassContents)
{
    Cmd &k = c->add(O_BEGIN_PASS);
    k.p = bi->renderPass;
    k.q = bi->framebuffer;
    k.a = (uint32_t)bi->renderArea.offset.x, k.b = (uint32_t)bi->renderArea.offset.y;
    k.c = bi->renderArea.extent.width, k.d = bi->renderArea.extent.height;
    k.e = bi->clearValueCount;
    k.data = c->put(bi->pClearValues, bi->clearValueCount);
}
VKD(void) d_vkCmdEndRenderPass(VkCommandBuffer c) { c->add(O_END_PASS); }
VKD(void) d_vkCmdBindPipeline(VkCommandBuffer c, VkPipelineBindPoint, VkPipeline p) { c->add(O_PIPELINE).p = p; }
VKD(void) d_vkCmdBindVertexBuffers(VkCommandBuffer c, uint32_t first, uint32_t n, const VkBuffer *b, const VkDeviceSize *off)
{
    Cmd &k = c->add(O_VB);
    k.a = first, k.b = n;
    k.data = c->put(b, n);
    c->put(off, n);
}
VKD(void) d_vkCmdBindIndexBuffer(VkCommandBuffer c, VkBuffer b, VkDeviceSize off, VkIndexType t)
{
    Cmd &k = c->add(O_IB);
    k.p = b;
    k.data = (size_t)off;
    k.a = (uint32_t)t;
}
VKD(void) d_vkCmdBindDescriptorSets(VkCommandBuffer c, VkPipelineBindPoint, VkPipelineLayout, uint32_t first, uint32_t n, const VkDescriptorSet *s, uint32_t,
                                    const uint32_t *)
{
    Cmd &k = c->add(O_SETS);
    k.a = first, k.b = n;
    k.data = c->put(s, n);
}
VKD(void) d_vkCmdPushConstants(VkCommandBuffer c, VkPipelineLayout, VkShaderStageFlags, uint32_t off, uint32_t size, const void *v)
{
    Cmd &k = c->add(O_PUSH);
    k.a = off, k.b = size;
    k.data = c->put((const uint8_t *)v, size);
}
VKD(void) d_vkCmdSetViewport(VkCommandBuffer c, uint32_t, uint32_t n, const VkViewport *v)
{
    if (!n) return;
    c->add(O_VIEWPORT).data = c->put(v, 1);
}
VKD(void) d_vkCmdSetScissor(VkCommandBuffer c, uint32_t, uint32_t n, const VkRect2D *r)
{
    if (!n) return;
    c->add(O_SCISSOR).data = c->put(r, 1);
}
VKD(void) d_vkCmdDraw(VkCommandBuffer c, uint32_t vc, uint32_t ic, uint32_t fv, uint32_t fi)
{
    Cmd &k = c->add(O_DRAW);
    k.a = vc, k.b = ic, k.c = fv, k.d = fi;
}
VKD(void) d_vkCmdDrawIndexed(VkCommandBuffer c, uint32_t ic, uint32_t inst, uint32_t fi, int32_t vo, uint32_t finst)
{
    Cmd &k = c->add(O_DRAW_INDEXED);
    k.a = ic, k.b = inst, k.c = fi, k.d = (uint32_t)vo, k.e = finst;
}
VKD(void) d_vkCmdDrawIndirect(VkCommandBuffer c, VkBuffer b, VkDeviceSize off, uint32_t n, uint32_t stride)
{
    Cmd &k = c->add(O_DRAW_INDIRECT);
    k.p = b, k.data = (size_t)off, k.a = n, k.b = stride;
}
VKD(void) d_vkCmdDrawIndexedIndirect(VkCommandBuffer c, VkBuffer b, VkDeviceSize off, uint32_t n, uint32_t stride)
{
    Cmd &k = c->add(O_DRAW_INDEXED_INDIRECT);
    k.p = b, k.data = (size_t)off, k.a = n, k.b = stride;
}
VKD(void) d_vkCmdCopyBuffer(VkCommandBuffer c, VkBuffer s, VkBuffer d, uint32_t n, const VkBufferCopy *r)
{
    Cmd &k = c->add(O_COPY_BUFFER);
    k.p = s, k.q = d, k.a = n;
    k.data = c->put(r, n);
}
VKD(void) d_vkCmdCopyBufferToImage(VkCommandBuffer c, VkBuffer s, VkImage d, VkImageLayout, uint32_t n, const VkBufferImageCopy *r)
{
    Cmd &k = c->add(O_COPY_TO_IMAGE);
    k.p = s, k.q = d, k.a = n;
    k.data = c->put(r, n);
}
VKD(void) d_vkCmdCopyImageToBuffer(VkCommandBuffer c, VkImage s, VkImageLayout, VkBuffer d, uint32_t n, const VkBufferImageCopy *r)
{
    Cmd &k = c->add(O_COPY_TO_BUFFER);
    k.p = s, k.q = d, k.a = n;
    k.data = c->put(r, n);
}
VKD(void) d_vkCmdCopyImage(VkCommandBuffer c, VkImage s, VkImageLayout, VkImage d, VkImageLayout, uint32_t n, const VkImageCopy *r)
{
    Cmd &k = c->add(O_COPY_IMAGE);
    k.p = s, k.q = d, k.a = n;
    k.data = c->put(r, n);
}
VKD(void) d_vkCmdBlitImage(VkCommandBuffer c, VkImage s, VkImageLayout, VkImage d, VkImageLayout, uint32_t n, const VkImageBlit *r, VkFilter f)
{
    Cmd &k = c->add(O_BLIT);
    k.p = s, k.q = d, k.a = n, k.b = (uint32_t)f;
    k.data = c->put(r, n);
}
VKD(void) d_vkCmdClearColorImage(VkCommandBuffer c, VkImage im, VkImageLayout, const VkClearColorValue *v, uint32_t n, const VkImageSubresourceRange *r)
{
    Cmd &k = c->add(O_CLEAR_COLOR);
    k.p = im, k.a = n;
    k.data = c->put(v, 1);
    c->put(r, n);
}
VKD(void) d_vkCmdClearAttachments(VkCommandBuffer c, uint32_t na, const VkClearAttachment *a, uint32_t nr, const VkClearRect *r)
{
    Cmd &k = c->add(O_CLEAR_ATT);
    k.a = na, k.b = nr;
    k.data = c->put(a, na);
    c->put(r, nr);
}
// The window of textures (native_vk.cpp's TEXWIN, 2026-12-03, the user's "Делай окно 16"): not Vulkan, the renderer's own call
// on D3D11. Places first .. first + n - 1 of 16 get these sets' textures (binding 0's image and sampler); the others keep theirs. The
// w_ pixel shaders take a draw's texture from the window by its place (native.frag's v_tex.x), so a run of draws of up to 16
// textures is one call.
static const uint32_t kWindow = 16;
void vk_d3d11_cmd_window(VkCommandBuffer c, uint32_t first, const VkDescriptorSet *sets, uint32_t n)
{
    if (!c || !n || first >= kWindow) return;
    n = std::min(n, kWindow - first);
    Cmd &k = c->add(O_WINDOW);
    k.a = n;
    k.b = first;
    k.data = c->put(sets, n);
}

VKD(void) d_vkCmdExecuteCommands(VkCommandBuffer c, uint32_t n, const VkCommandBuffer *cbs)
{
    Cmd &k = c->add(O_EXEC);
    k.a = n;
    k.data = c->put(cbs, n);
}
VKD(void) d_vkCmdPipelineBarrier(VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags, uint32_t, const VkMemoryBarrier *, uint32_t,
                                 const VkBufferMemoryBarrier *, uint32_t, const VkImageMemoryBarrier *)
{
}

// queries: timestamps (the log's GPU times), as D3D11 timestamp queries inside a disjoint query a submit; pipeline statistics
// (the log's pixel shader runs), as D3D11's: the Vulkan flags' bits are in the order of D3D11_QUERY_DATA_PIPELINE_STATISTICS's members
static std::vector<Disjoint *> g_dj_free;
static Disjoint *g_dj_now;                  // the submit being played: its disjoint query, begun at its first timestamp

static void dj_drop(Disjoint *d)
{
    if (d && --d->refs == 0) g_dj_free.push_back(d);
}

VKD(VkResult) d_vkCreateQueryPool(VkDevice, const VkQueryPoolCreateInfo *ci, const VkAllocationCallbacks *, VkQueryPool *out)
{
    *out = VK_NULL_HANDLE;
    const bool stats = ci->queryType == VK_QUERY_TYPE_PIPELINE_STATISTICS;
    if ((ci->queryType != VK_QUERY_TYPE_TIMESTAMP && !stats) || !ci->queryCount || (stats && (!ci->pipelineStatistics || ci->pipelineStatistics >> 11)))
        return VK_ERROR_FEATURE_NOT_PRESENT;
    auto *p = new VkQueryPool_T{};
    p->stats = stats ? ci->pipelineStatistics : 0;
    p->ended.assign(ci->queryCount, 0);
    D3D11_QUERY_DESC qd = {stats ? D3D11_QUERY_PIPELINE_STATISTICS : D3D11_QUERY_TIMESTAMP, 0};
    for (uint32_t i = 0; i < ci->queryCount; i++) {
        ID3D11Query *q = nullptr;
        if (FAILED(D->CreateQuery(&qd, &q))) {
            for (ID3D11Query *r : p->q) r->Release();
            delete p;
            return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        p->q.push_back(q);
    }
    p->dj.assign(ci->queryCount, nullptr);
    *out = p;
    return VK_SUCCESS;
}
VKD(void) d_vkDestroyQueryPool(VkDevice, VkQueryPool p, const VkAllocationCallbacks *)
{
    if (!p) return;
    std::lock_guard<std::recursive_mutex> hold(CTX);
    for (ID3D11Query *q : p->q) q->Release();
    for (Disjoint *d : p->dj) dj_drop(d);
    delete p;
}
VKD(void) d_vkCmdResetQueryPool(VkCommandBuffer c, VkQueryPool p, uint32_t first, uint32_t n)
{
    if (!p) return;
    Cmd &k = c->add(O_QUERY);
    k.p = p, k.a = first, k.b = n, k.c = 0;
}
VKD(void) d_vkCmdWriteTimestamp(VkCommandBuffer c, VkPipelineStageFlagBits, VkQueryPool p, uint32_t i)
{
    if (!p) return;
    Cmd &k = c->add(O_QUERY);
    k.p = p, k.a = i, k.b = 1, k.c = 1;
}
VKD(void) d_vkCmdBeginQuery(VkCommandBuffer c, VkQueryPool p, uint32_t i, VkQueryControlFlags)
{
    if (!p || !p->stats) return;
    Cmd &k = c->add(O_QUERY);
    k.p = p, k.a = i, k.b = 1, k.c = 2;
}
VKD(void) d_vkCmdEndQuery(VkCommandBuffer c, VkQueryPool p, uint32_t i)
{
    if (!p || !p->stats) return;
    Cmd &k = c->add(O_QUERY);
    k.p = p, k.a = i, k.b = 1, k.c = 3;
}

// the submit's disjoint query begun (at its first timestamp, or at its start when it is timed: sub_time_begin)
static bool dj_begin()
{
    if (g_dj_now) return true;
    if (!g_dj_free.empty()) {
        g_dj_now = g_dj_free.back();
        g_dj_free.pop_back();
    } else {
        D3D11_QUERY_DESC qd = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        ID3D11Query *q = nullptr;
        if (FAILED(D->CreateQuery(&qd, &q))) return false;
        g_dj_now = new Disjoint{q, 0};
    }
    g_dj_now->refs = 1;                     // the submit's own, till its end
    X->Begin(g_dj_now->q);
    return true;
}

// The card's time a picture for the stats line (d_vkQueueSubmit): each submit between two timestamps of its own, summed when the
// card is through with it. A submit with no free slot goes untimed.
struct SubTime {
    ID3D11Query *t0, *t1;
    Disjoint *dj;                           // null: free
};
static SubTime g_sub[16];
static int g_sub_now = -1;                  // the submit being played: its slot
static double g_gpu_ms;                     // this stats window's sum
static uint64_t g_gpu_subs, g_presents;

static void sub_time_read()
{
    for (SubTime &t : g_sub) {
        if (!t.dj) continue;
        uint64_t a = 0, b = 0;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd = {};
        if (X->GetData(t.t1, &b, sizeof b, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK || X->GetData(t.t0, &a, sizeof a, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
            X->GetData(t.dj->q, &dd, sizeof dd, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
            continue;
        if (!dd.Disjoint && dd.Frequency && b >= a) {
            g_gpu_ms += (double)(b - a) * 1000.0 / (double)dd.Frequency;
            g_gpu_subs++;
        }
        dj_drop(t.dj);
        t.dj = nullptr;
    }
}

static void sub_time_begin()
{
    sub_time_read();
    g_sub_now = -1;
    for (int i = 0; i < 16; i++)
        if (!g_sub[i].dj) {
            g_sub_now = i;
            break;
        }
    if (g_sub_now < 0) return;
    SubTime &t = g_sub[g_sub_now];
    D3D11_QUERY_DESC qd = {D3D11_QUERY_TIMESTAMP, 0};
    if ((!t.t0 && FAILED(D->CreateQuery(&qd, &t.t0))) || (!t.t1 && FAILED(D->CreateQuery(&qd, &t.t1))) || !dj_begin()) {
        g_sub_now = -1;
        return;
    }
    X->End(t.t0);
}

// a query as played (play)
static void query_play(const Cmd &k)
{
    auto *p = (VkQueryPool_T *)k.p;
    if (k.c == 0) {
        for (uint32_t i = k.a; i < k.a + k.b && i < p->dj.size(); i++) dj_drop(p->dj[i]), p->dj[i] = nullptr, p->ended[i] = 0;
        return;
    }
    if (k.c >= 2) {
        if (k.a >= p->q.size()) return;
        if (k.c == 2) X->Begin(p->q[k.a]);
        else X->End(p->q[k.a]), p->ended[k.a] = 1;
        return;
    }
    if (k.a >= p->q.size() || !dj_begin()) return;
    X->End(p->q[k.a]);
    g_dj_now->refs++;
    dj_drop(p->dj[k.a]);
    p->dj[k.a] = g_dj_now;
}

// at a submit's end: its disjoint query ends
static void query_submit_end()
{
    if (!g_dj_now) return;
    if (g_sub_now >= 0) {
        X->End(g_sub[g_sub_now].t1);
        g_sub[g_sub_now].dj = g_dj_now;
        g_dj_now->refs++;
        g_sub_now = -1;
    }
    X->End(g_dj_now->q);
    dj_drop(g_dj_now);
    g_dj_now = nullptr;
}

VKD(VkResult) d_vkGetQueryPoolResults(VkDevice, VkQueryPool p, uint32_t first, uint32_t n, size_t size, void *data, VkDeviceSize stride,
                                      VkQueryResultFlags flags)
{
    if (!p) return VK_NOT_READY;
    std::lock_guard<std::recursive_mutex> hold(CTX);
    VkResult r = VK_SUCCESS;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t at = first + i;
        uint8_t *out = (uint8_t *)data + (size_t)i * stride;
        const bool b64 = (flags & VK_QUERY_RESULT_64_BIT) != 0;
        if (p->stats) {
            // the asked statistics in their bits' order, as Vulkan writes them
            const int count = __builtin_popcount(p->stats);
            if ((size_t)i * stride + (size_t)count * (b64 ? 8 : 4) > size || at >= p->q.size()) return VK_ERROR_UNKNOWN;
            D3D11_QUERY_DATA_PIPELINE_STATISTICS ps = {};
            bool ready = false;
            for (int tries = 0; p->ended[at]; tries++) {
                const UINT f = (flags & VK_QUERY_RESULT_WAIT_BIT) ? 0 : D3D11_ASYNC_GETDATA_DONOTFLUSH;
                ready = X->GetData(p->q[at], &ps, sizeof ps, f) == S_OK;
                if (ready || !(flags & VK_QUERY_RESULT_WAIT_BIT) || tries > 2000) break;
                Sleep(0);
            }
            if (!ready) {
                r = VK_NOT_READY;
                continue;
            }
            static_assert(sizeof ps == 11 * sizeof(UINT64), "D3D11_QUERY_DATA_PIPELINE_STATISTICS: 11 counts");
            const UINT64 *v = &ps.IAVertices;
            int o = 0;
            for (int bit = 0; bit < 11; bit++) {
                if (!(p->stats >> bit & 1)) continue;
                if (b64) memcpy(out + o * 8, &v[bit], 8);
                else {
                    const uint32_t w = (uint32_t)v[bit];
                    memcpy(out + o * 4, &w, 4);
                }
                o++;
            }
            continue;
        }
        if ((size_t)i * stride + (b64 ? 8 : 4) > size || at >= p->q.size()) return VK_ERROR_UNKNOWN;
        Disjoint *d = p->dj[at];
        uint64_t t = 0;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd = {};
        bool ready = false;
        for (int tries = 0; d; tries++) {
            const UINT f = (flags & VK_QUERY_RESULT_WAIT_BIT) ? 0 : D3D11_ASYNC_GETDATA_DONOTFLUSH;
            ready = X->GetData(p->q[at], &t, sizeof t, f) == S_OK && X->GetData(d->q, &dd, sizeof dd, f) == S_OK;
            if (ready || !(flags & VK_QUERY_RESULT_WAIT_BIT) || tries > 2000) break;
            Sleep(0);
        }
        // a disjoint interval (the clock changed its pace) is no time: as not ready
        if (!ready || dd.Disjoint || !dd.Frequency) {
            r = VK_NOT_READY;
            continue;
        }
        const uint64_t ns = (uint64_t)((double)t * (1.0e9 / (double)dd.Frequency));
        if (b64) memcpy(out, &ns, 8);
        else {
            const uint32_t v = (uint32_t)ns;
            memcpy(out, &v, 4);
        }
    }
    return r;
}

// ---- playing a command buffer ---------------------------------------------------------------------------------------------------
struct Stage {                              // a staging texture a readback goes through
    ID3D11Texture2D *t;
    uint32_t w, h;
    DXGI_FORMAT fmt;
    int users;
};
struct Pending {
    uint64_t serial;
    Stage *s;
    VkBufferImageCopy r;
    uint8_t *dst;
    uint32_t bpp;
};
static std::vector<Stage *> g_stage_free;
static std::deque<Pending> g_pending;

static struct {
    // as recorded
    VkPipeline_T *pipe;
    VkBuffer_T *vb[2];
    VkDeviceSize vb_off[2];
    VkBuffer_T *ib;
    VkDeviceSize ib_off;
    VkIndexType it;
    VkDescriptorSet_T *sets[8];
    uint8_t push[256];
    uint32_t push_slot;                     // its block in g_ring
    bool push_dirty, vp_dirty, sc_dirty, sets_dirty;
    D3D11_VIEWPORT vp;
    D3D11_RECT sc;
    VkRenderPass_T *rp;
    VkFramebuffer_T *fb;
    ID3D11RenderTargetView *rtv[8];
    ID3D11DepthStencilView *dsv;
    uint32_t n_rtv;
    uint64_t serial;                        // the submit being played
    // as set on the context
    VkPipeline_T *b_pipe;
    ID3D11Buffer *b_vb[2];
    UINT b_vb_off[2], b_vb_stride[2];
    ID3D11Buffer *b_ib;
    UINT b_ib_off;
    DXGI_FORMAT b_ib_fmt;
    ID3D11ShaderResourceView *b_srv[32];    // the pixel shader's
    ID3D11ShaderResourceView *b_vsrv[32];   // the vertex shader's (only the slots it reads are kept up)
    ID3D11SamplerState *b_smp[32];
    // the pipeline's parts as set, each on its own: pipelines that differ in the blend alone change only that
    ID3D11VertexShader *b_vs;
    ID3D11PixelShader *b_ps;
    ID3D11InputLayout *b_il;
    D3D11_PRIMITIVE_TOPOLOGY b_topo;
    ID3D11RasterizerState *b_rs;
    ID3D11DepthStencilState *b_dss;
    ID3D11BlendState *b_bs;
    float b_bk[4];
    bool b_parts;                           // the parts above are what the context has
    VkDescriptorSet_T *win[16];             // the window as recorded (O_WINDOW)
    ID3D11ShaderResourceView *b_wsrv[16];   // the window's views as set (t32-t47); its samplers are b_smp[0-15]
    int b_top;
    VkPipelineLayout_T *b_layout;           // the sets were last bound for
    bool b_pull;                            // the pipeline's vertex shader is its merged calls' one
    bool b_ring;                            // constant buffer 0 is g_ring
    ID3D11ShaderResourceView *b_pull_srv[2];
    uint32_t b_pull_k[3];                   // the pull constants as written: vbits, the two bindings' offsets
    uint32_t b_base;                        // the first instance in constant buffer 12 (base_set); UINT32_MAX: not set yet
    bool b_base_dyn;                        // b12 is g_base_dyn (written), else a window of g_base
    // the last readback, shared by the next of the same image while it has not changed
    VkImage_T *rb_img;
    uint32_t rb_sub;
    uint64_t rb_gen;
    Stage *rb_stage;
} S = [] { decltype(S) s{}; s.b_base = UINT32_MAX; return s; }();

// the draw's first instance, for a vertex shader that reads gl_InstanceIndex (hp2_base, constant buffer 12): its window of g_base by
// offset, or g_base_dyn written; false: not to be drawn
// A slot bound by offset is set to nothing before the same buffer goes in at another offset (2026-12-04, the user: on D3D11 the
// cars and what is round them gone for a frame now and then, every draw drawn by the trap's count). Microsoft's remarks on
// *SetConstantBuffers1 ask for it where only the offset changes, and drivers are known to take offsets unreliably (Mozilla's
// bugs 1379413, 1379314): a change missed gives the draws after it another draw's number or push constants. HP2_D3D11CBNULL=0: not.
static bool cb_null_first()
{
    static const bool on = !(getenv("HP2_D3D11CBNULL") && atoi(getenv("HP2_D3D11CBNULL")) == 0);
    return on;
}

static bool base_set(uint32_t base)
{
    if (base == S.b_base) return true;
    if (g_base_offsets && base_room(base + 1)) {
        const UINT first = base * 16, num = 16;
        if (cb_null_first() && !S.b_base_dyn && S.b_base != UINT32_MAX) {
            ID3D11Buffer *none = nullptr;
            X->VSSetConstantBuffers(12, 1, &none);
        }
        X1->VSSetConstantBuffers1(12, 1, &g_base, &first, &num);
        S.b_base_dyn = false;
    } else {
        D3D11_MAPPED_SUBRESOURCE m;
        if (!g_base_dyn || FAILED(X->Map(g_base_dyn, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
        const uint32_t v[4] = {base, 0, 0, 0};
        memcpy(m.pData, v, sizeof v);
        X->Unmap(g_base_dyn, 0);
        if (!S.b_base_dyn) {
            if (X1) {
                const UINT first = 0, num = 16;     // (a binding by offset of 16 bytes' buffer: its 16 bytes)
                X1->VSSetConstantBuffers1(12, 1, &g_base_dyn, &first, &num);
            } else X->VSSetConstantBuffers(12, 1, &g_base_dyn);
            S.b_base_dyn = true;
        }
    }
    S.b_base = base;
    return true;
}

static void forget(const void *gone)
{
    if (S.b_pipe == gone) S.b_pipe = nullptr;
    if (S.pipe == gone) S.pipe = nullptr;
    if (S.rb_img == gone) S.rb_img = nullptr, S.rb_stage = nullptr;
}

static void set_views(ID3D11ShaderResourceView *const *srv, ID3D11SamplerState *const *smp, int n, uint32_t vs_mask)
{
    int lo = n, hi = -1;
    for (int i = 0; i < n; i++)
        if (srv[i] != S.b_srv[i]) lo = std::min(lo, i), hi = i;
    if (hi >= lo) {
        X->PSSetShaderResources(lo, hi - lo + 1, srv + lo);
        memcpy(S.b_srv + lo, srv + lo, sizeof(void *) * (hi - lo + 1));
    }
    // the vertex shader: the slots it reads; the others keep whatever they had (unbind_views clears them with the rest)
    lo = n, hi = -1;
    ID3D11ShaderResourceView *vput[32];
    for (int i = 0; i < n; i++) {
        vput[i] = (vs_mask >> i & 1) ? srv[i] : S.b_vsrv[i];
        if (vput[i] != S.b_vsrv[i]) lo = std::min(lo, i), hi = i;
    }
    if (hi >= lo) {
        X->VSSetShaderResources(lo, hi - lo + 1, vput + lo);
        memcpy(S.b_vsrv + lo, vput + lo, sizeof(void *) * (hi - lo + 1));
    }
    lo = n, hi = -1;
    for (int i = 0; i < n; i++)
        if (smp[i] && smp[i] != S.b_smp[i]) lo = std::min(lo, i), hi = i;
    if (hi >= lo) {
        ID3D11SamplerState *put[32];
        for (int i = lo; i <= hi; i++) put[i] = smp[i] ? smp[i] : S.b_smp[i];
        X->PSSetSamplers(lo, hi - lo + 1, put + lo);
        memcpy(S.b_smp + lo, put + lo, sizeof(void *) * (hi - lo + 1));
    }
}

static void unbind_views()
{
    // the window's too: one of its textures may be a picture drawn into next (the mirror's), which D3D11 would take off by itself
    bool any = false;
    for (uint32_t i = 0; i < kWindow; i++) any |= S.b_wsrv[i] != nullptr;
    if (any) {
        static ID3D11ShaderResourceView *const none16[16] = {};
        X->PSSetShaderResources(32, kWindow, none16);
        memset(S.b_wsrv, 0, sizeof S.b_wsrv);
    }
    if (S.b_top <= 0) return;
    static ID3D11ShaderResourceView *const none[32] = {};
    X->VSSetShaderResources(0, S.b_top, none);
    X->PSSetShaderResources(0, S.b_top, none);
    memset(S.b_srv, 0, sizeof S.b_srv);
    memset(S.b_vsrv, 0, sizeof S.b_vsrv);
    S.b_top = 0;
    S.sets_dirty = true;
}

static void bind_sets(VkPipelineLayout_T *layout)
{
    ID3D11ShaderResourceView *srv[32] = {};
    ID3D11SamplerState *smp[32] = {};
    int top = 0;
    const size_t sets = layout ? std::min<size_t>(layout->sets.size(), 8) : 0;
    for (size_t s = 0; s < sets; s++) {
        VkDescriptorSet_T *set = S.sets[s];
        if (!set) continue;
        for (int b = 0; b < 4; b++) {
            const Desc &d = set->d[b];
            const int slot = (int)s * 4 + b;
            if (d.type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
                srv[slot] = d.view ? d.view->srv : nullptr;
                smp[slot] = d.sampler ? d.sampler->s : nullptr;
            } else if (d.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER && d.buf)
                srv[slot] = buffer_srv(d.buf, d.off, d.range);
            if (srv[slot]) top = slot + 1;
        }
    }
    // a window pipeline's samplers s0-s15 are the window's (prep): the sets' are not bound over them
    if (S.pipe && S.pipe->win) memset(smp, 0, sizeof smp);
    set_views(srv, smp, std::max(top, S.b_top), S.pipe ? S.pipe->vs_srv : ~0u);
    S.b_top = top;
}

// the push constants of a submit, a block of 256 bytes for each vkCmdPushConstants in the order played (scan), written at once
static ID3D11Buffer *g_ring;
static uint32_t g_ring_cap;                 // bytes
static std::vector<uint8_t> g_ring_data;
static bool g_ring_now;                     // this submit's blocks are in g_ring
// the merged calls of a submit (scan, pull_plan)
static ID3D11Buffer *g_pix, *g_jobs;        // the indices the index pass writes; its jobs
static ID3D11UnorderedAccessView *g_pix_uav;
static ID3D11ShaderResourceView *g_jobs_srv;
static uint32_t g_pix_cap, g_jobs_cap;      // indices, jobs
struct PullJob {
    uint32_t dst, src, count, tag;
};
struct PullChunk {
    uint32_t first, count, base;            // DrawIndexedInstanced(count, 1, first, 0, base)
};
struct PullDraw {
    uint32_t chunk0, chunks, batch, vbits;
    uint32_t most;                          // the instances' numbers go up to
};
struct PullBatch {
    VkBuffer_T *src;                        // the indices read
    uint32_t job0, jobs;
    bool done;
};
static std::vector<PullJob> g_pj;
static std::vector<PullChunk> g_pc;
static std::vector<PullDraw> g_pd;
static std::vector<PullBatch> g_pb;
static std::vector<int> g_ind;              // each indexed indirect draw of the submit in the order played: its PullDraw, or -1
static uint32_t g_pix_n;
static bool g_pull_now;
static size_t g_ind_at;                     // play's next of g_ind
static struct {
    uint64_t calls, merged_calls, merged_cmds, blocks, passes, submits;
    double play_ms;
    ULONGLONG t0;
} g_st;

// before a draw: what changed since the last (pull: a merged call's, by the vertex shader that reads its own vertices)
static bool prep(bool indexed, uint32_t base, const PullDraw *pull = nullptr)
{
    VkPipeline_T *p = S.pipe;
    if (!p) return false;
    if (S.b_pipe != p || S.b_pull != (pull != nullptr)) {
        ID3D11VertexShader *vs = pull ? p->vs_pull : p->vs;
        ID3D11InputLayout *il = pull ? p->il_pull : p->il;
        const bool all = !S.b_parts;
        if (all || vs != S.b_vs) X->VSSetShader(vs, nullptr, 0), S.b_vs = vs;
        if (all || p->ps != S.b_ps) X->PSSetShader(p->ps, nullptr, 0), S.b_ps = p->ps;
        if (all || il != S.b_il) X->IASetInputLayout(il), S.b_il = il;
        if (all || p->topo != S.b_topo) X->IASetPrimitiveTopology(p->topo), S.b_topo = p->topo;
        if (all || p->rs != S.b_rs) X->RSSetState(p->rs), S.b_rs = p->rs;
        if (all || p->dss != S.b_dss) X->OMSetDepthStencilState(p->dss, 0), S.b_dss = p->dss;
        if (all || p->bs != S.b_bs || memcmp(p->blend_k, S.b_bk, sizeof S.b_bk)) {
            X->OMSetBlendState(p->bs, p->blend_k, 0xffffffff);
            S.b_bs = p->bs;
            memcpy(S.b_bk, p->blend_k, sizeof S.b_bk);
        }
        S.b_parts = true;
        S.b_pipe = p;
        S.b_pull = pull != nullptr;
    }
    if (p->inst && !base_set(base)) return false;
    if (pull) {
        ID3D11ShaderResourceView *v[2] = {};
        for (int i = 0; i < 2; i++)
            if (p->stride[i] && S.vb[i]) v[i] = buffer_srv(S.vb[i], 0, VK_WHOLE_SIZE);
        if (v[0] != S.b_pull_srv[0] || v[1] != S.b_pull_srv[1]) {
            X->VSSetShaderResources(126, 2, v);
            S.b_pull_srv[0] = v[0], S.b_pull_srv[1] = v[1];
        }
        const uint32_t k[3] = {pull->vbits, (uint32_t)S.vb_off[0], (uint32_t)S.vb_off[1]};
        if (memcmp(k, S.b_pull_k, sizeof k)) {
            D3D11_MAPPED_SUBRESOURCE m;
            if (FAILED(X->Map(g_pull_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
            const uint32_t all[4] = {k[0], k[1], k[2], 0};
            memcpy(m.pData, all, sizeof all);
            X->Unmap(g_pull_cb, 0);
            memcpy(S.b_pull_k, k, sizeof k);
        }
        if (g_pix != S.b_ib || S.b_ib_off || S.b_ib_fmt != DXGI_FORMAT_R32_UINT) {
            X->IASetIndexBuffer(g_pix, DXGI_FORMAT_R32_UINT, 0);
            S.b_ib = g_pix, S.b_ib_off = 0, S.b_ib_fmt = DXGI_FORMAT_R32_UINT;
        }
    } else {
        for (int i = 0; i < 2; i++) {
            if (!p->stride[i]) continue;
            ID3D11Buffer *b = gpu_buf(S.vb[i]);
            const UINT off = (UINT)S.vb_off[i];
            if (b != S.b_vb[i] || off != S.b_vb_off[i] || p->stride[i] != S.b_vb_stride[i]) {
                X->IASetVertexBuffers(i, 1, &b, &p->stride[i], &off);
                S.b_vb[i] = b, S.b_vb_off[i] = off, S.b_vb_stride[i] = p->stride[i];
            }
        }
        if (indexed) {
            ID3D11Buffer *b = gpu_buf(S.ib);
            const UINT off = (UINT)S.ib_off;
            const DXGI_FORMAT f = S.it == VK_INDEX_TYPE_UINT16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
            if (b != S.b_ib || off != S.b_ib_off || f != S.b_ib_fmt) {
                X->IASetIndexBuffer(b, f, off);
                S.b_ib = b, S.b_ib_off = off, S.b_ib_fmt = f;
            }
        }
    }
    if (S.sets_dirty || S.b_layout != p->layout) {
        bind_sets(p->layout);
        S.sets_dirty = false;
        S.b_layout = p->layout;
    }
    if (p->win) {                           // the window's textures and samplers, where they are not what is set
        ID3D11ShaderResourceView *v[16];
        ID3D11SamplerState *sm[16];
        int lo = 16, hi = -1, slo = 16, shi = -1;
        for (int i = 0; i < 16; i++) {
            const Desc *d = S.win[i] ? &S.win[i]->d[0] : nullptr;
            v[i] = d && d->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && d->view ? arr_srv(d->view) : nullptr;
            sm[i] = d && d->sampler ? d->sampler->s : S.b_smp[i];
            if (v[i] != S.b_wsrv[i]) lo = std::min(lo, i), hi = i;
            if (sm[i] != S.b_smp[i]) slo = std::min(slo, i), shi = i;
        }
        if (hi >= lo) {
            X->PSSetShaderResources(32 + lo, hi - lo + 1, v + lo);
            memcpy(S.b_wsrv + lo, v + lo, sizeof(void *) * (hi - lo + 1));
        }
        if (shi >= slo) {
            X->PSSetSamplers(slo, shi - slo + 1, sm + slo);
            memcpy(S.b_smp + slo, sm + slo, sizeof(void *) * (shi - slo + 1));
        }
    }
    if (S.push_dirty) {
        if (g_ring_now) {
            const UINT first = S.push_slot * 16, num = 16;     // in constants of 16 bytes: a block of 256
            if (cb_null_first() && S.b_ring) {      // (base_set: the slot emptied before the same buffer at another offset)
                ID3D11Buffer *none = nullptr;
                X->VSSetConstantBuffers(0, 1, &none);
                X->PSSetConstantBuffers(0, 1, &none);
            }
            X1->VSSetConstantBuffers1(0, 1, &g_ring, &first, &num);
            X1->PSSetConstantBuffers1(0, 1, &g_ring, &first, &num);
            S.b_ring = true;
        } else {
            if (S.b_ring) {
                X->VSSetConstantBuffers(0, 1, &g_push_cb);
                X->PSSetConstantBuffers(0, 1, &g_push_cb);
                S.b_ring = false;
            }
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(X->Map(g_push_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
                memcpy(m.pData, S.push, sizeof S.push);
                X->Unmap(g_push_cb, 0);
            }
        }
        S.push_dirty = false;
    }
    if (S.vp_dirty) X->RSSetViewports(1, &S.vp), S.vp_dirty = false;
    if (S.sc_dirty) X->RSSetScissorRects(1, &S.sc), S.sc_dirty = false;
    return true;
}

// after a pass of this file's own: what the next draw is to set again
static void lost_state()
{
    S.b_pipe = nullptr;
    S.vp_dirty = S.sc_dirty = true;
}

static void internal_begin(ID3D11PixelShader *ps, ID3D11DepthStencilState *dss, ID3D11BlendState *bs)
{
    X->VSSetShader(g_vs_full, nullptr, 0);
    X->PSSetShader(ps, nullptr, 0);
    X->IASetInputLayout(nullptr);
    X->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    X->RSSetState(g_rs_int);
    X->OMSetDepthStencilState(dss, 0);
    X->OMSetBlendState(bs, nullptr, 0xffffffff);
    S.b_pipe = nullptr;
    S.b_parts = false;
}

static void internal_consts(float a0, float a1, float a2, float a3, float b0, float b1 = 0, float b2 = 0)
{
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(X->Map(g_int_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    const float v[8] = {a0, a1, a2, a3, b0, b1, b2, 0};
    memcpy(m.pData, v, sizeof v);
    X->Unmap(g_int_cb, 0);
}

static void internal_rect(int x, int y, int w, int h)
{
    const D3D11_VIEWPORT vp = {(float)x, (float)y, (float)w, (float)h, 0, 1};
    const D3D11_RECT sc = {x, y, x + w, y + h};
    X->RSSetViewports(1, &vp);
    X->RSSetScissorRects(1, &sc);
}

static void internal_texture(ID3D11ShaderResourceView *srv, ID3D11SamplerState *smp)
{
    ID3D11ShaderResourceView *v[32] = {};
    ID3D11SamplerState *s[32] = {};
    memcpy(v, S.b_srv, sizeof v);
    memcpy(s, S.b_smp, sizeof s);
    v[0] = srv;
    s[0] = smp;
    set_views(v, s, std::max(S.b_top, 1), 0);       // (the internal passes' vertex shader reads nothing)
    S.b_top = std::max(S.b_top, 1);
    S.sets_dirty = true;
}

static void depth_rects(ID3D11DepthStencilView *dsv, const D3D11_RECT *r, uint32_t n, float depth, uint32_t fb_w, uint32_t fb_h)
{
    if (!dsv) return;
    for (uint32_t i = 0; i < n; i++)
        if (r[i].left <= 0 && r[i].top <= 0 && (uint32_t)r[i].right >= fb_w && (uint32_t)r[i].bottom >= fb_h) {
            X->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, depth, 0);
            return;
        }
    internal_begin(nullptr, g_dss_write, g_bs_none);
    internal_consts(0, 0, 1, 1, depth);
    for (uint32_t i = 0; i < n; i++) {
        internal_rect(r[i].left, r[i].top, r[i].right - r[i].left, r[i].bottom - r[i].top);
        X->Draw(3, 0);
    }
    lost_state();
}

static void begin_pass(const Cmd &k, const VkClearValue *clear)
{
    VkRenderPass_T *rp = (VkRenderPass_T *)k.p;
    VkFramebuffer_T *fb = (VkFramebuffer_T *)k.q;
    unbind_views();
    S.rp = rp, S.fb = fb;
    S.n_rtv = (uint32_t)std::min<size_t>(rp->color.size(), 8);
    for (uint32_t i = 0; i < S.n_rtv; i++) S.rtv[i] = view_rtv(fb->views[rp->color[i]]);
    S.dsv = rp->depth >= 0 ? view_dsv(fb->views[rp->depth], rp->depth_ro) : nullptr;
    X->OMSetRenderTargets(S.n_rtv, S.rtv, S.dsv);
    for (VkImageView_T *v : fb->views) v->img->gen++;
    const D3D11_RECT area = {(LONG)k.a, (LONG)k.b, (LONG)(k.a + k.c), (LONG)(k.b + k.d)};
    const bool whole = !k.a && !k.b && k.c >= fb->w && k.d >= fb->h;
    for (uint32_t i = 0; i < S.n_rtv; i++) {
        const int at = rp->color[i];
        if (rp->att[at].load != VK_ATTACHMENT_LOAD_OP_CLEAR || (uint32_t)at >= k.e || !S.rtv[i]) continue;
        if (whole || !X1) X->ClearRenderTargetView(S.rtv[i], clear[at].color.float32);
        else X1->ClearView(S.rtv[i], clear[at].color.float32, &area, 1);
    }
    if (rp->depth >= 0 && !rp->depth_ro && rp->att[rp->depth].load == VK_ATTACHMENT_LOAD_OP_CLEAR && (uint32_t)rp->depth < k.e)
        depth_rects(S.dsv, &area, 1, clear[rp->depth].depthStencil.depth, fb->w, fb->h);
}

static void resolve_depth(VkImage_T *src, VkImageView_T *dst)
{
    if (!src->srv_all) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = srv_desc(src, 0, 1);
        D->CreateShaderResourceView(src->tex, &sd, &src->srv_all);
    }
    ID3D11DepthStencilView *dsv = view_dsv(dst, false);
    if (!src->srv_all || !dsv) return;
    unbind_views();
    X->OMSetRenderTargets(0, nullptr, dsv);
    internal_begin(g_ps_resolve, g_dss_write, g_bs_none);
    internal_texture(src->srv_all, g_smp_point);
    internal_rect(0, 0, (int)std::max(1u, dst->img->w >> dst->level), (int)std::max(1u, dst->img->h >> dst->level));
    X->Draw(3, 0);
    X->OMSetRenderTargets(0, nullptr, nullptr);
    unbind_views();
    lost_state();
}

static void end_pass()
{
    VkRenderPass_T *rp = S.rp;
    VkFramebuffer_T *fb = S.fb;
    X->OMSetRenderTargets(0, nullptr, nullptr);
    S.rp = nullptr, S.fb = nullptr, S.dsv = nullptr, S.n_rtv = 0;
    if (!rp) return;
    for (size_t i = 0; i < rp->color.size(); i++) {
        if (rp->resolve[i] < 0) continue;
        VkImageView_T *s = fb->views[rp->color[i]], *d = fb->views[rp->resolve[i]];
        X->ResolveSubresource(d->img->tex, D3D11CalcSubresource(d->level, d->layer, d->img->levels), s->img->tex, 0, d->img->typed);
    }
    if (rp->depth_resolve >= 0 && rp->depth >= 0) resolve_depth(fb->views[rp->depth]->img, fb->views[rp->depth_resolve]);
}

static void clear_attachments(const Cmd &k, const VkClearAttachment *a, const VkClearRect *r)
{
    if (!S.rp) return;
    std::vector<D3D11_RECT> rects(k.b);
    for (uint32_t i = 0; i < k.b; i++)
        rects[i] = {r[i].rect.offset.x, r[i].rect.offset.y, (LONG)(r[i].rect.offset.x + r[i].rect.extent.width), (LONG)(r[i].rect.offset.y + r[i].rect.extent.height)};
    for (uint32_t i = 0; i < k.a; i++) {
        if (a[i].aspectMask & VK_IMAGE_ASPECT_COLOR_BIT) {
            if (a[i].colorAttachment >= S.n_rtv || !S.rtv[a[i].colorAttachment]) continue;
            if (X1) X1->ClearView(S.rtv[a[i].colorAttachment], a[i].clearValue.color.float32, rects.data(), k.b);
            else X->ClearRenderTargetView(S.rtv[a[i].colorAttachment], a[i].clearValue.color.float32);
        }
        if ((a[i].aspectMask & VK_IMAGE_ASPECT_DEPTH_BIT) && S.dsv) depth_rects(S.dsv, rects.data(), k.b, a[i].clearValue.depthStencil.depth, S.fb->w, S.fb->h);
    }
}

static uint32_t level_w(VkImage_T *im, uint32_t l) { return std::max(1u, im->w >> l); }
static uint32_t level_h(VkImage_T *im, uint32_t l) { return std::max(1u, im->h >> l); }

static void blit(VkImage_T *src, VkImage_T *dst, const VkImageBlit &r, VkFilter filter)
{
    const int sx0 = r.srcOffsets[0].x, sy0 = r.srcOffsets[0].y, sx1 = r.srcOffsets[1].x, sy1 = r.srcOffsets[1].y;
    const int dx0 = r.dstOffsets[0].x, dy0 = r.dstOffsets[0].y, dx1 = r.dstOffsets[1].x, dy1 = r.dstOffsets[1].y;
    const uint32_t sl = r.srcSubresource.mipLevel, dl = r.dstSubresource.mipLevel;
    const UINT ssub = D3D11CalcSubresource(sl, r.srcSubresource.baseArrayLayer, src->levels);
    const UINT dsub = D3D11CalcSubresource(dl, r.dstSubresource.baseArrayLayer, dst->levels);
    dst->gen++;
    if (sx1 - sx0 == dx1 - dx0 && sy1 - sy0 == dy1 - dy0 && src->tex_fmt == dst->tex_fmt && src->samples == dst->samples && !src->depth) {
        const D3D11_BOX box = {(UINT)sx0, (UINT)sy0, 0, (UINT)sx1, (UINT)sy1, 1};
        X->CopySubresourceRegion(dst->tex, dsub, dx0, dy0, 0, src->tex, ssub, &box);
        return;
    }
    ID3D11RenderTargetView *rtv = level_rtv(dst, dl);
    ID3D11ShaderResourceView *srv = level_srv(src, sl);
    if (!rtv || !srv) return;
    unbind_views();
    X->OMSetRenderTargets(1, &rtv, nullptr);
    internal_begin(g_ps_blit, g_dss_off, g_bs_all);
    const float w = (float)level_w(src, sl), h = (float)level_h(src, sl);
    internal_consts(sx0 / w, sy0 / h, sx1 / w, sy1 / h, 0);
    internal_texture(srv, filter == VK_FILTER_LINEAR ? g_smp_linear : g_smp_point);
    internal_rect(std::min(dx0, dx1), std::min(dy0, dy1), std::abs(dx1 - dx0), std::abs(dy1 - dy0));
    X->Draw(3, 0);
    X->OMSetRenderTargets(0, nullptr, nullptr);
    unbind_views();
    lost_state();
}

static void copy_image(VkImage_T *src, VkImage_T *dst, const VkImageCopy &r)
{
    const uint32_t sl = r.srcSubresource.mipLevel, dl = r.dstSubresource.mipLevel;
    const UINT ssub = D3D11CalcSubresource(sl, r.srcSubresource.baseArrayLayer, src->levels);
    const UINT dsub = D3D11CalcSubresource(dl, r.dstSubresource.baseArrayLayer, dst->levels);
    dst->gen++;
    const bool whole = !r.srcOffset.x && !r.srcOffset.y && !r.dstOffset.x && !r.dstOffset.y && r.extent.width == level_w(src, sl) &&
                       r.extent.height == level_h(src, sl) && level_w(src, sl) == level_w(dst, dl) && level_h(src, sl) == level_h(dst, dl);
    if (whole) {
        X->CopySubresourceRegion(dst->tex, dsub, 0, 0, 0, src->tex, ssub, nullptr);
        return;
    }
    if (!src->depth && src->samples == 1) {
        const D3D11_BOX box = {(UINT)r.srcOffset.x, (UINT)r.srcOffset.y, 0, (UINT)(r.srcOffset.x + r.extent.width), (UINT)(r.srcOffset.y + r.extent.height), 1};
        X->CopySubresourceRegion(dst->tex, dsub, r.dstOffset.x, r.dstOffset.y, 0, src->tex, ssub, &box);
        return;
    }
    // part of a depth image: D3D11 copies a depth image only whole, so by a pass that writes the depth it reads
    ID3D11DepthStencilView *dsv = level_dsv(dst, dl);
    ID3D11ShaderResourceView *srv = level_srv(src, sl);
    if (!dsv || !srv || src->samples > 1) return;
    unbind_views();
    X->OMSetRenderTargets(0, nullptr, dsv);
    internal_begin(g_ps_copy, g_dss_write, g_bs_none);
    internal_consts(0, 0, 1, 1, 0, (float)(r.srcOffset.x - r.dstOffset.x), (float)(r.srcOffset.y - r.dstOffset.y));
    internal_texture(srv, g_smp_point);
    internal_rect(r.dstOffset.x, r.dstOffset.y, (int)r.extent.width, (int)r.extent.height);
    X->Draw(3, 0);
    X->OMSetRenderTargets(0, nullptr, nullptr);
    unbind_views();
    lost_state();
}

static void copy_to_image(VkBuffer_T *src, VkImage_T *dst, const VkBufferImageCopy &r)
{
    const uint8_t *from = src->host();
    if (!from) return;
    from += r.bufferOffset;
    const uint32_t row = (r.bufferRowLength ? r.bufferRowLength : r.imageExtent.width) * dst->bpp;
    const uint32_t rows = r.bufferImageHeight ? r.bufferImageHeight : r.imageExtent.height;
    const UINT sub = D3D11CalcSubresource(r.imageSubresource.mipLevel, r.imageSubresource.baseArrayLayer, dst->levels);
    dst->gen++;
    if (!dst->swap) {
        const D3D11_BOX box = {(UINT)r.imageOffset.x, (UINT)r.imageOffset.y, 0, r.imageOffset.x + r.imageExtent.width, r.imageOffset.y + r.imageExtent.height, 1};
        X->UpdateSubresource(dst->tex, sub, &box, from, row, row * rows);
        return;
    }
    // the window's image: through a texture of its own (a back buffer is copied to, not updated)
    static ID3D11Texture2D *scratch;
    static uint32_t sw, sh;
    if (!scratch || sw < r.imageExtent.width || sh < r.imageExtent.height) {
        rel(scratch);
        sw = std::max(sw, r.imageExtent.width), sh = std::max(sh, r.imageExtent.height);
        D3D11_TEXTURE2D_DESC td = {sw, sh, 1, 1, dst->tex_fmt, {1, 0}, D3D11_USAGE_DEFAULT, 0, 0, 0};
        if (FAILED(D->CreateTexture2D(&td, nullptr, &scratch))) {
            scratch = nullptr;
            return;
        }
    }
    const D3D11_BOX box = {0, 0, 0, r.imageExtent.width, r.imageExtent.height, 1};
    X->UpdateSubresource(scratch, 0, &box, from, row, row * rows);
    X->CopySubresourceRegion(dst->tex, sub, r.imageOffset.x, r.imageOffset.y, 0, scratch, 0, &box);
}

static void stage_release(Stage *s)
{
    if (--s->users > 0) return;
    if (S.rb_stage == s) S.rb_stage = nullptr;
    g_stage_free.push_back(s);
}

static void copy_to_buffer(VkImage_T *src, VkBuffer_T *dst, const VkBufferImageCopy &r)
{
    uint8_t *to = dst->host();
    if (!to || src->samples > 1) return;
    const uint32_t l = r.imageSubresource.mipLevel;
    const UINT sub = D3D11CalcSubresource(l, r.imageSubresource.baseArrayLayer, src->levels);
    Stage *s = S.rb_stage && S.rb_img == src && S.rb_sub == sub && S.rb_gen == src->gen ? S.rb_stage : nullptr;
    if (!s) {
        const uint32_t w = level_w(src, l), h = level_h(src, l);
        for (size_t i = 0; i < g_stage_free.size(); i++)
            if (g_stage_free[i]->w == w && g_stage_free[i]->h == h && g_stage_free[i]->fmt == src->tex_fmt) {
                s = g_stage_free[i];
                g_stage_free.erase(g_stage_free.begin() + (ptrdiff_t)i);
                break;
            }
        if (!s) {
            D3D11_TEXTURE2D_DESC td = {w, h, 1, 1, src->tex_fmt, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
            ID3D11Texture2D *t = nullptr;
            if (FAILED(D->CreateTexture2D(&td, nullptr, &t))) return;
            s = new Stage{t, w, h, src->tex_fmt, 0};
        }
        X->CopySubresourceRegion(s->t, 0, 0, 0, 0, src->tex, sub, nullptr);
        S.rb_img = src, S.rb_sub = sub, S.rb_gen = src->gen, S.rb_stage = s;
    }
    s->users++;
    g_pending.push_back({S.serial, s, r, to, src->bpp});
}

// the readbacks of the submits the GPU is through with, into the memory the CPU reads
static void resolve_upto(uint64_t serial)
{
    while (!g_pending.empty() && g_pending.front().serial <= serial) {
        Pending p = g_pending.front();
        g_pending.pop_front();
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(X->Map(p.s->t, 0, D3D11_MAP_READ, 0, &m))) {
            const VkBufferImageCopy &r = p.r;
            const uint32_t row = (r.bufferRowLength ? r.bufferRowLength : r.imageExtent.width) * p.bpp;
            for (uint32_t y = 0; y < r.imageExtent.height; y++)
                memcpy(p.dst + r.bufferOffset + (size_t)y * row, (const uint8_t *)m.pData + (size_t)(r.imageOffset.y + y) * m.RowPitch + (size_t)r.imageOffset.x * p.bpp,
                       (size_t)r.imageExtent.width * p.bpp);
            X->Unmap(p.s->t, 0);
        }
        stage_release(p.s);
    }
}

// ---- a submit looked through before it is played: its push constants' blocks, its merged calls -----------------------------------
struct Scan {
    VkPipeline_T *pipe;
    VkBuffer_T *vb[2];
    VkDeviceSize vb_off[2];
    VkBuffer_T *ib;
    VkDeviceSize ib_off;
    VkIndexType it;
    uint8_t push[256];
    int batch;                              // the index pass the next merged call's jobs join; -1: a new one
};

static uint32_t bits_for(uint64_t n)        // the bits that hold 0 .. n - 1
{
    uint32_t b = 0;
    while (b < 32 && ((uint64_t)1 << b) < n) b++;
    return b;
}

// the last merged call planned (pull_plan): the same one again takes its PullDraw
static struct {
    int pd;
    bool indexed;
    const void *cmds;
    uint64_t at;
    uint32_t n, stride;
    VkBuffer_T *ib;
    VkDeviceSize ib_off;
    uint32_t vbits;
} g_pl = {-1};

// an indirect draw as a few calls: its PullDraw, or -1 to play it command by command. indexed: vkCmdDrawIndexedIndirect's commands
// {count, instances, first index, vertex offset, first instance}; else vkCmdDrawIndirect's {count, instances, first vertex, first
// instance}, whose indices the index pass makes (first vertex, + 1, ...)
static int pull_plan(const Cmd &k, const Scan &s, bool indexed)
{
    VkPipeline_T *p = s.pipe;
    if (!g_pull_on || !p || !p->vs_pull || k.a < 2 || k.b < (indexed ? 20u : 16u)) return -1;
    if (indexed && (!s.ib || s.it != VK_INDEX_TYPE_UINT32 || (s.ib_off & 3) || !gpu_buf(s.ib))) return -1;
    const uint8_t *host = ((VkBuffer_T *)k.p)->host();
    if (!host) return -1;
    host += k.data;
    // the vertex's number in the low bits of an index, its draw within the call in the rest: as many bits as the vertex buffers need
    uint32_t vbits = 1;
    for (int i = 0; i < 2; i++) {
        if (!p->stride[i]) continue;
        if (!s.vb[i] || !gpu_buf(s.vb[i]) || s.vb_off[i] >= s.vb[i]->size || (s.vb_off[i] & 3)) return -1;
        vbits = std::max(vbits, bits_for((s.vb[i]->size - s.vb_off[i]) / p->stride[i] + 1));
    }
    if (vbits > 28) return -1;
    const uint32_t per_call = 1u << (32 - vbits);
    for (uint32_t i = 0; i < k.a; i++) {
        const uint32_t *c = (const uint32_t *)(host + (size_t)i * k.b);
        if (c[0] && (c[1] != 1 || (indexed && c[3] != 0) || (c[0] & 0x80000000u))) return -1;     // one instance each, no vertex offset: native_vk.cpp's MergeCmd
    }
    // a new index pass first (scan makes it and asks again); commands without indices read none, any open pass takes them
    if (s.batch < 0 || (indexed && g_pb[(size_t)s.batch].src != s.ib)) return -2;
    // the same commands again in the same index pass (native_vk.cpp's multi_merge: a run's later passes): the indices written for
    // the first serve them all, as they depend on nothing else (the vertex buffers' places go to the shader at the draw)
    if (g_pl.pd >= 0 && g_pl.indexed == indexed && g_pl.cmds == k.p && g_pl.at == k.data && g_pl.n == k.a && g_pl.stride == k.b && g_pl.ib == s.ib &&
        g_pl.ib_off == s.ib_off && g_pl.vbits == vbits && g_pd[(size_t)g_pl.pd].batch == (uint32_t)s.batch)
        return g_pl.pd;
    PullBatch &b = g_pb[(size_t)s.batch];
    PullDraw pd = {(uint32_t)g_pc.size(), 0, (uint32_t)s.batch, vbits, 0};
    bool open = false;
    uint32_t base = 0;
    for (uint32_t i = 0; i < k.a; i++) {
        const uint32_t *c = (const uint32_t *)(host + (size_t)i * k.b);
        if (!c[0]) continue;
        const uint32_t draw = c[indexed ? 4 : 3];
        if (!open || draw < base || draw - base >= per_call) {
            g_pc.push_back({g_pix_n, 0, draw});
            base = draw;
            open = true;
            pd.chunks++;
        }
        g_pj.push_back({g_pix_n, indexed ? (uint32_t)(s.ib_off / 4) + c[2] : c[2], indexed ? c[0] : c[0] | 0x80000000u, (draw - base) << vbits});
        b.jobs++;
        g_pc.back().count += c[0];
        g_pix_n += c[0];
        pd.most = std::max(pd.most, draw + 1);
    }
    if (!pd.chunks) return -1;
    g_pd.push_back(pd);
    g_pl = {(int)g_pd.size() - 1, indexed, k.p, k.data, k.a, k.b, s.ib, s.ib_off, vbits};
    return g_pl.pd;
}

static void scan(VkCommandBuffer_T *cb, Scan &s)
{
    s.pipe = nullptr;                       // as play has it
    s.vb[0] = s.vb[1] = nullptr;
    s.ib = nullptr;
    const uint8_t *bytes = cb->bytes.data();
    for (const Cmd &k : cb->cmds) {
        const uint8_t *at = bytes + k.data;
        switch (k.op) {
        case O_PIPELINE: s.pipe = (VkPipeline_T *)k.p; break;
        case O_VB: {
            const VkBuffer *b = (const VkBuffer *)at;
            const VkDeviceSize *off = (const VkDeviceSize *)(at + sizeof(VkBuffer) * k.b);
            for (uint32_t i = 0; i < k.b; i++)
                if (k.a + i < 2) s.vb[k.a + i] = b[i], s.vb_off[k.a + i] = off[i];
            break;
        }
        case O_IB: s.ib = (VkBuffer_T *)k.p, s.ib_off = k.data, s.it = (VkIndexType)k.a; break;
        case O_PUSH:
            if (k.a + k.b <= sizeof s.push) {
                memcpy(s.push + k.a, at, k.b);
                g_ring_data.insert(g_ring_data.end(), s.push, s.push + sizeof s.push);
            }
            break;
        // what writes the indices an index pass reads: the merged calls after it are another pass's, made after the write
        case O_COPY_BUFFER:
        case O_COPY_TO_BUFFER:
            if (s.batch >= 0 && g_pb[(size_t)s.batch].src == (VkBuffer_T *)k.q) s.batch = -1;
            break;
        case O_DRAW_INDIRECT:
        case O_DRAW_INDEXED_INDIRECT: {
            const bool indexed = k.op == O_DRAW_INDEXED_INDIRECT;
            int got = pull_plan(k, s, indexed);
            if (got == -2) {
                g_pb.push_back({s.ib, (uint32_t)g_pj.size(), 0, false});
                s.batch = (int)g_pb.size() - 1;
                got = pull_plan(k, s, indexed);
            }
            g_ind.push_back(got < 0 ? -1 : got);
            break;
        }
        case O_EXEC: {
            const VkCommandBuffer *c = (const VkCommandBuffer *)at;
            for (uint32_t i = 0; i < k.a; i++) scan(c[i], s);
            break;
        }
        default: break;
        }
    }
}

template <class T> static bool grow_to(uint32_t &cap, uint32_t want)
{
    if (want <= cap) return false;
    uint32_t c = cap ? cap : 1u << 16;
    while (c < want) c *= 2;
    cap = c;
    return true;
}

// the submit's blocks and jobs on the card, before it is played; false for the merged calls: one by one this time
static void scan_submit(uint32_t n, const VkSubmitInfo *si)
{
    g_ring_data.clear();
    g_pj.clear(), g_pc.clear(), g_pd.clear(), g_pb.clear(), g_ind.clear();
    g_pix_n = 0;
    g_ind_at = 0;
    g_pl.pd = -1;
    Scan s = {};
    memcpy(s.push, S.push, sizeof s.push);
    s.batch = -1;
    // block 0: the push constants as the last submit left them (a draw before this one's first vkCmdPushConstants); play counts on
    S.push_slot = 0;
    g_ring_data.insert(g_ring_data.end(), S.push, S.push + sizeof S.push);
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t k = 0; k < si[i].commandBufferCount; k++) scan(si[i].pCommandBuffers[k], s);
    // the push constants
    g_ring_now = false;
    if (g_ring_on && !g_ring_data.empty()) {
        uint32_t cap = g_ring_cap;
        if (grow_to<uint8_t>(cap, (uint32_t)g_ring_data.size())) {
            rel(g_ring);
            D3D11_BUFFER_DESC bd = {cap, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
            g_ring_cap = SUCCEEDED(D->CreateBuffer(&bd, nullptr, &g_ring)) ? cap : 0;
            S.b_ring = S.b_ring && g_ring;
            if (!g_ring_cap) {
                g_ring = nullptr;
                fprintf(g_hle_log, "native: d3d11: no constant buffer of %u KB: the push constants one draw at a time\n", cap >> 10);
                g_ring_on = false;
            }
        }
        D3D11_MAPPED_SUBRESOURCE m;
        if (g_ring && SUCCEEDED(X->Map(g_ring, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            memcpy(m.pData, g_ring_data.data(), g_ring_data.size());
            X->Unmap(g_ring, 0);
            g_ring_now = true;
        }
    }
    // the merged calls: their indices' room and the index passes' jobs
    g_pull_now = false;
    if (!g_pd.empty()) {
        bool ok = true;
        uint32_t cap = g_pix_cap;
        if (grow_to<uint32_t>(cap, g_pix_n)) {
            if (S.b_ib == g_pix) X->IASetIndexBuffer(nullptr, DXGI_FORMAT_R32_UINT, 0), S.b_ib = nullptr;
            rel(g_pix_uav);
            rel(g_pix);
            D3D11_BUFFER_DESC bd = {cap * 4, D3D11_USAGE_DEFAULT, D3D11_BIND_INDEX_BUFFER | D3D11_BIND_UNORDERED_ACCESS, 0,
                                    D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
            D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
            ud.Format = DXGI_FORMAT_R32_TYPELESS;
            ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            ud.Buffer.NumElements = cap;
            ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
            if (FAILED(D->CreateBuffer(&bd, nullptr, &g_pix)) || FAILED(D->CreateUnorderedAccessView(g_pix, &ud, &g_pix_uav))) {
                rel(g_pix_uav);
                rel(g_pix);
                cap = 0;
            }
            g_pix_cap = cap;
            char t[96];
            snprintf(t, sizeof t, "the merged calls' index room made for %u indices%s", cap, cap ? "" : " and failed");
            trap_event(t);
        }
        ok = g_pix != nullptr;
        cap = g_jobs_cap;
        if (ok && grow_to<PullJob>(cap, (uint32_t)g_pj.size())) {
            rel(g_jobs_srv);
            rel(g_jobs);
            D3D11_BUFFER_DESC bd = {cap * (UINT)sizeof(PullJob), D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE,
                                    D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, (UINT)sizeof(PullJob)};
            D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
            sd.Format = DXGI_FORMAT_UNKNOWN;
            sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            sd.Buffer.NumElements = cap;
            if (FAILED(D->CreateBuffer(&bd, nullptr, &g_jobs)) || FAILED(D->CreateShaderResourceView(g_jobs, &sd, &g_jobs_srv))) {
                rel(g_jobs_srv);
                rel(g_jobs);
                cap = 0;
            }
            g_jobs_cap = cap;
        }
        ok = ok && g_jobs;
        D3D11_MAPPED_SUBRESOURCE m;
        if (ok && SUCCEEDED(X->Map(g_jobs, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            memcpy(m.pData, g_pj.data(), g_pj.size() * sizeof(PullJob));
            X->Unmap(g_jobs, 0);
            g_pull_now = true;
        }
        if (!g_pull_now) {
            static int told;
            if (told++ < 3) fprintf(g_hle_log, "native: d3d11: no room for %u indices of merged calls: one by one\n", g_pix_n);
            trap_event("this submit's merged calls one by one (no index room)");
        }
    }
}

// an index pass: its jobs' indices, each with its draw's number in the top bits, where its calls read them
static void index_pass(PullBatch &b)
{
    b.done = true;
    if (!b.jobs) return;
    // (a pass of commands without indices only: no source, its loads not made)
    ID3D11ShaderResourceView *src = b.src && gpu_buf(b.src) ? buffer_srv(b.src, 0, VK_WHOLE_SIZE) : nullptr;
    if (b.src && !src) g_trap.ix_lost++;    // (its indices read as 0: the run drawn as nothing)
    if (S.b_ib == g_pix) X->IASetIndexBuffer(nullptr, DXGI_FORMAT_R32_UINT, 0), S.b_ib = nullptr;
    const uint32_t w = std::min<uint32_t>(b.jobs, 65535), h = (b.jobs + w - 1) / w;
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(X->Map(g_cs_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        g_trap.ix_lost++;
        return;
    }
    const uint32_t k[4] = {b.job0, b.jobs, w, 0};
    memcpy(m.pData, k, sizeof k);
    X->Unmap(g_cs_cb, 0);
    ID3D11ShaderResourceView *srv[2] = {src, g_jobs_srv};
    X->CSSetShader(g_cs_ix, nullptr, 0);
    X->CSSetConstantBuffers(0, 1, &g_cs_cb);
    X->CSSetShaderResources(0, 2, srv);
    X->CSSetUnorderedAccessViews(0, 1, &g_pix_uav, nullptr);
    X->Dispatch(w, h, 1);
    ID3D11ShaderResourceView *none[2] = {};
    ID3D11UnorderedAccessView *no_uav = nullptr;
    X->CSSetShaderResources(0, 2, none);
    X->CSSetUnorderedAccessViews(0, 1, &no_uav, nullptr);
    g_st.passes++;
}

static void play(VkCommandBuffer_T *cb)
{
    // a command buffer starts with nothing bound (as Vulkan has it): nothing of the last one's is read by its draws
    S.pipe = nullptr;
    S.vb[0] = S.vb[1] = nullptr;
    S.ib = nullptr;
    memset(S.sets, 0, sizeof S.sets);
    memset(S.win, 0, sizeof S.win);
    S.sets_dirty = true;
    S.b_layout = nullptr;
    const uint8_t *bytes = cb->bytes.data();
    for (const Cmd &k : cb->cmds) {
        const uint8_t *at = bytes + k.data;
        switch (k.op) {
        case O_BEGIN_PASS: begin_pass(k, (const VkClearValue *)at); break;
        case O_END_PASS: end_pass(); break;
        case O_PIPELINE: S.pipe = (VkPipeline_T *)k.p; break;
        case O_VB: {
            const VkBuffer *b = (const VkBuffer *)at;
            const VkDeviceSize *off = (const VkDeviceSize *)(at + sizeof(VkBuffer) * k.b);
            for (uint32_t i = 0; i < k.b; i++)
                if (k.a + i < 2) S.vb[k.a + i] = b[i], S.vb_off[k.a + i] = off[i];
            break;
        }
        case O_IB: S.ib = (VkBuffer_T *)k.p, S.ib_off = k.data, S.it = (VkIndexType)k.a; break;
        case O_SETS: {
            const VkDescriptorSet *s = (const VkDescriptorSet *)at;
            for (uint32_t i = 0; i < k.b; i++)
                if (k.a + i < 8) S.sets[k.a + i] = s[i];
            S.sets_dirty = true;
            break;
        }
        case O_PUSH:
            if (k.a + k.b <= sizeof S.push) memcpy(S.push + k.a, at, k.b), S.push_dirty = true, S.push_slot++;
            break;
        case O_VIEWPORT: {
            const VkViewport &v = *(const VkViewport *)at;
            S.vp = {v.x, v.y, v.width, v.height, v.minDepth, v.maxDepth};
            S.vp_dirty = true;
            break;
        }
        case O_SCISSOR: {
            const VkRect2D &r = *(const VkRect2D *)at;
            S.sc = {r.offset.x, r.offset.y, (LONG)(r.offset.x + r.extent.width), (LONG)(r.offset.y + r.extent.height)};
            S.sc_dirty = true;
            break;
        }
        case O_DRAW:
            if (k.a && k.b) {
                g_trap.cmds++;
                if (prep(false, k.d)) X->DrawInstanced(k.a, k.b, k.c, k.d), g_st.calls++, g_trap.drawn++;
                else (S.pipe ? g_trap.no_prep : g_trap.no_pipe)++;
            }
            break;
        case O_DRAW_INDEXED:
            if (k.a && k.b) {
                g_trap.cmds++;
                if (prep(true, k.e)) X->DrawIndexedInstanced(k.a, k.b, k.c, (INT)k.d, k.e), g_st.calls++, g_trap.drawn++;
                else (S.pipe ? g_trap.no_prep : g_trap.no_pipe)++;
            }
            break;
        case O_DRAW_INDIRECT:
        case O_DRAW_INDEXED_INDIRECT: {
            const bool indexed = k.op == O_DRAW_INDEXED_INDIRECT;
            // a merged run as a few calls (pull_plan), its indices written by its index pass the first time one of the pass's is drawn;
            // scan has an entry for each indirect one, taken here whatever becomes of the draw
            const int pulled = g_ind_at < g_ind.size() ? g_ind[g_ind_at++] : -1;
            const uint8_t *host = ((VkBuffer_T *)k.p)->host();
            g_trap.cmds += k.a;
            if (!host) {
                static int told;
                if (told++ < 5) fprintf(g_hle_log, "native: d3d11: an indirect draw from the card's own memory is not done\n");
                g_trap.no_host += k.a;
                break;
            }
            host += k.data;
            if (pulled >= 0 && g_pull_now && S.pipe && S.pipe->vs_pull) {
                const PullDraw &pd = g_pd[(size_t)pulled];
                PullBatch &b = g_pb[pd.batch];
                if (!b.done) index_pass(b);
                if (!pd.chunks || !prep(true, g_pc[pd.chunk0].base, &pd)) {
                    g_trap.no_pull += k.a;
                    break;
                }
                for (uint32_t i = 0; i < pd.chunks; i++) {
                    const PullChunk &c = g_pc[pd.chunk0 + i];
                    if (base_set(c.base)) X->DrawIndexedInstanced(c.count, 1, c.first, 0, c.base);
                    else g_trap.no_base++;
                }
                g_trap.drawn += k.a;
                g_st.calls += pd.chunks;
                g_st.merged_calls += pd.chunks;
                g_st.merged_cmds += k.a;
                break;
            }
            if (!k.a) break;
            if (!prep(indexed, ((const uint32_t *)host)[indexed ? 4 : 3])) {
                (S.pipe ? g_trap.no_prep : g_trap.no_pipe) += k.a;
                break;
            }
            for (uint32_t i = 0; i < k.a; i++) {
                const uint32_t *c = (const uint32_t *)(host + (size_t)i * k.b);
                if (!c[0] || !c[1]) {
                    g_trap.drawn++;         // (nothing to draw: not lost)
                    continue;
                }
                if (S.pipe->inst && !base_set(c[indexed ? 4 : 3])) {
                    g_trap.no_base++;
                    continue;
                }
                if (indexed) X->DrawIndexedInstanced(c[0], c[1], c[2], (INT)c[3], c[4]);
                else X->DrawInstanced(c[0], c[1], c[2], c[3]);
                g_st.calls++;
                g_trap.drawn++;
            }
            break;
        }
        case O_COPY_BUFFER: {
            VkBuffer_T *s = (VkBuffer_T *)k.p, *d = (VkBuffer_T *)k.q;
            const VkBufferCopy *r = (const VkBufferCopy *)at;
            ID3D11Buffer *db = gpu_buf(d);
            if (!db) break;
            if (s->host()) {
                static std::vector<UpPiece> pieces;
                pieces.clear();
                for (uint32_t i = 0; i < k.a; i++)
                    if (r[i].size) pieces.push_back({(UINT)r[i].dstOffset, (UINT)r[i].size, s->host() + r[i].srcOffset});
                upload(db, pieces.data(), pieces.size());
                break;
            }
            for (uint32_t i = 0; i < k.a; i++) {
                if (s->buf) {
                    const D3D11_BOX sb = {(UINT)r[i].srcOffset, 0, 0, (UINT)(r[i].srcOffset + r[i].size), 1, 1};
                    X->CopySubresourceRegion(db, 0, (UINT)r[i].dstOffset, 0, 0, s->buf, 0, &sb);
                }
            }
            break;
        }
        case O_COPY_TO_IMAGE: {
            const VkBufferImageCopy *r = (const VkBufferImageCopy *)at;
            for (uint32_t i = 0; i < k.a; i++) copy_to_image((VkBuffer_T *)k.p, (VkImage_T *)k.q, r[i]);
            break;
        }
        case O_COPY_TO_BUFFER: {
            const VkBufferImageCopy *r = (const VkBufferImageCopy *)at;
            for (uint32_t i = 0; i < k.a; i++) copy_to_buffer((VkImage_T *)k.p, (VkBuffer_T *)k.q, r[i]);
            break;
        }
        case O_COPY_IMAGE: {
            const VkImageCopy *r = (const VkImageCopy *)at;
            for (uint32_t i = 0; i < k.a; i++) copy_image((VkImage_T *)k.p, (VkImage_T *)k.q, r[i]);
            break;
        }
        case O_BLIT: {
            const VkImageBlit *r = (const VkImageBlit *)at;
            for (uint32_t i = 0; i < k.a; i++) blit((VkImage_T *)k.p, (VkImage_T *)k.q, r[i], (VkFilter)k.b);
            break;
        }
        case O_CLEAR_COLOR: {
            VkImage_T *im = (VkImage_T *)k.p;
            const VkClearColorValue &v = *(const VkClearColorValue *)at;
            const VkImageSubresourceRange *r = (const VkImageSubresourceRange *)(at + sizeof v);
            im->gen++;
            for (uint32_t i = 0; i < k.a; i++) {
                const uint32_t n = r[i].levelCount == VK_REMAINING_MIP_LEVELS ? im->levels - r[i].baseMipLevel : r[i].levelCount;
                for (uint32_t l = r[i].baseMipLevel; l < r[i].baseMipLevel + n; l++)
                    if (ID3D11RenderTargetView *rtv = level_rtv(im, l)) X->ClearRenderTargetView(rtv, v.float32);
            }
            break;
        }
        case O_CLEAR_ATT: clear_attachments(k, (const VkClearAttachment *)at, (const VkClearRect *)(at + sizeof(VkClearAttachment) * k.a)); break;
        case O_EXEC: {
            // (the window is the recording's state: what the buffers played here set goes with them)
            VkDescriptorSet_T *win[16];
            memcpy(win, S.win, sizeof win);
            const VkCommandBuffer *c = (const VkCommandBuffer *)at;
            for (uint32_t i = 0; i < k.a; i++) play(c[i]);
            memcpy(S.win, win, sizeof win);
            break;
        }
        case O_QUERY: query_play(k); break;
        case O_WINDOW: {
            const VkDescriptorSet *w = (const VkDescriptorSet *)at;
            for (uint32_t i = 0; i < k.a && k.b + i < kWindow; i++) S.win[k.b + i] = w[i];
            break;
        }
        }
    }
}

// ---- submits, fences --------------------------------------------------------------------------------------------------------------
static uint64_t completed()
{
    if (g_fence) {
        const uint64_t v = g_fence->GetCompletedValue();
        if (v != UINT64_MAX && v > g_done) g_done = v;
        return g_done;
    }
    std::lock_guard<std::recursive_mutex> hold(CTX);
    while (!g_events.empty()) {
        BOOL done = FALSE;
        if (X->GetData(g_events.front().q, &done, sizeof done, 0) != S_OK || !done) break;
        g_done = g_events.front().serial;
        g_events.front().q->Release();
        g_events.pop_front();
    }
    return g_done;
}

static void signal(uint64_t serial)
{
    if (g_fence) X4->Signal(g_fence, serial);
    else {
        D3D11_QUERY_DESC qd = {D3D11_QUERY_EVENT, 0};
        ID3D11Query *q = nullptr;
        if (SUCCEEDED(D->CreateQuery(&qd, &q))) {
            X->End(q);
            g_events.push_back({serial, q});
        }
    }
    X->Flush();
}

// till the GPU is through with this submit (ms: UINT64_MAX waits for it); false: not yet
static bool wait_serial(uint64_t serial, uint64_t ns)
{
    if (completed() >= serial) return true;
    const ULONGLONG until = ns == UINT64_MAX ? UINT64_MAX : GetTickCount64() + ns / 1000000;
    if (g_fence) {
        for (;;) {
            if (completed() >= serial) return true;
            const ULONGLONG now = GetTickCount64();
            if (now >= until) return false;
            if (FAILED(g_fence->SetEventOnCompletion(serial, g_fence_event))) return completed() >= serial;
            WaitForSingleObject(g_fence_event, until == UINT64_MAX ? INFINITE : (DWORD)std::min<ULONGLONG>(until - now, 1000));
        }
    }
    for (int spin = 0;; spin++) {
        if (completed() >= serial) return true;
        if (GetTickCount64() >= until) return false;
        if (spin < 50) SwitchToThread();
        else Sleep(1);
    }
}

// a submit played on the context (CTX held): its serial given already
static void submit_now(uint32_t n, const VkSubmitInfo *si, uint64_t serial)
{
    resolve_upto(completed());
    update_mirrors();
    S.serial = serial;
    LARGE_INTEGER t0, t1, freq;
    QueryPerformanceCounter(&t0);
    sub_time_begin();
    scan_submit(n, si);
    // the ring was written anew (its old blocks gone with the discard): the first draw binds block 0, the push constants as they stood
    if (g_ring_now) S.push_dirty = true;
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t k = 0; k < si[i].commandBufferCount; k++) play(si[i].pCommandBuffers[k]);
    query_submit_end();
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&freq);
    g_st.play_ms += (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;
    g_st.blocks += g_ring_data.size() / 256;
    g_st.submits++;
    // what the driver was given, every 10 seconds: the calls a second, how many of them were merged runs and for how many commands
    const ULONGLONG now = GetTickCount64();
    if (!g_st.t0) g_st.t0 = now;
    if (now - g_st.t0 >= 10000) {
        const double s = (double)(now - g_st.t0) / 1000.0;
        fprintf(g_hle_log, "native: d3d11: a second: %.0f draw calls (%.0f of them merged runs, for %.0f commands), %.0f constant blocks, %.0f index passes; "
                "%.2f ms a submit on the context; a picture: %.2f ms on the context, %.2f ms of the card's (%.0f pictures)\n", g_st.calls / s,
                g_st.merged_calls / s, g_st.merged_cmds / s, g_st.blocks / s, g_st.passes / s, g_st.submits ? g_st.play_ms / (double)g_st.submits : 0.0,
                g_presents ? g_st.play_ms / (double)g_presents : 0.0,
                // (the submits timed are most of them: their mean stands for the untimed)
                g_presents && g_gpu_subs ? g_gpu_ms * ((double)g_st.submits / (double)g_gpu_subs) / (double)g_presents : 0.0, (double)g_presents / s);
        g_gpu_ms = 0, g_gpu_subs = 0, g_presents = 0;
        const ULONGLONG keep = now;
        memset(&g_st, 0, sizeof g_st);
        g_st.t0 = keep;
    }
    signal(serial);
}

// ---- the submits' thread ------------------------------------------------------------------------------------------------------------
// The user's "Делай все 5" (2026-12-03): the context's calls took the renderer's thread 2.6-10 ms a picture in his log (17:46), all
// of it within vkQueueSubmit. Now vkQueueSubmit and vkQueuePresentKHR put the work in a queue and return; a thread of the layer's own
// plays it in their order (CTX held for each), and the renderer goes on to the next picture meanwhile. Nothing Vulkan lets the
// renderer do before a submit's fence is through can see the difference: the fence's serial is given at once (its wait waits for
// the card, which comes after the play), the host memory a submit reads is read at its play, before the card would have read it,
// and the command buffers are not recorded again before their fence. vkDeviceWaitIdle and the swapchain's making and unmaking wait
// for the queue first. A present's checks (the swapchain out of date, the window's size) are made at once; a failure of the
// present itself (the device lost) is told at the next one. HP2_D3D11THREAD=0: all on the calling thread, as before.
struct QJob {
    uint64_t serial;                        // 0: a present
    std::vector<std::vector<VkCommandBuffer>> lists;
    std::vector<VkSwapchainKHR> scs;
};
static std::mutex g_q_mx;
static std::condition_variable g_q_cv, g_q_done;
static std::deque<QJob> g_q;
static bool g_q_busy, g_q_stop;
static std::thread g_q_thread;
static std::atomic<int> g_present_err;
static VkResult present_now(const VkPresentInfoKHR *pi);

static void q_main()
{
    std::vector<VkSubmitInfo> si;
    for (;;) {
        QJob j;
        {
            std::unique_lock<std::mutex> lk(g_q_mx);
            g_q_cv.wait(lk, [] { return g_q_stop || !g_q.empty(); });
            if (g_q.empty()) return;
            j = std::move(g_q.front());
            g_q.pop_front();
            g_q_busy = true;
        }
        if (j.serial) {
            si.assign(j.lists.size(), VkSubmitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO});
            for (size_t i = 0; i < j.lists.size(); i++) si[i].commandBufferCount = (uint32_t)j.lists[i].size(), si[i].pCommandBuffers = j.lists[i].data();
            std::lock_guard<std::recursive_mutex> hold(CTX);
            submit_now((uint32_t)si.size(), si.data(), j.serial);
        } else {
            VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
            std::vector<uint32_t> idx(j.scs.size(), 0);
            pi.swapchainCount = (uint32_t)j.scs.size();
            pi.pSwapchains = j.scs.data();
            pi.pImageIndices = idx.data();
            const VkResult r = present_now(&pi);
            if (r == VK_ERROR_DEVICE_LOST || r == VK_ERROR_OUT_OF_DATE_KHR) g_present_err = (int)r;
        }
        {
            std::lock_guard<std::mutex> lk(g_q_mx);
            g_q_busy = false;
        }
        g_q_done.notify_all();
    }
}

static void q_stop()
{
    {
        std::lock_guard<std::mutex> lk(g_q_mx);
        g_q_stop = true;
    }
    g_q_cv.notify_all();
    if (g_q_thread.joinable()) g_q_thread.join();
}

static bool q_on()
{
    static int on = -1;
    if (on < 0) {
        on = !(getenv("HP2_D3D11THREAD") && atoi(getenv("HP2_D3D11THREAD")) == 0);
        if (on) {
            g_q_thread = std::thread(q_main);
            atexit(q_stop);                 // (before the statics it uses are gone)
        }
        fprintf(g_hle_log, "native: d3d11: the context's calls on a thread of their own %s\n", on ? "on" : "off (HP2_D3D11THREAD=0)");
    }
    return on != 0;
}

// till the queue is played (not the card)
static void q_drain()
{
    std::unique_lock<std::mutex> lk(g_q_mx);
    g_q_done.wait(lk, [] { return g_q.empty() && !g_q_busy; });
}

static void q_push(QJob &&j)
{
    {
        std::lock_guard<std::mutex> lk(g_q_mx);
        g_q.push_back(std::move(j));
    }
    g_q_cv.notify_one();
}

VKD(VkResult) d_vkQueueSubmit(VkQueue, uint32_t n, const VkSubmitInfo *si, VkFence fence)
{
    if (!q_on()) {
        std::lock_guard<std::recursive_mutex> hold(CTX);
        const uint64_t serial = ++g_serial;
        submit_now(n, si, serial);
        if (fence) fence->serial = serial, fence->signaled = false;
        return VK_SUCCESS;
    }
    QJob j;
    j.lists.resize(n);
    for (uint32_t i = 0; i < n; i++) j.lists[i].assign(si[i].pCommandBuffers, si[i].pCommandBuffers + si[i].commandBufferCount);
    {
        std::lock_guard<std::mutex> lk(g_q_mx);   // (the serials in the queue's order)
        j.serial = ++g_serial;
        if (fence) fence->serial = j.serial, fence->signaled = false;
        g_q.push_back(std::move(j));
    }
    g_q_cv.notify_one();
    return VK_SUCCESS;
}

VKD(VkResult) d_vkCreateFence(VkDevice, const VkFenceCreateInfo *ci, const VkAllocationCallbacks *, VkFence *out)
{
    auto *f = new VkFence_T{};
    f->signaled = (ci->flags & VK_FENCE_CREATE_SIGNALED_BIT) != 0;
    *out = f;
    return VK_SUCCESS;
}
VKD(void) d_vkDestroyFence(VkDevice, VkFence f, const VkAllocationCallbacks *) { delete f; }

VKD(VkResult) d_vkResetFences(VkDevice, uint32_t n, const VkFence *f)
{
    for (uint32_t i = 0; i < n; i++) f[i]->signaled = false, f[i]->serial = 0;
    return VK_SUCCESS;
}

VKD(VkResult) d_vkWaitForFences(VkDevice, uint32_t n, const VkFence *f, VkBool32 all, uint64_t ns)
{
    bool any = false, every = true;
    for (uint32_t i = 0; i < n; i++) {
        bool done = f[i]->signaled;
        if (!done && f[i]->serial) {
            done = wait_serial(f[i]->serial, all ? ns : 0);
            if (done) {
                std::lock_guard<std::recursive_mutex> hold(CTX);
                resolve_upto(f[i]->serial);
                f[i]->signaled = true;
            }
        }
        any |= done;
        every &= done;
    }
    if (all ? every : any) return VK_SUCCESS;
    if (!all && ns) {                       // any of them, with time: by turns
        const ULONGLONG until = ns == UINT64_MAX ? UINT64_MAX : GetTickCount64() + ns / 1000000;
        while (GetTickCount64() < until) {
            for (uint32_t i = 0; i < n; i++)
                if (f[i]->serial && completed() >= f[i]->serial) {
                    std::lock_guard<std::recursive_mutex> hold(CTX);
                    resolve_upto(f[i]->serial);
                    f[i]->signaled = true;
                    return VK_SUCCESS;
                }
            Sleep(1);
        }
    }
    return VK_TIMEOUT;
}

VKD(VkResult) d_vkDeviceWaitIdle(VkDevice)
{
    q_drain();
    uint64_t serial;
    {
        std::lock_guard<std::recursive_mutex> hold(CTX);
        serial = ++g_serial;
        signal(serial);
    }
    wait_serial(serial, UINT64_MAX);
    std::lock_guard<std::recursive_mutex> hold(CTX);
    resolve_upto(serial);
    return VK_SUCCESS;
}

VKD(VkResult) d_vkCreateSemaphore(VkDevice, const VkSemaphoreCreateInfo *, const VkAllocationCallbacks *, VkSemaphore *out)
{
    *out = new VkSemaphore_T{};
    return VK_SUCCESS;
}
VKD(void) d_vkDestroySemaphore(VkDevice, VkSemaphore s, const VkAllocationCallbacks *) { delete s; }

// ---- the swapchain ---------------------------------------------------------------------------------------------------------------
static void swap_image_drop(VkSwapchainKHR_T *sc)
{
    if (!sc->img) return;
    sc->img->views_free();
    rel(sc->img->tex);
    delete sc->img;
    sc->img = nullptr;
}

static bool swap_image_take(VkSwapchainKHR_T *sc)
{
    auto *im = new VkImage_T{};
    const bool f16 = sc->surf->scrgb;
    im->format = f16 ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_B8G8R8A8_UNORM;
    im->typed = im->tex_fmt = f16 ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
    im->bpp = f16 ? 8 : 4;
    im->w = sc->w, im->h = sc->h;
    im->levels = im->layers = im->samples = 1;
    im->swap = true;
    im->bind = D3D11_BIND_RENDER_TARGET;
    if (FAILED(sc->surf->sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&im->tex))) {
        delete im;
        return false;
    }
    im->rtv.assign(1, nullptr);
    im->srv.assign(1, nullptr);
    im->dsv.assign(1, nullptr);
    sc->img = im;
    return true;
}

VKD(VkResult) d_vkCreateSwapchainKHR(VkDevice, const VkSwapchainCreateInfoKHR *ci, const VkAllocationCallbacks *, VkSwapchainKHR *out)
{
    q_drain();                              // (a present of it may be in the queue)
    std::lock_guard<std::recursive_mutex> hold(CTX);
    VkSurfaceKHR_T *s = ci->surface;
    // one DXGI swapchain for the window, made at another size when Vulkan makes another (its images let go of first)
    if (s->live) swap_image_drop(s->live), s->live = nullptr;
    X->OMSetRenderTargets(0, nullptr, nullptr);
    X->Flush();
    const UINT w = ci->imageExtent.width, h = ci->imageExtent.height;
    const bool scrgb = ci->imageFormat == VK_FORMAT_R16G16B16A16_SFLOAT;
    const DXGI_FORMAT fmt = scrgb ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
    HRESULT hr = S_OK;
    if (s->sc) hr = s->sc->ResizeBuffers(0, w, h, fmt, s->flags);
    if (!s->sc || FAILED(hr)) {
        if (s->wait) CloseHandle(s->wait), s->wait = nullptr;
        rel(s->sc);
        IDXGIFactory2 *f2 = nullptr;
        if (FAILED(g_factory->QueryInterface(__uuidof(IDXGIFactory2), (void **)&f2))) return VK_ERROR_INITIALIZATION_FAILED;
        DXGI_SWAP_CHAIN_DESC1 sd = {};
        sd.Width = w;
        sd.Height = h;
        sd.Format = fmt;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 3;
        sd.Scaling = DXGI_SCALING_STRETCH;
        sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        // the flip model with the frame latency's object (Windows 10), else the flip model of Windows 8, else the old copy
        const DXGI_SWAP_EFFECT effects[3] = {DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_SWAP_EFFECT_DISCARD};
        for (int e = 0; e < 3; e++) {
            sd.SwapEffect = effects[e];
            s->flip = e < 2;
            sd.BufferCount = s->flip ? 3 : 1;
            sd.Flags = s->flip ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT | (g_tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0) : 0;
            hr = f2->CreateSwapChainForHwnd(D, s->hwnd, &sd, nullptr, nullptr, &s->sc);
            if (SUCCEEDED(hr)) break;
            s->sc = nullptr;
        }
        f2->MakeWindowAssociation(s->hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        rel(f2);
        if (!s->sc) {
            fprintf(g_hle_log, "native: d3d11: no swapchain for the window (%08lx)\n", (unsigned long)hr);
            return VK_ERROR_INITIALIZATION_FAILED;
        }
        s->flags = sd.Flags;
        IDXGISwapChain2 *s2 = nullptr;
        if ((s->flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) && SUCCEEDED(s->sc->QueryInterface(__uuidof(IDXGISwapChain2), (void **)&s2))) {
            s2->SetMaximumFrameLatency(2);  // as a swapchain of three images: two frames may wait to be shown
            s->wait = s2->GetFrameLatencyWaitableObject();
            rel(s2);
        }
    }
    // its colour space (HDR): scRGB for half floats, sRGB's for 8 bits; the flip model's swapchains have it
    s->scrgb = scrgb;
    IDXGISwapChain3 *s3 = nullptr;
    if (s->flip && SUCCEEDED(s->sc->QueryInterface(__uuidof(IDXGISwapChain3), (void **)&s3))) {
        const DXGI_COLOR_SPACE_TYPE space = scrgb ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
        UINT can = 0;
        if (SUCCEEDED(s3->CheckColorSpaceSupport(space, &can)) && (can & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)) s3->SetColorSpace1(space);
        else if (scrgb) fprintf(g_hle_log, "native: d3d11: the window takes no scRGB (%x)\n", can);
        rel(s3);
    }
    auto *sc = new VkSwapchainKHR_T{};
    sc->surf = s;
    sc->mode = ci->presentMode;
    sc->w = w, sc->h = h;
    if (!swap_image_take(sc)) {
        delete sc;
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    s->live = sc;
    *out = sc;
    return VK_SUCCESS;
}

VKD(void) d_vkDestroySwapchainKHR(VkDevice, VkSwapchainKHR sc, const VkAllocationCallbacks *)
{
    q_drain();                              // (a present of it may be in the queue)
    if (!sc) return;
    std::lock_guard<std::recursive_mutex> hold(CTX);
    if (sc->surf->live == sc) sc->surf->live = nullptr;
    swap_image_drop(sc);
    delete sc;
}

VKD(VkResult) d_vkGetSwapchainImagesKHR(VkDevice, VkSwapchainKHR sc, uint32_t *n, VkImage *out)
{
    if (!out) {
        *n = 1;
        return VK_SUCCESS;
    }
    if (!*n) return VK_INCOMPLETE;
    out[0] = sc->img;
    *n = 1;
    return VK_SUCCESS;
}

VKD(VkResult) d_vkAcquireNextImageKHR(VkDevice, VkSwapchainKHR sc, uint64_t ns, VkSemaphore, VkFence f, uint32_t *index)
{
    if (!sc->img) return VK_ERROR_OUT_OF_DATE_KHR;
    if (sc->surf->wait) {
        // Asked with no time (native_vk.cpp: a frame that finds no image is not shown), it waits up to two refreshes here all the same:
        // the frame latency's object is a frame behind Vulkan's three images, and on the UHD 630 a third of the pictures drawn were
        // thrown away (32 drawn, 22 shown a second), the card's work for nothing
        const DWORD ms = ns == UINT64_MAX ? INFINITE : ns ? (DWORD)std::min<uint64_t>(ns / 1000000, 0xfffffffe) : 34;
        if (WaitForSingleObjectEx(sc->surf->wait, ms, FALSE) != WAIT_OBJECT_0) return ns ? VK_TIMEOUT : VK_NOT_READY;
    }
    if (f) f->signaled = true;
    *index = 0;
    return VK_SUCCESS;
}

VKD(VkResult) d_vkQueuePresentKHR(VkQueue, const VkPresentInfoKHR *pi)
{
    if (!q_on()) return present_now(pi);
    // what can be told now, as present_now tells it; the present itself in the queue, after the picture's submits
    VkResult all = (VkResult)g_present_err.exchange(0);
    QJob j;
    j.serial = 0;
    for (uint32_t i = 0; i < pi->swapchainCount; i++) {
        VkSwapchainKHR_T *sc = pi->pSwapchains[i];
        VkSurfaceKHR_T *s = sc->surf;
        VkResult r = VK_SUCCESS;
        if (!s->sc || s->live != sc) r = VK_ERROR_OUT_OF_DATE_KHR;
        else {
            j.scs.push_back(sc);
            RECT c = {};
            GetClientRect(s->hwnd, &c);
            if ((uint32_t)c.right != sc->w || (uint32_t)c.bottom != sc->h) r = VK_SUBOPTIMAL_KHR;
        }
        if (pi->pResults) pi->pResults[i] = r;
        if (r != VK_SUCCESS && all == VK_SUCCESS) all = r;
    }
    if (!j.scs.empty()) q_push(std::move(j));
    return all;
}

static VkResult present_now(const VkPresentInfoKHR *pi)
{
    std::lock_guard<std::recursive_mutex> hold(CTX);
    g_presents++;
    trap_picture();
    VkResult all = VK_SUCCESS;
    for (uint32_t i = 0; i < pi->swapchainCount; i++) {
        VkSwapchainKHR_T *sc = pi->pSwapchains[i];
        VkSurfaceKHR_T *s = sc->surf;
        VkResult r = VK_SUCCESS;
        if (!s->sc || s->live != sc) r = VK_ERROR_OUT_OF_DATE_KHR;
        else {
            UINT sync = 1, flags = 0;
            if (sc->mode != VK_PRESENT_MODE_FIFO_KHR) {
                sync = 0;
                if (sc->mode == VK_PRESENT_MODE_IMMEDIATE_KHR && (s->flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)) flags = DXGI_PRESENT_ALLOW_TEARING;
            }
            const HRESULT hr = s->sc->Present(sync, flags);
            if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) r = VK_ERROR_DEVICE_LOST;
            else if (FAILED(hr)) r = VK_ERROR_OUT_OF_DATE_KHR;
            else {
                RECT c = {};
                GetClientRect(s->hwnd, &c);
                if ((uint32_t)c.right != sc->w || (uint32_t)c.bottom != sc->h) r = VK_SUBOPTIMAL_KHR;
            }
        }
        if (pi->pResults) pi->pResults[i] = r;
        if (r != VK_SUCCESS && all == VK_SUCCESS) all = r;
    }
    return all;
}

// ---- the functions by name ---------------------------------------------------------------------------------------------------------
static PFN_vkVoidFunction lookup(const char *name);

VKD(PFN_vkVoidFunction) d_vkGetDeviceProcAddr(VkDevice, const char *name) { return lookup(name); }
VKD(PFN_vkVoidFunction) d_vkGetInstanceProcAddr(VkInstance, const char *name) { return lookup(name); }

#define VK_D3D11_FUNCS(X)                                                                                                          \
    X(vkCreateInstance) X(vkEnumerateInstanceExtensionProperties) X(vkEnumerateDeviceExtensionProperties) X(vkEnumeratePhysicalDevices)  \
    X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceQueueFamilyProperties)            \
    X(vkGetPhysicalDeviceFeatures) X(vkGetPhysicalDeviceFormatProperties) X(vkGetPhysicalDeviceImageFormatProperties)               \
    X(vkCreateWin32SurfaceKHR) X(vkDestroySurfaceKHR) X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR) X(vkGetPhysicalDeviceSurfacePresentModesKHR) X(vkCreateDevice) X(vkGetDeviceQueue)       \
    X(vkGetDeviceProcAddr) X(vkGetInstanceProcAddr) X(vkAllocateMemory) X(vkFreeMemory) X(vkMapMemory) X(vkCreateBuffer)             \
    X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkDestroyBuffer) X(vkCreateImage) X(vkGetImageMemoryRequirements)       \
    X(vkBindImageMemory) X(vkDestroyImage) X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateSampler) X(vkDestroySampler)          \
    X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout)                 \
    X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool)                        \
    X(vkAllocateDescriptorSets) X(vkFreeDescriptorSets) X(vkUpdateDescriptorSets) X(vkCreateRenderPass) X(vkCreateRenderPass2)        \
    X(vkDestroyRenderPass) X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCreatePipelineCache) X(vkDestroyPipelineCache)        \
    X(vkGetPipelineCacheData) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) X(vkCreateCommandPool) X(vkDestroyCommandPool)       \
    X(vkResetCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkResetCommandBuffer)           \
    X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdBindVertexBuffers) X(vkCmdBindIndexBuffer)             \
    X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdDraw) X(vkCmdDrawIndexed)          \
    X(vkCmdDrawIndirect) X(vkCmdDrawIndexedIndirect) X(vkCmdCopyBuffer) X(vkCmdCopyBufferToImage) X(vkCmdCopyImageToBuffer)            \
    X(vkCmdCopyImage) X(vkCmdBlitImage) X(vkCmdClearColorImage) X(vkCmdClearAttachments) X(vkCmdExecuteCommands)                      \
    X(vkCmdPipelineBarrier) X(vkCreateQueryPool) X(vkDestroyQueryPool) X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp)                  \
    X(vkCmdBeginQuery) X(vkCmdEndQuery) X(vkGetQueryPoolResults) X(vkQueueSubmit) X(vkCreateFence) X(vkDestroyFence) X(vkResetFences) \
    X(vkWaitForFences) X(vkDeviceWaitIdle) X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR) \
    X(vkGetSwapchainImagesKHR) X(vkAcquireNextImageKHR) X(vkQueuePresentKHR)

static PFN_vkVoidFunction lookup(const char *name)
{
#define VK_D3D11_ENTRY(n) {#n, (PFN_vkVoidFunction)d_##n},
    static const struct {
        const char *name;
        PFN_vkVoidFunction f;
    } table[] = {VK_D3D11_FUNCS(VK_D3D11_ENTRY)};
    for (const auto &e : table)
        if (!strcmp(e.name, name)) return e.f;
    return nullptr;
}

PFN_vkGetInstanceProcAddr vk_d3d11_gipa() { return d_vkGetInstanceProcAddr; }
