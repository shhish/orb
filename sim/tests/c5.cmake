set(ORB_C5_BASELINE_MEMORY "" CACHE FILEPATH "Optional original orb_memory.c for C5 A/B receipts")
foreach(policy current baseline)
    if(policy STREQUAL "baseline")
        if(NOT ORB_C5_BASELINE_MEMORY)
            continue()
        endif()
        set(memory_source ${ORB_C5_BASELINE_MEMORY})
    else()
        set(memory_source ${COMPONENTS}/orb_memory/orb_memory.c)
    endif()
    add_library(c5_ports_${policy} OBJECT ${memory_source}
        ${COMPONENTS}/orb_ui/orb_glass_masks.c
        ${LVGL_DIR}/src/core/lv_obj_raster.c
        ${LVGL_DIR}/src/draw/sw/lv_draw_sw_blur_cache.c)
    target_compile_definitions(c5_ports_${policy} PRIVATE ESP_PLATFORM=1)
    target_include_directories(c5_ports_${policy} PRIVATE ${COMPONENTS}/orb_memory/tests/host/stubs
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/c5_stubs)
    target_link_libraries(c5_ports_${policy} PRIVATE orb_games_view)
    target_compile_options(c5_ports_${policy} PRIVATE ${ORB_WARNINGS} -UNDEBUG)
    add_executable(test_cache_pressure_${policy} tests/test_cache_pressure.c tests/c5_heap.c
        emu_fixture.c emu_input.c sim_display.c sim_board.c
        ${COMPONENTS}/orb_games/orb_games.c ${COMPONENTS}/orb_games/orb_game_storage.c
        ${COMPONENTS}/orb_games/orb_game_worker.c ${COMPONENTS}/orb_voice/voice_core.c
        $<TARGET_OBJECTS:c5_ports_${policy}>)
    target_include_directories(test_cache_pressure_${policy} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
        ${COMPONENTS}/orb_memory/tests/host/stubs ${COMPONENTS}/orb_voice)
    target_compile_options(test_cache_pressure_${policy} PRIVATE ${ORB_WARNINGS} -UNDEBUG)
    target_link_libraries(test_cache_pressure_${policy} PRIVATE orb_games_view SDL2::SDL2 m)
    if(policy STREQUAL "baseline")
        target_compile_definitions(test_cache_pressure_${policy} PRIVATE C5_BASELINE=1)
    else()
        add_test(NAME cache_pressure_game COMMAND test_cache_pressure_current)
        add_test(NAME cache_pressure_soak COMMAND test_cache_pressure_current soak)
        set_tests_properties(cache_pressure_game cache_pressure_soak PROPERTIES TIMEOUT 120)
    endif()
endforeach()
add_executable(test_cache_policy ${COMPONENTS}/orb_memory/tests/host/test_cache_policy.c
    ${COMPONENTS}/orb_memory/orb_memory.c)
target_include_directories(test_cache_policy PRIVATE ${COMPONENTS}/orb_memory/include
    ${COMPONENTS}/orb_memory/tests/host/stubs)
target_compile_definitions(test_cache_policy PRIVATE ESP_PLATFORM=1)
target_compile_options(test_cache_policy PRIVATE ${ORB_WARNINGS} -UNDEBUG
    -fsanitize=address,undefined -fno-omit-frame-pointer)
target_link_options(test_cache_policy PRIVATE -fsanitize=address,undefined)
add_test(NAME cache_policy COMMAND test_cache_policy)
# The shipping/default host leaves this experiment disabled. Exercise its
# device admission/lifetime independently without changing parity defaults.
add_library(c5_material OBJECT ${LVGL_DIR}/src/core/lv_obj_material.c)
target_compile_definitions(c5_material PRIVATE ESP_PLATFORM=1 CONFIG_ORB_DISPLAY_RETAINED_MATERIAL=1)
target_include_directories(c5_material PRIVATE ${COMPONENTS}/orb_memory/tests/host/stubs
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/c5_stubs)
target_link_libraries(c5_material PRIVATE orb)
target_compile_options(c5_material PRIVATE ${ORB_WARNINGS} -UNDEBUG)
add_executable(test_material_policy tests/test_material_policy.c tests/c5_heap.c sim_display.c sim_board.c
    $<TARGET_OBJECTS:c5_ports_current> $<TARGET_OBJECTS:c5_material>)
target_include_directories(test_material_policy PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
    ${COMPONENTS}/orb_memory/tests/host/stubs)
target_link_libraries(test_material_policy PRIVATE orb m)
target_compile_options(test_material_policy PRIVATE ${ORB_WARNINGS} -UNDEBUG)
add_test(NAME material_policy COMMAND test_material_policy)
