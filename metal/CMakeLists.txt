cmake_minimum_required(VERSION 3.25)
project(nfsuc LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(rexglue 0.13.1 REQUIRED CONFIG)
rexglue_project(nfsuc OUTPUT_DIR generated/default)

add_executable(nfsuc src/main.cpp)
rexglue_setup_target(nfsuc)
file(GLOB NFSAP_REGISTER_CHUNKS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/register_chunks/*.cpp")
target_sources(nfsuc_recompiled PRIVATE src/game_fixes.cpp src/game_fibers.cpp ${NFSAP_REGISTER_CHUNKS})

# AppKit/ObjC runtime is used by the host to move the UI window into a native
# full-screen Space (required for macOS Game Mode to activate).
target_link_libraries(nfsuc PRIVATE "-framework CoreFoundation" "-framework Foundation")
