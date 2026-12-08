cmake_minimum_required(VERSION 3.16)
project(can_edge_gateway LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static linking avoids copying libstdc++.so/libc.so into the minimal BusyBox rootfs
option(BUILD_STATIC "Link statically for minimal BusyBox rootfs" ON)

add_executable(can_edge_gateway
    src/main.cpp
    src/can_client.cpp
)

target_include_directories(can_edge_gateway PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../driver
)

target_compile_options(can_edge_gateway PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)

target_link_libraries(can_edge_gateway PRIVATE pthread)

add_executable(vcan_gen
    src/vcan_gen.cpp
)

target_compile_options(vcan_gen PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)

target_link_libraries(vcan_gen PRIVATE pthread)

if(BUILD_STATIC)
    target_link_options(can_edge_gateway PRIVATE -static)
    target_link_options(vcan_gen PRIVATE -static)
endif()
