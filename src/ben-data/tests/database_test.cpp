#include "ben/data/database.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace
{

using namespace ben::data;

TEST(Database, OpenInMemoryEnablesForeignKeys)
{
    // `.value()` throws if the database did not open, and GoogleTest reports the exception
    // as a failure.
    Database database = Database::open_in_memory().value();

    Statement pragma = database.connection().prepare("PRAGMA foreign_keys").value();
    ASSERT_TRUE(pragma.step().value()) << "foreign_keys pragma should be readable";

    EXPECT_EQ(pragma.column_int64(0), 1);
}

// The UUIDv7s that `Database` makes.

TEST(Database, MakesVersion7UuidsInTheStandardTextForm)
{
    Database database = Database::open_in_memory().value();
    const std::string uid = database.next_uid();

    ASSERT_EQ(uid.size(), 36U) << uid;
    for (std::size_t index = 0; index < uid.size(); ++index)
    {
        if (index == 8 || index == 13 || index == 18 || index == 23)
        {
            EXPECT_EQ(uid[index], '-') << uid;
        }
        else
        {
            // Lowercase hex.
            EXPECT_TRUE((uid[index] >= '0' && uid[index] <= '9') || (uid[index] >= 'a' && uid[index] <= 'f')) << uid;
        }
    }
    EXPECT_EQ(uid[14], '7') << "version 7: " << uid;
    EXPECT_NE(std::string("89ab").find(uid[19]), std::string::npos) << "RFC 9562 variant: " << uid;
}

TEST(Database, UuidsSortInCreationOrder)
{
    Database database = Database::open_in_memory().value();
    // Many fall in the same millisecond, where the order comes from the counter bits.
    std::vector<std::string> uids;
    for (int count = 0; count < 100'000; ++count)
    {
        uids.push_back(database.next_uid());
    }
    for (std::size_t index = 1; index < uids.size(); ++index)
    {
        ASSERT_LT(uids[index - 1], uids[index]) << "at " << index;
    }
    EXPECT_EQ(std::set<std::string>(uids.begin(), uids.end()).size(), uids.size());
}

TEST(Database, AMovedDatabaseKeepsItsOrder)
{
    Database first = Database::open_in_memory().value();
    const std::string before = first.next_uid();
    Database second = std::move(first);
    EXPECT_LT(before, second.next_uid());
}

} // namespace
