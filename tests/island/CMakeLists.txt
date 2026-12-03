cmake_minimum_required(VERSION 3.16)
project(island_unit_tests C)
set(CMAKE_C_STANDARD 11)

# CPM.cmake bootstrap — shared with sim/ and the other test dirs
include(../../cmake/get_cpm.cmake)

CPMAddPackage(
    NAME       unity
    GITHUB_REPOSITORY ThrowTheSwitch/Unity
    VERSION    2.6.0
    GIT_SHALLOW TRUE
)

set(APP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../components/cyberdeck_app)

# island is pure C; it reads pstatus records, so it builds with pstatus.
add_executable(test_island
    test_island.c
    ${APP_DIR}/island.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../components/pstatus/pstatus.c
)

target_include_directories(test_island PRIVATE
    ${APP_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../components/pstatus/include
    ${unity_SOURCE_DIR}/src
)

target_link_libraries(test_island PRIVATE unity)

enable_testing()
add_test(NAME island_tests COMMAND test_island)
