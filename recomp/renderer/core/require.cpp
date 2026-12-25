#include "core/require.h"

#include <cstdlib>

#include "core/log.h"

namespace core {

void fail(std::string_view reason, std::source_location where)
{
    log_error("{} ({}:{})", reason, where.file_name(), where.line());
    std::abort();
}

} // namespace core
