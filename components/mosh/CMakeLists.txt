include(${PROJECT_DIR}/cmake/cyberdeck_component.cmake)

# mosh transport codecs (docs/mosh.md). Inflate uses tinfl: the ESP32-S3
# ROM copy on the device, miniz on the host. The host build expects the
# tfpsacrypto target (Mbed TLS 4, from libssh2_esp) to exist already.
if(BUILD_SIMULATOR)
    include(${PROJECT_DIR}/cmake/get_cpm.cmake)
    CPMAddPackage(
        NAME          miniz
        URL           https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip
        URL_HASH      SHA256=ada38db0b703a56d3dd6d57bf84a9c5d664921d870d8fea4db153979fb5332c5
        DOWNLOAD_ONLY YES   # the single-file release; its CMake predates CMake 4
    )
    add_library(miniz STATIC ${miniz_SOURCE_DIR}/miniz.c)
    target_include_directories(miniz PUBLIC ${miniz_SOURCE_DIR})
endif()

cyberdeck_component_register(
    SRCS         mosh_ocb.c mosh_zlib.c mosh_pb.c mosh_wire.c mosh_ssp.c mosh_start.c mosh_net.c mosh_predict.c
    INCLUDE_DIRS include
    REQUIRES     tsm
    REQUIRES_DEV mbedtls esp_rom lwip freertos esp_timer
    REQUIRES_SIM tfpsacrypto miniz ws2_32
)
