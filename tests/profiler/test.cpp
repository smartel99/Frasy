/**
 * @file    test.cpp
 * @author  Sam Martel
 * @date    2026-12-01
 * @brief   Lua profiler: events reported by several threads while the UI reads and resets them.
 *
 * Races are timing dependent: a pass doesn't prove their absence, a crash or a wrong count shows one.
 */
#include <Brigerad/Core/Log.h>
#include <gtest/gtest.h>
#include <utils/lua/profile_events.h>

#include <atomic>
#include <format>
#include <latch>
#include <mutex>
#include <thread>
#include <vector>

using Frasy::ProfileEventHeader;
using Frasy::Profiler;

namespace {
constexpr int s_threadCount = 4;
constexpr int s_iterations  = 2000;

/// One top-level event with a child, as Lua does for a test calling a function.
void reportNested(int i)
{
    Profiler& profiler = Profiler::get();
    profiler.reportCallEvent({"top", "test.lua", 1});
    profiler.reportCallEvent({std::format("child{}", i % 3), "test.lua", 2});
    profiler.reportReturnEvent({});
    profiler.reportReturnEvent({});
}
}    // namespace

class ProfilerTest : public ::testing::Test {
protected:
    static void SetUpTestSuite()
    {
        // The profiler logs unbalanced returns.
        static std::once_flag once;
        std::call_once(once, [] { Brigerad::Log::Init(true, true); });
    }

    void SetUp() override
    {
        Profiler::get().reset();
        Profiler::get().enable();
    }

    void TearDown() override
    {
        Profiler::get().disable();
        Profiler::get().reset();
    }

    /// Run @p body on s_threadCount threads at once.
    static void runThreads(auto&& body)
    {
        std::latch               start {s_threadCount};
        std::vector<std::thread> threads;
        for (int t = 0; t < s_threadCount; ++t) {
            threads.emplace_back([&] {
                start.arrive_and_wait();
                body();
            });
        }
        for (auto& thread : threads) {
            thread.join();
        }
    }
};

TEST_F(ProfilerTest, ConcurrentReportsKeepEveryEvent)
{
    runThreads([] {
        for (int i = 0; i < s_iterations; ++i) {
            reportNested(i);
        }
    });

    Profiler::get().read([](const auto& threads) {
        ASSERT_EQ(threads.size(), static_cast<std::size_t>(s_threadCount));
        for (const auto& [id, details] : threads) {
            ASSERT_EQ(details.getEvents().size(), 1u);
            const auto& top = details.getEvents().front();
            EXPECT_EQ(top.hitCount, s_iterations);
            EXPECT_EQ(top.childs.size(), 3u);
        }
    });
}

// The UI reads and resets while Lua threads report.
TEST_F(ProfilerTest, ReadAndResetWhileReporting)
{
    std::atomic_bool done = false;
    std::thread      ui([&done] {
        for (int frame = 0; !done; ++frame) {
            Profiler::get().read([](const auto& threads) {
                std::size_t events = 0;
                for (const auto& [id, details] : threads) {
                    for (const auto& event : details.getEvents()) {
                        events += event.history.size() + event.childs.size();
                    }
                }
                return events;
            });
            if (frame % 50 == 0) { Profiler::get().reset(); }
        }
    });
    runThreads([] {
        for (int i = 0; i < s_iterations; ++i) {
            reportNested(i);
        }
    });
    done = true;
    ui.join();

    // Whatever survived the last reset is consistent: no event counted twice, no child lost its parent.
    Profiler::get().read([](const auto& threads) {
        for (const auto& [id, details] : threads) {
            for (const auto& top : details.getEvents()) {
                EXPECT_EQ(top.header.name, "top");
                EXPECT_LE(top.hitCount, s_iterations);
                EXPECT_LE(top.childs.size(), 3u);
                for (const auto& child : top.childs) {
                    EXPECT_EQ(child.parent, &top);
                }
            }
        }
    });
}

// A reset in the middle of an event forgets it: its return is unbalanced, not a use after free.
TEST_F(ProfilerTest, ResetForgetsActiveEvent)
{
    Profiler& profiler = Profiler::get();
    profiler.reportCallEvent({"top", "test.lua", 1});
    profiler.reset(std::this_thread::get_id());
    profiler.reportReturnEvent({});

    reportNested(0);
    profiler.read([](const auto& threads) {
        const auto& events = threads.at(std::this_thread::get_id()).getEvents();
        ASSERT_EQ(events.size(), 1u);
        EXPECT_EQ(events.front().hitCount, 1);
    });
}
