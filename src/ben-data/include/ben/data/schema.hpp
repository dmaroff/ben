#pragma once

#include <expected>

#include "ben/data/sqlite.hpp"

namespace ben::data::schema
{

// Creates every table and index in an empty database. The SQL text is fixed, character for
// character, because SQLite keeps it in sqlite_master.
std::expected<void, DataError> initialize(Connection& connection);

} // namespace ben::data::schema
