// The NFS Editions of the BMW M5 and Z8, which the build A0.98 had and the released game has not: two cars after the disc's 64.
#pragma once
#include "game/alpha_cars.h"

namespace game {

inline constexpr u32 kDiscCars = 64, kCarBytes = 1376;              // CarTypeInfo

struct Edition {
    u32 type, base;                     // its number in the game's memory; the disc's car it is made from
    const char *name, *base_name;       // CarTypeName
    float torque[4];                    // the last four of the torque curve's nine, against the base's: the middle of the disc's other NFS Editions
    u32 full_name, short_name;          // the disc's texts, in every language
};
inline constexpr Edition kEditions[] = {
    {64, 19, "BMWM5HP", "BMWM5", {1.071f, 1.149f, 1.229f, 1.074f}, 41209, 41409},
    {65, 20, "BMWZ8HP", "BMWZ8", {1.071f, 1.149f, 1.229f, 1.074f}, 41210, 41410},
};

void add_editions();                                    // the game has just read the disc's cars
const Edition *edition_of_ride(u32 type, u32 paint);    // the one a ride of Fred's stands for, by the base car's number and the paint; or none
void edition_paint(u32 type, u32 paint);                // one of its paints, as the table of paints has them: the first is what it comes in
bool build_edition_ride(u32 ride, u32 type, u32 paint); // FrontendPlayerInfo::BuildRideInfo for one of them; false: another car

} // namespace game
