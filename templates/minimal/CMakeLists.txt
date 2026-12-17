cmake_minimum_required(VERSION 3.24)
project(VectorMod LANGUAGES CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "A Vector mod requires Windows x86")
endif()

find_package(vmod 0.1 CONFIG REQUIRED)
add_library(mod SHARED src/main.cpp)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/mod.def" CONTENT "EXPORTS\n  vmod_start\n  vmod_stop\n")
target_sources(mod PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/mod.def")
target_link_libraries(mod PRIVATE vmod::sdk)
set_target_properties(mod PROPERTIES PREFIX "" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")