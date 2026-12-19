cmake_minimum_required(VERSION 3.15)
project(dupfinder CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(DUPFINDER_WERROR "Treat compiler warnings as errors" OFF)

find_package(Threads REQUIRED)

add_library(dupfinder_lib src/dupfinder.cpp src/content.cpp src/report.cpp src/actions.cpp)
target_include_directories(dupfinder_lib PUBLIC src)
target_link_libraries(dupfinder_lib PUBLIC Threads::Threads)

add_executable(dupfinder src/main.cpp)
target_link_libraries(dupfinder dupfinder_lib)

enable_testing()
add_executable(dupfinder_tests tests/test_main.cpp)
target_link_libraries(dupfinder_tests dupfinder_lib)
add_test(NAME fixtures COMMAND dupfinder_tests $<TARGET_FILE:dupfinder>)

# Creates two 1 GiB files; excluded from the default run with `ctest -LE slow`.
add_executable(dupfinder_memtest tests/test_memory.cpp)
target_link_libraries(dupfinder_memtest dupfinder_lib)
add_test(NAME memory COMMAND dupfinder_memtest)
set_tests_properties(memory PROPERTIES LABELS slow)

foreach(t dupfinder_lib dupfinder dupfinder_tests dupfinder_memtest)
  if(MSVC)
    target_compile_options(${t} PRIVATE /W4 /utf-8 $<$<BOOL:${DUPFINDER_WERROR}>:/WX>)
  else()
    target_compile_options(${t} PRIVATE -Wall -Wextra $<$<BOOL:${DUPFINDER_WERROR}>:-Werror>)
  endif()
endforeach()
