// Where there is no Windows. Its library of sources leaves this file out where there is: CMakeLists.txt.
#include "render/card/card.h"

namespace render::d3d11 {

core::Result<std::unique_ptr<Card>> make_card(const CardSetup &) { return core::Error{"Direct3D 11 is a part of Windows"}; }
core::Result<std::vector<DeviceInfo>> find_devices() { return core::Error{"Direct3D 11 is a part of Windows"}; }

} // namespace render::d3d11
