/**
 * @file    progress_events.cpp
 * @brief   Events reported through __progress.report by RunSequence / RunTest, for every outcome.
 */
#include "orchestrator_test_fixture.h"

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {
/// "type name result", e.g. "test_end T1 pass".
using Events = std::vector<std::string>;
}    // namespace

class ProgressEventsTest : public OrchestratorTestFixture {
protected:
    void SetUp() override
    {
        OrchestratorTestFixture::SetUp();
        lua.open_libraries(sol::lib::os);    // ExecuteSection / RunTest time with os.clock().
        // Record every event but expectations, which are out of scope for these ordering tests.
        // The fixture's Team.Fail is registered as a global named "Team.Fail", not as a field: define it here.
        // ScopeRequirement keeps its generation implementation in this fixture (picked when first required), so
        // ToPass() isn't checked when executing: unmet requirements use an always-false RuntimeRequirement.
        lua.script(R"(
            Team.Fail = function() end
            Unmet = function()
                if Context.info.stage == Stage.execution then
                    local RuntimeRequirement = require("lua/core/framework/runtime_requirement")
                    Requires(RuntimeRequirement:New(function() return false end, "Unmet on purpose"))
                end
            end
            __events = {}
            __progress = {
                report = function(type, uut, name, parentA, parentB, result)
                    if type ~= "expectation" then
                        table.insert(__events, string.format("%s %s %s", type, name, tostring(result)))
                    end
                end
            }
        )");
    }

    /**
     * Generate, run `setup` (Lua, e.g. Orchestrator.Disable calls), then execute every section as UUT 1.
     * @return the error that stopped the run (re-raised by RunSequence), empty if none
     */
    std::string run(const std::string& setup = "")
    {
        lua.script("Orchestrator.Generate()");
        lua.script("Context.orchestrator.enable_list = {}");
        if (!setup.empty()) { lua.script(setup); }
        return lua
          .script(R"(
            Context.info.stage = Stage.execution
            Context.info.uut = 1
            Context.info.time = Context.info.time or {}
            for index = 1, #Context.orchestrator.solution do
                local ok, err = pcall(Orchestrator.ExecuteSection, index)
                if not ok then return tostring(type(err) == "table" and err.what or err) end
            end
            return ""
        )")
          .get<std::string>();
    }

    Events events() { return lua["__events"].get<Events>(); }
};

TEST_F(ProgressEventsTest, PassAndFail)
{
    lua.script(R"(
        Sequence("Seq", function()
            Test("T1", function() Expect(1, "One"):ToBeEqual(1) end)
            Test("T2", function()
                Requires(Test("T1"):ToBeFirst())
                Expect(false, "Falsehood"):ToBeTrue()
            end)
        end)
    )");
    EXPECT_EQ(run(), "");
    EXPECT_EQ(events(),
              (Events {
                "sequence_start Seq pass",
                "test_start T1 pass",
                "test_end T1 pass",
                "test_start T2 pass",
                "test_end T2 fail",
                "sequence_end Seq fail",
              }));
}

TEST_F(ProgressEventsTest, TestSkippedByRequirement)
{
    lua.script(R"(
        Sequence("Seq", function()
            Test("T1", function() Expect(false, "Falsehood"):ToBeTrue() end)
            Test("T2", function()
                Requires(Test("T1"):ToBeFirst())
                Unmet()
            end)
        end)
    )");
    EXPECT_EQ(run(), "");
    EXPECT_EQ(events(),
              (Events {
                "sequence_start Seq pass",
                "test_start T1 pass",
                "test_end T1 fail",
                "test_start T2 pass",
                "test_end T2 skipped",
                "sequence_end Seq fail",
              }));
}

TEST_F(ProgressEventsTest, TestDisabled)
{
    lua.script(R"(
        Sequence("Seq", function()
            Test("T1", function() end)
            Test("T2", function() Requires(Test("T1"):ToPass()) end)
        end)
    )");
    // T1 has no entry at all: enabled.
    EXPECT_EQ(run("Orchestrator.Disable('Seq', 'T2')"), "");
    EXPECT_EQ(events(),
              (Events {
                "sequence_start Seq pass",
                "test_start T1 pass",
                "test_end T1 pass",
                "test_start T2 pass",
                "test_end T2 disabled",
                // A disabled test makes its sequence incomplete, not failed.
                "sequence_end Seq incomplete",
              }));
}

// Tests named after enable_list's own fields: disabling one leaves the sequence and the other test alone.
TEST_F(ProgressEventsTest, TestNamedLikeEnableListField)
{
    lua.script(R"(
        Sequence("Seq", function()
            Test("enabled", function() end)
            Test("tests", function() Requires(Test("enabled"):ToBeBefore()) end)
        end)
    )");
    EXPECT_EQ(run("Orchestrator.Disable('Seq', 'enabled')"), "");
    EXPECT_EQ(events(),
              (Events {
                "sequence_start Seq pass",
                "test_start enabled pass",
                "test_end enabled disabled",
                "test_start tests pass",
                "test_end tests pass",
                "sequence_end Seq incomplete",
              }));
}

TEST_F(ProgressEventsTest, SequenceSkippedByRequirement)
{
    lua.script(R"(
        Sequence("A", function()
            Test("A1", function() Expect(false, "Falsehood"):ToBeTrue() end)
        end)
        Sequence("B", function()
            Requires(Sequence("A"):ToBeFirst())
            Unmet()
            Test("B1", function() end)
        end)
    )");
    EXPECT_EQ(run(), "");
    // B reports its start and its end, skipped, but nothing about its tests: they take its result silently.
    EXPECT_EQ(events(),
              (Events {
                "sequence_start A pass",
                "test_start A1 pass",
                "test_end A1 fail",
                "sequence_end A fail",
                "sequence_start B pass",
                "sequence_end B skipped",
              }));
}

TEST_F(ProgressEventsTest, SequenceDisabled)
{
    lua.script(R"(
        Sequence("A", function()
            Test("A1", function() end)
        end)
        Sequence("B", function()
            Requires(Sequence("A"):ToPass())
            Test("B1", function() end)
        end)
    )");
    EXPECT_EQ(run("Orchestrator.Disable('B')"), "");
    EXPECT_EQ(events(),
              (Events {
                "sequence_start A pass",
                "test_start A1 pass",
                "test_end A1 pass",
                "sequence_end A pass",
                "sequence_start B pass",
                "sequence_end B disabled",
              }));
}

TEST_F(ProgressEventsTest, AbortReportsFailEnds)
{
    // The test and its sequence still end, as failed, before the error stops the run.
    lua.script(R"(
        Sequence("Seq", function()
            Test("T1", function() Expect(false, "Abort", { policy = ErrorPolicy.stopAll }):ToBeTrue() end)
        end)
    )");
    // Aborted by the expectation itself, not by a missing mock.
    const auto error = run();
    EXPECT_TRUE(error.starts_with("UnmetExpectation")) << error;
    EXPECT_EQ(events(),
              (Events {"sequence_start Seq pass", "test_start T1 pass", "test_end T1 fail", "sequence_end Seq fail"}));
}

// =============================================================================
// Sequence split across sections: RunSequence is entered once per section
// =============================================================================

class ProgressEventsSplitTest : public ProgressEventsTest {
protected:
    void SetUp() override
    {
        ProgressEventsTest::SetUp();
        // Sync() puts T1 in a later section than T2, so "Split" is entered once per section.
        lua.script(R"(
            Sequence("Split", function()
                SplitBody()
                Test("T1", function() Sync() end)
                Test("T2", function() end)
            end)
            Sequence("Other", function()
                Test("O1", function() end)
            end)
        )");
    }

    /// Number of sections in which "Split" has a subsequence.
    int splitSections()
    {
        return lua.script(R"(
            local count = 0
            for _, section in ipairs(Context.orchestrator.solution) do
                local found = false
                for _, stage in ipairs(section) do
                    for _, sq in ipairs(stage) do found = found or sq.name == "Split" end
                end
                if found then count = count + 1 end
            end
            return count
        )");
    }

    /// Recorded events about "Split" or its tests.
    Events splitEvents()
    {
        Events result;
        for (const auto& event : events()) {
            if (event.find(" Split ") != std::string::npos || event.find(" T1 ") != std::string::npos ||
                event.find(" T2 ") != std::string::npos) {
                result.push_back(event);
            }
        }
        return result;
    }
};

TEST_F(ProgressEventsSplitTest, SkippedReportedOnce)
{
    lua.script("SplitBody = function() Unmet() end");
    EXPECT_EQ(run(), "");
    ASSERT_GE(splitSections(), 2);
    EXPECT_EQ(splitEvents(), (Events {"sequence_start Split pass", "sequence_end Split skipped"}));
}

TEST_F(ProgressEventsSplitTest, DisabledReportedOnce)
{
    lua.script("SplitBody = function() end");
    EXPECT_EQ(run("Orchestrator.Disable('Split')"), "");
    ASSERT_GE(splitSections(), 2);
    EXPECT_EQ(splitEvents(), (Events {"sequence_start Split pass", "sequence_end Split disabled"}));
}

// =============================================================================
// Operator selection (pushed by the host): Lua can't enable what the operator disabled
// =============================================================================

class ProgressEventsSelectionTest : public ProgressEventsTest {
protected:
    void SetUp() override
    {
        ProgressEventsTest::SetUp();
        lua.script(R"(
            warnings = {}
            Log.W = function(msg)
                if string.find(msg, "disabled by the operator", 1, true) then table.insert(warnings, msg) end
            end
        )");
    }

    /// Warnings about an Enable the operator's selection overrides.
    std::vector<std::string> warnings() { return lua["warnings"].get<std::vector<std::string>>(); }
};

TEST_F(ProgressEventsSelectionTest, OperatorDisabledTestStaysDisabled)
{
    lua.script(R"(
        Sequence("Seq", function()
            Test("T1", function() end)
            Test("T2", function()
                Requires(Test("T1"):ToBeBefore())
                if Context.info.stage == Stage.execution then ranT2 = true end
            end)
        end)
    )");
    EXPECT_EQ(run(R"(
        Context.orchestrator.selection = { Seq = { enabled = true, tests = { T2 = { enabled = false } } } }
        Orchestrator.Enable("Seq", "T1")
        Orchestrator.Enable("Seq", "T2")
    )"),
              "");
    EXPECT_FALSE(lua["ranT2"].valid());
    EXPECT_EQ(events(),
              (Events {
                "sequence_start Seq pass",
                "test_start T1 pass",
                "test_end T1 pass",
                "test_start T2 pass",
                "test_end T2 disabled",
                "sequence_end Seq incomplete",
              }));
    // Only the call the operator's selection overrides warns.
    const auto logged = warnings();
    ASSERT_EQ(logged.size(), 1u);
    EXPECT_NE(logged[0].find("T2"), std::string::npos) << logged[0];
}

TEST_F(ProgressEventsSelectionTest, OperatorDisabledSequenceStaysDisabled)
{
    lua.script(R"(
        Sequence("A", function()
            Test("A1", function() end)
        end)
        Sequence("B", function()
            Requires(Sequence("A"):ToBeBefore())
            Test("B1", function() end)
        end)
    )");
    // Enabling one of its tests doesn't help either.
    EXPECT_EQ(run(R"(
        Context.orchestrator.selection = { B = { enabled = false, tests = {} } }
        Orchestrator.Enable("B")
        Orchestrator.Enable("B", "B1")
    )"),
              "");
    EXPECT_EQ(events(),
              (Events {
                "sequence_start A pass",
                "test_start A1 pass",
                "test_end A1 pass",
                "sequence_end A pass",
                "sequence_start B pass",
                "sequence_end B disabled",
              }));
    EXPECT_EQ(warnings().size(), 2u);
}

TEST_F(ProgressEventsSelectionTest, LuaStillDisablesMore)
{
    lua.script(R"(
        Sequence("Seq", function()
            Test("T1", function() end)
            Test("T2", function() Requires(Test("T1"):ToBeBefore()) end)
        end)
    )");
    EXPECT_EQ(run(R"(
        Context.orchestrator.selection = { Seq = { enabled = true, tests = { T2 = { enabled = false } } } }
        Orchestrator.Disable("Seq", "T1")
    )"),
              "");
    EXPECT_EQ(events(),
              (Events {
                "sequence_start Seq pass",
                "test_start T1 pass",
                "test_end T1 disabled",
                "test_start T2 pass",
                "test_end T2 disabled",
                "sequence_end Seq incomplete",
              }));
    EXPECT_TRUE(warnings().empty());
}
