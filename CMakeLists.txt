cmake_minimum_required(VERSION 3.20)
project(YukonTrail VERSION 1.0.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(YT_FETCH_DEPS "Download and build SDL2 and FreeType (static)" ON)

# ------------------------------------------------------------------ sources
file(GLOB YT_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)

# Fonts used for dialog/menu text are compiled into the program.
set(YT_FONTS
  ${CMAKE_CURRENT_SOURCE_DIR}/fonts/YTSans-Regular.ttf
  ${CMAKE_CURRENT_SOURCE_DIR}/fonts/YTSans-Bold.ttf
  ${CMAKE_CURRENT_SOURCE_DIR}/fonts/YTSerif-Regular.ttf
  ${CMAKE_CURRENT_SOURCE_DIR}/fonts/YTSerif-Bold.ttf)
string(REPLACE ";" "," YT_FONT_ARG "${YT_FONTS}")
add_custom_command(
  OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/fonts_data.cpp
  COMMAND ${CMAKE_COMMAND} -DOUT=${CMAKE_CURRENT_BINARY_DIR}/fonts_data.cpp "-DINPUTS=${YT_FONT_ARG}"
          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
  DEPENDS ${YT_FONTS} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
  COMMENT "Embedding fonts")
list(APPEND YT_SOURCES ${CMAKE_CURRENT_BINARY_DIR}/fonts_data.cpp)

if(WIN32)
  if(MSVC)
    set(YT_MANIFEST res/yukontrail.manifest)
  endif()
  configure_file(res/yukontrail.rc.in ${CMAKE_CURRENT_BINARY_DIR}/yukontrail.rc @ONLY)
  add_executable(YukonTrail WIN32 ${YT_SOURCES} ${CMAKE_CURRENT_BINARY_DIR}/yukontrail.rc ${YT_MANIFEST})
  target_link_libraries(YukonTrail PRIVATE comdlg32)
elseif(APPLE)
  # Objective-C++ file picker compiled in C++ mode with -x objective-c++ (enable_language(OBJCXX) would
  # leak C++ flags onto SDL's Objective-C sources).
  set_source_files_properties(src/platform_mac.mm PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xobjective-c++")
  add_executable(YukonTrail MACOSX_BUNDLE ${YT_SOURCES} src/platform_mac.mm)
  target_link_libraries(YukonTrail PRIVATE "-framework AppKit")
  set_target_properties(YukonTrail PROPERTIES
    OUTPUT_NAME "YukonTrail"
    MACOSX_BUNDLE_BUNDLE_NAME "The Yukon Trail"
    MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.vanseters.yukontrail"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/res/Info.plist.in)
else()
  add_executable(YukonTrail ${YT_SOURCES})
endif()
target_include_directories(YukonTrail PRIVATE src)
target_compile_definitions(YukonTrail PRIVATE YT_VERSION="${PROJECT_VERSION}")

# ------------------------------------------------------------------ dependencies
include(FetchContent)
find_package(SDL2 CONFIG QUIET)
if(NOT SDL2_FOUND AND YT_FETCH_DEPS)
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_TEST OFF CACHE BOOL "" FORCE)
  set(SDL2_DISABLE_UNINSTALL ON CACHE BOOL "" FORCE)
  FetchContent_Declare(SDL2
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-2.30.9
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(SDL2)
endif()
if(TARGET SDL2::SDL2main)
  target_link_libraries(YukonTrail PRIVATE SDL2::SDL2main)
endif()
if(TARGET SDL2::SDL2-static)
  target_link_libraries(YukonTrail PRIVATE SDL2::SDL2-static)
else()
  target_link_libraries(YukonTrail PRIVATE SDL2::SDL2)
endif()

find_package(Freetype QUIET)
if(FREETYPE_FOUND AND NOT YT_FETCH_DEPS)
  target_link_libraries(YukonTrail PRIVATE Freetype::Freetype)
else()
  set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
  set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
  set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
  set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
  set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(freetype
    GIT_REPOSITORY https://github.com/freetype/freetype.git
    GIT_TAG VER-2-13-3
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(freetype)
  target_link_libraries(YukonTrail PRIVATE freetype)
endif()

if(MSVC)
  target_compile_definitions(YukonTrail PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
  target_compile_options(YukonTrail PRIVATE /W3 /utf-8)
  set_property(TARGET YukonTrail PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  if(TARGET freetype)
    set_property(TARGET freetype PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  endif()
else()
  target_compile_options(YukonTrail PRIVATE -Wall -Wno-unused-function -Wno-misleading-indentation)
endif()
if(UNIX AND NOT APPLE)
  find_package(Threads REQUIRED)
  target_link_libraries(YukonTrail PRIVATE Threads::Threads)
endif()

install(TARGETS YukonTrail BUNDLE DESTINATION . RUNTIME DESTINATION .)
