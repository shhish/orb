# Enabled-build test exercises the same cleanup scopes as ESP-IDF. Its log
# parser also verifies exactly one line per boundary, including failed attach.
if(ORB_HOME_PROFILE)
    add_executable(test_home_profile tests/test_home_profile.c tests/home_scale_fixture.c sim_display.c sim_board.c)
    target_include_directories(test_home_profile PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
        ${COMPONENTS}/orb_shell ${COMPONENTS}/orb_home)
    target_link_libraries(test_home_profile PRIVATE orb m)
    target_compile_options(test_home_profile PRIVATE ${ORB_WARNINGS} -UNDEBUG)
    add_test(NAME home_profile COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_home_profile.py $<TARGET_FILE:test_home_profile>)
endif()
