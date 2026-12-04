cmake_minimum_required(VERSION 3.20)
project(cvmpp VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CVM_ENABLE_SANITIZERS "Enable ASan and UBSan" OFF)

add_library(cvm_compile_options INTERFACE)
if(MSVC)
    target_compile_options(cvm_compile_options INTERFACE /W4)
else()
    target_compile_options(cvm_compile_options INTERFACE -Wall -Wextra -Wpedantic)
    if(CVM_ENABLE_SANITIZERS)
        target_compile_options(cvm_compile_options INTERFACE
            -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
        target_link_options(cvm_compile_options INTERFACE -fsanitize=address,undefined)
    endif()
endif()

add_executable(cvm src/main.cpp)
target_include_directories(cvm PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(cvm PRIVATE cvm_compile_options)

include(CTest)
if(BUILD_TESTING)
    add_executable(cvm_tests tests/test_cvm.cpp)
    target_include_directories(cvm_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(cvm_tests PRIVATE CVM_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(cvm_tests PRIVATE cvm_compile_options)
    add_test(NAME cvm_tests COMMAND cvm_tests)
    add_test(NAME cvm_cli_tests COMMAND ${CMAKE_COMMAND} -DCVM=$<TARGET_FILE:cvm> -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/cvm_cli.cmake)
endif()
