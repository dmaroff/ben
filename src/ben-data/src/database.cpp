#include "ben/data/database.hpp"

#include <boost/uuid/time_generator_v7.hpp>
#include <boost/uuid/uuid_io.hpp>

#include <exception>
#include <utility>

#include "ben/data/schema.hpp"

namespace ben::data
{

class UidGenerator
{
public:
    std::string next()
    {
        return boost::uuids::to_string(generator_());
    }

private:
    // Seeded from the operating system's random source when constructed. It keeps the
    // last timestamp it used, which is what keeps its UUIDs in creation order.
    boost::uuids::time_generator_v7 generator_;
};

std::expected<Database, DataError> Database::open_in_memory()
{
    std::expected<Connection, DataError> connection = Connection::open_in_memory();
    if (!connection)
    {
        return std::unexpected(std::move(connection.error()));
    }
    if (auto enabled = connection->execute_batch("PRAGMA foreign_keys = ON; PRAGMA secure_delete = ON"); !enabled)
    {
        return std::unexpected(std::move(enabled.error()));
    }
    if (auto initialized = schema::initialize(*connection); !initialized)
    {
        return std::unexpected(std::move(initialized.error()));
    }
    std::unique_ptr<UidGenerator> uid_generator;
    try
    {
        uid_generator = std::make_unique<UidGenerator>();
    }
    catch (const std::exception& error)
    {
        // Seeding throws if the system has no random source
        return std::unexpected(DataError{.message = std::string("cannot seed the UUID generator: ") + error.what()});
    }
    return Database{std::move(*connection), std::move(uid_generator)};
}

Database::Database(Connection connection, std::unique_ptr<UidGenerator> uid_generator)
    : connection_(std::move(connection)), uid_generator_(std::move(uid_generator))
{
}

Database::Database(Database&& other) noexcept = default;
Database& Database::operator=(Database&& other) noexcept = default;
Database::~Database() = default;

std::string Database::next_uid()
{
    return uid_generator_->next();
}

} // namespace ben::data
