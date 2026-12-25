#include "import/car/car_list.h"

#include <algorithm>

#include "import/common/chunks.h"

namespace disc {
namespace {

constexpr std::uint32_t kCars = 0x34600, kSkins = 0x34601;
constexpr std::size_t kCarBytes = 1376, kSkinBytes = 64, kWheelBytes = 32, kNameLength = 32;

CarRecord read_car(Record r, int number)
{
    CarRecord car;
    car.number = number;
    car.name = r.text(0, kNameLength);
    car.models = r.text(32, kNameLength);
    car.has_dashboard = !r.text(128, 64).empty();
    car.maker = r.text(192, 16);
    car.headlight_position = r.vec3(208);
    car.headlight_fov = r.f32(224);
    car.open_top = r.s8(231) != 0;
    car.driver_offset = r.vec3(240);
    car.steering_wheel_offset = r.vec3(256);
    car.center_of_gravity = r.vec3(272);
    for (std::size_t w = 0; w < car.wheels.size(); ++w) {
        const std::size_t at = 288 + w * kWheelBytes;
        car.wheels[w] = {r.vec3(at), r.f32(at + 12), r.f32(at + 16), r.f32(at + 24)};
    }
    car.size = r.vec3(484);
    const int use = r.s32(1336);
    car.use = use == 1 ? world::CarUse::cop : use == 2 ? world::CarUse::traffic : world::CarUse::racing;
    car.default_skin = r.s8(1364);
    return car;
}

} // namespace

core::Result<CarList> read_car_list(std::span<const std::byte> file)
{
    CarList list;
    const bool good = each_chunk(file, [&](const Chunk &chunk) {
        if (chunk.id == kCars) {
            const auto bytes = chunk.aligned(16);
            for (std::size_t i = 0; (i + 1) * kCarBytes <= bytes.size(); ++i)
                list.cars.push_back(read_car(Record(bytes.subspan(i * kCarBytes, kCarBytes)), static_cast<int>(i)));
        }
        if (chunk.id == kSkins)
            for (std::size_t i = 0; (i + 1) * kSkinBytes <= chunk.body.size(); ++i) {
                Record r(chunk.body.subspan(i * kSkinBytes, kSkinBytes));
                list.skins.push_back({r.s32(0), r.s32(4), r.text(8, kNameLength), r.hash(44)});
            }
    });
    if (!good || list.cars.empty() || list.skins.empty()) return core::Error{"the list of cars cannot be read"};
    return list;
}

const CarRecord *find_car(const CarList &list, std::string_view name)
{
    for (auto text : {&CarRecord::name, &CarRecord::models}) {
        const auto at = std::find_if(list.cars.begin(), list.cars.end(), [&](const CarRecord &c) { return c.*text == name; });
        if (at != list.cars.end()) return &*at;
    }
    return nullptr;
}

} // namespace disc
