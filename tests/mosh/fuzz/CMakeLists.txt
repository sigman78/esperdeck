if(CMAKE_C_COMPILER_ID STREQUAL "MSVC")
    # ASan cannot coexist with Debug's runtime checks or incremental linking.
    foreach(config DEBUG RELWITHDEBINFO RELEASE MINSIZEREL)
        string(REGEX REPLACE "/RTC[1su]+" "" CMAKE_C_FLAGS_${config} "${CMAKE_C_FLAGS_${config}}")
    endforeach()
    set(fuzz_compile /fsanitize=address /fsanitize=fuzzer /Zi)
    set(fuzz_link /INCREMENTAL:NO /DEBUG)
elseif(CMAKE_C_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
    set(fuzz_compile -g -UNDEBUG -fsanitize=fuzzer,address,undefined
        -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
    set(fuzz_link -fsanitize=fuzzer,address,undefined)
else()
    message(FATAL_ERROR "mosh fuzzing needs MSVC with C++ AddressSanitizer, or Clang (GNU driver).")
endif()

# The code under test, built again with coverage and ASan.
add_library(mosh_fuzz_lib STATIC ${MOSH_LIB_SRC})
target_include_directories(mosh_fuzz_lib PUBLIC ${MOSH_LIB_INC})
target_include_directories(mosh_fuzz_lib PRIVATE ${TSM_DIR}/src)
target_link_libraries(mosh_fuzz_lib PUBLIC tfpsacrypto miniz)
if(CMAKE_C_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(mosh_fuzz_lib PRIVATE ${fuzz_compile})
else()
    target_compile_options(mosh_fuzz_lib PRIVATE -g -fsanitize=fuzzer-no-link,address,undefined
        -fno-omit-frame-pointer)
endif()

foreach(name wire inflate pb start ssp)
    add_executable(fuzz_${name} fuzz_${name}.c)
    target_link_libraries(fuzz_${name} PRIVATE mosh_fuzz_lib)
    target_compile_options(fuzz_${name} PRIVATE ${fuzz_compile})
    target_link_options(fuzz_${name} PRIVATE ${fuzz_link})
    if(CMAKE_C_COMPILER_ID STREQUAL "MSVC")
        get_filename_component(msvc_bin "${CMAKE_C_COMPILER}" DIRECTORY)
        file(GLOB asan_runtime "${msvc_bin}/clang_rt.asan_dynamic-*.dll")
        foreach(runtime IN LISTS asan_runtime)
            add_custom_command(TARGET fuzz_${name} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${runtime}" "$<TARGET_FILE_DIR:fuzz_${name}>")
        endforeach()
    endif()
    add_test(NAME fuzz_${name}_corpus COMMAND fuzz_${name}
        -runs=0 -max_len=65536 "${CMAKE_CURRENT_SOURCE_DIR}/corpus/${name}")
    set_tests_properties(fuzz_${name}_corpus PROPERTIES TIMEOUT 120)
endforeach()

# The seed writer runs uninstrumented.
add_executable(fuzz_seeds fuzz_seeds.c)
target_link_libraries(fuzz_seeds PRIVATE mosh_lib)
