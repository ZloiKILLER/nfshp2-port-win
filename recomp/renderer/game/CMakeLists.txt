# The game: the recompiled program and its Windows side (recomp/runtime), this folder, which joins them to the renderer, and the libraries of
# this project. The playable build is recompwin/speed.exe, next to data/, hp2.ini and saves/.
set(PROJECT "${CMAKE_CURRENT_SOURCE_DIR}/../../..")
cmake_path(NORMAL_PATH PROJECT)
set(RUNTIME "${PROJECT}/recomp/runtime")
set(GAME_CODE "${PROJECT}/work/recomp/gen_nr2")         # tools/recomp/gen.py --hooks recomp/renderer/game/hooks.txt --out work/recomp/gen_nr2
set(SOUND_CODE "${PROJECT}/work/recomp/gen")            # iop_stream_*.cpp: the sound's program (tools/recomp/gen_iop.py)
if(NOT EXISTS "${GAME_CODE}/funcs.h" OR NOT EXISTS "${SOUND_CODE}/iop_gen_table.h")
    message(WARNING "The game's code is not made yet: tools/recomp/gen.py and gen_iop.py (README.md of this folder). speed.exe cannot be built without it.")
endif()

# gamepads: SDL3 inside the exe, nothing of it but the gamepads
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
foreach(part TEST_LIBRARY TESTS EXAMPLES INSTALL AUDIO VIDEO RENDER GPU CAMERA DIALOG TRAY POWER SENSOR)
    set(SDL_${part} OFF CACHE BOOL "" FORCE)
endforeach()
# its source: the unpacked one of the working tree, else third_party/SDL3-3.4.18.tar.gz unpacked into the build folder
set(SDL3_SOURCE "${PROJECT}/work/ref/sdl3/SDL3-3.4.18")
if(NOT EXISTS "${SDL3_SOURCE}/CMakeLists.txt")
    set(SDL3_SOURCE "${CMAKE_BINARY_DIR}/sdl3-src/SDL3-3.4.18")
    if(NOT EXISTS "${SDL3_SOURCE}/CMakeLists.txt")
        file(ARCHIVE_EXTRACT INPUT "${PROJECT}/third_party/SDL3-3.4.18.tar.gz" DESTINATION "${CMAKE_BINARY_DIR}/sdl3-src")
    endif()
endif()
add_subdirectory("${SDL3_SOURCE}" "${CMAKE_CURRENT_BINARY_DIR}/sdl3" EXCLUDE_FROM_ALL)
# DirectInput's gamepads as well (older ones, arcade sticks). SDL looks for DirectX only with its sound or its window, which are off here,
# and left that part out: it is told by hand. dinput8 is linked below.
if(WIN32)
    target_compile_definitions(SDL3-static PRIVATE HAVE_DINPUT_H=1 SDL_JOYSTICK_DINPUT=1)
endif()

# ---- the game and what is round it ----
file(GLOB game_code CONFIGURE_DEPENDS "${GAME_CODE}/*.cpp")
file(GLOB sound_code CONFIGURE_DEPENDS "${SOUND_CODE}/iop_stream_*.cpp")
set(runtime_sources
    ps2 mem_block pcmenu pcsettings pclang install pcplatform pcactions pad hle_iop dma vif phase cores hot_math native_phys native_mem memwatch
    native_movie native_movie_hd native_tex gs_regs pcconfig pcfov traffic challenge_modes lap_count jukebox enginepitch policelog profile iop_cpu iop_kernel iop_libsd libsd sound_driver spu2 audio_wasapi disc host setup
    pcwheel wheel_win window debugcam photomode lan_race lan_results lan_marks lan_bots lan_cop lan_police lan_rules lan_cars lan_choice lan_menu lan_hub lan_client lan_finder lan_sock lan_server lan_firewall lan_firewall_win)
list(TRANSFORM runtime_sources PREPEND "${RUNTIME}/")
list(TRANSFORM runtime_sources APPEND ".cpp")
add_library(game_runtime OBJECT ${runtime_sources} ${game_code} ${sound_code})
target_include_directories(game_runtime PRIVATE "${RUNTIME}" "${GAME_CODE}" "${SOUND_CODE}" "${SPEED2_VULKAN_HEADERS}")
target_link_libraries(game_runtime PRIVATE SDL3::SDL3-static)
set_target_properties(game_runtime PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS ON EXPORT_COMPILE_COMMANDS OFF)
target_compile_definitions(game_runtime PRIVATE HP2_DEBUGCAM)
target_compile_options(game_runtime PRIVATE -O2 -g0 -w -fno-strict-aliasing -mllvm -static-func-full-module-prefix=false)
# Built by what the game really runs: recomp/pgo/speed.profdata holds counts taken from runs. SPEED2_COUNT=ON is the build that counts
# (recompwin/speed_pgo.exe, build.py --count; tools/recomp/pgo.sh does all of it).
option(SPEED2_COUNT "The game that counts what it runs" OFF)
if(SPEED2_COUNT)
    target_compile_options(game_runtime PRIVATE -fprofile-generate)
    target_compile_definitions(game_runtime PRIVATE HP2_PGO_GEN)
else()
    target_compile_options(game_runtime PRIVATE "-fprofile-use=${PROJECT}/recomp/pgo/speed.profdata"
        -Wno-profile-instr-out-of-date -Wno-profile-instr-unprofiled -Wno-backend-plugin)
    # the compiler does not name the counts among what an object is made of: without this line new ones build nothing again
    set_property(SOURCE ${runtime_sources} ${game_code} ${sound_code} APPEND PROPERTY OBJECT_DEPENDS "${PROJECT}/recomp/pgo/speed.profdata")
endif()
set_source_files_properties("${RUNTIME}/hot_math.cpp" PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
set_source_files_properties("${RUNTIME}/native_phys.cpp" PROPERTIES COMPILE_OPTIONS "-ffp-contract=off;-fdenormal-fp-math=preserve-sign")
set_source_files_properties("${RUNTIME}/native_movie.cpp" PROPERTIES COMPILE_OPTIONS "-fwrapv")
# the cockpit's steering wheel is turned there around the game's own drawing of the dash, which is heard here (objects.cpp)
set_source_files_properties("${RUNTIME}/pcsettings.cpp" PROPERTIES COMPILE_DEFINITIONS
    "HOOK_RenderDashboard__13CarRenderInfoP5eViewP8bVector3P8bMatrix4=dashboard_with_its_wheel")

# ---- the game's side of the renderer ----
file(GLOB bridge_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
# the game's rules for light and glows as the viewer has them, for tyre marks, the focus, the shade under a car; what was where a step before; pressed plants; Photo Mode's ring; the minimap's marks
add_library(game_bridge OBJECT ${bridge_sources} ../app/light_rules.cpp ../app/glows.cpp ../app/tyre_marks.cpp ../app/camera_focus.cpp
    ../app/car_shade.cpp ../app/last_places.cpp ../app/picture_box.cpp ../app/squares_before.cpp ../app/close_shots.cpp
    ../app/road_loop.cpp ../app/ground_map.cpp ../app/pressed_plants.cpp ../app/orbit_guard.cpp ../app/map_colours.cpp)
target_include_directories(game_bridge SYSTEM PRIVATE "${RUNTIME}" "${GAME_CODE}")
target_link_libraries(game_bridge PRIVATE import render)
target_compile_definitions(game_bridge PRIVATE HP2_DEBUGCAM)
target_compile_options(game_bridge PRIVATE -fno-strict-aliasing -Wno-old-style-cast -Wno-error=old-style-cast -Wno-sign-conversion -Wno-shorten-64-to-32
    -Wno-error=shorten-64-to-32 -Wno-float-conversion -Wno-cast-align -Wno-unused-parameter)
# the game's own fixes and the wide screen's rules, older code: their own rules for warnings
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/game_fixes.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/wide.cpp" PROPERTIES COMPILE_OPTIONS "-w")

# ---- the programs ----
# savestransfer.exe, beside speed.exe: saves from PS2 memory cards and to them (recomp/savestransfer). speed.exe carries it for its setup.
set(SAVES_MANAGER "${PROJECT}/recomp/savestransfer")
add_executable(savestransfer "${SAVES_MANAGER}/savestransfer.cpp" "${SAVES_MANAGER}/savestransfer.rc")
target_include_directories(savestransfer PRIVATE "${SAVES_MANAGER}")
target_compile_options(savestransfer PRIVATE -O2 -g0 -w)
set_source_files_properties("${SAVES_MANAGER}/savestransfer.rc" PROPERTIES OBJECT_DEPENDS "${SAVES_MANAGER}/savestransfer.ico")
set_target_properties(savestransfer PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS ON WIN32_EXECUTABLE ON     # a window; --list and --import write to the console it came from
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT}/recompwin" PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
set(todays_controls "LINKER:/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'")
target_link_options(savestransfer PRIVATE -Wl,/entry:wmainCRTStartup -Wl,/opt:ref -Wl,/opt:icf -Wl,/pdbaltpath:%_PDB% "${todays_controls}")

# every text of the port's menus has its line in each language file, or the build stops
add_custom_target(check_lang COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT}/tools/recomp/check_lang.py" VERBATIM)
# and every address that our code calls the game at is the beginning of one of its functions
add_custom_target(check_calls COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT}/tools/recomp/check_calls.py" --code "${GAME_CODE}" VERBATIM)

add_executable(speed "${RUNTIME}/speed.rc")
add_dependencies(speed savestransfer check_lang check_calls)
# what speed.exe carries for its setup (speed.rc): the files it names, or a change of them would not reach it
file(STRINGS "${RUNTIME}/speed.rc" carried REGEX "^[A-Za-z0-9_]+ +(ICON|RCDATA) +\"")
set(carried_files)
foreach(line ${carried})
    string(REGEX REPLACE "^[^\"]*\"([^\"]+)\".*$" "\\1" name "${line}")
    cmake_path(ABSOLUTE_PATH name BASE_DIRECTORY "${RUNTIME}" NORMALIZE OUTPUT_VARIABLE file)
    list(APPEND carried_files "${file}")
endforeach()
set_source_files_properties("${RUNTIME}/speed.rc" PROPERTIES OBJECT_DEPENDS "${carried_files}")
target_include_directories(speed PRIVATE "${RUNTIME}")
target_link_libraries(speed PRIVATE game_runtime game_bridge import render SDL3::SDL3-static
    user32 gdi32 ole32 oleaut32 comctl32 comdlg32 shell32 uuid dinput8 dxguid d3d11 dxgi mfuuid ws2_32 iphlpapi)
# speed.pdb and speed.map (names for a crash in speed.log) stay in the build folder; the program names the first without this machine's path
set_target_properties(speed PROPERTIES WIN32_EXECUTABLE ON RUNTIME_OUTPUT_DIRECTORY "${PROJECT}/recompwin" PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_link_options(speed PRIVATE -Wl,/entry:mainCRTStartup -Wl,/opt:ref -Wl,/opt:icf "-Wl,/map:${CMAKE_BINARY_DIR}/speed.map" -Wl,/pdbaltpath:%_PDB% "${todays_controls}")
if(SPEED2_COUNT)
    set_target_properties(speed PROPERTIES OUTPUT_NAME speed_pgo)
    target_link_options(speed PRIVATE -fprofile-generate)
endif()
