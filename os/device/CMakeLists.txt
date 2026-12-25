cmake_minimum_required(VERSION 3.22)

# Board drivers proven on this hardware; everything above them is new.
set(ORB_OLD ${CMAKE_CURRENT_LIST_DIR}/../../firmware/components)
set(EXTRA_COMPONENT_DIRS ${ORB_OLD}/orb_board ${ORB_OLD}/orb_touch_cst9217
                         ${CMAKE_CURRENT_LIST_DIR}/../gfx ${CMAKE_CURRENT_LIST_DIR}/../present
                         ${CMAKE_CURRENT_LIST_DIR}/../devlink
                         ${CMAKE_CURRENT_LIST_DIR}/../net
                         ${CMAKE_CURRENT_LIST_DIR}/../link
                         ${CMAKE_CURRENT_LIST_DIR}/../sound
                         ${CMAKE_CURRENT_LIST_DIR}/../games
                         ${CMAKE_CURRENT_LIST_DIR}/../ota
                         ${CMAKE_CURRENT_LIST_DIR}/../power)

# The release number the hub compares: raise the patch for each release.
set(PROJECT_VER "9.0.16-orb2")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Only what main needs: a few hundred objects instead of all of ESP-IDF.
idf_build_set_property(MINIMAL_BUILD ON)
project(orb_device)
