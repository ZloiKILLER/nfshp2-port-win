// The card as Direct3D 11 has it. One thread draws: it alone uses `context`. Things are made with `device` on any thread.
#pragma once
#include "render/d3d11/system.h"

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <utility>

#include "render/card/card.h"

namespace render::d3d11 {

using Microsoft::WRL::ComPtr;

DXGI_FORMAT dxgi_format(Format format);
std::string result_text(HRESULT result);

// How far the card has come. On the drawing thread.
class Progress {
public:
    bool start(ID3D11Device &device, ID3D11DeviceContext &context);
    ~Progress();
    std::uint64_t mark();               // after everything told so far; hands it over to the card
    Answer wait(std::uint64_t mark);

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11DeviceContext4> signals_;              // Windows 10 from 2017 on
    ComPtr<ID3D11Fence> fence_;
    HANDLE event_ = nullptr;
    std::deque<std::pair<std::uint64_t, ComPtr<ID3D11Query>>> asked_;       // else: asked again and again
    std::uint64_t last_ = 0;
};

struct Device {
    static core::Result<std::unique_ptr<Device>> create(const CardSetup &setup);

    ComPtr<IDXGIFactory2> factory;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    Progress progress;
    HWND window = nullptr;              // null: there is none
    DeviceInfo info;
    bool appends = false;               // a buffer that shaders read may be written further while the card reads what is before

    Answer answer_of(HRESULT result, const char *what) const;               // says in the log what went wrong
    Answer still_there(const char *what) const { return answer_of(device->GetDeviceRemovedReason(), what); }
    void wait_idle();
    void tell_complaints();             // of the system's own checks

private:
    ComPtr<ID3D11InfoQueue> complaints_;
};

} // namespace render::d3d11
