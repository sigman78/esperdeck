cmake_minimum_required(VERSION 3.16)
project(mosh_unit_tests C)
set(CMAKE_C_STANDARD 11)

include(../../cmake/get_cpm.cmake)

CPMAddPackage(
    NAME       unity
    GITHUB_REPOSITORY ThrowTheSwitch/Unity
    VERSION    2.6.0
    GIT_SHALLOW TRUE
)

# Same Mbed TLS as ESP-IDF 6 and the simulator (components/libssh2_esp).
# Clang's GNU driver on Windows reports MSVC as the simulated compiler.
# Mbed TLS would then pass it MSVC flags, so it sees plain Clang.
set(saved_simulate_id "${CMAKE_C_SIMULATE_ID}")
if(CMAKE_C_COMPILER_ID STREQUAL "Clang" AND CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
    set(CMAKE_C_SIMULATE_ID "")
endif()
CPMAddPackage(
    NAME       mbedtls
    URL        https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-4.0.0/mbedtls-4.0.0.tar.bz2
    URL_HASH   SHA256=2f3a47f7b3a541ddef450e4867eeecb7ce2ef7776093f3a11d6d43ead6bf2827
    OPTIONS "ENABLE_PROGRAMS OFF" "ENABLE_TESTING OFF"
            "MBEDTLS_FATAL_WARNINGS OFF" "GEN_FILES OFF"
)
set(CMAKE_C_SIMULATE_ID "${saved_simulate_id}")

# Host stand-in for the ESP32-S3 ROM tinfl.
CPMAddPackage(
    NAME          miniz
    URL           https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip
    URL_HASH      SHA256=ada38db0b703a56d3dd6d57bf84a9c5d664921d870d8fea4db153979fb5332c5
    DOWNLOAD_ONLY YES   # the single-file release; its CMake predates CMake 4
)
add_library(miniz STATIC ${miniz_SOURCE_DIR}/miniz.c)
target_include_directories(miniz PUBLIC ${miniz_SOURCE_DIR})

set(MOSH_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../components/mosh)
set(TSM_DIR  ${CMAKE_CURRENT_SOURCE_DIR}/../../components/tsm)
set(IDFSIM   ${CMAKE_CURRENT_SOURCE_DIR}/../../idfsim)

set(MOSH_LIB_SRC
    ${MOSH_DIR}/mosh_ocb.c
    ${MOSH_DIR}/mosh_zlib.c
    ${MOSH_DIR}/mosh_pb.c
    ${MOSH_DIR}/mosh_wire.c
    ${MOSH_DIR}/mosh_ssp.c
    ${MOSH_DIR}/mosh_start.c
    ${MOSH_DIR}/mosh_predict.c
    ${TSM_DIR}/src/vtparse.c
    ${TSM_DIR}/src/color.c
    ${TSM_DIR}/src/charsets.c
    ${TSM_DIR}/src/termstate.c
    ${TSM_DIR}/src/wcwidth.c
)
set(MOSH_LIB_INC
    ${MOSH_DIR}/include
    ${TSM_DIR}/include
    ${IDFSIM}
    ${mbedtls_SOURCE_DIR}/include
)
add_library(mosh_lib STATIC ${MOSH_LIB_SRC})
target_include_directories(mosh_lib PUBLIC ${MOSH_LIB_INC})
target_include_directories(mosh_lib PRIVATE ${TSM_DIR}/src)
target_link_libraries(mosh_lib PUBLIC tfpsacrypto miniz)

enable_testing()
foreach(t test_mosh test_ssp test_start test_predict)
    add_executable(${t} ${t}.c)
    target_include_directories(${t} PRIVATE ${unity_SOURCE_DIR}/src)
    target_link_libraries(${t} PRIVATE unity mosh_lib)
    if(NOT MSVC)
        target_compile_options(${t} PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME ${t} COMMAND ${t})
endforeach()
if(NOT MSVC)
    target_compile_options(mosh_lib PRIVATE -Wall -Wextra)
endif()

# Live runs against a real mosh-server (capture/live.sh); Windows only,
# through idfsim. Not a ctest.
if(WIN32)
    add_executable(mosh_live mosh_live.c ${MOSH_DIR}/mosh_net.c)
    target_include_directories(mosh_live PRIVATE ${TSM_DIR}/include)
    target_link_libraries(mosh_live PRIVATE mosh_lib ws2_32)
    add_executable(conf_cmp conf_cmp.c)
    add_executable(dg_dump dg_dump.c)
    target_link_libraries(dg_dump PRIVATE mosh_lib)
    target_link_libraries(conf_cmp PRIVATE mosh_lib)
endif()

# libFuzzer targets with AddressSanitizer (fuzz/README.md).
option(MOSH_BUILD_FUZZERS "Build host libFuzzer targets with sanitizers" OFF)
if(MOSH_BUILD_FUZZERS)
    add_subdirectory(fuzz)
endif()
