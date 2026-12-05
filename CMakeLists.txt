cmake_minimum_required(VERSION 3.25)
project(nier_fsr VERSION 0.1.0 LANGUAGES CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "nier_fsr ne se compile qu'en x64")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Runtime C++ statique : aucune DLL supplémentaire à installer.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/W4 /utf-8 /permissive-)

add_library(nier_fsr SHARED
    src/entry/plugin.cpp
    src/diag/log.cpp)
target_include_directories(nier_fsr PRIVATE src)
target_compile_definitions(nier_fsr PRIVATE NIER_FSR_VERSION="${PROJECT_VERSION}")

# Test hors jeu : charge la DLL et appelle son entrée comme le ferait NAMS.
enable_testing()
add_executable(entry_test tests/entry_test.cpp)
target_include_directories(entry_test PRIVATE src)
add_test(NAME entry COMMAND entry_test $<TARGET_FILE:nier_fsr>)
