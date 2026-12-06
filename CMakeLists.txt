cmake_minimum_required(VERSION 3.24)
project(FlightViewer VERSION 0.2.4 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
add_compile_options(/W4 /permissive- /utf-8 /EHsc)

add_library(dataflash STATIC native/dataflash.cpp)
target_include_directories(dataflash PUBLIC native)

add_library(map_tiles STATIC native/map_tiles.cpp)
target_link_libraries(map_tiles PRIVATE wininet windowscodecs ole32)

add_executable(FlightViewer WIN32 native/viewer.cpp native/tile_download.cpp native/viewer.rc)
target_link_libraries(FlightViewer PRIVATE dataflash map_tiles d2d1 dwrite comdlg32 comctl32 shell32 ole32)
target_link_options(FlightViewer PRIVATE /MANIFEST:NO)

add_library(FlightProperties SHARED native/property_handler.cpp native/thumbnail.cpp native/FlightProperties.def)
target_link_libraries(FlightProperties PRIVATE dataflash map_tiles propsys ole32 advapi32 shell32 shlwapi gdi32)

include(CTest)
if(BUILD_TESTING)
    add_executable(FlightTests native/tests.cpp)
    target_link_libraries(FlightTests PRIVATE dataflash map_tiles ole32 propsys shell32 shlwapi psapi gdi32)
    add_test(NAME dataflash_and_property_handler COMMAND FlightTests $<TARGET_FILE:FlightProperties>)
endif()
