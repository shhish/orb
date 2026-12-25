cmake_minimum_required(VERSION 3.22)

include("${CMAKE_CURRENT_LIST_DIR}/project-version.cmake")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(orb)

# A defaults overlay cannot override saved sdkconfig choices. Fail closed if a
# reused or manually selected config would put developer input into a release.
if(ORB_BUILD_CHANNEL STREQUAL "stable" AND CONFIG_ORB_DEVTOOLS)
    message(FATAL_ERROR
        "Stable builds require CONFIG_ORB_DEVTOOLS=n. Remove the stable build's "
        "sdkconfig and configure again with scripts/idf.sh --channel stable.")
endif()

# Deliberate JTAG sessions use an isolated configuration and explicit opt-in.
if(ORB_JTAG_DEBUG AND ORB_BUILD_CHANNEL STREQUAL "stable")
    message(FATAL_ERROR "JTAG debug configuration cannot be released as stable")
endif()
if(NOT ORB_JTAG_DEBUG AND CONFIG_ESP_DEBUG_OCDAWARE)
    message(FATAL_ERROR "Normal images require CONFIG_ESP_DEBUG_OCDAWARE=n")
endif()
if(NOT CONFIG_ESP_TASK_WDT_PANIC)
    message(FATAL_ERROR "All images require CONFIG_ESP_TASK_WDT_PANIC=y")
endif()
# Keep the drift check deliberately focused on the recovery policy.
foreach(orb_policy CONFIG_ESP_DEBUG_OCDAWARE CONFIG_ESP_TASK_WDT_PANIC)
    file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults" orb_choices
         REGEX "^(# )?${orb_policy}(=| is not set)")
    if(NOT orb_choices)
        message(FATAL_ERROR "sdkconfig.defaults must explicitly set ${orb_policy}")
    endif()
    list(GET orb_choices -1 orb_choice)
    if(orb_policy STREQUAL "CONFIG_ESP_DEBUG_OCDAWARE")
        set(orb_expected "# CONFIG_ESP_DEBUG_OCDAWARE is not set")
    else()
        set(orb_expected "CONFIG_ESP_TASK_WDT_PANIC=y")
    endif()
    if(NOT orb_choice STREQUAL orb_expected)
        message(FATAL_ERROR "sdkconfig.defaults recovery policy drifted: ${orb_policy}")
    endif()
endforeach()
# These callers are deliberately wired here to keep the supervisor independent
# of the display/board dependency graph (and usable by the LVGL fork).
foreach(orb_caller main orb_display orb_board)
    idf_component_get_property(orb_caller_lib ${orb_caller} COMPONENT_LIB)
    target_link_libraries(${orb_caller_lib} PRIVATE idf::orb_watchdog)
endforeach()
