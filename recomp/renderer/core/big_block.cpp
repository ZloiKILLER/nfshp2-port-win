#include "core/big_block.h"

namespace core {
namespace {
thread_local bool g_present = false;
}

BigBlockOwner::BigBlockOwner(BigBlock) : before_(g_present) { g_present = true; }
BigBlockOwner::~BigBlockOwner() { g_present = before_; }
bool BigBlockOwner::present() { return g_present; }

} // namespace core
