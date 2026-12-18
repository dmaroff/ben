#include "sensitive_data.hpp"

#include <gtest/gtest.h>

#include <chrono>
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
    for (const std::string_view kind : {"OPENSSH PRIVATE KEY", "EC PRIVATE KEY", "PRIVATE KEY", "PGP PRIVATE KEY BLOCK"})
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
    const std::string text = "-----BEGIN CERTIFICATE-----\nMIID\n-----END CERTIFICATE-----\n-----BEGIN PUBLIC KEY-----\nMFww\n-----END "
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
    EXPECT_EQ(redacted("curl -u 'bob:pw 1' x"), "curl -u 'bob:" + std::string(kPassword) + " 1' x");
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
    EXPECT_EQ(redacted("{\"password\": \"x1\", \"user\": \"a\"}"), "{\"password\": \"" + std::string(kPassword) + "\", \"user\": \"a\"}");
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
    EXPECT_EQ(redacted("mytool --password hunter2 --verbose"), "mytool --password " + std::string(kPassword) + " --verbose");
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
         {"PASSWORD=$DB_PASS", "password=${PASS}", "token=<your-token>", "password=", "password:", "Password: ",
          "max_tokens=100", "tokenizer=bert", "tokens: 20", "--password-file /etc/pw", "token_path=/x", "api_key=null",
          "secret=true", "password=****", "password=xxxxxx", "password: required", "password: incorrect",
          "password: authentication failed", "passwd: files systemd", "Password for alice", "reset your password",
          "the token is expired", "[redacted: password]", "password=[redacted: password]", "echo password"})
    {
        EXPECT_EQ(redacted(text), text) << text;
    }
}

TEST(SensitiveData, AColonValueMustLookLikeASecret)
{
    EXPECT_EQ(redacted("password: s3cretvalue"), "password: " + std::string(kPassword));
    EXPECT_EQ(redacted("password: Abcdefgh"), "password: " + std::string(kPassword));
    EXPECT_EQ(redacted("password: abcdefgh"), "password: abcdefgh");
    EXPECT_EQ(redacted("password: ab1"), "password: ab1") << "too short to tell from a word";
}

TEST(SensitiveData, SeveralValuesAndTheTextAroundThemArePreserved)
{
    const std::string text = "パスワード password=abc 日本語 token=def\nnext line\tPASSWORD=ghi!";
    const std::string expected = "パスワード password=" + std::string(kPassword) + " 日本語 token=" + std::string(kToken) +
                                 "\nnext line\tPASSWORD=" + std::string(kPassword) + "!";
    // A trailing `!` is part of the value.
    EXPECT_EQ(redacted(text), expected.substr(0, expected.size() - 1));
    EXPECT_EQ(redact_sensitive(text).count, 3U);
}

TEST(SensitiveData, ANameInsideAnotherWordOrAPathIsNotAnAssignment)
{
    for (const std::string_view text :
         {"cat /etc/passwd", "ls /var/secrets", "grep -r password .", "the secret: is out", "https://example.com/token/new"})
    {
        EXPECT_EQ(redacted(text), text) << text;
    }
}

// ---- Properties

TEST(SensitiveData, RedactingTwiceChangesNothingMore)
{
    for (const std::string_view text :
         {"PASSWORD=hunter2 and token=abc123 and Authorization: Bearer abcdef0123456789",
          "psql postgres://app:s3cret@db/x curl -u a:b x", "-----BEGIN PRIVATE KEY-----\nAAA\n-----END PRIVATE KEY-----",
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
    for (const std::string_view text : {"", " ", "ls -la\n", "make: *** [Makefile:4: app] Error 1", "日本語のテキスト\n"})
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
          "echo hi | cat .netrc", "cat server.key", "cat 'secret.pem'", "grep x terraform.tfstate", "cat /proc/1/environ",
          "base64 id_ed25519", "cat ~/.docker/config.json", "tail -n 3 ~/.pgpass", "cat ~/.kube/config",
          "ls ~/.gnupg/private-keys-v1.d", "cat wp-config.php", "cat prod.tfvars", "head credentials.json"})
    {
        EXPECT_TRUE(withholds_output(command)) << command;
    }
}

TEST(WithholdsOutput, CommandsThatPrintTheEnvironmentOrAskForSecretsAreNamed)
{
    for (const std::string_view command :
         {"printenv", "printenv HOME", "env", "export", "export -p", "declare -x", "set", "history", "history | grep x",
          "pass show web/x", "gopass show x", "op read op://vault/item/password", "vault kv get secret/x",
          "aws configure get aws_secret_access_key", "aws secretsmanager get-secret-value --secret-id x",
          "aws ssm get-parameter --name x --with-decryption", "gcloud auth print-access-token", "az account get-access-token",
          "az keyvault secret show --name x", "gpg --decrypt file.gpg", "cat a | gpg -d", "kubectl get secret x -o yaml",
          "kubectl describe secrets", "kubectl config view --raw", "sops -d secrets.enc.yaml", "security find-generic-password -s x",
          "secret-tool lookup user x", "sudo printenv", "FOO=1 printenv"})
    {
        EXPECT_TRUE(withholds_output(command)) << command;
    }
}

TEST(WithholdsOutput, OrdinaryCommandsAreNot)
{
    for (const std::string_view command :
         {"ls", "ls -la ~/.ssh", "cat ~/.ssh/id_rsa.pub", "cat README.md", "export PATH=/x:$PATH", "env FOO=1 make",
          "set -e", "kubectl get pods", "aws s3 ls", "git status", "ssh-keygen -l -f id_rsa.pub", "echo environment",
          "cat notes.txt", "make", "gpg --list-keys", "history_size=1 make", "cd .ssh", "docker ps", "vault status", ""})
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

} // namespace
