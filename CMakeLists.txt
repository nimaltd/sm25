cmake_minimum_required(VERSION 3.16)

# For a CMake project that does not use libnima. In your CMakeLists.txt:
#
#   add_subdirectory(osal)
#   add_subdirectory(fingerprint-sm25)
#   target_link_libraries(${CMAKE_PROJECT_NAME} nimaltd::sm25)
#
# INTERFACE on purpose, the same kind of target libnima writes: sm25.c is
# compiled as part of your own target, so it finds main.h and the HAL with your
# include paths and defines. The host tests are a project of their own, in test/.

add_library(sm25_lib INTERFACE)
add_library(nimaltd::sm25 ALIAS sm25_lib)

target_sources(sm25_lib INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src/sm25.c)
target_include_directories(sm25_lib INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(sm25_lib INTERFACE c_std_11)

# sm25 waits and locks through osal. Add it to the build as well, with
# add_subdirectory(osal), before or after this one.
target_link_libraries(sm25_lib INTERFACE nimaltd::osal)
