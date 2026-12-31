cmake_minimum_required(VERSION 3.16)
project(Deepfish VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(deepfish src/main.cpp)
target_compile_options(deepfish PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Wconversion;-Wshadow>
)
find_package(Threads REQUIRED)
target_link_libraries(deepfish PRIVATE Threads::Threads)

include(CTest)
if(BUILD_TESTING)
    add_test(NAME deepfish_selftest COMMAND deepfish --selftest)
endif()
