cmake_minimum_required(VERSION 3.16)
project(proxy_d3d8 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(d3d8 SHARED
    proxy_d3d8.cpp
    d3d8.def
)

set_target_properties(d3d8 PROPERTIES
    PREFIX ""
    OUTPUT_NAME "d3d8"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/build"
)

if (MINGW)
    target_link_options(d3d8 PRIVATE "-Wl,--kill-at" "-static-libgcc" "-static-libstdc++")
endif()
