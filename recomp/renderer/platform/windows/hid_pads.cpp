#include "platform/windows/hid_pads.h"

#include <hidsdi.h>

#include <algorithm>
#include <cwchar>
#include <string>

#include "core/log.h"

#pragma comment(lib, "hid")

namespace platform {
namespace {

constexpr USAGE kDesktopPage = 1, kButtonPage = 9;
constexpr USAGE kX = 0x30, kHat = 0x39;

} // namespace

struct HidPads::Device {
    HANDLE handle = nullptr;
    PadKind kind = PadKind::unknown;
    std::vector<std::byte> description;                 // the system's, of the pad's reports
    std::vector<HIDP_VALUE_CAPS> values;                // its axes and its hat
    ULONG button_limit = 0;
    GamepadState state;

    PHIDP_PREPARSED_DATA prepared() { return reinterpret_cast<PHIDP_PREPARSED_DATA>(description.data()); }
    PadReport read(std::span<std::uint8_t> report);
};

namespace {

// Some pads say their greatest value as a negative number, having meant it without a sign.
std::uint32_t mask_of(USHORT bits) { return bits >= 32 ? 0xffffffffu : (1u << bits) - 1u; }

float part_of_range(ULONG value, const HIDP_VALUE_CAPS &caps)
{
    LONG low = caps.LogicalMin, high = caps.LogicalMax;
    std::int64_t v = value;
    if (high <= low) {
        low = 0;
        high = static_cast<LONG>(mask_of(static_cast<USHORT>(std::min<int>(caps.BitSize, 31))));
    } else if (low < 0 && caps.BitSize < 32 && (value >> (caps.BitSize - 1) & 1u) != 0) {
        v = static_cast<std::int64_t>(value) - (std::int64_t{1} << caps.BitSize);
    }
    const double part = static_cast<double>(v - low) / (static_cast<double>(high) - low);
    return static_cast<float>(std::clamp(part, 0.0, 1.0));
}

int hat_of(ULONG value, const HIDP_VALUE_CAPS &caps)
{
    const LONG v = static_cast<LONG>(value) - caps.LogicalMin, places = caps.LogicalMax - caps.LogicalMin + 1;
    if (v < 0 || v >= places) return -1;
    return places == 4 ? static_cast<int>(v) * 2 : places == 8 ? static_cast<int>(v) : -1;
}

} // namespace

PadReport HidPads::Device::read(std::span<std::uint8_t> report)
{
    PadReport r;
    std::array<USAGE, 64> pressed{};
    ULONG count = std::min<ULONG>(button_limit, static_cast<ULONG>(pressed.size()));
    const PCHAR bytes = reinterpret_cast<PCHAR>(report.data());
    const ULONG size = static_cast<ULONG>(report.size());
    if (count > 0 && HidP_GetUsages(HidP_Input, kButtonPage, 0, pressed.data(), &count, prepared(), bytes, size) == HIDP_STATUS_SUCCESS)
        for (ULONG i = 0; i < count; ++i)
            if (pressed[i] >= 1 && pressed[i] <= r.buttons.size()) r.buttons.set(pressed[i] - 1u);
    for (const HIDP_VALUE_CAPS &caps : values) {
        const USAGE usage = caps.NotRange.Usage;
        ULONG value = 0;
        if (HidP_GetUsageValue(HidP_Input, kDesktopPage, 0, usage, &value, prepared(), bytes, size) != HIDP_STATUS_SUCCESS) continue;
        if (usage == kHat) r.hat = hat_of(value, caps);
        else r.axes[static_cast<std::size_t>(usage - kX)] = part_of_range(value, caps);
    }
    return r;
}

HidPads::HidPads() = default;
HidPads::~HidPads() = default;

HidPads::Device *HidPads::find(HANDLE device) const
{
    for (const auto &d : devices_)
        if (d->handle == device) return d.get();
    return nullptr;
}
bool HidPads::knows(HANDLE device) const { return find(device) != nullptr; }

void HidPads::came(HANDLE handle, int id)
{
    if (find(handle)) return;
    UINT size = 0;
    GetRawInputDeviceInfoW(handle, RIDI_DEVICENAME, nullptr, &size);
    std::wstring path(size, L'\0');
    if (size == 0 || GetRawInputDeviceInfoW(handle, RIDI_DEVICENAME, path.data(), &size) == static_cast<UINT>(-1)) return;
    if (path.find(L"IG_") != std::wstring::npos) return;                // XInput has it

    RID_DEVICE_INFO info{};
    info.cbSize = size = sizeof info;
    if (GetRawInputDeviceInfoW(handle, RIDI_DEVICEINFO, &info, &size) == static_cast<UINT>(-1) || info.dwType != RIM_TYPEHID) return;

    auto device = std::make_unique<Device>();
    device->handle = handle;
    size = 0;
    GetRawInputDeviceInfoW(handle, RIDI_PREPARSEDDATA, nullptr, &size);
    device->description.resize(size);
    if (size == 0 || GetRawInputDeviceInfoW(handle, RIDI_PREPARSEDDATA, device->description.data(), &size) == static_cast<UINT>(-1)) return;
    HIDP_CAPS caps{};
    if (HidP_GetCaps(device->prepared(), &caps) != HIDP_STATUS_SUCCESS) return;
    device->button_limit = HidP_MaxUsageListLength(HidP_Input, kButtonPage, device->prepared());
    std::vector<HIDP_VALUE_CAPS> all(caps.NumberInputValueCaps);
    USHORT count = caps.NumberInputValueCaps;
    if (count > 0 && HidP_GetValueCaps(HidP_Input, all.data(), &count, device->prepared()) == HIDP_STATUS_SUCCESS) {
        all.resize(count);
        for (HIDP_VALUE_CAPS &v : all) {
            if (v.IsRange) v.NotRange.Usage = v.Range.UsageMin;         // sticks are told one by one; a range has no other use here
            const bool axis = v.NotRange.Usage >= kX && v.NotRange.Usage < kX + kPadAxisCount;
            if (v.UsagePage == kDesktopPage && (axis || v.NotRange.Usage == kHat)) device->values.push_back(v);
        }
    }

    const PadMake make = pad_make(static_cast<int>(info.hid.dwVendorId), static_cast<int>(info.hid.dwProductId));
    device->kind = device->state.kind = make.kind;
    device->state.id = id;
    device->state.name = make.name;
    core::log_info("gamepad {}: {} (HID {:04x}:{:04x})", id, make.name, info.hid.dwVendorId, info.hid.dwProductId);
    devices_.push_back(std::move(device));
}

void HidPads::went(HANDLE handle)
{
    std::erase_if(devices_, [&](const std::unique_ptr<Device> &d) {
        if (d->handle != handle) return false;
        core::log_info("gamepad {} is gone", d->state.id);
        return true;
    });
}

void HidPads::report(HANDLE handle, std::span<const std::uint8_t> reports, std::size_t report_size)
{
    Device *device = find(handle);
    if (!device || report_size == 0) return;
    std::vector<std::uint8_t> one(report_size);
    for (std::size_t at = 0; at + report_size <= reports.size(); at += report_size) {
        std::copy_n(reports.begin() + static_cast<std::ptrdiff_t>(at), report_size, one.begin());
        const auto before = device->state.down;
        std::optional<PadReport> r;
        if (device->kind == PadKind::playstation) r = read_long_sony_report(one);
        lay_out_pad(r ? *r : device->read(one), device->kind, device->state);
        device->state.pressed |= device->state.down & ~before;
    }
}

void HidPads::add_states(std::vector<GamepadState> &pads)
{
    for (const auto &d : devices_) {
        pads.push_back(d->state);
        d->state.pressed.reset();
    }
}

void HidPads::let_go()
{
    for (const auto &d : devices_) {
        GamepadState &s = d->state;
        s.down.reset();
        s.pressed.reset();
        s.left_x = s.left_y = s.right_x = s.right_y = s.left_trigger = s.right_trigger = 0;
    }
}

} // namespace platform
