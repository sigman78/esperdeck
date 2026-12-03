cmake_minimum_required(VERSION 3.16)
project(pbar_unit_tests C)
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

# pbar is pure C; it reads pstatus records, so it builds with pstatus.
add_executable(test_pbar
    test_pbar.c
    ${APP_DIR}/pbar.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../components/pstatus/pstatus.c
)

target_include_directories(test_pbar PRIVATE
    ${APP_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../components/pstatus/include
    ${unity_SOURCE_DIR}/src
)

target_link_libraries(test_pbar PRIVATE unity)

enable_testing()
add_test(NAME pbar_tests COMMAND test_pbar)
