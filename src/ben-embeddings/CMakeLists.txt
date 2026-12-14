# ben-embeddings: local text embeddings. Built as libben-embeddings.a.
#
# ONNX Runtime is not linked: Embedder::load opens the bundled library with dlopen. Only its headers are needed to build (Ubuntu: libonnxruntime-dev).
find_path(ONNXRUNTIME_INCLUDE_DIR onnxruntime_c_api.h PATH_SUFFIXES onnxruntime REQUIRED)
find_path(UTF8PROC_INCLUDE_DIR utf8proc.h REQUIRED)
find_library(UTF8PROC_LIBRARY utf8proc REQUIRED)
find_package(nlohmann_json 3 REQUIRED)

add_library(ben-embeddings STATIC
    src/embedder.cpp
    src/tokenizer.cpp
)
add_library(ben::embeddings ALIAS ben-embeddings)

target_include_directories(ben-embeddings
    PUBLIC include
    PRIVATE ${ONNXRUNTIME_INCLUDE_DIR} ${UTF8PROC_INCLUDE_DIR}
)
target_compile_features(ben-embeddings PUBLIC cxx_std_23)
target_compile_options(ben-embeddings PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)
target_link_libraries(ben-embeddings
    PRIVATE nlohmann_json::nlohmann_json ${UTF8PROC_LIBRARY} ${CMAKE_DL_LIBS}
)

# The tests also exercise the private tokenizer, so they see src/.
add_executable(ben-embeddings-tests
    tests/embeddings_test.cpp
)
target_include_directories(ben-embeddings-tests PRIVATE src)
target_compile_definitions(ben-embeddings-tests PRIVATE
    BEN_EMBEDDINGS_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/reference.json"
)
target_link_libraries(ben-embeddings-tests
    PRIVATE ben::embeddings nlohmann_json::nlohmann_json GTest::gtest_main
)
# In a ThreadSanitizer build only, these tests get the ONNX Runtime suppressions; the file
# says why, what they can hide, and when to revisit them. They are appended to any
# TSAN_OPTIONS already set. Other builds and other test suites are unaffected.
if(CMAKE_CXX_FLAGS MATCHES "-fsanitize=thread")
    gtest_discover_tests(ben-embeddings-tests PROPERTIES
        ENVIRONMENT_MODIFICATION
        "TSAN_OPTIONS=string_append: suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tests/tsan.supp"
    )
else()
    gtest_discover_tests(ben-embeddings-tests)
endif()
