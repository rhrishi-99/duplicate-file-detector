cmake_minimum_required(VERSION 3.15)
project(dupfinder CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(dupfinder_lib src/dupfinder.cpp)
target_include_directories(dupfinder_lib PUBLIC src)

add_executable(dupfinder src/main.cpp)
target_link_libraries(dupfinder dupfinder_lib)

enable_testing()
add_executable(dupfinder_tests tests/test_main.cpp)
target_link_libraries(dupfinder_tests dupfinder_lib)
add_test(NAME fixtures COMMAND dupfinder_tests $<TARGET_FILE:dupfinder>)

foreach(t dupfinder_lib dupfinder dupfinder_tests)
  if(MSVC)
    target_compile_options(${t} PRIVATE /W4 /utf-8)
  else()
    target_compile_options(${t} PRIVATE -Wall -Wextra)
  endif()
endforeach()
