cmake_minimum_required(VERSION 3.16)
project(bar_unit_tests C)
set(CMAKE_C_STANDARD 11)

# CPM.cmake bootstrap — shared with sim/ and the other test dirs
include(../../cmake/get_cpm.cmake)

CPMAddPackage(
    NAME       unity
    GITHUB_REPOSITORY ThrowTheSwitch/Unity
    VERSION    2.6.0
    GIT_SHALLOW TRUE
)

# bar_comet.h is header-only and pure: the render ISR's bar motion.
add_executable(test_bar test_bar.c)

target_include_directories(test_bar PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../components/display
    ${unity_SOURCE_DIR}/src
)

target_link_libraries(test_bar PRIVATE unity)

enable_testing()
add_test(NAME bar_tests COMMAND test_bar)
