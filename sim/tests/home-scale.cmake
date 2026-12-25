option(ORB_HOME_PROFILE "Enable Home attach profiler in the host build" OFF)
if(ORB_HOME_PROFILE)
    target_compile_definitions(orb PUBLIC CONFIG_ORB_HOME_PROFILE=1)
endif()
target_sources(orb PRIVATE ${COMPONENTS}/orb_home/orb_home_list.c ${COMPONENTS}/orb_home/orb_home_summary.c ${COMPONENTS}/orb_home/orb_home_rooms_lazy.c)
add_executable(bench_home tests/bench_home.c tests/home_scale_fixture.c sim_display.c sim_board.c)
target_include_directories(bench_home PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
    ${COMPONENTS}/orb_shell ${COMPONENTS}/orb_home)
target_link_libraries(bench_home PRIVATE orb m)
target_compile_options(bench_home PRIVATE ${ORB_WARNINGS} -UNDEBUG)

# Optional copies of the branch-start Home and kit sources make the benchmark
# runnable before/after without switching the checkout or touching Git state.
if(ORB_HOME_BENCH_BASELINE_DIR)
    add_executable(bench_home_before tests/bench_home.c tests/home_scale_fixture.c
        ${ORB_HOME_BENCH_BASELINE_DIR}/orb_home_view.c sim_display.c sim_board.c)
    target_include_directories(bench_home_before PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
        ${COMPONENTS}/orb_shell ${COMPONENTS}/orb_home ${COMPONENTS}/orb_ui)
    target_sources(bench_home_before PRIVATE ${ORB_HOME_BENCH_BASELINE_DIR}/orb_kit_row_layout.c)
    target_link_libraries(bench_home_before PRIVATE orb m)
    target_compile_options(bench_home_before PRIVATE ${ORB_WARNINGS} -UNDEBUG)
    target_compile_definitions(bench_home_before PRIVATE
        ORB_HOME_ROOMS_SOURCE="${ORB_HOME_BENCH_BASELINE_DIR}/orb_home_rooms.c"
        ORB_KIT_ROW_BENCH_SOURCE="${ORB_HOME_BENCH_BASELINE_DIR}/orb_kit_row.c"
        ORB_HOME_BENCH_LEGACY=1)
endif()

add_executable(test_home_scale tests/test_home_scale.c tests/home_scale_fixture.c sim_display.c sim_board.c)
target_include_directories(test_home_scale PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${COMPONENTS}/orb_home)
target_link_libraries(test_home_scale PRIVATE orb m)
target_compile_options(test_home_scale PRIVATE ${ORB_WARNINGS} -UNDEBUG)
foreach(profile default ax3 rt)
    add_test(NAME home_scale_${profile} COMMAND test_home_scale ${profile})
endforeach()

add_executable(test_home_lazy tests/test_home_lazy.c tests/home_scale_fixture.c sim_display.c sim_board.c)
target_include_directories(test_home_lazy PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${COMPONENTS}/orb_home)
target_link_libraries(test_home_lazy PRIVATE orb m)
target_compile_options(test_home_lazy PRIVATE ${ORB_WARNINGS} -UNDEBUG)
foreach(profile default ax3 rt)
    add_test(NAME home_lazy_${profile} COMMAND test_home_lazy ${profile})
    add_test(NAME home_lazy_sources_${profile} COMMAND test_home_lazy ${profile} require-sources)
endforeach()

include(${CMAKE_CURRENT_SOURCE_DIR}/tests/home-profile.cmake)
add_executable(bench_home_retention tests/bench_home_retention.c tests/home_scale_fixture.c
    home_memory.c sim_display.c sim_board.c)
target_include_directories(bench_home_retention PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
    ${COMPONENTS}/orb_shell ${COMPONENTS}/orb_home)
target_link_libraries(bench_home_retention PRIVATE orb m)
target_compile_options(bench_home_retention PRIVATE ${ORB_WARNINGS} -UNDEBUG)

add_executable(test_home_retained tests/test_home_retained.c tests/home_scale_fixture.c
    home_memory.c sim_display.c sim_board.c)
target_include_directories(test_home_retained PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
    ${COMPONENTS}/orb_shell ${COMPONENTS}/orb_home)
target_link_libraries(test_home_retained PRIVATE orb m)
target_compile_options(test_home_retained PRIVATE ${ORB_WARNINGS} -UNDEBUG)
foreach(profile default ax3 rt)
    add_test(NAME home_retained_${profile} COMMAND test_home_retained ${profile})
endforeach()

# The board policy is compiled with a fake PSRAM floor; the real root/pins are
# exercised independently above with the production Home host and LVGL.
add_executable(test_home_pressure tests/test_home_pressure.c ${COMPONENTS}/orb_memory/orb_memory.c)
target_include_directories(test_home_pressure PRIVATE ${COMPONENTS}/orb_memory/include
    ${COMPONENTS}/orb_memory/tests/host/stubs)
target_compile_definitions(test_home_pressure PRIVATE ESP_PLATFORM)
target_compile_options(test_home_pressure PRIVATE ${ORB_WARNINGS} -UNDEBUG)
add_test(NAME home_retained_pressure COMMAND test_home_pressure)

add_executable(test_home_feedback tests/test_home_feedback.c tests/home_scale_fixture.c sim_display.c sim_board.c)
target_include_directories(test_home_feedback PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${COMPONENTS}/orb_home)
target_link_libraries(test_home_feedback PRIVATE orb m)
target_compile_options(test_home_feedback PRIVATE ${ORB_WARNINGS} -UNDEBUG)
foreach(profile default ax3 rt)
    add_test(NAME home_retained_feedback_${profile} COMMAND test_home_feedback ${profile})
endforeach()

add_executable(test_home_cold tests/test_home_cold.c tests/home_scale_fixture.c home_memory.c sim_display.c sim_board.c)
target_include_directories(test_home_cold PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${COMPONENTS}/orb_shell ${COMPONENTS}/orb_home)
target_link_libraries(test_home_cold PRIVATE orb m)
target_compile_options(test_home_cold PRIVATE ${ORB_WARNINGS} -UNDEBUG)
foreach(profile default ax3 rt rm)
    add_test(NAME home_retained_cold_${profile} COMMAND test_home_cold ${profile})
    add_test(NAME home_retained_cold_detail_${profile} COMMAND test_home_cold ${profile} detail)
endforeach()

add_executable(test_home_layers tests/test_home_layers.c sim_display.c sim_board.c)
target_include_directories(test_home_layers PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${COMPONENTS}/orb_shell ${COMPONENTS}/orb_home)
target_link_libraries(test_home_layers PRIVATE orb m)
target_compile_options(test_home_layers PRIVATE ${ORB_WARNINGS} -UNDEBUG)
foreach(profile default ax3 rt rm)
    add_test(NAME home_layers_${profile} COMMAND test_home_layers ${profile})
    add_test(NAME home_layers_missing_${profile} COMMAND test_home_layers ${profile} missing)
endforeach()

if(ORB_REFRESH_PROFILE)
    # Own collector object supplies a deterministic clock/log sink; the archive
    # collector is not extracted. Rendering still uses production LVGL hooks.
    add_executable(test_refresh_profile tests/test_refresh_profile.c home_memory.c)
    target_link_libraries(test_refresh_profile PRIVATE lvgl m pthread)
    target_compile_options(test_refresh_profile PRIVATE ${ORB_WARNINGS} -UNDEBUG)
    add_test(NAME refresh_profile COMMAND test_refresh_profile)
endif()

add_executable(test_home_chain tests/test_home_chain.c sim_display.c sim_board.c)
target_include_directories(test_home_chain PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${COMPONENTS}/orb_shell ${COMPONENTS}/orb_home)
target_link_libraries(test_home_chain PRIVATE orb m)
target_compile_options(test_home_chain PRIVATE ${ORB_WARNINGS} -UNDEBUG)
foreach(profile default ax3 rt rm)
    add_test(NAME home_chain_${profile} COMMAND test_home_chain ${profile})
endforeach()

add_executable(test_home_admission tests/test_home_admission.c tests/home_scale_fixture.c sim_display.c sim_board.c)
target_include_directories(test_home_admission PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${COMPONENTS}/orb_shell ${COMPONENTS}/orb_home)
target_link_libraries(test_home_admission PRIVATE orb m)
target_compile_options(test_home_admission PRIVATE ${ORB_WARNINGS} -UNDEBUG)
foreach(profile default ax3 rt rm)
    add_test(NAME home_admission_${profile} COMMAND test_home_admission ${profile})
endforeach()

foreach(profile default ax3 rt rm)
    add_test(NAME home_admission_scale_${profile} COMMAND test_home_admission ${profile} scale)
endforeach()

add_test(NAME home_admission_offline COMMAND test_home_admission default offline)

add_executable(test_home_source_hold tests/test_home_source_hold.c tests/home_scale_fixture.c sim_display.c sim_board.c)
target_include_directories(test_home_source_hold PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${COMPONENTS}/orb_shell ${COMPONENTS}/orb_home)
target_link_libraries(test_home_source_hold PRIVATE orb m)
target_compile_options(test_home_source_hold PRIVATE ${ORB_WARNINGS} -UNDEBUG)
foreach(profile default ax3 rt rm)
    add_test(NAME home_source_hold_${profile} COMMAND test_home_source_hold ${profile})
    add_test(NAME home_source_hold_scale_${profile} COMMAND test_home_source_hold ${profile} scale)
endforeach()

add_executable(test_home_followups tests/test_home_followups.c sim_display.c sim_board.c)
target_include_directories(test_home_followups PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${COMPONENTS}/orb_shell ${COMPONENTS}/orb_home)
target_link_libraries(test_home_followups PRIVATE orb m)
target_compile_options(test_home_followups PRIVATE ${ORB_WARNINGS} -UNDEBUG)
foreach(profile default ax3 rt rm)
    add_test(NAME home_followups_${profile} COMMAND test_home_followups ${profile})
endforeach()
