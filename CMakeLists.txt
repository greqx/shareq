# Copyright (c) 2026 Greg
cmake_minimum_required(VERSION 3.16)
project(shareq CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(shareq src/main.cpp src/qr.cpp src/net.cpp)

if(WIN32)
    target_link_libraries(shareq ws2_32 shell32)
endif()

if(MSVC)
    target_compile_options(shareq PRIVATE /utf-8)
endif()
