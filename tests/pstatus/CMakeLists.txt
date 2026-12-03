cmake_minimum_required(VERSION 3.16)
project(pstatus_unit_tests C)
set(CMAKE_C_STANDARD 11)

# CPM.cmake bootstrap — shared with sim/ and the other test dirs
include(../../cmake/get_cpm.cmake)

CPMAddPackage(
    NAME       unity
    GITHUB_REPOSITORY ThrowTheSwitch/Unity
    VERSION    2.6.0
    GIT_SHALLOW TRUE
)

set(PSTATUS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../components/pstatus)

add_executable(test_pstatus
    test_pstatus.c
    ${PSTATUS_DIR}/pstatus.c
)

target_include_directories(test_pstatus PRIVATE
    ${PSTATUS_DIR}/include
    ${unity_SOURCE_DIR}/src
)

target_link_libraries(test_pstatus PRIVATE unity)

enable_testing()
add_test(NAME pstatus_tests COMMAND test_pstatus)
