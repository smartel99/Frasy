/**
 * @file    log.cpp
 * @brief   Unit tests for Brigerad's Log: logging before Init(), sinks shared by every logger, and Init() itself.
 *
 * Init() opens logs/frasy/log.json relative to the working directory, so the tests calling it first move to a
 * directory of their own: other test processes share the build's.
 */
#include <Brigerad/Core/Log.h>
#include <gtest/gtest.h>
#include <spdlog/sinks/ostream_sink.h>

#include <charconv>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>

#include <Windows.h>
#include <process.h>

using Brigerad::Log;

namespace {
/// Captures what loggers write, from construction until Stop() or destruction.
class Capture {
public:
    Capture() { Log::AddSink(m_sink); }
    ~Capture() { Stop(); }
    Capture(const Capture&)            = delete;
    Capture& operator=(const Capture&) = delete;

    void Stop()
    {
        if (m_added) { Log::RemoveSink(m_sink); }
        m_added = false;
    }

    [[nodiscard]] std::string Text() const { return m_stream.str(); }
    [[nodiscard]] bool        Has(std::string_view text) const { return Text().find(text) != std::string::npos; }
    [[nodiscard]] const spdlog::sink_ptr& Sink() const { return m_sink; }

private:
    std::ostringstream m_stream;
    spdlog::sink_ptr   m_sink  = std::make_shared<spdlog::sinks::ostream_sink_mt>(m_stream);
    bool               m_added = true;
};

std::size_t Count(const std::string& text, std::string_view what)
{
    std::size_t count = 0;
    for (auto at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) {
        ++count;
    }
    return count;
}

/// True if the process that named @p directory "<pid>_<test>" still runs, or if it can't be told.
bool OwnerIsRunning(const std::filesystem::path& directory)
{
    const std::string name = directory.filename().string();
    unsigned long     pid  = 0;
    const auto [end, error] = std::from_chars(name.data(), name.data() + name.size(), pid);
    if (error != std::errc {} || end == name.data() + name.size() || *end != '_') { return true; }

    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (process == nullptr) { return GetLastError() == ERROR_ACCESS_DENIED; }
    const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    return running;
}

std::string ReadFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
}    // namespace

// =============================================================================
// Before Init(): must not call it.
// =============================================================================

TEST(LogBeforeInit, LoggingDoesNotCrash)
{
    Log::GetLogger("BeforeInit")->info("dropped");
    BR_APP_WARN("dropped {}", 1);
    BR_LOG_ERROR("BeforeInit", "dropped");
    SUCCEED();
}

// A logger created before any sink is added still writes to it: the loggers share one sink.
TEST(LogBeforeInit, SinkAddedLaterReachesExistingLogger)
{
    const auto logger = Log::GetLogger("Early");
    Capture    capture;
    logger->warn("first");
    BR_LOG_WARN("Early", "second");
    EXPECT_TRUE(capture.Has("first"));
    EXPECT_TRUE(capture.Has("second"));
}

TEST(LogBeforeInit, RemovedSinkGetsNothingMore)
{
    const auto logger = Log::GetLogger("Removed");
    Capture    capture;
    logger->warn("before removal");
    capture.Stop();
    logger->warn("after removal");
    EXPECT_TRUE(capture.Has("before removal"));
    EXPECT_FALSE(capture.Has("after removal"));
}

TEST(LogBeforeInit, RemovingUnknownSinkChangesNothing)
{
    Capture capture;
    Log::RemoveSink(std::make_shared<spdlog::sinks::ostream_sink_mt>(std::cout));
    Log::GetLogger("Unknown")->warn("still captured");
    EXPECT_TRUE(capture.Has("still captured"));
}

// A sink added twice gets every line twice, and one removal takes out both.
TEST(LogBeforeInit, SameSinkTwice)
{
    Capture capture;
    Log::AddSink(capture.Sink());
    Log::GetLogger("Twice")->warn("doubled");
    EXPECT_EQ(Count(capture.Text(), "doubled"), 2u);
    capture.Stop();
    Log::GetLogger("Twice")->warn("gone");
    EXPECT_FALSE(capture.Has("gone"));
}

TEST(LogBeforeInit, LevelStillFilters)
{
    Capture    capture;
    const auto logger = Log::GetLogger("Filtered");
    logger->debug("below the default level");
    logger->info("at the default level");
    EXPECT_FALSE(capture.Has("below"));
    EXPECT_TRUE(capture.Has("at the default level"));
}

// =============================================================================
// Init(), in a directory of this process's own.
// =============================================================================

namespace {
class LogInit : public ::testing::Test {
protected:
    void SetUp() override
    {
        m_previous = std::filesystem::current_path();
        // Unique per process and test: the file of an earlier Init() may still be open.
        const auto* test = ::testing::UnitTest::GetInstance()->current_test_info();
        const auto  root = std::filesystem::temp_directory_path() / "frasy_log_tests";
        m_directory      = root / std::format("{}_{}", _getpid(), test->name());
        // Left by earlier processes, whose files were still open at TearDown(). Not those of running ones: the tests
        // run in parallel, and their files are closed at times.
        std::error_code ignored;
        for (const auto& entry : std::filesystem::directory_iterator(root, ignored)) {
            if (!OwnerIsRunning(entry.path())) { std::filesystem::remove_all(entry.path(), ignored); }
        }
        std::filesystem::remove_all(m_directory);
        std::filesystem::create_directories(m_directory);
        std::filesystem::current_path(m_directory);
    }

    void TearDown() override
    {
        std::filesystem::current_path(m_previous);
        // The file sink stays open until the next Init() or the end of the process.
        std::error_code ignored;
        std::filesystem::remove_all(m_directory, ignored);
    }

    [[nodiscard]] std::filesystem::path File(const char* name = "log.json") const
    {
        return m_directory / "logs" / "frasy" / name;
    }

    std::filesystem::path m_previous;
    std::filesystem::path m_directory;
};
}    // namespace

TEST_F(LogInit, LoggerCreatedBeforeInitWritesToTheFile)
{
    const auto logger = Log::GetLogger("CreatedBeforeInit");
    Log::Init(false, true);
    logger->warn("reaches the file");
    logger->flush();
    EXPECT_NE(ReadFile(File()).find("reaches the file"), std::string::npos);
}

// The previous file sink is released first, so the new one can rotate the file on open.
TEST_F(LogInit, SecondInitRotatesTheFile)
{
    const auto logger = Log::GetLogger("Rotated");
    Log::Init(false, true);
    logger->warn("first run");
    logger->flush();
    Log::Init(false, true);
    logger->warn("second run");
    logger->flush();

    ASSERT_TRUE(std::filesystem::exists(File("log.1.json")));
    EXPECT_NE(ReadFile(File("log.1.json")).find("first run"), std::string::npos);
    const auto current = ReadFile(File());
    EXPECT_NE(current.find("second run"), std::string::npos);
    EXPECT_EQ(current.find("first run"), std::string::npos);
}

// Init() replaces only its own sinks.
TEST_F(LogInit, SinksAddedElsewhereStay)
{
    Capture before;
    Log::Init(false, true);
    Capture after;
    Log::Init(false, true);
    Log::GetLogger("Kept")->warn("still here");
    EXPECT_TRUE(before.Has("still here"));
    EXPECT_TRUE(after.Has("still here"));
    // Once: the second Init() didn't add its sinks on top of the first's.
    Log::GetLogger("Kept")->flush();
    EXPECT_EQ(Count(ReadFile(File()), "still here"), 1u);
}
