// One loading: whoever reads the disc's files needs one. When it ends, nothing of the files is left in memory: the importers keep file
// blocks only in it. After a loading the program may touch import/ only through the streams of sounds.h and movies.h.
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/files.h"
#include "core/jobs.h"
#include "core/result.h"

namespace disc {

class Loading {
public:
    // `data`: the game's data folder. Pictures of data/replace, or of another folder if one is named, take the place of the disc's.
    Loading(const core::FileTree &data, core::JobPool &jobs, std::filesystem::path replacements = {});
    ~Loading();
    Loading(const Loading &) = delete;
    Loading &operator=(const Loading &) = delete;

    const core::FileTree &data() const { return data_; }
    core::JobPool &jobs() { return jobs_; }

    // A whole file, unpacked if it is a packed one, read once however many ask for it. The block lives as long as someone holds it or the
    // loading runs. Any thread.
    core::Result<std::shared_ptr<const core::Bytes>> file(std::string_view name);
    void drop(std::string_view name);                   // no longer needed before the loading ends

    // The file name.png in the folder of replacements or any folder in it, letters of any case; empty: there is none. Any thread.
    std::filesystem::path replacement(std::string_view name);

    // What of the files could not be used as they say, in words for the log: something else is shown instead of it. Any thread.
    void tell(std::string trouble);
    std::vector<std::string> troubles() const;

    static int running();                               // how many there are now

private:
    const core::FileTree &data_;
    core::JobPool &jobs_;
    mutable std::mutex lock_;
    std::unordered_map<std::string, std::shared_ptr<const core::Bytes>> files_;
    std::vector<std::string> troubles_;
    std::filesystem::path replacements_in_;
    std::once_flag looked_;
    std::unordered_map<std::string, std::filesystem::path> replacements_;                  // by name in small letters
};

} // namespace disc
