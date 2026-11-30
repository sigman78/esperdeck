cmake_minimum_required(VERSION 3.16)
project(notif_unit_tests C)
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

# notif is pure C with no dependency beyond the C library.
add_executable(test_notif
    test_notif.c
    ${APP_DIR}/notif.c
)

target_include_directories(test_notif PRIVATE
    ${APP_DIR}
    ${unity_SOURCE_DIR}/src
)

target_link_libraries(test_notif PRIVATE unity)

enable_testing()
add_test(NAME notif_tests COMMAND test_notif)
