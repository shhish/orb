cmake_minimum_required(VERSION 3.22)

# Board drivers proven on this hardware; the renderer and everything above it is new.
set(ORB_OLD ${CMAKE_CURRENT_LIST_DIR}/../../firmware/components)
set(EXTRA_COMPONENT_DIRS ${ORB_OLD}/orb_board ${ORB_OLD}/orb_touch_cst9217 ${CMAKE_CURRENT_LIST_DIR}/../gfx
                         ${CMAKE_CURRENT_LIST_DIR}/../devlink ${CMAKE_CURRENT_LIST_DIR}/../present)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Only what main needs: a few hundred objects instead of all of ESP-IDF.
idf_build_set_property(MINIMAL_BUILD ON)
project(orb_bench)
