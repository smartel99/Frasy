#include "execution_fixture.h"

#include <gtest/gtest.h>
#include <string>

// =============================================================================
// RunSequence / RunTest — results set during execution
// =============================================================================

TEST_F(ExecutionTest, AllPass)
{
    lua.script("Define({ { name = 'S', tests = { { name = 'T1' }, { name = 'T2' } } } })");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S", "T1"), "pass");
    EXPECT_EQ(result("S", "T2"), "pass");
    EXPECT_EQ(result("S"), "pass");
    EXPECT_TRUE(field("S", "T1", "pass"));
    EXPECT_FALSE(field("S", "T1", "skipped"));
    EXPECT_TRUE(field("S", "T1", "enabled"));
    EXPECT_TRUE(query("HasPassed", "S"));
}

TEST_F(ExecutionTest, FailedExpectation_FailsTestAndSequence)
{
    lua.script("Define({ { name = 'S', tests = { { name = 'T1', func = Fail }, { name = 'T2' } } } })");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S", "T1"), "fail");
    EXPECT_EQ(reason("S", "T1"), "Unmet expectation");
    EXPECT_EQ(result("S", "T2"), "pass");
    EXPECT_EQ(result("S"), "fail");
    EXPECT_FALSE(field("S", "T1", "pass"));
    EXPECT_FALSE(query("HasPassed", "S"));
}

TEST_F(ExecutionTest, RealExpectations_DecideTestResult)
{
    lua.script(R"(
        local Expectation = require('lua/core/framework/expectation/expectation')
        Define({ { name = 'S', tests = {
            { name = 'Met', func = function() Expectation:New(1, 'x'):ToBeEqual(1) end },
            { name = 'Unmet', func = function() Expectation:New(1, 'x'):ToBeEqual(2) end },
            { name = 'InvertedUnmet', func = function()
                Expectation:New(1, 'x', { inverted = true }):ToBeEqual(2)
            end },
        } } })
    )");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S", "Met"), "pass");
    EXPECT_EQ(result("S", "Unmet"), "fail");
    EXPECT_EQ(reason("S", "Unmet"), "Unmet expectation");
    EXPECT_EQ(result("S", "InvertedUnmet"), "pass");
    EXPECT_EQ(result("S"), "fail");
}

TEST_F(ExecutionTest, UnmetRequirement_SkipsTestOnly)
{
    lua.script(R"(Define({ { name = 'S', tests = {
        { name = 'T1', func = function() error(UnmetRequirement('needs X')) end },
        { name = 'T2' },
    } } }))");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S", "T1"), "skipped");
    // The reason says what was required, without a traceback.
    EXPECT_EQ(reason("S", "T1"), "UnmetRequirement: needs X");
    EXPECT_TRUE(field("S", "T1", "skipped"));
    EXPECT_TRUE(field("S", "T1", "enabled"));
    EXPECT_TRUE(query("HasBeenSkipped", "S", "T1"));
    EXPECT_FALSE(query("HasPassed", "S", "T1"));
    EXPECT_EQ(result("S"), "pass");
}

TEST_F(ExecutionTest, FailedExpectationThenUnmetRequirement_Fails)
{
    lua.script(R"(Define({ { name = 'S', tests = {
        { name = 'T1', func = function() Fail(); error(UnmetRequirement('late')) end },
    } } }))");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S", "T1"), "fail");
    EXPECT_EQ(reason("S", "T1"), "Unmet expectation");
    EXPECT_EQ(result("S"), "fail");
}

// =============================================================================
// Requirements on a disabled scope: it counts as passed, so its dependents run
// =============================================================================

class RequirementOnDisabledTest : public ExecutionTest {
protected:
    void SetUp() override
    {
        ExecutionTest::SetUp();
        // Need(kind, sequence[, test]): a test body that requires the scope to pass, fail or be complete.
        lua.script(R"(
            local ScopeRequirement = require('lua/core/framework/scope_requirement/execution')
            local Scope = require('lua/core/framework/scope')
            function Need(kind, sequence, test)
                return function()
                    local requirement = ScopeRequirement:New(Orchestrator, Scope:New(sequence, test))
                    Requires(requirement[kind](requirement))
                end
            end
        )");
        // T1 is the target; the others depend on it.
        lua.script(R"(Define({ { name = 'S', tests = {
            { name = 'T1' },
            { name = 'Pass', func = Need('ToPass', 'S', 'T1') },
            { name = 'Fail', func = Need('ToFail', 'S', 'T1') },
            { name = 'Complete', func = Need('ToBeComplete', 'S', 'T1') },
        } } }))");
    }
};

TEST_F(RequirementOnDisabledTest, DisabledTest)
{
    lua.script("Deselect('S', 'T1')");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_FALSE(ran("S", "T1"));
    EXPECT_EQ(result("S", "T1"), "disabled");
    EXPECT_EQ(result("S", "Pass"), "pass");
    EXPECT_EQ(result("S", "Complete"), "pass");
    // ToFail is for diagnostics on a real failure.
    EXPECT_EQ(result("S", "Fail"), "skipped");
    EXPECT_EQ(reason("S", "Fail"), "UnmetRequirement: Test \"T1\" of sequence \"S\" has not failed");
    // The target keeps its real result.
    EXPECT_FALSE(query("HasPassed", "S", "T1"));
    EXPECT_TRUE(query("HasBeenSkipped", "S", "T1"));
    EXPECT_EQ(result("S"), "incomplete");
}

TEST_F(RequirementOnDisabledTest, SkippedTestDoesntCount)
{
    lua.script("Context.orchestrator.sequences['S'].tests['T1'].func = function() error(UnmetRequirement('no')) end");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S", "T1"), "skipped");
    EXPECT_EQ(result("S", "Pass"), "skipped");
    EXPECT_EQ(result("S", "Complete"), "skipped");
    EXPECT_EQ(result("S", "Fail"), "pass");
}

TEST_F(RequirementOnDisabledTest, FailedTest)
{
    lua.script("Context.orchestrator.sequences['S'].tests['T1'].func = Fail");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S", "T1"), "fail");
    EXPECT_EQ(result("S", "Pass"), "skipped");
    EXPECT_EQ(result("S", "Complete"), "pass");
    EXPECT_EQ(result("S", "Fail"), "pass");
}

TEST_F(ExecutionTest, RequirementOnDisabledOrIncompleteSequence_RunsDependent)
{
    lua.script(R"(
        local ScopeRequirement = require('lua/core/framework/scope_requirement/execution')
        local Scope = require('lua/core/framework/scope')
        local function Need(kind, sequence, test)
            return function()
                local requirement = ScopeRequirement:New(Orchestrator, Scope:New(sequence, test))
                Requires(requirement[kind](requirement))
            end
        end
        Define({
            { name = 'Off', tests = { { name = 'T1' } } },
            { name = 'Partial', tests = { { name = 'T1' }, { name = 'T2' } } },
            { name = 'D', tests = {
                { name = 'PassOff', func = Need('ToPass', 'Off') },
                { name = 'FailOff', func = Need('ToFail', 'Off') },
                { name = 'CompleteOff', func = Need('ToBeComplete', 'Off') },
                { name = 'PassOffT1', func = Need('ToPass', 'Off', 'T1') },
                { name = 'FailOffT1', func = Need('ToFail', 'Off', 'T1') },
                { name = 'PassPartial', func = Need('ToPass', 'Partial') },
                { name = 'FailPartial', func = Need('ToFail', 'Partial') },
                { name = 'CompletePartial', func = Need('ToBeComplete', 'Partial') },
            } },
        })
    )");
    lua.script("Deselect('Off'); Deselect('Partial', 'T2')");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("Off"), "disabled");
    EXPECT_EQ(result("Partial"), "incomplete");
    EXPECT_EQ(result("D", "PassOff"), "pass");
    EXPECT_EQ(result("D", "FailOff"), "skipped");
    EXPECT_EQ(result("D", "CompleteOff"), "pass");
    EXPECT_EQ(result("D", "PassPartial"), "pass");
    EXPECT_EQ(result("D", "FailPartial"), "skipped");
    EXPECT_EQ(result("D", "CompletePartial"), "pass");
    // A test of a disabled sequence is disabled through its sequence, not RunTest.
    EXPECT_EQ(result("Off", "T1"), "disabled");
    EXPECT_EQ(result("D", "PassOffT1"), "pass");
    EXPECT_EQ(result("D", "FailOffT1"), "skipped");
    EXPECT_FALSE(query("HasPassed", "Off"));
    EXPECT_FALSE(query("HasPassed", "Partial"));
}

TEST_F(ExecutionTest, AllTestsSkipped_SequencePasses)
{
    lua.script(R"(Define({ { name = 'S', tests = {
        { name = 'T1', func = function() error(UnmetRequirement('no')) end },
    } } }))");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S", "T1"), "skipped");
    EXPECT_EQ(result("S"), "pass");
}

TEST_F(ExecutionTest, DisabledTest_SequenceIncomplete)
{
    lua.script("Define({ { name = 'S', tests = { { name = 'T1' }, { name = 'T2' } } } })");
    lua.script("Deselect('S', 'T1')");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_FALSE(ran("S", "T1"));
    EXPECT_EQ(result("S", "T1"), "disabled");
    EXPECT_EQ(reason("S", "T1"), "Disabled");
    EXPECT_FALSE(field("S", "T1", "enabled"));
    EXPECT_TRUE(field("S", "T1", "skipped"));
    EXPECT_TRUE(query("HasBeenSkipped", "S", "T1"));
    EXPECT_EQ(result("S", "T2"), "pass");
    EXPECT_EQ(result("S"), "incomplete");
    EXPECT_FALSE(query("HasPassed", "S"));
    EXPECT_FALSE(query("HasBeenSkipped", "S"));
}

TEST_F(ExecutionTest, DisabledTestAndFailure_SequenceFails)
{
    lua.script("Define({ { name = 'S', tests = { { name = 'T1' }, { name = 'T2', func = Fail } } } })");
    lua.script("Deselect('S', 'T1')");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S", "T1"), "disabled");
    EXPECT_EQ(result("S"), "fail");
}

TEST_F(ExecutionTest, DisabledSequence_TestsInheritDisabled)
{
    lua.script(R"(
        sequenceRan = false
        Define({ { name = 'S', func = function() sequenceRan = true end,
                   tests = { { name = 'T1' }, { name = 'T2' } } } })
        Deselect('S')
    )");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_FALSE(lua.script("return sequenceRan").get<bool>());
    EXPECT_EQ(result("S"), "disabled");
    for (const char* test : {"T1", "T2"}) {
        EXPECT_FALSE(ran("S", test)) << test;
        EXPECT_EQ(result("S", test), "disabled") << test;
        EXPECT_EQ(reason("S", test), "Disabled") << test;
        EXPECT_FALSE(field("S", test, "enabled")) << test;
    }
    EXPECT_TRUE(query("HasBeenSkipped", "S"));
}

TEST_F(ExecutionTest, SkippedSequence_TestsInheritSkipped)
{
    lua.script(R"(Define({ { name = 'S', func = function() error(UnmetRequirement('no fixture')) end,
                            tests = { { name = 'T1' }, { name = 'T2' } } } }))");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S"), "skipped");
    EXPECT_EQ(reason("S"), "UnmetRequirement: no fixture");
    for (const char* test : {"T1", "T2"}) {
        EXPECT_FALSE(ran("S", test)) << test;
        EXPECT_EQ(result("S", test), "skipped") << test;
        EXPECT_EQ(reason("S", test), reason("S")) << test;
        EXPECT_TRUE(field("S", test, "enabled")) << test;
    }
}

TEST_F(ExecutionTest, SequenceError_FailsSequenceWithStringReason)
{
    lua.script("Define({ { name = 'S', func = function() error('boom') end, tests = { { name = 'T1' } } } })");
    EXPECT_FALSE(runSection());
    EXPECT_EQ(result("S"), "fail");
    EXPECT_TRUE(lua.script("return type(ResultOf('S').reason) == 'string'").get<bool>());
    EXPECT_NE(reason("S").find("boom"), std::string::npos);
    EXPECT_FALSE(ran("S", "T1"));
}

TEST_F(ExecutionTest, TestError_FailsTestWithStringReason)
{
    lua.script(R"(Define({ { name = 'S', tests = {
        { name = 'T1', func = function() error('boom') end },
        { name = 'T2' },
    } } }))");
    EXPECT_FALSE(runSection());
    EXPECT_EQ(result("S", "T1"), "fail");
    EXPECT_TRUE(lua.script("return type(ResultOf('S', 'T1').reason) == 'string'").get<bool>());
    EXPECT_NE(reason("S", "T1").find("boom"), std::string::npos);
    EXPECT_EQ(teamFailCount, 1);
    // A test cut off by the error keeps the default result.
    EXPECT_FALSE(ran("S", "T2"));
    EXPECT_EQ(result("S", "T2"), "fail");
}

TEST_F(ExecutionTest, StopCurrentExpectation_FailsTestAndContinues)
{
    lua.script(R"(Define({ { name = 'S', tests = {
        { name = 'T1', func = function() error(UnmetExpectation(ErrorPolicy.stopCurrent, 'limit')) end },
        { name = 'T2' },
    } } }))");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S", "T1"), "fail");
    EXPECT_NE(reason("S", "T1").find("limit"), std::string::npos);
    EXPECT_TRUE(ran("S", "T2"));
    EXPECT_EQ(result("S", "T2"), "pass");
    EXPECT_EQ(result("S"), "fail");
}

TEST_F(ExecutionTest, StopAllExpectation_FailsTestAndStops)
{
    lua.script(R"(Define({ { name = 'S', tests = {
        { name = 'T1', func = function() error(UnmetExpectation(ErrorPolicy.stopAll, 'halt')) end },
        { name = 'T2' },
    } } }))");
    EXPECT_FALSE(runSection());
    EXPECT_EQ(result("S", "T1"), "fail");
    EXPECT_NE(reason("S", "T1").find("halt"), std::string::npos);
    EXPECT_FALSE(ran("S", "T2"));
}

TEST_F(ExecutionTest, PendingTestsOfLaterSections_AreNotCounted)
{
    lua.script(R"(Define({ { name = 'S', tests = {
        { name = 'T1' },
        { name = 'T2', section = 2 },
    } } }))");
    lua.script("Deselect('S', 'T2')");
    ASSERT_TRUE(runSection(1)) << lastError;
    EXPECT_EQ(result("S"), "pass");
    ASSERT_TRUE(runSection(2)) << lastError;
    EXPECT_EQ(result("S", "T2"), "disabled");
    EXPECT_EQ(result("S"), "incomplete");
}

TEST_F(ExecutionTest, DisabledSequenceAcrossSections_StaysDisabled)
{
    lua.script(R"(
        sequenceRuns = 0
        Define({ { name = 'S', func = function() sequenceRuns = sequenceRuns + 1 end,
                   tests = { { name = 'T1' }, { name = 'T2', section = 2 } } } })
        Deselect('S')
    )");
    ASSERT_TRUE(runSection(1)) << lastError;
    ASSERT_TRUE(runSection(2)) << lastError;
    EXPECT_EQ(lua.script("return sequenceRuns").get<int>(), 0);
    EXPECT_EQ(result("S"), "disabled");
    EXPECT_FALSE(ran("S", "T2"));
    EXPECT_EQ(result("S", "T2"), "disabled");
}

TEST_F(ExecutionTest, SkippedSequenceAcrossSections_RunsBodyOnce)
{
    lua.script(R"(
        sequenceRuns = 0
        Define({ { name = 'S', func = function()
                       sequenceRuns = sequenceRuns + 1
                       error(UnmetRequirement('no'))
                   end,
                   tests = { { name = 'T1' }, { name = 'T2', section = 2 } } } })
    )");
    ASSERT_TRUE(runSection(1)) << lastError;
    ASSERT_TRUE(runSection(2)) << lastError;
    EXPECT_EQ(lua.script("return sequenceRuns").get<int>(), 1);
    EXPECT_EQ(result("S"), "skipped");
    EXPECT_FALSE(ran("S", "T2"));
    EXPECT_EQ(result("S", "T2"), "skipped");
}

TEST_F(ExecutionTest, SeveralSequences_AreIndependent)
{
    lua.script(R"(Define({
        { name = 'A', tests = { { name = 'T1', func = Fail } } },
        { name = 'B', tests = { { name = 'T1' } } },
        { name = 'C', tests = { { name = 'T1' } } },
    }))");
    lua.script("Deselect('C')");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("A"), "fail");
    EXPECT_EQ(result("B"), "pass");
    EXPECT_EQ(result("C"), "disabled");
}

// =============================================================================
// Team.Sync inside RunTest — real team.lua, host side mocked through Team.__sync
// =============================================================================

class TeamExecutionTest : public ExecutionTest {
protected:
    void SetUp() override
    {
        ExecutionTest::SetUp();
        lua.script_file(getLuaBaseDir() + "/lua/core/sdk/environment/team.lua");
        lua.script("Context.team.hasTeam = true");
    }
};

TEST_F(TeamExecutionTest, TeammateFailure_FailsPassingTest)
{
    lua.script("function Team.__sync(status) return Team.Status.fail end");
    lua.script("Define({ { name = 'S', tests = { { name = 'T1' } } } })");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S", "T1"), "fail");
    EXPECT_EQ(reason("S", "T1"), "Teammate failure");
    EXPECT_EQ(result("S"), "fail");
}

TEST_F(TeamExecutionTest, TeammateCriticalFailure_FailsTestAndStops)
{
    lua.script("function Team.__sync(status) return Team.Status.critical_failure end");
    lua.script("Define({ { name = 'S', tests = { { name = 'T1' }, { name = 'T2' } } } })");
    EXPECT_FALSE(runSection());
    EXPECT_EQ(result("S", "T1"), "fail");
    EXPECT_EQ(reason("S", "T1"), "Teammate critical failure");
    EXPECT_FALSE(ran("S", "T2"));
}

TEST_F(TeamExecutionTest, SkippedTest_SentAsFail)
{
    lua.script("sent = {}; function Team.__sync(status) table.insert(sent, status); return status end");
    lua.script(R"(Define({ { name = 'S', tests = {
        { name = 'T1', func = function() error(UnmetRequirement('no')) end },
    } } }))");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(lua.script("return sent[1]").get<int>(), 1);
    EXPECT_EQ(result("S", "T1"), "skipped");
}

TEST_F(ExecutionTest, ErrorReason_KeepsTraceback)
{
    lua.script(R"(Define({ { name = 'S', tests = {
        { name = 'T1', func = function() error(UnmetExpectation(ErrorPolicy.stopCurrent, 'bad value')) end },
    } } }))");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_NE(reason("S", "T1").find("bad value"), std::string::npos);
    EXPECT_NE(reason("S", "T1").find("stack traceback:"), std::string::npos);
}

TEST_F(ExecutionTest, RequirementWithoutReason_SkipReasonIsItsLocation)
{
    lua.script(R"(
Define({ { name = 'S', tests = {
    { name = 'T1', func = function() Requires(RequirementSpecifier(function() return false end)) end },
} } }))",
               "@C:/frasy/lua/user/product/test.lua");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S", "T1"), "skipped");
    EXPECT_EQ(reason("S", "T1"), "UnmetRequirement: requirement at product/test.lua:3");
}

// =============================================================================
// Value read of a disabled scope: the host disables the readers generation saw, any other read is reported
// =============================================================================

namespace {
// T1 exports "v"; T2 reads it.
constexpr auto s_valueReader = R"(Define({ { name = 'S', tests = {
    { name = 'T1', func = function() Orchestrator.SetValue(Orchestrator.GetScope(), 'v', 5) end },
    { name = 'T2', func = function() got = Sequence('S'):Test('T1'):Value(name or 'v') end },
} } }))";
}    // namespace

TEST_F(ExecutionTest, ValueOfDisabledTest_UndetectedDependency)
{
    lua.script(s_valueReader);
    lua.script("Deselect('S', 'T1')");
    EXPECT_FALSE(runSection());
    EXPECT_EQ(result("S", "T2"), "fail");
    EXPECT_NE(reason("S", "T2").find("Undetected dependency: test \"T2\" of sequence \"S\" reads \"v\" of test \"T1\" "
                                     "of sequence \"S\", which is disabled"),
              std::string::npos)
      << reason("S", "T2");
}

TEST_F(ExecutionTest, ValueOfTestInDisabledSequence_UndetectedDependency)
{
    lua.script(R"(Define({
        { name = 'Src', tests = {
            { name = 'T1', func = function() Orchestrator.SetValue(Orchestrator.GetScope(), 'v', 5) end },
        } },
        { name = 'R', tests = { { name = 'Use', func = function() Sequence('Src'):Test('T1'):Value('v') end } } },
    }))");
    lua.script("Deselect('Src')");
    EXPECT_FALSE(runSection());
    EXPECT_NE(reason("R", "Use").find("Undetected dependency"), std::string::npos) << reason("R", "Use");
}

TEST_F(ExecutionTest, SequenceBodyReadsDisabledTest_UndetectedDependency)
{
    lua.script(R"(Define({
        { name = 'Src', tests = {
            { name = 'T1', func = function() Orchestrator.SetValue(Orchestrator.GetScope(), 'v', 5) end },
            { name = 'T2' },
        } },
        { name = 'R', func = function() Sequence('Src'):Test('T1'):Value('v') end, tests = { { name = 'Use' } } },
    }))");
    lua.script("Deselect('Src', 'T1')");
    EXPECT_FALSE(runSection());
    EXPECT_EQ(result("R"), "fail");
    EXPECT_EQ(reason("R").find("Undetected dependency: sequence \"R\" reads \"v\" of test \"T1\" of sequence \"Src\""),
              0u)
      << reason("R");
}

TEST_F(ExecutionTest, ValueOfEnabledTest_Read)
{
    lua.script(s_valueReader);
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S", "T2"), "pass");
    EXPECT_EQ(lua["got"].get<int>(), 5);
}

TEST_F(ExecutionTest, MissingValue_StillNotFound)
{
    lua.script("name = 'nope'");
    lua.script(s_valueReader);
    EXPECT_FALSE(runSection());
    EXPECT_NE(reason("S", "T2").find("NotFound"), std::string::npos) << reason("S", "T2");
    EXPECT_EQ(reason("S", "T2").find("Undetected"), std::string::npos);
}

TEST_F(OrchestratorTestFixture, ValueOfDisabledTest_OnlyReportedAfterGeneration)
{
    createTest("S", "T1");
    createTest("S", "T2", true);
    lua.script(R"(
        local Scope = require('lua/core/framework/scope')
        Orchestrator.SetValue(Scope:New('S', 'T1'), 'v', 5)
        Deselect('S', 'T1')
        function Read()
            local ok, err = pcall(Orchestrator.GetValue, Scope:New('S', 'T1'), 'v')
            if ok then return 'read ' .. tostring(err) end
            return err.what
        end
    )");
    EXPECT_EQ(lua.script("return Read()").get<std::string>(), "read 5");
    for (const char* stage : {"validation", "execution"}) {
        SCOPED_TRACE(stage);
        setStage(stage);
        EXPECT_NE(lua.script("return Read()").get<std::string>().find("Undetected dependency"), std::string::npos);
    }
    // Outside any scope.
    lua.script("Context.orchestrator.scope = nil");
    EXPECT_EQ(lua.script("return Read()").get<std::string>().find("Undetected dependency: a script reads \"v\""), 0u);
}

// =============================================================================
// ToBeEnabled(): checked at generation, met once the scope runs
// =============================================================================

TEST_F(ExecutionTest, ToBeEnabled_MetWhenRunning)
{
    lua.script(R"(
        local Execution = require('lua/core/framework/scope_requirement/execution')
        Define({ { name = 'S', tests = {
            { name = 'T1', func = function() Requires(Execution:New(Orchestrator, Orchestrator.GetScope()):ToBeEnabled()) end },
        } } })
    )");
    ASSERT_TRUE(runSection()) << lastError;
    EXPECT_EQ(result("S", "T1"), "pass");
}

TEST_F(OrchestratorTestFixture, ToBeEnabled_MetAtValidation)
{
    createTest("S", "T1", true);
    setStage("validation");
    EXPECT_TRUE(lua.script(R"(
        local Validation = require('lua/core/framework/scope_requirement/validation')
        return pcall(Requires, Validation:New(Orchestrator, Orchestrator.GetScope()):ToBeEnabled())
    )").get<bool>());
}
