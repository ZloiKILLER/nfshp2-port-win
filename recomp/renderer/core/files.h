// Files by name under one folder. Names are relative, with '/', and found whatever the case of their letters.
#pragma once
#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/result.h"

namespace core {

using Bytes = std::vector<std::byte>;

// A file read piece by piece: music, speech, movies.
class FileReader {
public:
    virtual ~FileReader() = default;
    virtual std::size_t size() const = 0;
    virtual std::size_t read(std::size_t at, std::span<std::byte> into) = 0;        // how many bytes it read
};

class FileTree {
public:
    explicit FileTree(std::filesystem::path root);

    const std::filesystem::path &root() const { return root_; }
    bool has(std::string_view name) const;
    Result<Bytes> read(std::string_view name) const;
    std::unique_ptr<FileReader> open(std::string_view name) const;                  // null if there is none
    std::vector<std::string> list(std::string_view folder, std::string_view ending = {}) const;    // names under root, sorted

private:
    std::filesystem::path find(std::string_view name) const;                        // empty if there is none
    std::filesystem::path root_;
};

Result<Bytes> read_file(const std::filesystem::path &file);
// Through a file beside it, renamed at the end: a write that breaks off never leaves half a file under the name.
bool write_file(const std::filesystem::path &file, std::span<const std::byte> bytes);

} // namespace core
