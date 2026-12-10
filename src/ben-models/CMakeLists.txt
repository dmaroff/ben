# ben-models: entities and enumerations, no persistence logic. Built as libben-models.a.
# Must never depend on ben-data.
add_library(ben-models STATIC
    src/enums.cpp
)
add_library(ben::models ALIAS ben-models)

target_include_directories(ben-models PUBLIC include)
target_compile_features(ben-models PUBLIC cxx_std_23)
target_compile_options(ben-models PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)

add_executable(ben-models-tests
    tests/enums_test.cpp
)
target_link_libraries(ben-models-tests PRIVATE ben::models GTest::gtest_main)
gtest_discover_tests(ben-models-tests)
