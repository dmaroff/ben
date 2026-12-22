# ben-shell: the bash session wrapper. Built as libben-shell.a.
# Runs bash in a PTY inside the user's terminal, with the readline integration: the
# session directory and token, the core event loop, line access and prompt state.
add_library(ben-shell STATIC
    src/chat_settings.cpp
    src/context_selection.cpp
    src/prepared_context.cpp
    src/review_editor.cpp
    src/sensitive_data.cpp
    src/command_line.cpp
    src/utf8.cpp
    src/file_descriptor.cpp
    src/bash_version.cpp
    src/bash_startup.cpp
    src/child_command.cpp
    src/event_loop.cpp
    src/platform_facts.cpp
    src/pty_writer.cpp
    src/random_hex.cpp
    src/run.cpp
    src/session_dir.cpp
    src/session_history.cpp
    src/output_capture.cpp
    src/execution_capture.cpp
    src/session_token.cpp
    src/shell_session.cpp
    src/shelf.cpp
    src/transcript.cpp
    src/transcript_view.cpp
    src/signal_watcher.cpp
    src/stop_signal.cpp
    src/suggestions.cpp
    src/request_line.cpp
    src/terminal.cpp
    src/readline/filter.cpp
    src/readline/activation.cpp
    src/model_dialog.cpp
    src/toast.cpp
    src/troubleshooting.cpp
    src/readline/line_access.cpp
    src/readline/message.cpp
    src/readline/prompt.cpp
)
add_library(ben::shell ALIAS ben-shell)

# The integration script is compiled in, as a string in a generated header. Editing the
# script reruns CMake, which regenerates the header.
set(BEN_INTEGRATION_SCRIPT_FILE ${CMAKE_CURRENT_SOURCE_DIR}/shell/readline-integration.bash)
file(READ ${BEN_INTEGRATION_SCRIPT_FILE} BEN_INTEGRATION_SCRIPT)
string(FIND "${BEN_INTEGRATION_SCRIPT}" ")ben_script\"" BEN_DELIMITER_FOUND)
if(NOT BEN_DELIMITER_FOUND EQUAL -1)
    message(FATAL_ERROR "The integration script must not contain the raw string delimiter )ben_script\"")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${BEN_INTEGRATION_SCRIPT_FILE})
configure_file(src/integration_script.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/generated/integration_script.hpp @ONLY)

target_include_directories(ben-shell
    PUBLIC include
    PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated
)
target_compile_features(ben-shell PUBLIC cxx_std_23)
# Public: `ChatSettings` holds a `ben::ai::ApiKey`. ben-ai never links ben-shell (TRB-5).
target_link_libraries(ben-shell PUBLIC ben::ai)
# The session's in-memory database, used only by the core thread (D-44, P3).
target_link_libraries(ben-shell PRIVATE ben::data)
# The reader, writer and signal threads.
find_package(Threads REQUIRED)
target_link_libraries(ben-shell PRIVATE Threads::Threads)
target_compile_options(ben-shell PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)

add_executable(ben-shell-tests
    tests/chat_settings_test.cpp
    tests/context_selection_test.cpp
    tests/prepared_context_test.cpp
    tests/review_editor_test.cpp
    tests/sensitive_data_test.cpp
    tests/command_line_test.cpp
    tests/bash_version_test.cpp
    tests/filter_test.cpp
    tests/output_capture_test.cpp
    tests/execution_capture_test.cpp
    tests/file_descriptor_test.cpp
    tests/session_dir_test.cpp
    tests/session_token_test.cpp
    tests/message_test.cpp
    tests/child_command_test.cpp
    tests/bash_startup_test.cpp
    tests/shell_test_support.cpp
    tests/shell_session_test.cpp
    tests/terminal_test.cpp
    tests/signal_watcher_test.cpp
    tests/event_queue_test.cpp
    tests/event_loop_test.cpp
    tests/activation_test.cpp
    tests/model_dialog_test.cpp
    tests/toast_test.cpp
    tests/line_access_test.cpp
    tests/prompt_test.cpp
    tests/init_script_test.cpp
    tests/run_test.cpp
    tests/platform_facts_test.cpp
    tests/version_report_test.cpp
    tests/suggestions_test.cpp
    tests/request_line_test.cpp
    tests/shelf_test.cpp
    tests/transcript_test.cpp
    tests/troubleshooting_test.cpp
)
# The tests also cover the private parts, such as the message filter.
target_include_directories(ben-shell-tests PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_compile_definitions(
    ben-shell-tests PRIVATE BEN_INTEGRATION_SCRIPT_FILE="${BEN_INTEGRATION_SCRIPT_FILE}"
    BEN_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/..")
target_compile_options(ben-shell-tests PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)
target_link_libraries(ben-shell-tests PRIVATE ben::shell ben::data GTest::gtest_main)
# The tests start bash, which reads startup files from `HOME`. They get a home of their own,
# so no test can read or change the real one.
set(BEN_SHELL_TEST_HOME ${CMAKE_CURRENT_BINARY_DIR}/test-home)
file(MAKE_DIRECTORY ${BEN_SHELL_TEST_HOME})
# They also get a temporary directory of their own, readable only by its owner, for the session
# directories they create: one left by a test that was killed is never mixed with a real
# session's in /tmp. Tests that run at once share it safely, as each name holds the process id
# and a random part. It is made again after each build, in case it was removed.
set(BEN_SHELL_TEST_TMPDIR ${CMAKE_CURRENT_BINARY_DIR}/test-tmp)
file(MAKE_DIRECTORY ${BEN_SHELL_TEST_TMPDIR})
file(CHMOD ${BEN_SHELL_TEST_TMPDIR} DIRECTORY_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
add_custom_command(TARGET ben-shell-tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory ${BEN_SHELL_TEST_TMPDIR}
    COMMAND chmod 700 ${BEN_SHELL_TEST_TMPDIR}
)
gtest_discover_tests(ben-shell-tests PROPERTIES
    ENVIRONMENT "HOME=${BEN_SHELL_TEST_HOME}\;TMPDIR=${BEN_SHELL_TEST_TMPDIR}"
)
