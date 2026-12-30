#include "import/common/light_source.h"

#include <string>
#include <utility>

namespace disc {
namespace {

using enum world::LightSource;

// Not by how light a picture is: a white wall is no lamp.
constexpr std::pair<std::string_view, world::LightSource> kSources[] = {
    {"SUNCENTER", sun},
    {"HEADLIGHTFLAREINNER", glare}, {"HEADLIGHTFLAREOUTER", glare},
    {"FIREA_CS", fire}, {"XE_EXPLOSIONA", fire},
    {"XE_SPARKSA", spark},
};
constexpr std::string_view kLampsOn[] = {"_HEADLIGHT_ON", "_BRAKELIGHT_ON"};           // after the car's name

} // namespace

world::LightSource light_source_of(std::string_view name, core::NameHash hash)
{
    for (const auto &[source, light] : kSources)
        if (name == source) return light;
    for (const std::string_view lamp : kLampsOn) {
        const std::size_t at = name.rfind(lamp.substr(0, lamp.find('L')));              // its "LIGHT_ON" may be cut short
        if (at == std::string_view::npos) continue;
        const std::string whole = std::string(name.substr(0, at)).append(lamp);
        if (name == whole || core::name_hash(whole) == hash) return car_lamp;
    }
    return none;
}

} // namespace disc
