# ben-data: schema, database connection and repositories. Built as libben-data.a.
find_package(SQLite3 REQUIRED)
# CMake 4.1 renamed the imported target to SQLite3::SQLite3 and deprecated SQLite::SQLite3.
# Older versions (the minimum is 3.28) have only the old name.
if(TARGET SQLite3::SQLite3)
    set(BEN_SQLITE_TARGET SQLite3::SQLite3)
else()
    set(BEN_SQLITE_TARGET SQLite::SQLite3)
endif()
# Boost.Uuid, header-only, for UUIDv7s (time_generator_v7 is new in 1.86).
find_package(Boost 1.86 REQUIRED CONFIG COMPONENTS headers)

add_library(ben-data STATIC
    src/sqlite.cpp
    src/database.cpp
    src/schema.cpp
    src/timestamp.cpp
    src/repositories.cpp
)
add_library(ben::data ALIAS ben-data)

target_include_directories(ben-data
    PUBLIC include
    PRIVATE src
)
target_compile_features(ben-data PUBLIC cxx_std_23)
target_compile_options(ben-data PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)
# The enums are public, because repositories.hpp takes an `InteractionType`. The public
# headers include neither <sqlite3.h> nor Boost, so those links are private.
target_link_libraries(ben-data
    PUBLIC ben::models
    PRIVATE ${BEN_SQLITE_TARGET} Boost::headers
)

add_executable(ben-data-tests
    tests/database_test.cpp
    tests/schema_test.cpp
    tests/repositories_test.cpp
    tests/timestamp_test.cpp
)
# The tests also cover the private timestamp format.
target_include_directories(ben-data-tests PRIVATE src)
target_compile_options(ben-data-tests PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)
target_link_libraries(ben-data-tests PRIVATE ben::data GTest::gtest_main)
gtest_discover_tests(ben-data-tests)
