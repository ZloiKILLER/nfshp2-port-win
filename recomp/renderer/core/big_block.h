// Who owns the big pieces of memory. A block of kBigBlock bytes or more is made while a BigBlockOwner is alive on its thread; the check
// build stops at one without an owner. The owners are this list and no other: each is a block that is filled, used and let go of. So no arena
// can come back under a name nobody looked at.
#pragma once
#include <cstddef>

namespace core {

inline constexpr std::size_t kBigBlock = std::size_t{16} << 20;

enum class BigBlock {
    picture_packed,                     // into a file
    picture_unpacked,                   // of the disc, or one put in its place
    picture_levels,                     // its smaller levels
    picture_read_back,                  // from the card
    depth_read_back,
    triangles,                          // of one library, on their way to the card
};

class BigBlockOwner {
public:
    explicit BigBlockOwner(BigBlock what);
    ~BigBlockOwner();
    BigBlockOwner(const BigBlockOwner &) = delete;
    BigBlockOwner &operator=(const BigBlockOwner &) = delete;
    static bool present();                              // on this thread

private:
    bool before_;
};

} // namespace core
