#include "render/d3d11/device.h"

#include <array>
#include <format>
#include <vector>

#include "core/log.h"

namespace render::d3d11 {
namespace {

std::string narrow(const wchar_t *wide)
{
    std::string out(static_cast<std::size_t>(std::max(WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr), 1)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), static_cast<int>(out.size()), nullptr, nullptr);
    out.pop_back();
    return out;
}

struct Adapter {
    ComPtr<IDXGIAdapter1> handle;
    DeviceInfo info;
};

// Those of the most memory first: a card in the processor may be the one the screen hangs on. A name is there once: programs that add a
// screen of their own to the system show the card that draws it a second time.
std::vector<Adapter> adapters_of(IDXGIFactory2 &factory)
{
    constexpr std::uint64_t kLittle = std::uint64_t{512} << 20;            // of its own: such a card lives in the processor's memory
    std::vector<Adapter> out;
    ComPtr<IDXGIAdapter1> a;
    for (UINT i = 0; factory.EnumAdapters1(i, a.ReleaseAndGetAddressOf()) == S_OK; ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(a->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
        std::string name = narrow(desc.Description);
        if (std::ranges::any_of(out, [&](const Adapter &before) { return before.info.name == name; })) continue;
        out.push_back({a, {.name = std::move(name), .vendor = desc.VendorId, .device = desc.DeviceId, .integrated = desc.DedicatedVideoMemory < kLittle,
                           .memory_bytes = desc.DedicatedVideoMemory, .lacks = {}}});
    }
    std::ranges::stable_sort(out, std::greater(), [](const Adapter &one) { return one.info.memory_bytes; });
    return out;
}

// Without places for them it only says whether they can be made.
HRESULT make_device(IDXGIAdapter1 *adapter, UINT flags, ID3D11Device **device, ID3D11DeviceContext **context)
{
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    const HRESULT r = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels, 2, D3D11_SDK_VERSION, device, nullptr, context);
    if (r != E_INVALIDARG) return r;    // a Windows 7 that does not know of 11_1
    return D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels + 1, 1, D3D11_SDK_VERSION, device, nullptr, context);
}

} // namespace

DXGI_FORMAT dxgi_format(Format format)
{
    switch (format) {
    case Format::none:
    case Format::bgra10: return DXGI_FORMAT_UNKNOWN;
    case Format::rgba8: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case Format::bgra8: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case Format::rg8: return DXGI_FORMAT_R8G8_UNORM;
    case Format::r8: return DXGI_FORMAT_R8_UNORM;
    case Format::rgba10: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case Format::rgba16f: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case Format::rg16f: return DXGI_FORMAT_R16G16_FLOAT;
    case Format::r32f: return DXGI_FORMAT_R32_FLOAT;
    case Format::rgb11f: return DXGI_FORMAT_R11G11B10_FLOAT;
    case Format::depth: return DXGI_FORMAT_R32G8X24_TYPELESS;
    }
    return DXGI_FORMAT_UNKNOWN;
}

std::string result_text(HRESULT result)
{
    switch (result) {
    case S_OK: return "fine";
    case E_OUTOFMEMORY: return "out of memory";
    case DXGI_ERROR_DEVICE_REMOVED: return "the card is gone";
    case DXGI_ERROR_DEVICE_HUNG: return "the card hung";
    case DXGI_ERROR_DEVICE_RESET: return "the card was reset";
    case DXGI_ERROR_DRIVER_INTERNAL_ERROR: return "a fault in the driver";
    case DXGI_ERROR_UNSUPPORTED: return "not supported";
    default: return std::format("error {:08x}", static_cast<std::uint32_t>(result));
    }
}

bool Progress::start(ID3D11Device &device, ID3D11DeviceContext &context)
{
    device_ = &device;
    context_ = &context;
    ComPtr<ID3D11Device5> newer;
    if (FAILED(device_.As(&newer)) || FAILED(context_.As(&signals_)) || FAILED(newer->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)))) {
        signals_.Reset();
        fence_.Reset();
        return true;
    }
    event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    return event_ != nullptr;
}

Progress::~Progress()
{
    if (event_) CloseHandle(event_);
}

std::uint64_t Progress::mark()
{
    ++last_;
    if (fence_) {
        signals_->Signal(fence_.Get(), last_);
    } else {
        const D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT, 0};
        ComPtr<ID3D11Query> query;
        if (SUCCEEDED(device_->CreateQuery(&desc, &query))) {
            context_->End(query.Get());
            asked_.push_back({last_, query});
        }
    }
    context_->Flush();
    return last_;
}

Answer Progress::wait(std::uint64_t mark)
{
    if (fence_) {
        if (fence_->GetCompletedValue() >= mark) return SUCCEEDED(device_->GetDeviceRemovedReason()) ? Answer::fine : Answer::lost;         // of a lost card all is done
        if (FAILED(fence_->SetEventOnCompletion(mark, event_))) return Answer::lost;
        while (WaitForSingleObject(event_, 1000) == WAIT_TIMEOUT)
            if (FAILED(device_->GetDeviceRemovedReason())) return Answer::lost;
        return SUCCEEDED(device_->GetDeviceRemovedReason()) ? Answer::fine : Answer::lost;
    }
    while (!asked_.empty() && asked_.front().first <= mark) {
        BOOL done = FALSE;
        const HRESULT r = context_->GetData(asked_.front().second.Get(), &done, sizeof done, 0);
        if (FAILED(r)) return Answer::lost;
        if (r == S_OK && done) asked_.pop_front();
        else Sleep(0);
    }
    return Answer::fine;
}

Answer Device::answer_of(HRESULT result, const char *what) const
{
    if (SUCCEEDED(result)) return Answer::fine;
    const HRESULT why = device->GetDeviceRemovedReason();
    core::log_error("{}: {}", what, result_text(FAILED(why) ? why : result));
    return FAILED(why) ? Answer::lost : Answer::failed;
}

void Device::wait_idle()
{
    progress.wait(progress.mark());
    tell_complaints();
}

void Device::tell_complaints()
{
    if (!complaints_) return;
    const UINT64 count = complaints_->GetNumStoredMessages();
    for (UINT64 i = 0; i < count; ++i) {
        SIZE_T size = 0;
        if (FAILED(complaints_->GetMessage(i, nullptr, &size))) continue;
        std::vector<D3D11_MESSAGE> room(size / sizeof(D3D11_MESSAGE) + 1);              // the text comes right after it
        D3D11_MESSAGE *const message = room.data();
        if (FAILED(complaints_->GetMessage(i, message, &size))) continue;
        if (message->Severity <= D3D11_MESSAGE_SEVERITY_ERROR) core::log_error("Direct3D 11: {}", message->pDescription);
        else if (message->Severity == D3D11_MESSAGE_SEVERITY_WARNING) core::log_warning("Direct3D 11: {}", message->pDescription);
    }
    complaints_->ClearStoredMessages();
}

core::Result<std::unique_ptr<Device>> Device::create(const CardSetup &setup)
{
    auto d = std::make_unique<Device>();
    if (const HRESULT r = CreateDXGIFactory1(IID_PPV_ARGS(&d->factory)); FAILED(r)) return core::Error{"there is no Direct3D 11 on this machine: " + result_text(r)};
    if (setup.window.system == core::WindowSystem::windows) d->window = static_cast<HWND>(setup.window.window);
    std::string why = "there is no card";
    const std::vector<Adapter> all = adapters_of(*d->factory.Get());
    for (const bool any : {false, true})                                    // a card of its own first
        for (const Adapter &a : all) {
            if (!called_like(a.info.name, setup.gpu)) {
                why = "no card is named like \"" + setup.gpu + "\"";
                continue;
            }
            if (!any && a.info.integrated && setup.gpu.empty()) continue;
            HRESULT r = make_device(a.handle.Get(), setup.checks ? D3D11_CREATE_DEVICE_DEBUG : 0u, &d->device, &d->context);
            if (FAILED(r) && setup.checks) {
                core::log_info("the system's own checks of Direct3D 11 are not installed");
                r = make_device(a.handle.Get(), 0, &d->device, &d->context);
            } else if (SUCCEEDED(r) && setup.checks) {
                d->device.As(&d->complaints_);
            }
            if (FAILED(r)) {
                why = a.info.name + " has no Direct3D 11: " + result_text(r);
                continue;
            }
            d->info = a.info;
            D3D11_FEATURE_DATA_D3D11_OPTIONS options{};
            if (SUCCEEDED(d->device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof options))) d->appends = options.MapNoOverwriteOnDynamicBufferSRV;
            D3D11_FEATURE_DATA_D3D11_OPTIONS2 more{};
            if (SUCCEEDED(d->device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2, &more, sizeof more))) d->info.integrated = more.UnifiedMemoryArchitecture;
            if (!d->progress.start(*d->device.Get(), *d->context.Get())) return core::Error{"no event to wait for the card with"};
            const D3D_FEATURE_LEVEL level = d->device->GetFeatureLevel();
            core::log_info("card: {}, Direct3D {}", d->info.name, level >= D3D_FEATURE_LEVEL_11_1 ? "11.1" : "11.0");
            return d;
        }
    return core::Error{why};
}

core::Result<std::vector<DeviceInfo>> find_devices()
{
    ComPtr<IDXGIFactory2> factory;
    if (const HRESULT r = CreateDXGIFactory1(IID_PPV_ARGS(&factory)); FAILED(r)) return core::Error{"there is no Direct3D 11 on this machine: " + result_text(r)};
    std::vector<DeviceInfo> out;
    for (const Adapter &a : adapters_of(*factory.Get())) {
        out.push_back(a.info);
        if (FAILED(make_device(a.handle.Get(), 0, nullptr, nullptr))) out.back().lacks = "Direct3D 11.0";
    }
    return out;
}

} // namespace render::d3d11
