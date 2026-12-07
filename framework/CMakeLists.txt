cmake_minimum_required(VERSION 3.31.6)
project(CandleFramework LANGUAGES C CXX ASM)

# Keep workstation paths out of diagnostic __FILE__ strings in public artifacts.
get_filename_component(CANDLE_SOURCE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
add_compile_options("-ffile-prefix-map=${CANDLE_SOURCE_ROOT}/=CandleFramework/")

if(NOT ANDROID OR NOT ANDROID_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "CandleFramework native runtime requires the arm64-v8a Android NDK toolchain")
endif()

find_package(cxx REQUIRED CONFIG)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(DOBBY_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../Dobby" CACHE PATH "Dobby source directory")
set(LSPLANT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../LSPlant/lsplant/src/main/jni" CACHE PATH "LSPlant JNI source directory")
set(DEXKIT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../DexKit" CACHE PATH "DexKit source directory")
set(XZ_ROOT "" CACHE PATH "XZ Embedded upstream source directory; empty uses local development copy")

# External dependency checkouts must not leak workstation paths through __FILE__.
foreach(dependency_path IN ITEMS "${DOBBY_ROOT}" "${LSPLANT_ROOT}" "${DEXKIT_ROOT}" "${XZ_ROOT}")
    if(dependency_path)
        add_compile_options("-ffile-prefix-map=${dependency_path}/=CandleDependency/")
    endif()
endforeach()

if(NOT EXISTS "${DOBBY_ROOT}/CMakeLists.txt")
    message(FATAL_ERROR "Dobby source not found: ${DOBBY_ROOT}")
endif()
if(NOT EXISTS "${LSPLANT_ROOT}/CMakeLists.txt")
    message(FATAL_ERROR "LSPlant source not found: ${LSPLANT_ROOT}")
endif()
if(NOT EXISTS "${LSPLANT_ROOT}/external/dex_builder/CMakeLists.txt")
    message(FATAL_ERROR "LSPlant's DexBuilder submodule is missing. Populate LSPlant/lsplant/src/main/jni/external/dex_builder before building.")
endif()

set(DOBBY_BUILD_TEST OFF CACHE BOOL "" FORCE)
set(DOBBY_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(DOBBY_DEBUG OFF CACHE BOOL "" FORCE)
set(FullFloatingPointRegisterPack OFF CACHE BOOL "" FORCE)
add_subdirectory("${DOBBY_ROOT}" dobby)

# ANDROID_STL=none disables NDK libc++ defaults; Dobby needs the same standalone libc++ headers as LSPlant.
target_link_libraries(dobby_static PRIVATE cxx::cxx)

set(LSPLANT_STANDALONE ON CACHE BOOL "" FORCE)
set(LSPLANT_BUILD_SHARED OFF CACHE BOOL "" FORCE)
add_subdirectory("${LSPLANT_ROOT}" lsplant)

add_library(candlebootstrap SHARED
    src/main/cpp/preload.cpp
    src/main/cpp/art_symbol_resolver.cpp
    src/main/cpp/elf_symbols.cpp
    src/main/cpp/trampoline_pool.cpp
    src/main/cpp/native_module_runtime.cpp
)
target_include_directories(candlebootstrap PRIVATE
    "${DOBBY_ROOT}/include"
    "${LSPLANT_ROOT}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/main/cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_compile_options(candlebootstrap PRIVATE
    -Wall -Wextra -Werror
    -fvisibility=hidden
    -fno-exceptions
    -fno-rtti
)
target_link_options(candlebootstrap PRIVATE
    -Wl,--exclude-libs,ALL
    -Wl,-z,relro
    -Wl,-z,now
)
target_link_libraries(candlebootstrap PRIVATE
    lsplant_static
    dobby_static
    cxx::cxx
    log
    dl
)




if(XZ_ROOT)
    set(CANDLE_XZ_SRC "${XZ_ROOT}/linux/lib/xz")
    set(CANDLE_XZ_INCLUDE "${XZ_ROOT}/userspace" "${XZ_ROOT}/linux/include/linux" "${CANDLE_XZ_SRC}")
else()
    set(CANDLE_XZ_SRC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/xz")
    set(CANDLE_XZ_INCLUDE "${CANDLE_XZ_SRC}")
endif()
add_library(candle_xz STATIC
    "${CANDLE_XZ_SRC}/xz_crc32.c" "${CANDLE_XZ_SRC}/xz_crc64.c"
    "${CANDLE_XZ_SRC}/xz_dec_bcj.c" "${CANDLE_XZ_SRC}/xz_dec_lzma2.c" "${CANDLE_XZ_SRC}/xz_dec_stream.c")
target_include_directories(candle_xz PUBLIC ${CANDLE_XZ_INCLUDE})
target_compile_definitions(candle_xz PRIVATE XZ_DEC_SINGLE)
set_target_properties(candle_xz PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(candlebootstrap PRIVATE candle_xz)

# No changes to the DexKit API/schema: compile the supplied core and matching JNI together.
add_subdirectory("${DEXKIT_ROOT}/Core" dexkit_core)
target_link_libraries(dexkit_static PUBLIC cxx::cxx)
add_library(dexkit SHARED "${DEXKIT_ROOT}/dexkit/src/main/cpp/native-bridge.cpp")
target_compile_definitions(dexkit PRIVATE NDEXKIT_LOG)
target_link_libraries(dexkit PRIVATE dexkit_static cxx::cxx log z)
target_link_options(dexkit PRIVATE -Wl,--exclude-libs,ALL -Wl,-z,relro -Wl,-z,now)

add_executable(candle-zygote64 src/main/cpp/zygote_launcher.cpp)
target_link_libraries(candle-zygote64 PRIVATE cxx::cxx)
set_target_properties(candle-zygote64 PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}")
foreach(target candlebootstrap dexkit candle-zygote64)
    target_compile_options(${target} PRIVATE -mbranch-protection=standard)
    target_link_options(${target} PRIVATE -Wl,-z,max-page-size=16384 -Wl,-z,relro -Wl,-z,now)
endforeach()

target_compile_definitions(candlebootstrap PRIVATE XZ_USE_CRC64)
