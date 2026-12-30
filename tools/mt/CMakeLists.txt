# SPDX-License-Identifier: GPL-3.0-or-later
# Metaphor on Android arm64: the guest CPU (cpu/), the GPU library (gpu/) and bb-probe (src/) in one build
# graph. Configured by tools/mt/build.sh, which gives the toolchain, the dependency paths and the options.
cmake_minimum_required(VERSION 3.24)
project(mt LANGUAGES C CXX ASM)
get_filename_component(MT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
# No build folders inside the binaries: on the device LD_LIBRARY_PATH and $ORIGIN find the libraries.
set(CMAKE_SKIP_RPATH ON)

add_subdirectory(${MT_ROOT}/cpu cpu)
add_subdirectory(${MT_ROOT}/gpu gpu)

# Third-party decoder (submodule), without this project's warning policy.
file(GLOB ATRAC9_SOURCES CONFIGURE_DEPENDS "${MT_ROOT}/third_party/LibAtrac9/C/src/*.c")
list(FILTER ATRAC9_SOURCES EXCLUDE REGEX "/\\._")
add_library(atrac9 STATIC ${ATRAC9_SOURCES})
set_target_properties(atrac9 PROPERTIES C_STANDARD 99)
target_compile_options(atrac9 PRIVATE -O2 -g -w)

# The PS4 libraries. A new src/runtime_*.c, .cpp or .S is picked up by itself.
file(GLOB RUNTIME_SOURCES CONFIGURE_DEPENDS "${MT_ROOT}/src/runtime*.c" "${MT_ROOT}/src/runtime*.cpp" "${MT_ROOT}/src/runtime*.S")
add_library(bbruntime OBJECT ${MT_ROOT}/src/probe.c ${MT_ROOT}/src/vulkan_smoke.c ${RUNTIME_SOURCES})
set_target_properties(bbruntime PROPERTIES C_STANDARD 11 C_EXTENSIONS OFF CXX_STANDARD 20 POSITION_INDEPENDENT_CODE ON)
target_include_directories(bbruntime PRIVATE ${MT_ROOT} ${MT_ROOT}/src ${MT_PREFIX}/include)
target_compile_options(bbruntime PRIVATE -g -pthread $<$<COMPILE_LANGUAGE:C,CXX>:-O2 -Wall -Wextra -Werror>)

# libbbgpu takes runtime_* from the executable, hence the exported symbols. The libraries are named by
# file so that the GPU library's own static dependencies do not end up in the executable too.
add_executable(bb-probe $<TARGET_OBJECTS:bbruntime>)
set_target_properties(bb-probe PROPERTIES ENABLE_EXPORTS ON LINKER_LANGUAGE CXX)
target_link_options(bb-probe PRIVATE -pie "-Wl,-rpath,$ORIGIN/../lib")
target_link_libraries(bb-probe PRIVATE atrac9 "$<TARGET_FILE:bbgpu>" "$<TARGET_FILE:bbcpu>" m z)
add_dependencies(bb-probe bbgpu bbcpu)
