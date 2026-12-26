#include "import/loading.h"

#include <algorithm>
#include <atomic>

#include "import/common/packed_file.h"

namespace disc {
namespace {

namespace fs = std::filesystem;

std::atomic<int> g_running = 0;

std::string small_letters(std::string_view text)
{
    std::string out(text);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

std::unordered_map<std::string, fs::path> pictures_in(const fs::path &folder)
{
    std::unordered_map<std::string, fs::path> found;
    std::error_code error;
    for (fs::recursive_directory_iterator at(folder, fs::directory_options::skip_permission_denied, error), end; !error && at != end; at.increment(error)) {
        std::error_code unknown;
        if (!at->is_regular_file(unknown)) continue;
        std::string name;
        for (const char8_t c : at->path().filename().u8string()) name += static_cast<char>(c);
        name = small_letters(name);
        if (name.ends_with(".png")) found.emplace(name.substr(0, name.size() - 4), at->path());
    }
    return found;
}

// NAME.BUN, or NAME.LZC where the game was installed by version 0.12 or before: those kept the disc's packed files as they are. What a file
// is tells its mark, not its name, as in the game.
core::Result<core::Bytes> read_unpacked(const core::FileTree &data, std::string_view name)
{
    std::string file(name);
    if (const std::string packed = file.substr(0, file.rfind('.')) + ".LZC"; !data.has(name) && data.has(packed)) file = packed;
    core::Result<core::Bytes> bytes = data.read(file);
    if (!bytes || !is_packed(*bytes)) return bytes;
    core::Result<core::Bytes> plain = unpack_file(*bytes);
    if (!plain) return core::Error{file + ": " + plain.error()};
    return plain;
}

} // namespace

Loading::Loading(const core::FileTree &data, core::JobPool &jobs, fs::path replacements)
    : data_(data), jobs_(jobs), replacements_in_(replacements.empty() ? data.root() / "replace" : std::move(replacements))
{
    ++g_running;
}

Loading::~Loading() { --g_running; }
int Loading::running() { return g_running; }

core::Result<std::shared_ptr<const core::Bytes>> Loading::file(std::string_view name)
{
    {
        std::lock_guard hold(lock_);
        const auto found = files_.find(std::string(name));
        if (found != files_.end()) return found->second;
    }
    core::Result<core::Bytes> bytes = read_unpacked(data_, name);
    if (!bytes) return core::Error{bytes.error()};
    auto block = std::make_shared<const core::Bytes>(std::move(*bytes));
    std::lock_guard hold(lock_);
    return files_.emplace(std::string(name), std::move(block)).first->second;
}

fs::path Loading::replacement(std::string_view name)
{
    std::call_once(looked_, [&] { replacements_ = pictures_in(replacements_in_); });
    const auto at = replacements_.find(small_letters(name));
    return at == replacements_.end() ? fs::path{} : at->second;
}

void Loading::tell(std::string trouble)
{
    std::lock_guard hold(lock_);
    if (std::find(troubles_.begin(), troubles_.end(), trouble) == troubles_.end()) troubles_.push_back(std::move(trouble));
}

std::vector<std::string> Loading::troubles() const
{
    std::lock_guard hold(lock_);
    return troubles_;
}

void Loading::drop(std::string_view name)
{
    std::lock_guard hold(lock_);
    files_.erase(std::string(name));
}

} // namespace disc
