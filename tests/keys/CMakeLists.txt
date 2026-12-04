cmake_minimum_required(VERSION 3.16)
project(keys_unit_tests C)
set(CMAKE_C_STANDARD 11)

# CPM.cmake bootstrap — shared with sim/ and the other test dirs
include(../../cmake/get_cpm.cmake)

CPMAddPackage(
    NAME       unity
    GITHUB_REPOSITORY ThrowTheSwitch/Unity
    VERSION    2.6.0
    GIT_SHALLOW TRUE
)

set(KEYS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../components/keys)
set(KEYS_SRCS ${KEYS_DIR}/keys.c ${KEYS_DIR}/keys_chord.c ${KEYS_DIR}/keys_proto.c
              ${KEYS_DIR}/vtkeys.c)

# keys is pure C with no ESP-IDF dependency — no idfsim needed.
add_executable(test_keys test_keys.c ${KEYS_SRCS})
add_executable(test_vtkeys test_vtkeys.c ${KEYS_SRCS})

foreach(t test_keys test_vtkeys)
    target_include_directories(${t} PRIVATE ${KEYS_DIR}/include ${unity_SOURCE_DIR}/src)
    target_link_libraries(${t} PRIVATE unity)
endforeach()

enable_testing()
add_test(NAME keys_tests COMMAND test_keys)
add_test(NAME vtkeys_tests COMMAND test_vtkeys)
