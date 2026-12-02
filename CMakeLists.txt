cmake_minimum_required(VERSION 3.14)
project(fqr VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

set(FQR_SOURCES src/codec.cpp src/detect.cpp src/scan.cpp)

add_library(fqr_static STATIC ${FQR_SOURCES})
target_include_directories(fqr_static PUBLIC include)
set_target_properties(fqr_static PROPERTIES OUTPUT_NAME fqr)

add_library(fqr SHARED ${FQR_SOURCES})
target_include_directories(fqr PUBLIC include)

foreach(t fqr fqr_static)
  # exceptions stay enabled: std::bad_alloc must unwind cleanly and is caught at the C API
  target_compile_options(${t} PRIVATE -O3 -Wall -Wextra -fno-rtti)
endforeach()
find_package(Threads REQUIRED)
target_link_libraries(fqr PRIVATE Threads::Threads)
target_link_libraries(fqr_static PUBLIC Threads::Threads)

add_executable(fqr_cli tools/fqr_cli.cpp)
target_link_libraries(fqr_cli PRIVATE fqr_static)

enable_testing()
add_executable(test_rs tests/test_rs.cpp)
target_include_directories(test_rs PRIVATE src)
target_link_libraries(test_rs PRIVATE fqr_static)
add_test(NAME rs COMMAND test_rs)
