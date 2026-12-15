# ben-ai: the AI request library, built as libben-ai.a.
#
# TRB-5: this target must never link ben-shell or ben-data, nor add their include
# directories.

# HTTPS for the Anthropic provider (D-3).
find_package(CURL REQUIRED)
# The request body and the streamed events are JSON.
find_package(nlohmann_json 3 REQUIRED)

add_library(ben-ai STATIC
    src/ai.cpp
    src/anthropic.cpp
    src/curl_transport.cpp
    src/fingerprint.cpp
)
add_library(ben::ai ALIAS ben-ai)

target_include_directories(ben-ai PUBLIC include)
target_compile_features(ben-ai PUBLIC cxx_std_23)
target_compile_options(ben-ai PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)
target_link_libraries(ben-ai PRIVATE CURL::libcurl nlohmann_json::nlohmann_json)

add_executable(ben-ai-tests
    tests/api_key_test.cpp
    tests/reply_types_test.cpp
    tests/anthropic_test.cpp
    tests/curl_transport_test.cpp
    tests/fingerprint_test.cpp
    tests/command_generation_test.cpp
)
target_compile_options(ben-ai-tests PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)
# The tests reach the private transport through src/.
target_include_directories(ben-ai-tests PRIVATE src)
target_link_libraries(ben-ai-tests PRIVATE ben::ai nlohmann_json::nlohmann_json GTest::gtest_main)
gtest_discover_tests(ben-ai-tests)

# The boundary above, checked at configure time: ben-ai links neither library that holds the
# shell or the session's history (ARCHITECTURE.md, "Enforcement points").
get_target_property(BEN_AI_LINKS ben-ai LINK_LIBRARIES)
get_target_property(BEN_AI_INTERFACE_LINKS ben-ai INTERFACE_LINK_LIBRARIES)
foreach(BEN_AI_LINK IN LISTS BEN_AI_LINKS BEN_AI_INTERFACE_LINKS)
    if(BEN_AI_LINK MATCHES "ben-shell|ben-data|ben::shell|ben::data")
        message(FATAL_ERROR "ben-ai must not link ${BEN_AI_LINK} (TRB-5)")
    endif()
endforeach()
