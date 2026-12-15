#pragma once

#include <expected>
#include <memory>
#include <string>

#include "ben/data/sqlite.hpp"

namespace ben::data
{

// Makes UUIDv7s. Defined in database.cpp, so Boost stays private to ben-data.
class UidGenerator;

// An in-memory SQLite database owned by a single Ben process. Move-only, because it owns
// its `Connection`. Not thread-safe: one thread owns it, as one core thread owns all of
// Ben's state. Using a moved-from `Database` is a bug.
class Database
{
public:
    // Opens a new empty database with the schema created. Foreign key enforcement is
    // enabled because SQLite leaves it off by default, and `secure_delete` is on, so deleted
    // rows are overwritten (HIST-20, D-52).
    [[nodiscard]] static std::expected<Database, DataError> open_in_memory();

    // Defined in database.cpp, where `UidGenerator` is a complete type.
    Database(Database&& other) noexcept;
    Database& operator=(Database&& other) noexcept;
    ~Database();

    [[nodiscard]] Connection& connection()
    {
        return connection_;
    }

    // A new UUIDv7 in its standard text form, lowercase, with hyphens.
    // Each one sorts after every one this database made before,
    // unless the system clock goes back by a millisecond or more.
    [[nodiscard]] std::string next_uid();

private:
    Database(Connection connection, std::unique_ptr<UidGenerator> uid_generator);

    Connection connection_;
    std::unique_ptr<UidGenerator> uid_generator_;
};

} // namespace ben::data
