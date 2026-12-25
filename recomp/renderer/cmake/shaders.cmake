# speed2_shaders(library folder): every .vert .frag .comp of the folder is compiled; the code includes "render/shaders.h", where
# solid.frag is render::shaders::solid_frag. Shared parts are .glsl files taken in with #include.
function(speed2_shaders library folder)
    find_program(GLSLC glslc REQUIRED)                  # build.py names it
    file(GLOB shaders CONFIGURE_DEPENDS "${folder}/*.vert" "${folder}/*.frag" "${folder}/*.comp")
    set(out "${CMAKE_BINARY_DIR}/generated/render")
    file(MAKE_DIRECTORY "${out}/spirv")
    set(text "// Made by the build from render/shaders.\n#pragma once\n#include <cstdint>\n\nnamespace render::shaders {\n\n")
    set(made "")
    foreach(shader ${shaders})
        get_filename_component(file "${shader}" NAME)
        string(MAKE_C_IDENTIFIER "${file}" name)
        add_custom_command(OUTPUT "${out}/spirv/${file}.inc"
            COMMAND "${GLSLC}" --target-env=vulkan1.1 -O -Werror -mfmt=c -I "${folder}" -MD -MF "${out}/spirv/${file}.d" -MT "${out}/spirv/${file}.inc"
                    -o "${out}/spirv/${file}.inc" "${shader}"
            DEPENDS "${shader}" DEPFILE "${out}/spirv/${file}.d" COMMENT "Shader ${file}" VERBATIM)
        list(APPEND made "${out}/spirv/${file}.inc")
        string(APPEND text "inline constexpr std::uint32_t ${name}[] =\n#include \"render/spirv/${file}.inc\"\n;\n")
    endforeach()
    string(APPEND text "\n} // namespace render::shaders\n")
    file(CONFIGURE OUTPUT "${out}/shaders.h" CONTENT "${text}" @ONLY)
    target_sources(${library} PRIVATE ${made})
    if(WIN32)                                           # the same shaders for Direct3D 11
        find_program(SPIRV_CROSS spirv-cross REQUIRED)
        find_program(FXC fxc REQUIRED)
        set(script "${CMAKE_CURRENT_SOURCE_DIR}/tools/direct3d_shaders.py")
        set(pipes "${CMAKE_CURRENT_SOURCE_DIR}/render/pipes.inc")
        add_custom_command(OUTPUT "${out}/direct3d_shaders.h"
            COMMAND "${Python3_EXECUTABLE}" -I "${script}" --shaders "${folder}" --pipes "${pipes}" --out "${out}/direct3d_shaders.h" --depfile "${out}/direct3d_shaders.d"
                    --cache "${out}/dxbc" --glslc "${GLSLC}" --spirv-cross "${SPIRV_CROSS}" --fxc "${FXC}"
            DEPENDS ${shaders} "${script}" "${pipes}" DEPFILE "${out}/direct3d_shaders.d" COMMENT "Shaders for Direct3D 11" VERBATIM)
        target_sources(${library} PRIVATE "${out}/direct3d_shaders.h")
    endif()
    target_include_directories(${library} PRIVATE "${CMAKE_BINARY_DIR}/generated")
    if(TARGET test_${library})
        target_include_directories(test_${library} PRIVATE "${CMAKE_BINARY_DIR}/generated")
    endif()
endfunction()
