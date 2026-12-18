// Thin RAII wrappers over the parts of the SQLite C API that ben-data uses.
//
// Ownership:
// - `Connection` owns one `sqlite3*` and closes it when destroyed.
// - `Statement` owns one `sqlite3_stmt*` and finalizes it when destroyed.
// Both are move-only: copying would mean two owners closing the same handle. A moved-from
// object owns nothing, and destroying it does nothing; using it in any other way is a bug.
//
// Connections are closed with `sqlite3_close_v2`, so a `Statement` that outlives its
// `Connection` is still safe to use and destroy: SQLite closes the database when the last
// statement is finalized.
//
// This header does not include <sqlite3.h>, so users of ben-data do not see the C API.

#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

struct sqlite3;
struct sqlite3_stmt;

namespace ben::data
{

// Why a SQLite call failed.
struct DataError
{
    // SQLite's extended result code, for example SQLITE_CONSTRAINT_FOREIGNKEY. 0 when the
    // error is `not_found`, which does not come from SQLite.
    int code = 0;
    // SQLite's message, which may quote SQL but never bound values.
    std::string message;
    // An update found no row with the id it was given.
    bool not_found = false;

    // Whether a constraint (NOT NULL, UNIQUE, CHECK, FOREIGN KEY...) refused the change.
    [[nodiscard]] bool is_constraint_violation() const;
};

class Statement;

// One open SQLite database.
class Connection
{
public:
    // A new, empty in-memory database.
    [[nodiscard]] static std::expected<Connection, DataError> open_in_memory();

    // Runs one or more SQL statements that take no parameters and return no rows.
    std::expected<void, DataError> execute_batch(const std::string& sql);

    // Compiles the first statement in `sql`, to bind parameters and step through it.
    [[nodiscard]] std::expected<Statement, DataError> prepare(std::string_view sql);

    // The rowid of the most recent successful INSERT on this connection.
    [[nodiscard]] std::int64_t last_insert_rowid() const;

    // The number of rows the most recent INSERT, UPDATE or DELETE changed.
    [[nodiscard]] std::int64_t changes() const;

private:
    struct Closer
    {
        void operator()(sqlite3* handle) const noexcept;
    };

    explicit Connection(sqlite3* handle) : handle_(handle)
    {
    }

    [[nodiscard]] DataError last_error() const;

    std::unique_ptr<sqlite3, Closer> handle_;
};

// A savepoint: the changes made on its connection while it is open are kept by `commit`,
// and undone when it is destroyed without one, on every path, including an early return.
// Savepoints nest, so a function that uses one also works inside a caller's. Move-only; the
// connection is borrowed and must outlive it. A moved-from savepoint does nothing.
class Savepoint
{
public:
    [[nodiscard]] static std::expected<Savepoint, DataError> begin(Connection& connection);

    Savepoint(Savepoint&& other) noexcept;
    Savepoint& operator=(Savepoint&&) = delete;
    Savepoint(const Savepoint&) = delete;
    Savepoint& operator=(const Savepoint&) = delete;
    ~Savepoint();

    // Keeps the changes. A second call does nothing.
    std::expected<void, DataError> commit();

private:
    explicit Savepoint(Connection& connection) : connection_(&connection)
    {
    }

    // Not owned. Null once committed, rolled back or moved from.
    Connection* connection_;
};

// One compiled SQL statement. Parameter indexes start at 1, column indexes at 0, as in
// SQLite.
class Statement
{
public:
    std::expected<void, DataError> bind(int index, std::int64_t value);
    std::expected<void, DataError> bind(int index, std::string_view value);
    std::expected<void, DataError> bind_null(int index);

    // Runs the statement to its next row. `true` means a row is ready to read, `false`
    // means the statement has finished.
    std::expected<bool, DataError> step();

    // Columns of the current row.
    [[nodiscard]] std::int64_t column_int64(int index) const;
    // `std::nullopt` when the column is NULL.
    [[nodiscard]] std::optional<std::string> column_text(int index) const;

private:
    friend class Connection;

    struct Finalizer
    {
        void operator()(sqlite3_stmt* handle) const noexcept;
    };

    // `database` is not owned; it is only used to read error messages.
    Statement(sqlite3_stmt* handle, sqlite3* database) : handle_(handle), database_(database)
    {
    }

    [[nodiscard]] std::expected<void, DataError> check(int result) const;

    std::unique_ptr<sqlite3_stmt, Finalizer> handle_;
    sqlite3* database_;
};

} // namespace ben::data
