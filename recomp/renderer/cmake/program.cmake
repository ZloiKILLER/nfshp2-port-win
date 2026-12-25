# The program, its check build, the gate, and the copy to where the player runs it.
file(GLOB program_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/app/main.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/app/*.rc")
foreach(program speed2 speed2_check)
    add_executable(${program} ${program_sources})
    target_link_libraries(${program} PRIVATE app)
    target_link_options(${program} PRIVATE -Wl,/highentropyva -Wl,/dynamicbase -Wl,/opt:ref -Wl,/opt:icf -Wl,/manifest:no)          # its manifest is in the .rc
endforeach()
# The check build takes all addresses below 4 GB before anything runs: a pointer cut to 32 bits then never points at anything. It also
# wants an owner for every big block of memory.
target_sources(speed2_check PRIVATE platform/check_build/take_low_memory_windows.cpp platform/check_build/watch_blocks.cpp)
target_sources(test_platform PRIVATE platform/check_build/take_low_memory_windows.cpp platform/check_build/watch_blocks.cpp)

if(SPEED2_DATA AND NOT EXISTS "${CMAKE_BINARY_DIR}/speed2.ini")
    file(WRITE "${CMAKE_BINARY_DIR}/speed2.ini" "[Files]\r\ndata = ${SPEED2_DATA}\r\n")
endif()

# The check build has to run, not only to be there: the program's own test on every card, and a big picture after another track.
if(SPEED2_DATA)
    add_test(NAME check_build_selftest COMMAND speed2_check --selftest)
    add_test(NAME check_build_picture COMMAND speed2_check --shot 45 start "${CMAKE_BINARY_DIR}/test_output/check_build.png" --from 15 --checks --size 3840x2160 --after 2)
    set_tests_properties(check_build_selftest check_build_picture PROPERTIES RUN_SERIAL TRUE)
endif()

# The last step: after everything that is compiled, for it asks what the compiler took in.
get_property(test_programs GLOBAL PROPERTY SPEED2_TEST_PROGRAMS)
set(gate "${CMAKE_CURRENT_SOURCE_DIR}/check/no_ps2.py")
set(inputs "${CMAKE_CURRENT_SOURCE_DIR}/check/build_inputs.py")
add_custom_target(gate ALL
    COMMAND "${Python3_EXECUTABLE}" -I "${gate}" --self-test --quiet
    COMMAND "${Python3_EXECUTABLE}" -I "${inputs}" --self-test --quiet
    COMMAND "${Python3_EXECUTABLE}" -I "${gate}" --source "${CMAKE_CURRENT_SOURCE_DIR}" --exe "$<TARGET_FILE:speed2>"
    COMMAND "${Python3_EXECUTABLE}" -I "${inputs}" --source "${CMAKE_CURRENT_SOURCE_DIR}" --build "${CMAKE_BINARY_DIR}"
    DEPENDS speed2 speed2_check ${test_programs} COMMENT "The gate" VERBATIM USES_TERMINAL)
if(SPEED2_DEPLOY)
    add_custom_target(deploy ALL
        COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/check/deploy.py" "$<TARGET_FILE:speed2>" "$<TARGET_PDB_FILE:speed2>" "${SPEED2_DEPLOY}"
        COMMENT "To ${SPEED2_DEPLOY}" VERBATIM)
    add_dependencies(deploy gate)
endif()
