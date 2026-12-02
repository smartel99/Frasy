/**
 * @file    test.cpp
 * @author  Sam Martel
 * @date    2026-12-01
 * @brief   Crashes in guarded threads (Brigerad::MakeThread): reported on stderr, then the process aborts.
 *
 * Only the GUI app shows a dialog. A test that hangs instead of dying means the handler blocked (ctest TIMEOUT).
 */
#include <Brigerad/Core/Thread.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <latch>
#include <stdexcept>
#include <string>

using ::testing::AllOf;
using ::testing::HasSubstr;
using ::testing::Not;
using ::testing::Truly;

namespace {
constexpr auto s_reportFile = "crash_report.txt";

/// Exactly one crash report. Split so that the trace's source snippets, which can show this file, never match.
bool reportedOnce(const std::string& output)
{
    const std::string header = std::string("Stack trace (most recent ") + "call first):";
    std::size_t       count  = 0;
    for (auto at = output.find(header); at != std::string::npos; at = output.find(header, at + 1)) {
        ++count;
    }
    return count == 1;
}

/// Run @p body in a guarded thread. The death test child disables the CRT's abort message: put it back, so a
/// handler that lets Debug's "abort() has been called" dialog show hangs here.
void crashInThread(auto&& body)
{
    _set_abort_behavior(_WRITE_ABORT_MSG, _WRITE_ABORT_MSG);
    auto thread = Brigerad::MakeThread(std::forward<decltype(body)>(body));
    thread.join();
}
}    // namespace

class GuardedThreadDeathTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        std::filesystem::remove(s_reportFile);
    }

    void TearDown() override { std::filesystem::remove(s_reportFile); }
};

// Longer than the report's 1 KiB buffer: truncated, never written past it.
TEST_F(GuardedThreadDeathTest, ExceptionWithLongMessageIsTruncated)
{
    EXPECT_DEATH(
      crashInThread([] { throw std::runtime_error(std::string(4096, 'x')); }),
      AllOf(HasSubstr("Unhandled exception: " + std::string(900, 'x')), Not(HasSubstr(std::string(1024, 'x')))));
    EXPECT_FALSE(std::filesystem::exists(s_reportFile));    // Without initExceptionHandling().
}

TEST_F(GuardedThreadDeathTest, AccessViolationAborts)
{
    EXPECT_DEATH(crashInThread([] { RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr); }),
                 HasSubstr("Access Violation"));
}

// Not a std::exception: caught by the SEH filter, as a C++ exception code.
TEST_F(GuardedThreadDeathTest, NonStandardExceptionAborts)
{
    EXPECT_DEATH(crashInThread([] { throw 42; }), HasSubstr("Unknown Exception: 0xe06d7363"));
}

// Two threads crash together: exactly one reports, the other waits for the abort.
TEST_F(GuardedThreadDeathTest, ConcurrentCrashesReportOnce)
{
    EXPECT_DEATH(
      {
          _set_abort_behavior(_WRITE_ABORT_MSG, _WRITE_ABORT_MSG);
          std::latch both {2};
          auto       crash = [&both](const char* name) {
              both.arrive_and_wait();
              throw std::runtime_error(name);
          };
          auto firstThread  = Brigerad::MakeThread([&crash] { crash("first"); });
          auto secondThread = Brigerad::MakeThread([&crash] { crash("second"); });
          firstThread.join();
          secondThread.join();
      },
      AllOf(HasSubstr("Unhandled exception: "), Truly(reportedOnce)));
}

// Headless and MCP: the report file, no dialog.
TEST_F(GuardedThreadDeathTest, InitWritesReportFile)
{
    EXPECT_DEATH(
      {
          Brigerad::_internalDoNotUse::initExceptionHandling(false);
          crashInThread([] { throw std::runtime_error("reported"); });
      },
      HasSubstr("Unhandled exception: reported"));
    std::ifstream     file(s_reportFile);
    const std::string report {std::istreambuf_iterator<char>(file), {}};
    EXPECT_THAT(report, HasSubstr("Unhandled exception: reported"));
}
