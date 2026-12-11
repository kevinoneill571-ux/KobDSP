cmake_minimum_required(VERSION 3.16)
project(KobDSP VERSION 0.1.0 LANGUAGES CXX)

# Header-only: link `kobdsp` to get the include path and C++17.
add_library(kobdsp INTERFACE)
add_library(kobdsp::kobdsp ALIAS kobdsp)
target_include_directories(kobdsp INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(kobdsp INTERFACE cxx_std_17)

option(KOBDSP_BUILD_TESTS "Build the KobDSP behaviour tests" ${PROJECT_IS_TOP_LEVEL})
if(KOBDSP_BUILD_TESTS)
    add_executable(kobdsp-tests tests/tests.cpp)
    target_link_libraries(kobdsp-tests PRIVATE kobdsp)
    enable_testing()
    add_test(NAME kobdsp-tests COMMAND kobdsp-tests)
endif()
