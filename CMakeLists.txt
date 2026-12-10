cmake_minimum_required(VERSION 3.28)
project(ben LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

enable_testing()
find_package(GTest REQUIRED)
include(GoogleTest)

# Each library is a static library (lib<name>.a). The `ben` executable links them.
add_subdirectory(src/ben-ai)
add_subdirectory(src/ben-models)
add_subdirectory(src/ben-data)
add_subdirectory(src/ben-embeddings)
add_subdirectory(src/ben-shell)
add_subdirectory(src/ben)
