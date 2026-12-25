// Only in the check build: every `new` above core::kBigBlock bytes must have an owner (core/big_block.h).
#include <cstdlib>
#include <format>
#include <malloc.h>
#include <new>

#include "core/big_block.h"
#include "core/require.h"

namespace {

void watch(std::size_t size)
{
    if (size >= core::kBigBlock && !core::BigBlockOwner::present()) core::fail(std::format("a block of {} MB without an owner", size >> 20));
}

} // namespace

void *operator new(std::size_t size)
{
    watch(size);
    if (void *block = std::malloc(size ? size : 1)) return block;
    throw std::bad_alloc();
}
void operator delete(void *block) noexcept { std::free(block); }
void operator delete(void *block, std::size_t) noexcept { std::free(block); }

void *operator new(std::size_t size, std::align_val_t align)
{
    watch(size);
    if (void *block = _aligned_malloc(size ? size : 1, static_cast<std::size_t>(align))) return block;
    throw std::bad_alloc();
}
void operator delete(void *block, std::align_val_t) noexcept { _aligned_free(block); }
void operator delete(void *block, std::size_t, std::align_val_t) noexcept { _aligned_free(block); }
