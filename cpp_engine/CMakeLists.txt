cmake_minimum_required(VERSION 3.16)
project(file_scanner_engine VERSION 0.1.0 LANGUAGES CXX)

# Enforce C++17 strictly (no silent fallback to C++14)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Export compile_commands.json so VS Code IntelliSense matches your compiler exactly
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_executable(file_scanner
    src/main.cpp
)

# Enable strict compiler warnings for Windows (MSVC) vs GCC/Clang (MinGW)
if(MSVC)
    target_compile_options(file_scanner PRIVATE /W4 /utf-8)
else()
    target_compile_options(file_scanner PRIVATE -Wall -Wextra -Wpedantic)
endif()