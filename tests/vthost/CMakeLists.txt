cmake_minimum_required(VERSION 3.16)
project(vthost_unit_tests C)
set(CMAKE_C_STANDARD 11)

# CPM.cmake bootstrap — shared with sim/ and the other test dirs
include(../../cmake/get_cpm.cmake)

CPMAddPackage(
    NAME       unity
    GITHUB_REPOSITORY ThrowTheSwitch/Unity
    VERSION    2.6.0
    GIT_SHALLOW TRUE
)

set(ROOT      ${CMAKE_CURRENT_SOURCE_DIR}/../..)
set(VTERM_DIR ${ROOT}/components/vterm)

# vthost is pure C. It needs the vterm, tsm and pstatus headers for its types, and
# idfsim for the esp_err.h that vterm.h includes.
add_executable(test_vthost
    test_vthost.c
    ${VTERM_DIR}/vthost.c
)

target_include_directories(test_vthost PRIVATE
    ${VTERM_DIR}
    ${VTERM_DIR}/include
    ${ROOT}/components/tsm/include
    ${ROOT}/components/pstatus/include
    ${ROOT}/idfsim
    ${unity_SOURCE_DIR}/src
)

target_link_libraries(test_vthost PRIVATE unity)

enable_testing()
add_test(NAME vthost_tests COMMAND test_vthost)
