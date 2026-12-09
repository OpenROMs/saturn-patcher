cmake_minimum_required(VERSION 3.20)

project(saturn-patcher
    VERSION 0.2.0
    DESCRIPTION "Cross-platform applier for Sega Saturn Patcher (.ssp) patches"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 99)
set(CMAKE_OBJCXX_STANDARD 17)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(OpenSSL REQUIRED)
find_package(BZip2 REQUIRED)
find_package(OpenGL REQUIRED)
find_package(Threads REQUIRED)

find_package(libzip CONFIG QUIET)
if(NOT TARGET libzip::zip)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBZIP REQUIRED IMPORTED_TARGET libzip)
    add_library(libzip::zip ALIAS PkgConfig::LIBZIP)
endif()

find_package(SDL2 CONFIG QUIET)
if(NOT TARGET SDL2::SDL2)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
    add_library(SDL2::SDL2 ALIAS PkgConfig::SDL2)
endif()

add_library(saturn_core STATIC
    src/error.cpp
    src/md5.cpp
    src/ecc_edc.cpp
    src/bsdiff40.cpp
    src/bsdiff_encode.cpp
    src/iso9660.cpp
    src/saturn_patcher.cpp
    src/ssp_builder.cpp
    vendor/bsdiff/bspatch.c)
target_include_directories(saturn_core PUBLIC src)
target_link_libraries(saturn_core PUBLIC
    OpenSSL::Crypto
    BZip2::BZip2
    libzip::zip)
target_compile_options(saturn_core PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra>)

add_executable(saturn-patcher src/cli.cpp)
target_link_libraries(saturn-patcher PRIVATE saturn_core)

include(CTest)
if(BUILD_TESTING)
    add_executable(ssp_builder_test tests/ssp_builder_test.cpp)
    target_link_libraries(ssp_builder_test PRIVATE saturn_core)
    target_compile_options(ssp_builder_test PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra>)
    add_test(NAME ssp_builder COMMAND ssp_builder_test)
endif()

include(FetchContent)
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.93.1
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(imgui)

add_library(imgui_backend STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl2.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
target_include_directories(imgui_backend PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends)
target_link_libraries(imgui_backend PUBLIC SDL2::SDL2 OpenGL::GL)

add_executable(saturn-patcher-gui src/gui.cpp src/platform.cpp)
target_link_libraries(saturn-patcher-gui PRIVATE saturn_core imgui_backend SDL2::SDL2)
target_compile_options(saturn-patcher-gui PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra>)

if(TARGET SDL2::SDL2main)
    target_link_libraries(saturn-patcher-gui PRIVATE SDL2::SDL2main)
endif()

if(APPLE)
    enable_language(OBJCXX)
    find_library(COCOA_FRAMEWORK Cocoa REQUIRED)
    target_sources(saturn-patcher-gui PRIVATE src/platform_macos.mm)
    set_source_files_properties(src/platform_macos.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(saturn-patcher-gui PRIVATE ${COCOA_FRAMEWORK})
endif()

if(WIN32)
    target_link_libraries(saturn-patcher-gui PRIVATE comdlg32)
    set_target_properties(saturn-patcher-gui PROPERTIES WIN32_EXECUTABLE TRUE)
else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(GTK3 IMPORTED_TARGET gtk+-3.0)
        if(GTK3_FOUND)
            target_compile_definitions(saturn-patcher-gui PRIVATE SATURN_HAVE_GTK3)
            target_link_libraries(saturn-patcher-gui PRIVATE PkgConfig::GTK3)
        endif()
    endif()
endif()
