#include "core/files.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <system_error>

namespace core {
namespace fs = std::filesystem;
namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool same_letters(std::string_view a, std::string_view b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower(x) == lower(y); });
}

struct Closer {
    void operator()(std::FILE *f) const { std::fclose(f); }
};
using File = std::unique_ptr<std::FILE, Closer>;

File open_file(const fs::path &file, bool write)
{
#ifdef _WIN32
    std::FILE *f = nullptr;
    _wfopen_s(&f, file.c_str(), write ? L"wb" : L"rb");
    return File(f);
#else
    return File(std::fopen(file.c_str(), write ? "wb" : "rb"));
#endif
}

bool seek(std::FILE *f, std::size_t at)
{
#ifdef _WIN32
    return _fseeki64(f, static_cast<std::int64_t>(at), SEEK_SET) == 0;
#else
    return fseeko(f, static_cast<off_t>(at), SEEK_SET) == 0;
#endif
}

class DiskReader final : public FileReader {
public:
    DiskReader(File file, std::size_t size) : file_(std::move(file)), size_(size) {}
    std::size_t size() const override { return size_; }
    std::size_t read(std::size_t at, std::span<std::byte> into) override
    {
        if (at >= size_ || !seek(file_.get(), at)) return 0;
        return std::fread(into.data(), 1, into.size(), file_.get());
    }

private:
    File file_;
    std::size_t size_;
};

} // namespace

FileTree::FileTree(fs::path root) : root_(std::move(root)) {}

fs::path FileTree::find(std::string_view name) const
{
    std::error_code ec;
    fs::path direct = root_ / fs::path(name);
    if (fs::is_regular_file(direct, ec)) return direct;
    // letter by letter of another case: each folder on the way is looked through
    fs::path at = root_;
    while (!name.empty()) {
        const std::size_t cut = name.find('/');
        const std::string_view part = name.substr(0, cut);
        name = cut == std::string_view::npos ? std::string_view{} : name.substr(cut + 1);
        if (part.empty() || part == ".") continue;
        if (part == "..") return {};
        fs::path next;
        for (const fs::directory_entry &e : fs::directory_iterator(at, ec))
            if (same_letters(e.path().filename().string(), part)) {
                next = e.path();
                break;
            }
        if (next.empty()) return {};
        at = next;
    }
    return fs::is_regular_file(at, ec) ? at : fs::path{};
}

bool FileTree::has(std::string_view name) const { return !find(name).empty(); }

Result<Bytes> FileTree::read(std::string_view name) const
{
    const fs::path file = find(name);
    if (file.empty()) return Error{"no file " + std::string(name)};
    return read_file(file);
}

std::unique_ptr<FileReader> FileTree::open(std::string_view name) const
{
    const fs::path path = find(name);
    if (path.empty()) return nullptr;
    std::error_code ec;
    const std::uintmax_t size = fs::file_size(path, ec);
    File file = open_file(path, false);
    if (ec || !file) return nullptr;
    return std::make_unique<DiskReader>(std::move(file), static_cast<std::size_t>(size));
}

std::vector<std::string> FileTree::list(std::string_view folder, std::string_view ending) const
{
    std::vector<std::string> names;
    std::error_code ec;
    const fs::path at = root_ / fs::path(folder);
    for (const fs::directory_entry &e : fs::recursive_directory_iterator(at, ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::string name = fs::relative(e.path(), root_, ec).generic_string();
        if (name.size() < ending.size() || !same_letters(std::string_view(name).substr(name.size() - ending.size()), ending)) continue;
        names.push_back(std::move(name));
    }
    std::sort(names.begin(), names.end());
    return names;
}

Result<Bytes> read_file(const fs::path &path)
{
    std::error_code ec;
    const std::uintmax_t size = fs::file_size(path, ec);
    File file = open_file(path, false);
    if (ec || !file) return Error{"cannot open " + path.string()};
    Bytes bytes(static_cast<std::size_t>(size));
    if (std::fread(bytes.data(), 1, bytes.size(), file.get()) != bytes.size()) return Error{"cannot read " + path.string()};
    return bytes;
}

bool write_file(const fs::path &path, std::span<const std::byte> bytes)
{
    fs::path beside = path;
    beside += ".new";
    {
        File file = open_file(beside, true);
        if (!file || std::fwrite(bytes.data(), 1, bytes.size(), file.get()) != bytes.size()) return false;
        if (std::fflush(file.get()) != 0) return false;
    }
    std::error_code ec;
    fs::rename(beside, path, ec);
    if (!ec) return true;
    std::error_code ignored;
    fs::remove(beside, ignored);
    return false;
}

} // namespace core
