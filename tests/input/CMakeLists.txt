cmake_minimum_required(VERSION 3.16)
project(input_unit_tests C)
set(CMAKE_C_STANDARD 11)

# CPM.cmake bootstrap — shared with sim/ and the other test dirs
include(../../cmake/get_cpm.cmake)

CPMAddPackage(
    NAME       unity
    GITHUB_REPOSITORY ThrowTheSwitch/Unity
    VERSION    2.6.0
    GIT_SHALLOW TRUE
)

set(INPUT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../components/input)

# hid_report is pure C: no ESP-IDF, no idfsim.
add_executable(test_hid_report test_hid_report.c ${INPUT_DIR}/hid_report.c)
target_include_directories(test_hid_report PRIVATE ${INPUT_DIR} ${unity_SOURCE_DIR}/src)
target_link_libraries(test_hid_report PRIVATE unity)

enable_testing()
add_test(NAME hid_report_tests COMMAND test_hid_report)
