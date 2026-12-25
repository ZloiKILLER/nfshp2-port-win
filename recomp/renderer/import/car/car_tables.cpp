#include "import/car/car_tables.h"

#include "import/common/seen_pixels.h"

namespace disc {
namespace {

constexpr CarTexts kTexts[] = {         // car, its figures, full name, short name
    {0, 2, 41100, 41300},
    {2, 3, 41101, 41301},
    {4, 4, 41102, 41302},
    {5, 6, 41103, 41303},
    {7, 7, 41104, 41304},
    {9, 8, 41105, 41305},
    {11, 9, 41106, 41306},
    {13, 10, 41107, 41307},
    {15, 11, 41108, 41308},
    {17, 12, 41109, 41309},
    {19, 13, 41110, 41310},
    {20, 14, 41111, 41311},
    {21, 15, 41112, 41312},
    {23, 16, 41113, 41313},
    {27, 17, 41114, 41314},
    {29, 18, 41115, 41315},
    {31, 19, 41116, 41316},
    {32, 20, 41117, 41317},
    {33, 21, 41118, 41318},
    {34, 22, 41119, 41319},
    {35, 23, 41120, 41320},
    {37, 24, 41121, 41321},
    {39, 25, 41122, 41322},
    {41, 26, 41123, 41323},
    {43, 27, 41124, 41324},
    {45, 28, 41125, 41325},
    {47, 29, 41126, 41326},
    {25, 41, 41127, 41327},
    {1, 2, 41200, 41400},
    {3, 3, 41201, 41401},
    {6, 6, 41202, 41402},
    {8, 7, 41203, 41403},
    {10, 8, 41204, 41404},
    {12, 9, 41205, 41405},
    {14, 10, 41206, 41406},
    {16, 11, 41207, 41407},
    {18, 12, 41208, 41408},
    {24, 16, 41212, 41412},
    {28, 17, 41213, 41413},
    {30, 18, 41214, 41414},
    {36, 23, 41215, 41415},
    {38, 24, 41216, 41416},
    {40, 25, 41217, 41417},
    {42, 26, 41218, 41418},
    {44, 27, 41219, 41419},
    {46, 28, 41220, 41420},
    {48, 29, 41221, 41421},
    {26, 41, 41222, 41422},
    {22, 42, 41211, 41411},
};

constexpr core::Vec3 kDirections[] = {
    {1.0f, 0.0f, 0.0f},
    {-1.0f, 0.0f, 0.0f},
    {0.0f, 1.0f, 0.0f},
    {0.0f, -1.0f, 0.0f},
    {1.0f, 0.0f, 0.0f},
    {0.0f, 1.0f, 0.0f},
};

constexpr Breakable kBreakables[] = {
    {"SIDE_MIRROR_LEFT", {0.25f, 0.5f, 0.75f}, false},
    {"SIDE_MIRROR_RIGHT", {0.25f, 0.5f, 0.75f}, false},
    {"LICENSE_PLATE_FRONT", {0.25f, 0.5f, 0.75f}, false},
    {"LICENSE_PLATE_REAR", {0.25f, 0.5f, 0.75f}, false},
    {"HEADLIGHT_LEFT", {0.25f, 0.35f, 0.5f}, false},
    {"HEADLIGHT_RIGHT", {0.25f, 0.35f, 0.5f}, false},
    {"BRAKELIGHT_LEFT", {0.25f, 0.45f, 0.65f}, false},
    {"BRAKELIGHT_RIGHT", {0.25f, 0.45f, 0.65f}, false},
    {"WINDOW_FRONT", {0.25f, 0.5f, 0.75f}, true},
    {"WINDOW_REAR", {0.25f, 0.5f, 0.75f}, true},
    {"WINDOW_LEFT_FRONT", {0.25f, 0.5f, 0.75f}, true},
    {"WINDOW_LEFT_REAR", {0.25f, 0.5f, 0.75f}, true},
    {"WINDOW_RIGHT_FRONT", {0.25f, 0.5f, 0.75f}, true},
    {"WINDOW_RIGHT_REAR", {0.25f, 0.5f, 0.75f}, true},
    {"RADIATOR", {0.7f, 0.85f, 0.95f}, false},
};

constexpr DriverMove kDriverMoves[] = {
    {"steering", "DRIVER_ANIM01", 15, 30, 0, 0, false, false},
    {"idle", "DRIVER_ANIM01", 231, 30, 0, 0, false, true},
    {"driving_backwards", "DRIVER_ANIM01", 61, 30, 75, 1, true, false},
    {"looking_back_left", "DRIVER_ANIM01", 111, 20, 121, 1, true, true},
    {"looking_back_right", "DRIVER_ANIM01", 91, 20, 101, 1, true, true},
    {"hit", "DRIVER_ANIM01", 211, 20, 0, 2, true, false},
    {"hit_front", "DRIVER_ANIM01", 131, 20, 0, 3, true, false},
    {"hit_right", "DRIVER_ANIM01", 151, 20, 0, 3, true, false},
    {"hit_left", "DRIVER_ANIM01", 171, 20, 0, 3, true, false},
    {"hit_back", "DRIVER_ANIM01", 191, 20, 0, 3, true, false},
    {"gear_change", "DRIVER_SHIFT01", 1, 30, 0, 1, true, false},
};

constexpr int kWholeWindows[] = {19, 20, 31};
constexpr float kSizes[] = {seen_size_of_pixels(120), seen_size_of_pixels(45), seen_size_of_pixels(20)};

} // namespace

std::span<const CarTexts> car_texts() { return kTexts; }
std::span<const core::Vec3> light_directions() { return kDirections; }
std::span<const Breakable> breakables() { return kBreakables; }
std::span<const int> cars_with_unbreakable_windows() { return kWholeWindows; }
std::span<const DriverMove> driver_moves() { return kDriverMoves; }
std::span<const float> body_sizes() { return kSizes; }

} // namespace disc
