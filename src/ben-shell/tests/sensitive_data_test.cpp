#include "sensitive_data.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <vector>

// Every secret in these tests is made up: a shape, never a working credential.
namespace
{

using ben::shell::count_sensitive;
using ben::shell::redact_sensitive;
using ben::shell::withholds_output;

std::string redacted(std::string_view text)
{
    return redact_sensitive(text).text;
}

constexpr std::string_view kToken = "[redacted: token]";
constexpr std::string_view kPassword = "[redacted: password]";
constexpr std::string_view kSecret = "[redacted: secret]";
constexpr std::string_view kKey = "[redacted: private key]";

// ---- Private keys

TEST(SensitiveData, APrivateKeyBlockIsReplacedWhole)
{
    const std::string key =
        "-----BEGIN RSA PRIVATE KEY-----\nMIIEowIBAAKCAQEA0123456789\nabcdefghijklmnop\n-----END RSA PRIVATE KEY-----";
    EXPECT_EQ(redacted("before\n" + key + "\nafter"), "before\n" + std::string(kKey) + "\nafter");
    EXPECT_EQ(redact_sensitive(key).count, 1U);
    for (const std::string_view kind :
         {"OPENSSH PRIVATE KEY", "EC PRIVATE KEY", "PRIVATE KEY", "PGP PRIVATE KEY BLOCK"})
    {
        const std::string block = std::format("-----BEGIN {}-----\nAAAA\n-----END {}-----", kind, kind);
        EXPECT_EQ(redacted(block), kKey) << kind;
    }
}

TEST(SensitiveData, AnUnfinishedPrivateKeyIsReplacedToTheEndOfTheText)
{
    EXPECT_EQ(redacted("head\n-----BEGIN PRIVATE KEY-----\nMIIE\nstill key"), "head\n" + std::string(kKey));
}

TEST(SensitiveData, CertificatesAndPublicKeysAreNotPrivateKeys)
{
    const std::string text =
        "-----BEGIN CERTIFICATE-----\nMIID\n-----END CERTIFICATE-----\n-----BEGIN PUBLIC KEY-----\nMFww\n-----END "
        "PUBLIC KEY-----";
    EXPECT_EQ(redacted(text), text);
}

TEST(SensitiveData, ABeginLineThatIsNotATitleIsNotAKey)
{
    // The dashes are not on the same line.
    EXPECT_EQ(redacted("-----BEGIN\nPRIVATE KEY-----"), "-----BEGIN\nPRIVATE KEY-----");
    EXPECT_EQ(redacted("-----BEGIN "), "-----BEGIN ");
}

// ---- Tokens of known shapes

TEST(SensitiveData, TokensOfKnownShapesAreReplaced)
{
    const std::vector<std::string> tokens{
        "AKIAIOSFODNN7EXAMPLE",
        "ASIAIOSFODNN7EXAMPLE",
        "ghp_" + std::string(36, 'a'),
        "gho_" + std::string(36, 'B'),
        "github_pat_" + std::string(22, 'c') + "_" + std::string(30, 'D'),
        "glpat-" + std::string(20, 'x'),
        "xoxb-123456789012-abcdefghijkl",
        "AIza" + std::string(35, 'k'),
        "sk-ant-api03-" + std::string(30, 'z'),
        "sk-proj-" + std::string(24, '1'),
        "sk_live_" + std::string(24, 'q'),
        "rk_test_" + std::string(16, 'r'),
        "npm_" + std::string(36, 'n'),
        "ya29." + std::string(30, 'g'),
        "https://hooks.slack.com/services/T0000000/B0000000/XXXXXXXXXXXXXXXXXXXXXXXX",
        "eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0NTY3ODkwIn0.abcdefghij1234_-xyz",
    };
    for (const std::string& token : tokens)
    {
        const std::string result = redacted("found " + token + " in the log");
        EXPECT_EQ(result.find(token.substr(token.size() / 2)), std::string::npos) << token;
        EXPECT_NE(result.find(kToken), std::string::npos) << token;
        EXPECT_TRUE(result.starts_with("found ")) << token;
        EXPECT_TRUE(result.ends_with(" in the log")) << token;
    }
}

TEST(SensitiveData, AShapeThatIsTooShortOrInsideAWordIsNotAToken)
{
    for (const std::string_view text :
         {"AKIA123", "ghp_short", "sk-short", "xoxb-1", "eyJabc.def.ghi", "taskAKIAIOSFODNN7EXAMPLE",
          "disk-usage-of-the-whole-filesystem-is-high", "task-1234567890123456789012345", "npm_audit_fix"})
    {
        EXPECT_EQ(redacted(text), text) << text;
    }
}

TEST(SensitiveData, HashesAndIdentifiersAreNotSecrets)
{
    for (const std::string_view text :
         {"commit 3f786850e387550fdab836ed7e6dc881de23001b",
          "sha256:e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "550e8400-e29b-41d4-a716-446655440000", "/usr/lib/x86_64-linux-gnu/libc.so.6", "build 20261218-1"})
    {
        EXPECT_EQ(redacted(text), text) << text;
    }
}

// ---- Authorization headers

TEST(SensitiveData, AuthorizationValuesAreReplacedAndTheHeaderKept)
{
    EXPECT_EQ(
        redacted("curl -H \"Authorization: Bearer abcdef0123456789\" https://x"),
        "curl -H \"Authorization: Bearer " + std::string(kToken) + "\" https://x");
    EXPECT_EQ(redacted("Authorization: Basic dXNlcjpwYXNzd29yZA=="), "Authorization: Basic " + std::string(kToken));
    EXPECT_EQ(redacted("authorization=abcdefgh1234"), "authorization=" + std::string(kToken));
    EXPECT_EQ(redacted("Proxy-Authorization: Basic dXNlcjpwYXNz"), "Proxy-Authorization: Basic " + std::string(kToken));
    EXPECT_EQ(redacted("Got Bearer abcdefghijkl back"), "Got Bearer " + std::string(kToken) + " back");
}

TEST(SensitiveData, AnAuthorizationHeaderAndATokenInItCountOnce)
{
    const std::string text = "Authorization: Bearer ghp_" + std::string(36, 'a');
    EXPECT_EQ(redact_sensitive(text).count, 1U);
    EXPECT_EQ(redacted(text), "Authorization: Bearer " + std::string(kToken));
}

TEST(SensitiveData, ShortOrAbsentAuthorizationValuesAreLeftAlone)
{
    for (const std::string_view text :
         {"Authorization: Bearer x", "Bearer", "bearer of bad news", "Authorization required", "authorization: none"})
    {
        EXPECT_EQ(redacted(text), text) << text;
    }
}

// ---- URLs and -u

TEST(SensitiveData, ThePasswordInAUrlIsReplaced)
{
    EXPECT_EQ(
        redacted("psql postgres://app:s3cret@db.example.com:5432/prod"),
        "psql postgres://app:" + std::string(kPassword) + "@db.example.com:5432/prod");
    EXPECT_EQ(redacted("https://:abc123@host/x"), "https://:" + std::string(kPassword) + "@host/x");
    EXPECT_EQ(redacted("ftp://u:pa:ss@host"), "ftp://u:" + std::string(kPassword) + "@host");
}

TEST(SensitiveData, AUrlWithoutAPasswordIsLeftAlone)
{
    for (const std::string_view text :
         {"https://example.com:8080/path", "git clone https://token@github.com/x/y", "ssh://git@host/repo.git",
          "http://localhost:3000", "https://example.com/a@b:c"})
    {
        EXPECT_EQ(redacted(text), text) << text;
    }
}

TEST(SensitiveData, TheUserFlagsPasswordIsReplaced)
{
    EXPECT_EQ(redacted("curl -u admin:hunter2 https://x"), "curl -u admin:" + std::string(kPassword) + " https://x");
    EXPECT_EQ(redacted("curl --user bob:pw1 x"), "curl --user bob:" + std::string(kPassword) + " x");
    EXPECT_EQ(redacted("curl --user=bob:pw1 x"), "curl --user=bob:" + std::string(kPassword) + " x");
    EXPECT_EQ(redacted("curl -u 'bob:pw 1' x"), "curl -u 'bob:" + std::string(kPassword) + "' x")
        << "the whole quoted value";
    EXPECT_EQ(redacted("curl -uadmin:hunter2 x"), "curl -uadmin:" + std::string(kPassword) + " x") << "attached";
    EXPECT_EQ(redacted("curl --user bob:my\\ pass x"), "curl --user bob:" + std::string(kPassword) + " x");
}

TEST(SensitiveData, OtherUsesOfDashUAreLeftAlone)
{
    for (const std::string_view text :
         {"docker run -u 1000:1000 img", "sort -u file", "git push -u origin main", "curl -u admin x", "ls -ult",
          "mount -o user=bob"})
    {
        EXPECT_EQ(redacted(text), text) << text;
    }
}

// ---- Assignments

TEST(SensitiveData, AssignmentsWhoseNameSaysSecretAreReplaced)
{
    EXPECT_EQ(redacted("PASSWORD=hunter2"), "PASSWORD=" + std::string(kPassword));
    EXPECT_EQ(redacted("export API_TOKEN=abc123"), "export API_TOKEN=" + std::string(kToken));
    EXPECT_EQ(redacted("export PGPASSWORD=abc"), "export PGPASSWORD=" + std::string(kPassword));
    EXPECT_EQ(redacted("db.password = \"p@ss\""), "db.password = \"" + std::string(kPassword) + "\"");
    EXPECT_EQ(
        redacted("{\"password\": \"x1\", \"user\": \"a\"}"),
        "{\"password\": \"" + std::string(kPassword) + "\", \"user\": \"a\"}");
    EXPECT_EQ(redacted("\"api_key\":\"abcdef\""), "\"api_key\":\"" + std::string(kToken) + "\"");
    EXPECT_EQ(redacted("secret = 'abc'"), "secret = '" + std::string(kSecret) + "'");
    EXPECT_EQ(redacted("SECRET_KEY_BASE=abc123def"), "SECRET_KEY_BASE=" + std::string(kSecret));
    EXPECT_EQ(
        redacted("AWS_SECRET_ACCESS_KEY=wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY"),
        "AWS_SECRET_ACCESS_KEY=" + std::string(kSecret));
    EXPECT_EQ(redacted("client-secret: Zx81kqPw"), "client-secret: " + std::string(kSecret));
    EXPECT_EQ(redacted("passphrase=correct horse"), "passphrase=" + std::string(kPassword) + " horse");
}

TEST(SensitiveData, ACommandLineFlagWithASeparateValueIsReplaced)
{
    EXPECT_EQ(
        redacted("mytool --password hunter2 --verbose"), "mytool --password " + std::string(kPassword) + " --verbose");
    EXPECT_EQ(redacted("mytool --password=hunter2"), "mytool --password=" + std::string(kPassword));
    EXPECT_EQ(redacted("mytool --api-key abc123"), "mytool --api-key " + std::string(kToken));
    EXPECT_EQ(redacted("mytool --token"), "mytool --token");
    EXPECT_EQ(redacted("mytool --token --verbose"), "mytool --token --verbose");
}

TEST(SensitiveData, AQueryParameterEndsAtTheNextOne)
{
    EXPECT_EQ(redacted("GET /x?token=abc123&b=2"), "GET /x?token=" + std::string(kToken) + "&b=2");
}

TEST(SensitiveData, ValuesThatAreNoSecretsAreLeftAlone)
{
    for (const std::string_view text :
         {"PASSWORD=$DB_PASS",
          "password=${PASS}",
          "token=<your-token>",
          "password=",
          "password:",
          "Password: ",
          "max_tokens=100",
          "tokenizer=bert",
          "tokens: 20",
          "--password-file /etc/pw",
          "token_path=/x",
          "api_key=null",
          "secret=true",
          "password=****",
          "password=xxxxxx",
          "password: required",
          "password: authentication failed",
          "the password: incorrect again",
          "passwd: files systemd",
          "Password for alice",
          "reset your password",
          "the token is expired",
          "[redacted: password]",
          "password=[redacted: password]",
          "echo password"})
    {
        EXPECT_EQ(redacted(text), text) << text;
    }
}

TEST(SensitiveData, AColonValueMustLookLikeASecret)
{
    EXPECT_EQ(redacted("password: s3cretvalue"), "password: " + std::string(kPassword));
    EXPECT_EQ(redacted("password: Abcdefgh"), "password: " + std::string(kPassword));
    // In a sentence the value must look like a secret; on a line of its own, a configuration line, any word is one.
    EXPECT_EQ(redacted("see the password: abcdefgh please"), "see the password: abcdefgh please");
    EXPECT_EQ(redacted("see the password: ab1 please"), "see the password: ab1 please") << "too short to tell";
    EXPECT_EQ(redacted("password: abcdefgh"), "password: " + std::string(kPassword));
    EXPECT_EQ(
        redacted("db:\n  password: abcdefgh  # note\n  host: x"),
        "db:\n  password: " + std::string(kPassword) + "  # note\n  host: x");
    EXPECT_EQ(redacted("- token: abc"), "- token: " + std::string(kToken));
}

TEST(SensitiveData, SeveralValuesAndTheTextAroundThemArePreserved)
{
    const std::string text = "パスワード password=abc 日本語 token=def\nnext line\tPASSWORD=ghi!";
    const std::string expected = "パスワード password=" + std::string(kPassword) +
                                 " 日本語 token=" + std::string(kToken) +
                                 "\nnext line\tPASSWORD=" + std::string(kPassword) + "!";
    // A trailing `!` is part of the value.
    EXPECT_EQ(redacted(text), expected.substr(0, expected.size() - 1));
    EXPECT_EQ(redact_sensitive(text).count, 3U);
}

TEST(SensitiveData, ANameInsideAnotherWordOrAPathIsNotAnAssignment)
{
    for (const std::string_view text :
         {"cat /etc/passwd", "ls /var/secrets", "grep -r password .", "the secret: is out",
          "https://example.com/token/new"})
    {
        EXPECT_EQ(redacted(text), text) << text;
    }
}

// ---- Properties

TEST(SensitiveData, RedactingTwiceChangesNothingMore)
{
    for (const std::string_view text :
         {"PASSWORD=hunter2 and token=abc123 and Authorization: Bearer abcdef0123456789",
          "psql postgres://app:s3cret@db/x curl -u a:b x",
          "-----BEGIN PRIVATE KEY-----\nAAA\n-----END PRIVATE KEY-----",
          "found AKIAIOSFODNN7EXAMPLE and eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0NTY3ODkwIn0.abcdefghij1234"})
    {
        const std::string once = redacted(text);
        EXPECT_NE(once, text);
        EXPECT_EQ(redacted(once), once) << text;
        EXPECT_EQ(redact_sensitive(once).count, 0U) << text;
    }
}

TEST(SensitiveData, CountingChangesNothingAndAgreesWithRedacting)
{
    const std::string text = "token=abc123 password=hunter2 nothing here AKIAIOSFODNN7EXAMPLE";
    const std::string copy = text;
    EXPECT_EQ(count_sensitive(text), redact_sensitive(text).count);
    EXPECT_EQ(count_sensitive(text), 3U);
    EXPECT_EQ(text, copy);
    EXPECT_EQ(count_sensitive("plain text"), 0U);
    EXPECT_EQ(count_sensitive(""), 0U);
}

TEST(SensitiveData, NothingToFindLeavesTheTextUnchanged)
{
    for (const std::string_view text :
         {"", " ", "ls -la\n", "make: *** [Makefile:4: app] Error 1", "日本語のテキスト\n"})
    {
        const auto result = redact_sensitive(text);
        EXPECT_EQ(result.text, text);
        EXPECT_EQ(result.count, 0U);
    }
}

TEST(SensitiveData, InvalidUtf8AndOddBytesDoNotConfuseIt)
{
    const std::string text = std::string("password=\xff\xfe abc\0token=x", 24);
    const std::string result = redacted(text);
    EXPECT_NE(result.find(kPassword), std::string::npos);
    EXPECT_EQ(result.find('\xff'), std::string::npos);
}

TEST(SensitiveData, LargeAndAdversarialTextIsLinear)
{
    const auto started = std::chrono::steady_clock::now();
    std::string text;
    for (int round = 0; round < 40000; ++round)
    {
        text += "password token -----BEGIN :// -u --user Bearer ! authorization eyJ sk- ";
    }
    // No newline, no separator: nothing may be found, and nothing may take quadratic time.
    EXPECT_EQ(redact_sensitive(text).count, 0U);
    std::string one_line(2 * 1024 * 1024, 'a');
    EXPECT_EQ(redact_sensitive(one_line).count, 0U);
    std::string names;
    for (int round = 0; round < 100000; ++round)
    {
        names += "token_";
    }
    EXPECT_EQ(redact_sensitive(names).count, 0U);
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(10));
}

TEST(SensitiveData, AMegabyteOfMixedOutputIsRedactedInReasonableTime)
{
    const auto started = std::chrono::steady_clock::now();
    std::string text;
    for (int line = 0; line < 20000; ++line)
    {
        text += "line " + std::to_string(line) + ": ok token=abc" + std::to_string(line) + " done\n";
    }
    const auto result = redact_sensitive(text);
    EXPECT_EQ(result.count, 20000U);
    EXPECT_EQ(result.text.find("abc1"), std::string::npos);
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(10));
}

// ---- Commands that print secrets

TEST(WithholdsOutput, CommandsThatReadKnownSecretStoresAreNamed)
{
    for (const std::string_view command :
         {"cat ~/.ssh/id_rsa", "cat .env", "cat .env.local", "less /home/a/.aws/credentials", "sudo cat /etc/shadow",
          "echo hi | cat .netrc", "cat server.key", "cat 'secret.pem'", "grep x terraform.tfstate",
          "cat /proc/1/environ", "base64 id_ed25519", "cat ~/.docker/config.json", "tail -n 3 ~/.pgpass",
          "cat ~/.kube/config", "ls ~/.gnupg/private-keys-v1.d", "cat wp-config.php", "cat prod.tfvars",
          "head credentials.json"})
    {
        EXPECT_TRUE(withholds_output(command)) << command;
    }
}

TEST(WithholdsOutput, CommandsThatPrintTheEnvironmentOrAskForSecretsAreNamed)
{
    for (const std::string_view command :
         {"printenv",
          "printenv HOME",
          "env",
          "export",
          "export -p",
          "declare -x",
          "set",
          "history",
          "history | grep x",
          "pass show web/x",
          "gopass show x",
          "op read op://vault/item/password",
          "vault kv get secret/x",
          "aws configure get aws_secret_access_key",
          "aws secretsmanager get-secret-value --secret-id x",
          "aws ssm get-parameter --name x --with-decryption",
          "gcloud auth print-access-token",
          "az account get-access-token",
          "az keyvault secret show --name x",
          "gpg --decrypt file.gpg",
          "cat a | gpg -d",
          "kubectl get secret x -o yaml",
          "kubectl describe secrets",
          "kubectl config view --raw",
          "sops -d secrets.enc.yaml",
          "security find-generic-password -s x",
          "secret-tool lookup user x",
          "sudo printenv",
          "FOO=1 printenv"})
    {
        EXPECT_TRUE(withholds_output(command)) << command;
    }
}

TEST(WithholdsOutput, OrdinaryCommandsAreNot)
{
    for (const std::string_view command :
         {"ls",
          "ls -la ~/.ssh",
          "cat ~/.ssh/id_rsa.pub",
          "cat README.md",
          "export PATH=/x:$PATH",
          "env FOO=1 make",
          "set -e",
          "kubectl get pods",
          "aws s3 ls",
          "git status",
          "ssh-keygen -l -f id_rsa.pub",
          "echo environment",
          "cat notes.txt",
          "make",
          "gpg --list-keys",
          "history_size=1 make",
          "cd .ssh",
          "docker ps",
          "vault status",
          ""})
    {
        EXPECT_FALSE(withholds_output(command)) << command;
    }
}

TEST(WithholdsOutput, EverySegmentOfACompoundCommandIsChecked)
{
    EXPECT_TRUE(withholds_output("cd /tmp && cat .env"));
    EXPECT_TRUE(withholds_output("echo a; printenv; echo b"));
    EXPECT_TRUE(withholds_output("(cat .env)"));
    EXPECT_TRUE(withholds_output("cat `echo .env`"));
    EXPECT_FALSE(withholds_output("cd /tmp && ls && echo done"));
}

// ---- Gaps found by the S6b security review (D-75)

TEST(SensitiveDataReview, AnAuthorizationSchemeOfAnyNameStillHidesItsCredential)
{
    EXPECT_EQ(redacted("Authorization: ApiKey abcdef123456"), "Authorization: ApiKey " + std::string(kToken));
    EXPECT_EQ(redacted("Authorization: Basic dXNlcjpwYXNz"), "Authorization: Basic " + std::string(kToken));
    EXPECT_EQ(
        redacted("Proxy-Authorization: Bearer abcdefgh12345678"), "Proxy-Authorization: Bearer " + std::string(kToken));
    EXPECT_EQ(
        redacted("curl -H 'Authorization:Bearer abcdefgh12345678' x"),
        "curl -H 'Authorization:Bearer " + std::string(kToken) + "' x");
    EXPECT_EQ(
        redacted("{\"Authorization\": \"token abcdef123456\"}"),
        "{\"Authorization\": \"token " + std::string(kToken) + "\"}");
    EXPECT_EQ(
        redacted("curl -H \"X-API-Key: abc123def456\" x"), "curl -H \"X-API-Key: " + std::string(kToken) + "\" x");
    EXPECT_EQ(
        redacted("curl --oauth2-bearer abcdefgh12345678 x"), "curl --oauth2-bearer " + std::string(kToken) + " x");
}

TEST(SensitiveDataReview, CredentialsInUrlsInAnyEncodingAreHidden)
{
    EXPECT_EQ(
        redacted("git clone https://me:p%40ss%3Aw%2Frd@host/x.git"),
        "git clone https://me:" + std::string(kPassword) + "@host/x.git");
    EXPECT_EQ(redacted("https://me%40mail.com:pw123@h/x"), "https://me%40mail.com:" + std::string(kPassword) + "@h/x");
    EXPECT_EQ(redacted("redis://:hunter2@h:6379"), "redis://:" + std::string(kPassword) + "@h:6379");
    EXPECT_EQ(redacted("postgres://u:pw@/db"), "postgres://u:" + std::string(kPassword) + "@/db");
    EXPECT_EQ(redacted("https://abcdefghij0123456789klmnop@host/x"), "https://" + std::string(kToken) + "@host/x")
        << "a token as the user";
    EXPECT_EQ(redacted("https://alice@host/x"), "https://alice@host/x");
    EXPECT_EQ(
        redacted("GET /x?access_token=abc123&y=1 HTTP/1.1"),
        "GET /x?access_token=" + std::string(kToken) + "&y=1 HTTP/1.1");
    EXPECT_EQ(
        redacted("GET /x?X-Amz-Signature=0123abcd4567&X-Amz-Credential=AKI%2F2024"),
        "GET /x?X-Amz-Signature=" + std::string(kSecret) + "&X-Amz-Credential=" + std::string(kSecret));
    EXPECT_EQ(redacted("Server=db;Pwd=abc123;Uid=sa"), "Server=db;Pwd=" + std::string(kPassword) + ";Uid=sa");
}

TEST(SensitiveDataReview, QuotingAndEscapingDoNotSplitAValue)
{
    EXPECT_EQ(redacted("password='my pass phrase' x"), "password='" + std::string(kPassword) + "' x");
    EXPECT_EQ(redacted("password=\"my pass phrase\" x"), "password=\"" + std::string(kPassword) + "\" x");
    EXPECT_EQ(redacted("password=my\\ pass\\ phrase x"), "password=" + std::string(kPassword) + " x");
    EXPECT_EQ(redacted("--password \"two words\" x"), "--password \"" + std::string(kPassword) + "\" x");
    EXPECT_EQ(redacted("{\"password\" : \"a b c\"}"), "{\"password\" : \"" + std::string(kPassword) + "\"}");
    EXPECT_EQ(redacted("export TOKEN=$'abc123'"), "export TOKEN=$'" + std::string(kToken) + "'");
    EXPECT_EQ(redacted("bash -c 'curl -u me:hunter2'"), "bash -c 'curl -u me:" + std::string(kPassword) + "'");
}

TEST(SensitiveDataReview, AReferenceToAVariableIsNoSecretButAnOddValueIs)
{
    for (const std::string_view text :
         {"password=$HOME", "password=${DB_PASS}", "password=$(cat f)", "password=$1", "password=%DB_PASS%"})
    {
        EXPECT_EQ(redacted(text), text) << text;
    }
    EXPECT_EQ(redacted("password=%abc123"), "password=" + std::string(kPassword));
    EXPECT_EQ(redacted("password=$"), "password=" + std::string(kPassword));
    EXPECT_EQ(redacted("password=$9abc"), "password=" + std::string(kPassword));
}

TEST(SensitiveDataReview, OnlyBensWholeMarkerCountsAsAlreadyRedacted)
{
    EXPECT_EQ(redacted("password=[redactedXYZ123abc]"), "password=" + std::string(kPassword) + "]")
        << "a value that merely starts so";
    EXPECT_EQ(
        redacted("password=[redacted: password] token=abc123"),
        "password=[redacted: password] token=" + std::string(kToken));
    EXPECT_EQ(redacted(redacted("password=hunter2 token=abc123")), redacted("password=hunter2 token=abc123"));
}

TEST(SensitiveDataReview, PasswordsGivenToProgramsByAFlagAreHidden)
{
    EXPECT_EQ(redacted("mysql -u root -phunter2 db"), "mysql -u root -p" + std::string(kPassword) + " db");
    EXPECT_EQ(redacted("mysqldump -p'my pw' db"), "mysqldump -p'" + std::string(kPassword) + "' db");
    EXPECT_EQ(redacted("mysql -u root -p db"), "mysql -u root -p db") << "-p alone asks for the password";
    EXPECT_EQ(redacted("sshpass -p hunter2 ssh h"), "sshpass -p " + std::string(kPassword) + " ssh h");
    EXPECT_EQ(redacted("docker login -u me -p s3cr3t reg"), "docker login -u me -p " + std::string(kPassword) + " reg");
    EXPECT_EQ(redacted("docker run -p 8080:80 img"), "docker run -p 8080:80 img") << "a port, not a password";
    EXPECT_EQ(redacted("redis-cli -a pw123 ping"), "redis-cli -a " + std::string(kPassword) + " ping");
    EXPECT_EQ(redacted("unzip -P secret1 a.zip"), "unzip -P " + std::string(kPassword) + " a.zip");
    EXPECT_EQ(
        redacted("openssl enc -aes256 -pass pass:hunter2 -in a"),
        "openssl enc -aes256 -pass pass:" + std::string(kPassword) + " -in a");
    EXPECT_EQ(
        redacted("openssl rsa -passin pass:hunter2 -in k"),
        "openssl rsa -passin pass:" + std::string(kPassword) + " -in k");
    EXPECT_EQ(redacted("MYSQL_PWD=abc123 mysql x"), "MYSQL_PWD=" + std::string(kPassword) + " mysql x");
    EXPECT_EQ(redacted("ls -p /tmp"), "ls -p /tmp");
}

TEST(SensitiveDataReview, AValueSetByPositionalArgumentsIsHidden)
{
    EXPECT_EQ(
        redacted("aws configure set aws_secret_access_key abcd1234efgh"),
        "aws configure set aws_secret_access_key " + std::string(kSecret));
    EXPECT_EQ(
        redacted("npm config set //reg/:_authToken abc123def"),
        "npm config set //reg/:_authToken " + std::string(kToken));
    EXPECT_EQ(redacted("git set token"), "git set token") << "no value, nothing to hide";
}

TEST(SensitiveDataReview, NamesThatAreOnlyLookAlikesAreLeftAlone)
{
    for (const std::string_view text :
         {"PWD=/home/alice", "bypass=1", "OLDPWD=/tmp", "pass=", "pw: ", "compass=north", "spwd=1"})
    {
        EXPECT_EQ(redacted(text), text) << text;
    }
    EXPECT_EQ(redacted("pass=hunter2"), "pass=" + std::string(kPassword));
}

TEST(SensitiveDataReview, TheBodyOfAKeyWithoutItsHeaderIsHidden)
{
    // What Ben stores of a long output keeps its start and its end: a key's body can outlive its BEGIN line.
    const std::string line = "MIIEvQIBADANBgkqhkiG9w0BAQEFAASCBKcwggSjAgEAAoIBAQC7VJTUt9Us8cKj";
    const std::string body = line + "\n" + line + "\n" + line + "\n" + line + "\nZg==\n";
    EXPECT_EQ(
        redacted("[... 10 bytes omitted ...]\n" + body + "-----END PRIVATE KEY-----\n"),
        "[... 10 bytes omitted ...]\n" + std::string(kSecret) + "\n-----END PRIVATE KEY-----\n");
    EXPECT_EQ(redacted(line + "\r\n" + line + "\r\n" + line + "\r\n"), std::string(kSecret) + "\r\n");
    // Two lines are no body, a hash list is no key, and a sentence is no base64.
    EXPECT_EQ(redacted(line + "\n" + line + "\nthe end\n"), line + "\n" + line + "\nthe end\n");
    std::string hashes;
    for (int number = 0; number < 20; ++number)
    {
        hashes += std::format("{:040x}\n", 0x1234567890abcdefULL * static_cast<unsigned long long>(number + 1));
    }
    EXPECT_EQ(redacted(hashes), hashes);
    EXPECT_EQ(
        redacted("the quick brown fox jumps over the lazy dog and keeps running far away\nand again\nand once more\n"),
        "the quick brown fox jumps over the lazy dog and keeps running far away\nand again\nand once more\n");
}

TEST(SensitiveDataReview, AKeyThatIsCutOffIsHiddenToTheCut)
{
    EXPECT_EQ(
        redacted("a\n-----BEGIN OPENSSH PRIVATE KEY-----\nb3BlbnNzaC1rZXktdjEAAAAA\n"), "a\n" + std::string(kKey));
    EXPECT_EQ(redacted("-----BEGIN PRIVATE KEY-----\\nMIIE\\n-----END PRIVATE KEY-----\\n"), std::string(kKey) + "\\n");
}

TEST(SensitiveDataReview, WhatIsLeftOfATokenAtACutIsStillHidden)
{
    // The head of a long output ends where Ben's omission line begins; what stood there was cut mid-token.
    EXPECT_EQ(
        redacted("key ghp_abcdefghijklmnop\n[... 5000 bytes omitted ...]\nrest"),
        "key " + std::string(kToken) + "\n[... 5000 bytes omitted ...]\nrest");
    EXPECT_EQ(redacted("AKIAIOSFODNN7EX"), kToken);
    EXPECT_EQ(redacted("sk-ant-api03-abcdefghij"), kToken);
    // Not at a cut, a short run after a prefix is an ordinary word.
    EXPECT_EQ(redacted("ghp_abc12345 more text"), "ghp_abc12345 more text");
    EXPECT_EQ(redacted("see sk-learn docs"), "see sk-learn docs");
}

TEST(SensitiveDataReview, MoreTokenShapesAreKnown)
{
    // The two shapes that a code host's secret scanner reports (a DigitalOcean and a SendGrid token) are built here
    // from their parts, never written out: a literal in the exact format of a real token is reported even when it is
    // made up. The built ones keep the full length and character set of the real shape.
    const std::vector<std::string> tokens{
        "pypi-AgEIcHlwaS5vcmcCJDEyMzQ1Njc4OTBhYmNkZWZnaGlqa2xtbm9w",
        "hf_abcdefghijklmnopqrstuvwxyz012345",
        "dop_v1_SyntheticTestValueNotARealToken000000000000",
        "dop_v1_" + std::string(64, 'a'),
        "shpat_0123456789abcdef0123456789ab",
        "xapp-1-A0123456789-0123456789-abcdef",
        "SG." + std::string(22, 'a') + "." + std::string(43, 'b'),
    };
    for (const std::string& token : tokens)
    {
        EXPECT_EQ(redacted("x " + token + " y"), "x " + std::string(kToken) + " y") << token;
    }
}

TEST(SensitiveDataReview, SpansThatOverlapAreOneRedaction)
{
    // A URL password inside the value of a name that says secret, a token inside a header: one marker, whole.
    const std::string text = "secret=https://me:abc123@host/x?token=zz Authorization: Bearer abcdefgh12345678";
    const std::string result = redacted(text);
    for (const std::string_view leaked : {"abc123", "abcdefgh12345678"})
    {
        EXPECT_EQ(result.find(leaked), std::string::npos) << leaked << " in " << result;
    }
}

TEST(SensitiveDataReview, NoMixtureOfSecretsLeaksOrChangesOnASecondPass)
{
    // Each sample: a text, and the secret in it.
    struct Sample
    {
        std::string text;
        std::string secret;
    };
    const std::vector<Sample> samples{
        {"password=Zx9hunterQ", "Zx9hunterQ"},
        {"Authorization: Bearer Qq8abcdefghijk", "Qq8abcdefghijk"},
        {"curl -u me:Wp7secretpw host", "Wp7secretpw"},
        {"https://me:Rt5urlpassword@host/x", "Rt5urlpassword"},
        {"ghp_abcdefghijklmnopqrstuvwxyz0123456789", "abcdefghijklmnopqrstuvwxyz0123456789"},
        {"AKIAIOSFODNN7EXAMPLE", "IOSFODNN7EXAMPLE"},
        {"\"api_key\": \"Hj3quotedkeyvalue\"", "Hj3quotedkeyvalue"},
        {"-----BEGIN PRIVATE KEY-----\nKk4keybodyline\n-----END PRIVATE KEY-----", "Kk4keybodyline"},
        {"mysql -pPl6mysqlpw db", "Pl6mysqlpw"},
        {"token: Mn2yamltoken", "Mn2yamltoken"},
        {"eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiJ4eHh4eHgifQ.abcdefghijkLMN", "eyJzdWIiOiJ4eHh4eHgifQ"},
        {"export SECRET_KEY='Vb1 with spaces'", "Vb1 with spaces"},
    };
    const std::vector<std::string> separators{" ", "\n", "&", "\"", "'", ";", "\t", " && ", "\n\n  ", ",", ")"};
    std::uint64_t state = 0x9E3779B97F4A7C15ULL;
    const auto next = [&state](std::size_t bound)
    {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<std::size_t>((state >> 33) % bound);
    };
    for (int round = 0; round < 3000; ++round)
    {
        std::string text;
        std::vector<std::string> secrets;
        for (std::size_t count = 1 + next(4); count > 0; --count)
        {
            const Sample& sample = samples[next(samples.size())];
            text += sample.text;
            secrets.push_back(sample.secret);
            text += separators[next(separators.size())];
            if (next(3) == 0)
            {
                text += "plain words and numbers 12345\n";
            }
        }
        const std::string once = redacted(text);
        for (const std::string& secret : secrets)
        {
            ASSERT_EQ(once.find(secret), std::string::npos) << secret << " leaked from " << text << " as " << once;
        }
        ASSERT_EQ(redacted(once), once) << "not stable for " << text;
        ASSERT_EQ(count_sensitive(once), 0U) << once;
    }
}

TEST(SensitiveDataReview, NewScannersStayLinearOnAdversarialText)
{
    const auto elapsed = [](const std::string& text)
    {
        const auto start = std::chrono::steady_clock::now();
        static_cast<void>(redact_sensitive(text));
        return std::chrono::steady_clock::now() - start;
    };
    std::string flags;
    std::string lines;
    std::string setters;
    for (int number = 0; number < 15000; ++number)
    {
        flags += "mysql -p -p -p docker login -p -p sshpass -p zip -P ";
        lines += "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
                 "AAAAAAAAAAAAAA\n";
        setters += "set set set token set password set secret\n";
    }
    for (const std::string* text : {&flags, &lines, &setters})
    {
        EXPECT_LT(elapsed(*text), std::chrono::seconds(5)) << text->substr(0, 20);
    }
    std::string one_line(2'000'000, 'x');
    EXPECT_LT(elapsed("mysql " + one_line), std::chrono::seconds(5));
    EXPECT_LT(elapsed(std::string(300'000, '\n') + "password:"), std::chrono::seconds(5));
}

// ---- Commands that reach a secret store, by any wrapper

TEST(WithholdsOutputReview, ARunnerAroundTheCommandDoesNotHideIt)
{
    for (const std::string_view command :
         {"sudo -u root printenv",
          "sudo -E env",
          "env -i A=1 printenv",
          "time printenv",
          "{ printenv; }",
          "! printenv",
          "if true; then printenv; fi",
          "timeout 5 printenv",
          "nice -n 5 pass show x",
          "nohup printenv",
          "exec printenv",
          "bash -c \"printenv | head\"",
          "sh -c 'cat ~/.ssh/id_rsa'",
          "ssh host printenv",
          "ssh -p 22 host cat .env",
          "eval printenv",
          "watch -n 5 printenv",
          "env",
          "sudo env",
          "docker exec c env",
          "kubectl exec p -- printenv",
          "docker inspect c",
          "stdbuf -oL printenv",
          "xargs -I{} printenv",
          "find / -name x -exec printenv ';'"})
    {
        EXPECT_TRUE(withholds_output(command)) << command;
    }
}

TEST(WithholdsOutputReview, PrintingASecretVariableIsAnAccessToTheSecret)
{
    for (const std::string_view command :
         {"echo $API_TOKEN", "echo \"${GITHUB_TOKEN}\"", "printf '%s' $DB_PASSWORD", "echo x $AWS_SECRET_ACCESS_KEY y",
          "echo $PGPASSWORD"})
    {
        EXPECT_TRUE(withholds_output(command)) << command;
    }
    for (const std::string_view command :
         {"echo $HOME", "echo $PATH", "echo ${USER}", "echo $TOKENIZER_DIR", "curl -H \"A: $TOKEN\" host"})
    {
        EXPECT_FALSE(withholds_output(command)) << command;
    }
}

TEST(WithholdsOutputReview, QuotingRedirectsAndGlobsDoNotHideAFile)
{
    for (const std::string_view command :
         {"cat ~/.ssh/*",
          "cat ~/.ssh/id_ed25519",
          "cat '.env'",
          "cat \".env\"",
          "cat .e\"\"nv",
          "cat .e\\nv",
          "cat < ~/.netrc",
          "cat \"$HOME/.netrc\"",
          "less ~/.password-store/x.gpg",
          "cat ~/.git-credentials",
          "cat ~/.kube/config",
          "cat ~/.aws/credentials",
          "cat ~/.aws/*",
          "cat ~/.config/gh/hosts.yml",
          "cat ~/.gnupg/private-keys-v1.d/x.key",
          "echo hi && cat .env",
          "ls; cat .env | head",
          "echo $(cat .env)",
          "echo \"$(< .env)\"",
          "true\ncat .env",
          "cat .env > /dev/null",
          "tail -n 5 ~/.docker/config.json",
          "strings /proc/self/environ",
          "cat ~/.vault-token"})
    {
        EXPECT_TRUE(withholds_output(command)) << command;
    }
}

TEST(WithholdsOutputReview, FilesThatHoldNoSecretAreNot)
{
    for (const std::string_view command :
         {"cat ~/.ssh/known_hosts", "cat ~/.ssh/config", "cat ~/.ssh/id_ed25519.pub", "cat ~/.aws/config", "ls ~/.ssh",
          "git commit -m \"pass the test\"", "echo set", "man history", "grep pass file", "ls .envrc",
          "cat environment.md", "cat notes.txt | grep password", "find . -name '*.md'", "docker ps", "terraform plan",
          "npm install", "gh pr list"})
    {
        EXPECT_FALSE(withholds_output(command)) << command;
    }
}

TEST(WithholdsOutputReview, MoreSecretToolsAreKnown)
{
    for (const std::string_view command :
         {"gh auth token", "gh auth status --show-token", "heroku config", "doppler secrets", "terraform output",
          "terraform show", "terraform state pull", "npm token list", "npm config get //reg/:_authToken",
          "pulumi config get x --show-secrets", "docker compose config", "podman inspect x"})
    {
        EXPECT_TRUE(withholds_output(command)) << command;
    }
}

} // namespace
