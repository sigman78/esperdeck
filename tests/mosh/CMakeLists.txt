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
CPMAddPackage(
    NAME       mbedtls
    URL        https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-4.0.0/mbedtls-4.0.0.tar.bz2
    URL_HASH   SHA256=2f3a47f7b3a541ddef450e4867eeecb7ce2ef7776093f3a11d6d43ead6bf2827
    OPTIONS "ENABLE_PROGRAMS OFF" "ENABLE_TESTING OFF"
            "MBEDTLS_FATAL_WARNINGS OFF" "GEN_FILES OFF"
)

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

add_executable(test_mosh
    test_mosh.c
    ${MOSH_DIR}/mosh_ocb.c
    ${MOSH_DIR}/mosh_zlib.c
    ${MOSH_DIR}/mosh_pb.c
    ${MOSH_DIR}/mosh_wire.c
)

target_include_directories(test_mosh PRIVATE
    ${MOSH_DIR}/include
    ${mbedtls_SOURCE_DIR}/include
    ${unity_SOURCE_DIR}/src
)

target_link_libraries(test_mosh PRIVATE unity tfpsacrypto miniz)
if(NOT MSVC)
    target_compile_options(test_mosh PRIVATE -Wall -Wextra)
endif()

enable_testing()
add_test(NAME mosh_tests COMMAND test_mosh)
