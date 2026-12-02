/**
 * @file    admin_mode.cpp
 * @brief   Unit tests for the admin mode: hashing, default password, stored hash, password change.
 */
#include <Brigerad/Core/Log.h>
#include <gtest/gtest.h>
#include <utils/admin_mode.h>

#include <cctype>
#include <stdexcept>
#include <string>
#include <string_view>

using Frasy::AdminMode;
using Frasy::Sha256Hex;

namespace {
const std::string s_key {AdminMode::s_configKey};

/// The code under test logs; initialising twice in one process makes the file sink fail.
void initLogOnce()
{
    static const bool s_initialised = [] {
        Brigerad::Log::Init(false, true);
        return true;
    }();
    (void)s_initialised;
}

class AdminModeTest : public ::testing::Test {
protected:
    void SetUp() override { initLogOnce(); }

    nlohmann::json m_config = nlohmann::json::object();
    int            m_saves  = 0;
    bool           m_saveOk = true;
    AdminMode      m_admin {m_config, [this] {
        ++m_saves;
        return m_saveOk;
    }};
};
}    // namespace

TEST(Sha256, KnownVectors)
{
    EXPECT_EQ(Sha256Hex(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(Sha256Hex("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(Sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

// UTF-8 bytes, as the docs' PowerShell recipe hashes them: "é" is C3 A9.
TEST(Sha256, NonAscii)
{
    EXPECT_EQ(Sha256Hex("\xC3\xA9"),"4a99557e4033c3539de2eb65472017cad5f9557f7a0625a09f1c3f6e2ba69c4c");
}

// The whole view is hashed, not up to the first NUL.
TEST(Sha256, HashesEmbeddedNul)
{
    EXPECT_NE(Sha256Hex(std::string_view("abc\0", 4)), Sha256Hex("abc"));
}

TEST_F(AdminModeTest, LockedAtStart)
{
    EXPECT_FALSE(m_admin.IsUnlocked());
}

// The documented default, not just the constant.
TEST_F(AdminModeTest, DefaultPasswordIsFrasy)
{
    EXPECT_EQ(Sha256Hex(AdminMode::s_defaultPassword),
              "4fb205b867d54ec1151ab91a11f72e629a475007c7cc4421f0aa599700a3f409");
    EXPECT_TRUE(m_admin.Unlock("frasy"));
}

TEST_F(AdminModeTest, DefaultPasswordWithoutHash)
{
    EXPECT_FALSE(m_admin.Unlock("Frasy"));    // Case-sensitive.
    EXPECT_FALSE(m_admin.Unlock(""));
    EXPECT_FALSE(m_admin.IsUnlocked());
    EXPECT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword));
    EXPECT_TRUE(m_admin.IsUnlocked());
    EXPECT_FALSE(m_config.contains(s_key));    // Unlocking doesn't write the default.
}

TEST_F(AdminModeTest, StoredHashReplacesDefault)
{
    m_config[s_key] = Sha256Hex("bench");
    EXPECT_FALSE(m_admin.Unlock(AdminMode::s_defaultPassword));
    EXPECT_TRUE(m_admin.Unlock("bench"));
}

// A hash written by hand may be in uppercase.
TEST_F(AdminModeTest, StoredHashIgnoresCase)
{
    auto hash = Sha256Hex("bench");
    for (auto& c : hash) { c = static_cast<char>(std::toupper(static_cast<unsigned char>(c))); }
    m_config[s_key] = hash;
    EXPECT_TRUE(m_admin.Unlock("bench"));
}

TEST_F(AdminModeTest, MalformedHashFallsBackToDefault)
{
    const std::string hash = Sha256Hex("bench");
    for (const nlohmann::json& malformed : {nlohmann::json(42),
                                            nlohmann::json(nullptr),
                                            nlohmann::json(""),
                                            nlohmann::json(hash.substr(1)),
                                            nlohmann::json(hash + "0"),
                                            nlohmann::json("g" + hash.substr(1)),
                                            nlohmann::json::array({hash})}) {
        m_config[s_key] = malformed;
        EXPECT_FALSE(m_admin.Unlock("bench")) << malformed.dump();
        EXPECT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword)) << malformed.dump();
        m_admin.Lock();
    }
}

TEST_F(AdminModeTest, LockAndUnlockAgain)
{
    ASSERT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword));
    EXPECT_TRUE(m_admin.Unlock("wrong"));    // Already unlocked: stays so.
    m_admin.Lock();
    EXPECT_FALSE(m_admin.IsUnlocked());
    EXPECT_FALSE(m_admin.Unlock("wrong"));
    EXPECT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword));
}

TEST_F(AdminModeTest, SetPasswordRefusedWhileLocked)
{
    EXPECT_FALSE(m_admin.SetPassword("bench"));
    EXPECT_FALSE(m_config.contains(s_key));
    EXPECT_EQ(m_saves, 0);
}

TEST_F(AdminModeTest, SetPasswordRefusesEmpty)
{
    ASSERT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword));
    EXPECT_FALSE(m_admin.SetPassword(""));
    EXPECT_FALSE(m_config.contains(s_key));
    EXPECT_EQ(m_saves, 0);
}

TEST_F(AdminModeTest, SetPasswordStoresHashAndSaves)
{
    ASSERT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword));
    ASSERT_TRUE(m_admin.SetPassword("bench"));
    EXPECT_EQ(m_config.at(s_key), Sha256Hex("bench"));    // The hash, never the password.
    EXPECT_EQ(m_saves, 1);
    EXPECT_TRUE(m_admin.IsUnlocked());    // Changing it doesn't lock.

    m_admin.Lock();
    EXPECT_FALSE(m_admin.Unlock(AdminMode::s_defaultPassword));
    EXPECT_TRUE(m_admin.Unlock("bench"));

    // And again, over a stored hash.
    ASSERT_TRUE(m_admin.SetPassword("other"));
    m_admin.Lock();
    EXPECT_FALSE(m_admin.Unlock("bench"));
    EXPECT_TRUE(m_admin.Unlock("other"));
    EXPECT_EQ(m_saves, 2);
}

// Replaces a malformed entry instead of failing on it.
TEST_F(AdminModeTest, SetPasswordOverMalformedHash)
{
    m_config[s_key] = 42;
    ASSERT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword));
    ASSERT_TRUE(m_admin.SetPassword("bench"));
    m_admin.Lock();
    EXPECT_TRUE(m_admin.Unlock("bench"));
}

// A failed save keeps the previous password, in memory as on disk.
TEST_F(AdminModeTest, FailedSaveKeepsPreviousPassword)
{
    ASSERT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword));
    m_saveOk = false;
    EXPECT_FALSE(m_admin.SetPassword("bench"));
    EXPECT_FALSE(m_config.contains(s_key));    // No hash before: none after.

    m_saveOk = true;
    ASSERT_TRUE(m_admin.SetPassword("bench"));
    m_saveOk = false;
    EXPECT_FALSE(m_admin.SetPassword("other"));
    EXPECT_EQ(m_config.at(s_key), Sha256Hex("bench"));
    EXPECT_EQ(m_saves, 3);

    m_admin.Lock();
    EXPECT_FALSE(m_admin.Unlock("other"));
    EXPECT_TRUE(m_admin.Unlock("bench"));
}

TEST_F(AdminModeTest, ThrowingSaveKeepsPreviousPassword)
{
    nlohmann::json config = nlohmann::json::object();
    AdminMode      admin {config, []() -> bool { throw std::runtime_error("locked file"); }};
    ASSERT_TRUE(admin.Unlock(AdminMode::s_defaultPassword));
    EXPECT_FALSE(admin.SetPassword("bench"));
    EXPECT_FALSE(config.contains(s_key));
}

// =============================================================================
// Config root
// =============================================================================

TEST(AdminModeConfig, NullRootBecomesObject)
{
    initLogOnce();
    nlohmann::json config;
    AdminMode      admin {config};
    ASSERT_TRUE(admin.Unlock(AdminMode::s_defaultPassword));
    ASSERT_TRUE(admin.SetPassword("bench"));
    EXPECT_TRUE(config.is_object());
    EXPECT_EQ(config.at(s_key), Sha256Hex("bench"));
}

TEST(AdminModeConfig, ArrayRootUsesDefaultAndRefusesChange)
{
    initLogOnce();
    nlohmann::json config = nlohmann::json::array({1, 2});
    int            saves  = 0;
    AdminMode      admin {config, [&] { return ++saves != 0; }};
    ASSERT_TRUE(admin.Unlock(AdminMode::s_defaultPassword));
    EXPECT_FALSE(admin.SetPassword("bench"));
    EXPECT_EQ(config, nlohmann::json::array({1, 2}));
    EXPECT_EQ(saves, 0);
}

// =============================================================================
// Requests
// =============================================================================

TEST_F(AdminModeTest, RequestWhileUnlockedIsReadyAtOnce)
{
    ASSERT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword));
    int calls = 0;
    m_admin.Request([&] { ++calls; });
    auto request = m_admin.TakeRequest();
    ASSERT_TRUE(request && *request);
    (*request)();
    EXPECT_EQ(calls, 1);
    EXPECT_FALSE(m_admin.TakeRequest());    // Handed out once.
}

TEST_F(AdminModeTest, RequestWaitsForUnlock)
{
    int calls = 0;
    m_admin.Request([&] { ++calls; });
    EXPECT_TRUE(m_admin.HasRequest());
    EXPECT_FALSE(m_admin.TakeRequest());    // Locked.
    EXPECT_FALSE(m_admin.Unlock("wrong"));
    EXPECT_FALSE(m_admin.TakeRequest());
    EXPECT_TRUE(m_admin.HasRequest());    // A wrong password doesn't drop it.

    ASSERT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword));
    auto request = m_admin.TakeRequest();
    ASSERT_TRUE(request && *request);
    (*request)();
    EXPECT_EQ(calls, 1);
    EXPECT_FALSE(m_admin.HasRequest());
}

TEST_F(AdminModeTest, CancelledRequestIsDropped)
{
    int calls = 0;
    m_admin.Request([&] { ++calls; });
    m_admin.CancelRequest();
    ASSERT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword));
    EXPECT_FALSE(m_admin.TakeRequest());
    EXPECT_EQ(calls, 0);
}

TEST_F(AdminModeTest, LatestRequestWins)
{
    int first  = 0;
    int second = 0;
    m_admin.Request([&] { ++first; });
    m_admin.Request([&] { ++second; });
    ASSERT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword));
    auto request = m_admin.TakeRequest();
    ASSERT_TRUE(request && *request);
    (*request)();
    EXPECT_EQ(first, 0);
    EXPECT_EQ(second, 1);
}

// Unlocking without a callback is a request too, with nothing to run.
TEST_F(AdminModeTest, EmptyRequest)
{
    m_admin.Request({});
    ASSERT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword));
    auto request = m_admin.TakeRequest();
    ASSERT_TRUE(request);
    EXPECT_FALSE(*request);
}

TEST_F(AdminModeTest, LockDropsRequest)
{
    ASSERT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword));
    m_admin.Request([] {});
    m_admin.Lock();
    EXPECT_FALSE(m_admin.HasRequest());
    ASSERT_TRUE(m_admin.Unlock(AdminMode::s_defaultPassword));
    EXPECT_FALSE(m_admin.TakeRequest());
}

// Without a save callback, the change still applies in memory.
TEST(AdminModeNoSave, SetPasswordWithoutCallback)
{
    nlohmann::json config = nlohmann::json::object();
    AdminMode      admin {config};
    ASSERT_TRUE(admin.Unlock(AdminMode::s_defaultPassword));
    EXPECT_TRUE(admin.SetPassword("bench"));
    EXPECT_EQ(config.at(s_key), Sha256Hex("bench"));
}
