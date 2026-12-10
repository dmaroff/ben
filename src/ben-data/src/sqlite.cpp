#include "ben/data/sqlite.hpp"

#include <sqlite3.h>

#include <utility>

namespace ben::data
{

namespace
{

DataError error_from(sqlite3* database)
{
    return DataError{
        .code = sqlite3_extended_errcode(database),
        .message = sqlite3_errmsg(database),
    };
}

} // namespace

bool DataError::is_constraint_violation() const
{
    // The low byte of an extended result code is its primary code.
    return (code & 0xff) == SQLITE_CONSTRAINT;
}

void Connection::Closer::operator()(sqlite3* handle) const noexcept
{
    sqlite3_close_v2(handle);
}

std::expected<Connection, DataError> Connection::open_in_memory()
{
    sqlite3* handle = nullptr;
    const int result = sqlite3_open_v2(":memory:", &handle, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    if (handle == nullptr)
    {
        // SQLite could not even allocate the connection.
        return std::unexpected(DataError{.code = result, .message = sqlite3_errstr(result)});
    }
    // Owned from here on, so it is closed on every path, including failure.
    Connection connection{handle};
    if (result != SQLITE_OK)
    {
        return std::unexpected(connection.last_error());
    }
    // Report constraint and other failures with their extended codes.
    sqlite3_extended_result_codes(handle, 1);
    return connection;
}

std::expected<void, DataError> Connection::execute_batch(const std::string& sql)
{
    if (sqlite3_exec(handle_.get(), sql.c_str(), nullptr, nullptr, nullptr) != SQLITE_OK)
    {
        return std::unexpected(last_error());
    }
    return {};
}

std::expected<Statement, DataError> Connection::prepare(std::string_view sql)
{
    sqlite3_stmt* handle = nullptr;
    const int result = sqlite3_prepare_v2(handle_.get(), sql.data(), static_cast<int>(sql.size()), &handle, nullptr);
    // Owned from here on. Finalizing a null statement is a harmless no-op.
    Statement statement{handle, handle_.get()};
    if (result != SQLITE_OK)
    {
        return std::unexpected(last_error());
    }
    return statement;
}

std::int64_t Connection::last_insert_rowid() const
{
    return sqlite3_last_insert_rowid(handle_.get());
}

std::int64_t Connection::changes() const
{
    return sqlite3_changes64(handle_.get());
}

DataError Connection::last_error() const
{
    return error_from(handle_.get());
}

void Statement::Finalizer::operator()(sqlite3_stmt* handle) const noexcept
{
    sqlite3_finalize(handle);
}

std::expected<void, DataError> Statement::bind(int index, std::int64_t value)
{
    return check(sqlite3_bind_int64(handle_.get(), index, value));
}

std::expected<void, DataError> Statement::bind(int index, std::string_view value)
{
    // SQLITE_TRANSIENT makes SQLite copy the text, so `value` need not outlive the call.
    return check(
        sqlite3_bind_text(handle_.get(), index, value.data(), static_cast<int>(value.size()), SQLITE_TRANSIENT));
}

std::expected<void, DataError> Statement::bind_null(int index)
{
    return check(sqlite3_bind_null(handle_.get(), index));
}

std::expected<bool, DataError> Statement::step()
{
    switch (sqlite3_step(handle_.get()))
    {
        case SQLITE_ROW:
            return true;
        case SQLITE_DONE:
            return false;
        default:
            return std::unexpected(error_from(database_));
    }
}

std::int64_t Statement::column_int64(int index) const
{
    return sqlite3_column_int64(handle_.get(), index);
}

std::optional<std::string> Statement::column_text(int index) const
{
    const unsigned char* text = sqlite3_column_text(handle_.get(), index);
    if (text == nullptr)
    {
        return std::nullopt;
    }
    const int size = sqlite3_column_bytes(handle_.get(), index);
    return std::string(reinterpret_cast<const char*>(text), static_cast<std::size_t>(size));
}

std::expected<void, DataError> Statement::check(int result) const
{
    if (result != SQLITE_OK)
    {
        return std::unexpected(error_from(database_));
    }
    return {};
}

} // namespace ben::data
