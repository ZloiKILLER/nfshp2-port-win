// Takes every free address below 4 GB, for nobody, before the program's first line. A pointer that was cut to 32 bits on its way, or an
// offset used as an address, then stops the program at once instead of working by luck.
#include "platform/check_build/take_low_memory.h"

#include <corecrt_startup.h>

#include <bit>
#include <cstdint>

#include "platform/windows/system.h"

namespace platform {
namespace {

constinit LowMemory g_low;

constexpr std::uintptr_t kEnd = std::uintptr_t{1} << 32;
constexpr std::uintptr_t kGrain = 0x10000;              // addresses are given out in steps of 64 KB

int __cdecl take()
{
    MEMORY_BASIC_INFORMATION info{};
    std::uintptr_t at = 0;
    while (at < kEnd && VirtualQuery(std::bit_cast<const void *>(at), &info, sizeof info) == sizeof info) {
        const std::uintptr_t begin = std::bit_cast<std::uintptr_t>(info.BaseAddress), next = begin + info.RegionSize;
        const std::uintptr_t end = next < kEnd ? next : kEnd;
        if (info.State != MEM_FREE) {
            g_low.in_use_before += end - begin;
        } else {
            const std::uintptr_t first = begin < kGrain ? kGrain : (begin + kGrain - 1) / kGrain * kGrain;
            if (first < end && VirtualAlloc(std::bit_cast<void *>(first), end - first, MEM_RESERVE, PAGE_NOACCESS)) g_low.taken += end - first;
        }
        at = next;
    }
    MEM_ADDRESS_REQUIREMENTS low{};
    low.HighestEndingAddress = std::bit_cast<void *>(kEnd - 1);
    MEM_EXTENDED_PARAMETER parameter{};
    parameter.Type = MemExtendedParameterAddressRequirements;
    parameter.Pointer = &low;
    const HMODULE base = GetModuleHandleW(L"kernelbase.dll");
    const auto allocate = base ? std::bit_cast<decltype(&VirtualAlloc2)>(GetProcAddress(base, "VirtualAlloc2")) : nullptr;
    void *block = allocate ? allocate(nullptr, nullptr, kGrain, MEM_RESERVE, PAGE_NOACCESS, &parameter, 1) : nullptr;
    g_low.nothing_left = allocate && !block;
    if (block) VirtualFree(block, 0, MEM_RELEASE);
    return 0;
}

} // namespace

const LowMemory &low_memory() { return g_low; }

} // namespace platform

// The C runtime calls the functions of .CRT$XI* before any constructor of the program.
#pragma section(".CRT$XIU", long, read)
extern "C" __declspec(allocate(".CRT$XIU")) const _PIFV speed2_take_low_memory = platform::take;
#pragma comment(linker, "/include:speed2_take_low_memory")
