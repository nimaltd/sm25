# The host tests, a CMake project of their own: python test/run_tests.py builds
# and runs them. The CMakeLists.txt at the top of the repository is the one for
# your application, and has nothing of the tests.
cmake_minimum_required(VERSION 3.16)
project(sm25_tests LANGUAGES C)
enable_testing()

# Unity is vendored in test/unity. It is third party code, so it is built as its
# own target and is deliberately left out of this project's -Werror.
add_library(unity STATIC unity/unity.c)
target_include_directories(unity PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/unity)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    set(SM25_WARNINGS -Wall -Wextra -Wpedantic -Werror -Wundef -Wformat -Wformat-security)
endif()

# sm25 as the tests build it. The stub main.h stands in for your project's, and the
# osal in fake/ for the real one, which has its own tests. The test file has the UART,
# the module, the person and the clock.
function(sm25_suite name)
    add_executable(test_${name} test_sm25.c ../src/sm25.c)
    target_include_directories(test_${name} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../src
        ${CMAKE_CURRENT_SOURCE_DIR}/stub
        ${CMAKE_CURRENT_SOURCE_DIR}/fake)
    target_compile_features(test_${name} PRIVATE c_std_11)
    target_compile_options(test_${name} PRIVATE ${SM25_WARNINGS})
    target_compile_definitions(test_${name} PRIVATE ${ARGN})
    target_link_libraries(test_${name} PRIVATE unity)
    add_test(NAME ${name} COMMAND test_${name})
endfunction()

# On a UART with a FIFO, and on one without, as the older families have it.
sm25_suite(sm25)
sm25_suite(sm25_no_fifo STUB_NO_FIFO)
