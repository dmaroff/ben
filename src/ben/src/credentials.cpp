// What every platform's credential store shares. Each platform's `OsKeyStore::get` and
// `OsKeyStore::set` are in a file of their own: credentials_secret_service.cpp on Linux and
// credentials_keychain.cpp on macOS.

#include "credentials.hpp"

#include <format>

namespace ben::app
{

std::string label(CredentialIdentity identity)
{
    return std::format("keyring:{}@{}", identity.user, identity.service);
}

std::string to_string(const StoreError& error)
{
    return std::format("cannot use the OS credential store: {}", error.reason);
}

OsKeyStore::OsKeyStore(CredentialIdentity identity) : service_(identity.service), user_(identity.user)
{
}

} // namespace ben::app
