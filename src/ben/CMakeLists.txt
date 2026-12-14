# ben: the program. Everything but `main` is in the private static library ben-app
# (libben-app.a), so the tests can link it; the `ben` executable links it too.

# toml++ 3.4, used header-only, with errors returned rather than thrown. Only config.cpp
# includes it.
find_path(TOMLPLUSPLUS_INCLUDE_DIR toml++/toml.hpp REQUIRED)
# libsecret-1, for the Secret Service on Linux. Its headers and GLib's are kept to
# credentials.cpp and the credential tests.
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBSECRET REQUIRED IMPORTED_TARGET libsecret-1)

add_library(ben-app STATIC
    src/config.cpp
    src/secret_prompt.cpp
    src/credentials.cpp
    src/cli.cpp
    src/model_choice.cpp
    src/terminal_menu.cpp
    src/setup.cpp
)
# Its headers are private to the program, so they stay in src/.
target_include_directories(ben-app PUBLIC src)
# SYSTEM: the library's own headers are not built with this project's warnings.
target_include_directories(ben-app SYSTEM PRIVATE ${TOMLPLUSPLUS_INCLUDE_DIR})
target_compile_definitions(ben-app PRIVATE TOML_HEADER_ONLY=1 TOML_EXCEPTIONS=0)
target_compile_features(ben-app PUBLIC cxx_std_23)
target_compile_options(ben-app PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)
# Public: credentials.hpp uses `ben::ai::ApiKey`, and cli.hpp `ben::shell::ChatSettings`.
target_link_libraries(ben-app
    PUBLIC ben::ai ben::shell
    PRIVATE PkgConfig::LIBSECRET
)

add_executable(ben src/main.cpp)
target_compile_options(ben PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)
target_link_libraries(ben PRIVATE ben-app)

add_executable(ben-tests
    tests/config_test.cpp
    tests/secret_prompt_test.cpp
    tests/credentials_test.cpp
    tests/cli_test.cpp
    tests/model_choice_test.cpp
    tests/terminal_menu_test.cpp
    tests/setup_test.cpp
)
# The executable tests run the program they were built with.
add_dependencies(ben-tests ben)
target_compile_definitions(ben-tests PRIVATE BEN_EXECUTABLE="$<TARGET_FILE:ben>")
target_compile_options(ben-tests PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)
# libsecret too, for the opt-in test's own checks and clean-up.
target_link_libraries(ben-tests PRIVATE ben-app PkgConfig::LIBSECRET GTest::gtest_main)
# The setup tests stand in for Anthropic with a fake `ben::ai::Transport`, declared in
# ben-ai's private transport.hpp.
target_include_directories(ben-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../ben-ai/src)
# Under ctest the tests get a home directory of their own in the build tree, and no
# `XDG_CONFIG_HOME`, so nothing can reach the real settings file. The tests that run `ben`
# also set both themselves and refuse to run any command whose home or configuration
# directory could be outside their own directory.
set(BEN_TEST_HOME ${CMAKE_CURRENT_BINARY_DIR}/test-home)
file(MAKE_DIRECTORY ${BEN_TEST_HOME})
# A temporary directory of their own too, readable only by its owner, so a test that was
# killed leaves nothing in /tmp. Names there hold the process id, so tests that run at once
# never share one. It is made again after each build, in case it was removed.
set(BEN_TEST_TMPDIR ${CMAKE_CURRENT_BINARY_DIR}/test-tmp)
file(MAKE_DIRECTORY ${BEN_TEST_TMPDIR})
file(CHMOD ${BEN_TEST_TMPDIR} DIRECTORY_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
add_custom_command(TARGET ben-tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory ${BEN_TEST_TMPDIR}
    COMMAND chmod 700 ${BEN_TEST_TMPDIR}
)
gtest_discover_tests(ben-tests PROPERTIES
    ENVIRONMENT "HOME=${BEN_TEST_HOME}\;TMPDIR=${BEN_TEST_TMPDIR}"
    ENVIRONMENT_MODIFICATION "XDG_CONFIG_HOME=unset:"
)
