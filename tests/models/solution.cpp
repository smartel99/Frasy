/**
 * @file    solution.cpp
 * @brief   Unit tests for Models::Solution: ordering, generation parsing, enable flags and per-UUT states.
 */
#include <gtest/gtest.h>
#include <utils/models/solution.h>

#include <initializer_list>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using Frasy::Models::Dependency;
using Frasy::Models::ExecutionState;
using Frasy::Models::Sequence;
using Frasy::Models::Solution;

namespace {
using Names = std::vector<std::string>;

Solution FromJson(const std::string& text)
{
    std::istringstream is(text);
    return Solution::FromGeneration(is);
}

// Two sections, "A" is split across both (subsequences), with two test stages in "B".
constexpr auto s_splitGeneration = R"([
    [[ {"name": "A", "tests": [["a1", "a2"]]},
       {"name": "B", "tests": [["b1"], ["b2", "b3"]]} ]],
    [[ {"name": "A", "tests": [["a3"]]} ],
     [ {"name": "C", "tests": [["c1"]]} ]]
])";

// Invalid JSON, or valid JSON with a malformed entry, possibly after valid ones.
constexpr const char* s_badGenerations[] = {
  R"([[[ {"name": "Z", "tests": [["z1"]] )",                                       // Truncated.
  R"([[[ {"tests": [["z1"]]} ]]])",                                                // Missing name.
  R"([[[ {"name": "Z"} ]]])",                                                      // Missing tests.
  R"([[[ {"name": "Z", "tests": [[42]]} ]]])",                                     // Test is not a string.
  R"([[[ {"name": "A", "tests": [["x"]]}, {"name": "Z"} ]]])",                     // Valid prefix, then missing tests.
  R"([[[ {"name": "A", "tests": [["x"]]} ]], [[ {"name": 7, "tests": []} ]]])",    // Bad second section.
};

void LoadDependencies(Solution& solution, const std::string& text)
{
    std::istringstream is(text);
    solution.LoadDependencies(is);
}

// a2 reads a1's "v"; sequence C reads b3's "w".
constexpr auto s_dependencies = R"([
    {"from": {"sequence": "A", "test": "a2"}, "to": {"sequence": "A", "test": "a1"}, "kind": "value", "name": "v"},
    {"from": {"sequence": "C"}, "to": {"sequence": "B", "test": "b3"}, "kind": "value", "name": "w"}
])";

// Malformed, or an entry the solution can't hold, possibly after a valid one.
constexpr const char* s_badDependencies[] = {
  R"([ {"from": {"sequence": "A", "test": "a2"}, )",    // Truncated.
  R"({"from": {"sequence": "A"}})",                     // Not a list.
  R"([ {"from": {"sequence": "A"}, "to": {"sequence": "B", "test": "b1"}, "kind": "other", "name": "v"} ])",
  R"([ {"from": {"sequence": "A"}, "to": {"sequence": "A"}, "kind": "run", "name": "v"} ])",
  R"([ {"from": {"sequence": "A", "test": "a2"}, "to": {"sequence": "B", "test": "b1"}, "kind": "run"} ])",
  R"([ {"from": {"sequence": "A"}, "to": {"sequence": "B", "test": "b1"}, "name": "v"} ])",       // No kind.
  R"([ {"from": {"sequence": "A"}, "to": {"sequence": "B", "test": "b1"}, "kind": "value"} ])",    // No name.
  R"([ {"to": {"sequence": "B", "test": "b1"}, "kind": "value", "name": "v"} ])",                  // No from.
  R"([ {"from": {"test": "a1"}, "to": {"sequence": "B", "test": "b1"}, "kind": "value", "name": "v"} ])",
  R"([ {"from": {"sequence": "Z"}, "to": {"sequence": "B", "test": "b1"}, "kind": "value", "name": "v"} ])",
  R"([ {"from": {"sequence": "A"}, "to": {"sequence": "B", "test": "zz"}, "kind": "value", "name": "v"} ])",
  R"([ {"from": {"sequence": "A"}, "to": {"sequence": "B", "test": "b1"}, "kind": "value", "name": "v"},
       {"from": {"sequence": "A", "test": "a3"}, "to": {"sequence": "C", "test": "b1"}, "kind": "value",
        "name": "v"} ])",    // Valid, then a test of another sequence.
};

Solution Replaced(Solution solution, const std::string& text, std::size_t uutCount)
{
    solution.ReplaceWith(FromJson(text), uutCount);
    return solution;
}
}    // namespace

// =============================================================================
// Construction / ordering
// =============================================================================

TEST(Solution, NewEntriesAreEnabled)
{
    Solution solution;
    solution.AddTest("S", "T");
    EXPECT_TRUE(solution.sequences.at("S").enabled);
    EXPECT_TRUE(solution.sequences.at("S").tests.at("T").enabled);
}

TEST(Solution, AddSequenceKeepsFirstAppearanceOrder)
{
    Solution solution;
    solution.AddSequence("B");
    solution.AddSequence("A");
    solution.AddSequence("B");
    EXPECT_EQ(solution.sequenceOrder, (Names {"B", "A"}));
    EXPECT_EQ(solution.sequences.size(), 2u);
}

TEST(Solution, AddSequenceReturnsExistingEntry)
{
    Solution solution;
    solution.AddSequence("A").enabled = false;
    EXPECT_FALSE(solution.AddSequence("A").enabled);
}

TEST(Solution, AddTestCreatesSequenceAndDedupes)
{
    Solution solution;
    solution.AddTest("S", "T2");
    solution.AddTest("S", "T1");
    solution.AddTest("S", "T2");
    EXPECT_EQ(solution.sequenceOrder, (Names {"S"}));
    EXPECT_EQ(solution.sequences.at("S").testOrder, (Names {"T2", "T1"}));
    EXPECT_EQ(solution.sequences.at("S").tests.size(), 2u);
}

TEST(Solution, SequenceConstructorDedupesTests)
{
    Sequence sequence(false, {"T1", "T2", "T1"});
    EXPECT_FALSE(sequence.enabled);
    EXPECT_EQ(sequence.testOrder, (Names {"T1", "T2"}));
    EXPECT_EQ(sequence.tests.size(), 2u);
    EXPECT_TRUE(sequence.tests.at("T1").enabled);
}

TEST(Solution, ClearResetsOrder)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.Clear();
    EXPECT_TRUE(solution.sections.empty());
    EXPECT_TRUE(solution.sequences.empty());
    EXPECT_TRUE(solution.sequenceOrder.empty());
}

TEST(Solution, SetEnableOnUnknownThrows)
{
    Solution solution;
    solution.AddTest("S", "T");
    EXPECT_THROW(solution.SetSequenceEnable("X", false), std::out_of_range);
    EXPECT_THROW(solution.SetTestEnable("S", "X", false), std::out_of_range);
    EXPECT_THROW(solution.SetTestEnable("X", "T", false), std::out_of_range);
}

// =============================================================================
// FromGeneration
// =============================================================================

TEST(SolutionFromGeneration, KeepsSectionsLayout)
{
    const Solution solution = FromJson(s_splitGeneration);
    ASSERT_EQ(solution.sections.size(), 2u);
    ASSERT_EQ(solution.sections[0].size(), 1u);
    ASSERT_EQ(solution.sections[0][0].size(), 2u);
    EXPECT_EQ(solution.sections[0][0][1].first, "B");
    EXPECT_EQ(solution.sections[0][0][1].second, (std::vector<Names> {{"b1"}, {"b2", "b3"}}));
    ASSERT_EQ(solution.sections[1].size(), 2u);
    EXPECT_EQ(solution.sections[1][0][0].first, "A");
    EXPECT_EQ(solution.sections[1][1][0].first, "C");
}

TEST(SolutionFromGeneration, SequenceOrderIsFirstAppearance)
{
    const Solution solution = FromJson(s_splitGeneration);
    EXPECT_EQ(solution.sequenceOrder, (Names {"A", "B", "C"}));
    EXPECT_EQ(solution.sequences.size(), 3u);
}

TEST(SolutionFromGeneration, TestOrderSpansStagesAndSubsequences)
{
    const Solution solution = FromJson(s_splitGeneration);
    EXPECT_EQ(solution.sequences.at("A").testOrder, (Names {"a1", "a2", "a3"}));
    EXPECT_EQ(solution.sequences.at("B").testOrder, (Names {"b1", "b2", "b3"}));
    EXPECT_EQ(solution.sequences.at("C").testOrder, (Names {"c1"}));
}

TEST(SolutionFromGeneration, EntriesEnabledAndStatesEmpty)
{
    const Solution solution = FromJson(s_splitGeneration);
    for (const auto& [sName, sequence] : solution.sequences) {
        EXPECT_TRUE(sequence.enabled) << sName;
        EXPECT_TRUE(sequence.state.empty()) << sName;
        for (const auto& [tName, test] : sequence.tests) {
            EXPECT_TRUE(test.enabled) << tName;
            EXPECT_TRUE(test.state.empty()) << tName;
        }
    }
}

TEST(SolutionFromGeneration, EmptyGeneration)
{
    const Solution solution = FromJson("[]");
    EXPECT_TRUE(solution.sections.empty());
    EXPECT_TRUE(solution.sequences.empty());
    EXPECT_TRUE(solution.sequenceOrder.empty());
}

TEST(SolutionFromGeneration, BadInputThrows)
{
    for (const auto* text : s_badGenerations) {
        EXPECT_ANY_THROW(FromJson(text)) << text;
    }
}

// =============================================================================
// LoadDependencies
// =============================================================================

TEST(SolutionLoadDependencies, Loads)
{
    Solution solution = FromJson(s_splitGeneration);
    LoadDependencies(solution, s_dependencies);
    EXPECT_EQ(solution.dependencies,
              (std::vector<Dependency> {{"A", "a2", "A", "a1", Dependency::Kind::value, "v"},
                                        {"C", "", "B", "b3", Dependency::Kind::value, "w"}}));
}

TEST(SolutionLoadDependencies, LoadsRunEdges)
{
    Solution solution = FromJson(s_splitGeneration);
    LoadDependencies(solution, R"([
        {"from": {"sequence": "A", "test": "a2"}, "to": {"sequence": "A", "test": "a2"}, "kind": "run"},
        {"from": {"sequence": "C"}, "to": {"sequence": "C"}, "kind": "run"}
    ])");
    EXPECT_EQ(solution.dependencies,
              (std::vector<Dependency> {{"A", "a2", "A", "a2", Dependency::Kind::run, ""},
                                        {"C", "", "C", "", Dependency::Kind::run, ""}}));
}

TEST(SolutionLoadDependencies, NullOrEmptyIsNone)
{
    for (const auto* text : {"null", "[]"}) {
        Solution solution = FromJson(s_splitGeneration);
        LoadDependencies(solution, s_dependencies);
        LoadDependencies(solution, text);
        EXPECT_TRUE(solution.dependencies.empty()) << text;
    }
}

TEST(SolutionLoadDependencies, BadInputThrowsAndKeepsPrevious)
{
    Solution solution = FromJson(s_splitGeneration);
    LoadDependencies(solution, s_dependencies);
    const auto previous = solution.dependencies;
    for (const auto* text : s_badDependencies) {
        EXPECT_ANY_THROW(LoadDependencies(solution, text)) << text;
        EXPECT_EQ(solution.dependencies, previous) << text;
    }
}

TEST(SolutionLoadDependencies, ClearRemovesThem)
{
    Solution solution = FromJson(s_splitGeneration);
    LoadDependencies(solution, s_dependencies);
    solution.Clear();
    EXPECT_TRUE(solution.dependencies.empty());
}

// =============================================================================
// ReplaceWith
// =============================================================================

TEST(SolutionReplaceWith, TakesFreshDependencies)
{
    Solution solution = FromJson(s_splitGeneration);
    LoadDependencies(solution, s_dependencies);
    Solution fresh = FromJson(s_splitGeneration);
    LoadDependencies(fresh, R"([ {"from": {"sequence": "B", "test": "b1"}, "to": {"sequence": "A", "test": "a3"},
                                  "kind": "value", "name": "x"} ])");
    solution.ReplaceWith(std::move(fresh), 1);
    EXPECT_EQ(solution.dependencies, (std::vector<Dependency> {{"B", "b1", "A", "a3", Dependency::Kind::value, "x"}}));
}

TEST(SolutionReplaceWith, KeepsEnableFlags)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.SetSequenceEnable("B", false);
    solution.SetTestEnable("A", "a3", false);

    // "C" removed, "D" added, "a4" added.
    solution = Replaced(solution,
                        R"([[[ {"name": "A", "tests": [["a1", "a3", "a4"]]},
                               {"name": "B", "tests": [["b1"]]},
                               {"name": "D", "tests": [["d1"]]} ]]])",
                        1);

    EXPECT_EQ(solution.sequenceOrder, (Names {"A", "B", "D"}));
    EXPECT_FALSE(solution.sequences.contains("C"));
    EXPECT_FALSE(solution.sequences.at("B").enabled);
    EXPECT_TRUE(solution.sequences.at("B").tests.at("b1").enabled);
    EXPECT_TRUE(solution.sequences.at("A").enabled);
    EXPECT_FALSE(solution.sequences.at("A").tests.at("a3").enabled);
    EXPECT_TRUE(solution.sequences.at("A").tests.at("a4").enabled);
    EXPECT_TRUE(solution.sequences.at("D").enabled);
}

TEST(SolutionReplaceWith, RemovedThenReaddedEntryIsEnabledAgain)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.SetSequenceEnable("C", false);
    solution.SetTestEnable("A", "a3", false);

    solution.ReplaceWith(FromJson(R"([[[ {"name": "A", "tests": [["a1"]]} ]]])"), 1);
    ASSERT_FALSE(solution.sequences.contains("C"));
    solution.ReplaceWith(FromJson(s_splitGeneration), 1);

    EXPECT_TRUE(solution.sequences.at("C").enabled);
    EXPECT_TRUE(solution.sequences.at("A").tests.at("a3").enabled);
}

TEST(SolutionReplaceWith, ResetsStates)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.SetSequenceEnable("B", false);
    solution.ResetStates(1);
    solution.sequences.at("A").state[1] = ExecutionState::failed;

    solution.ReplaceWith(FromJson(s_splitGeneration), 2);

    const auto& a = solution.sequences.at("A");
    EXPECT_EQ(a.state, (std::vector {ExecutionState::idle, ExecutionState::idle, ExecutionState::idle}));
    EXPECT_EQ(a.tests.at("a3").state.size(), 3u);
    EXPECT_EQ(solution.sequences.at("B").state[2], ExecutionState::disabled);
    EXPECT_EQ(solution.sequences.at("B").tests.at("b2").state[1], ExecutionState::disabled);
}

TEST(SolutionReplaceWith, BadGenerationLeavesSolutionUntouched)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.SetSequenceEnable("B", false);
    solution.SetTestEnable("A", "a2", false);
    solution.ResetStates(2);
    solution.sequences.at("C").state[1] = ExecutionState::passed;

    for (const auto* text : s_badGenerations) {
        EXPECT_ANY_THROW(solution.ReplaceWith(FromJson(text), 4)) << text;
        EXPECT_EQ(solution.sections.size(), 2u) << text;
        EXPECT_EQ(solution.sequenceOrder, (Names {"A", "B", "C"})) << text;
        EXPECT_EQ(solution.sequences.at("A").testOrder, (Names {"a1", "a2", "a3"})) << text;
        EXPECT_FALSE(solution.sequences.contains("Z")) << text;
        EXPECT_FALSE(solution.sequences.at("B").enabled) << text;
        EXPECT_FALSE(solution.sequences.at("A").tests.at("a2").enabled) << text;
        EXPECT_EQ(solution.sequences.at("B").state.size(), 3u) << text;
        EXPECT_EQ(solution.sequences.at("C").state[1], ExecutionState::passed) << text;
    }
}

// =============================================================================
// ResetStates
// =============================================================================

TEST(SolutionResetStates, SizesForOneBasedUuts)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.ResetStates(3);
    for (const auto& [sName, sequence] : solution.sequences) {
        EXPECT_EQ(sequence.state.size(), 4u) << sName;
        for (const auto& [tName, test] : sequence.tests) {
            EXPECT_EQ(test.state.size(), 4u) << tName;
        }
    }
}

TEST(SolutionResetStates, NoUuts)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.ResetStates(0);
    EXPECT_EQ(solution.sequences.at("A").state.size(), 1u);
    EXPECT_EQ(solution.sequences.at("A").tests.at("a1").state.size(), 1u);
}

TEST(SolutionResetStates, IdleOrDisabledFromEnableFlags)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.SetSequenceEnable("B", false);
    solution.SetTestEnable("A", "a2", false);
    solution.ResetStates(2);

    const auto& a = solution.sequences.at("A");
    const auto& b = solution.sequences.at("B");
    EXPECT_EQ(a.state, (std::vector {ExecutionState::idle, ExecutionState::idle, ExecutionState::idle}));
    EXPECT_EQ(a.tests.at("a1").state[1], ExecutionState::idle);
    EXPECT_EQ(a.tests.at("a2").state[1], ExecutionState::disabled);
    EXPECT_EQ(b.state[2], ExecutionState::disabled);
    // Tests of a disabled sequence are disabled, whatever their own flag.
    EXPECT_TRUE(b.tests.at("b1").enabled);
    EXPECT_EQ(b.tests.at("b1").state[2], ExecutionState::disabled);
}

TEST(SolutionResetStates, OverwritesPreviousRun)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.ResetStates(1);
    auto& a                   = solution.sequences.at("A");
    a.state[1]                = ExecutionState::failed;
    a.tests.at("a1").state[1] = ExecutionState::running;

    solution.ResetStates(2);
    EXPECT_EQ(a.state, (std::vector {ExecutionState::idle, ExecutionState::idle, ExecutionState::idle}));
    EXPECT_EQ(a.tests.at("a1").state[1], ExecutionState::idle);
}

// =============================================================================
// State transitions
// =============================================================================

namespace {
using enum ExecutionState;

Solution Running(std::size_t uutCount = 2)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.ResetStates(uutCount);
    return solution;
}
}    // namespace

TEST(SolutionStates, NormalTestLifecycle)
{
    Solution solution = Running();
    EXPECT_TRUE(solution.SetTestState(1, "A", "a1", running));
    EXPECT_EQ(solution.sequences.at("A").tests.at("a1").state[1], running);
    EXPECT_EQ(solution.sequences.at("A").tests.at("a1").state[2], idle);    // Other UUT untouched.
    EXPECT_TRUE(solution.SetTestState(1, "A", "a1", passed));
    EXPECT_EQ(solution.sequences.at("A").tests.at("a1").state[1], passed);
    EXPECT_FALSE(solution.SetTestState(1, "A", "a1", passed));    // Unchanged.
}

TEST(SolutionStates, StartNeverOverwritesSkipOrDisable)
{
    for (const auto skip : {disabled, skipped}) {
        Solution solution = Running();
        ASSERT_TRUE(solution.SetTestState(1, "A", "a1", skip));
        ASSERT_TRUE(solution.SetSequenceState(1, "B", skip));
        EXPECT_FALSE(solution.SetTestState(1, "A", "a1", running)) << int(skip);
        EXPECT_FALSE(solution.SetSequenceState(1, "B", running)) << int(skip);
        EXPECT_EQ(solution.sequences.at("A").tests.at("a1").state[1], skip);
        EXPECT_EQ(solution.sequences.at("B").state[1], skip);
    }
}

// An end is what Lua decided: it always applies.
TEST(SolutionStates, EndOverwritesSkipOrDisable)
{
    for (const auto skip : {disabled, skipped}) {
        for (const auto end : {passed, failed, incomplete, error}) {
            Solution solution = Running();
            ASSERT_TRUE(solution.SetTestState(1, "A", "a1", skip));
            ASSERT_TRUE(solution.SetSequenceState(1, "B", skip));
            EXPECT_TRUE(solution.SetTestState(1, "A", "a1", end)) << int(skip) << " -> " << int(end);
            EXPECT_TRUE(solution.SetSequenceState(1, "B", end)) << int(skip) << " -> " << int(end);
            EXPECT_EQ(solution.sequences.at("A").tests.at("a1").state[1], end);
            EXPECT_EQ(solution.sequences.at("B").state[1], end);
        }
    }
}

TEST(SolutionStates, SkipAndDisableAlwaysApply)
{
    Solution solution = Running();
    ASSERT_TRUE(solution.SetTestState(1, "A", "a1", running));
    EXPECT_TRUE(solution.SetTestState(1, "A", "a1", skipped));
    EXPECT_TRUE(solution.SetTestState(1, "A", "a1", disabled));
    EXPECT_EQ(solution.sequences.at("A").tests.at("a1").state[1], disabled);
}

TEST(SolutionStates, FlagDisabledKeptByStartNotByEnd)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.SetTestEnable("A", "a2", false);
    solution.ResetStates(1);
    EXPECT_FALSE(solution.SetTestState(1, "A", "a2", running));
    EXPECT_EQ(solution.sequences.at("A").tests.at("a2").state[1], disabled);
    EXPECT_TRUE(solution.SetTestState(1, "A", "a2", passed));
    EXPECT_EQ(solution.sequences.at("A").tests.at("a2").state[1], passed);
}

TEST(SolutionStates, SequenceSkipCascadesToIdleTestsOnly)
{
    Solution solution = Running();
    ASSERT_TRUE(solution.SetTestState(1, "A", "a1", passed));
    ASSERT_TRUE(solution.SetSequenceState(1, "A", skipped));
    const auto& a = solution.sequences.at("A");
    EXPECT_EQ(a.state[1], skipped);
    EXPECT_EQ(a.tests.at("a1").state[1], passed);    // Already done, kept.
    EXPECT_EQ(a.tests.at("a2").state[1], skipped);
    EXPECT_EQ(a.tests.at("a3").state[1], skipped);
    EXPECT_EQ(a.tests.at("a2").state[2], idle);    // Other UUT untouched.
}

// Only skips cascade: tests that never ran stay idle under a failed or incomplete sequence.
TEST(SolutionStates, SequenceEndOtherThanSkipDoesntCascade)
{
    for (const auto end : {passed, failed, incomplete, error}) {
        Solution solution = Running();
        ASSERT_TRUE(solution.SetTestState(1, "A", "a1", failed));
        ASSERT_TRUE(solution.SetSequenceState(1, "A", end));
        const auto& a = solution.sequences.at("A");
        EXPECT_EQ(a.tests.at("a1").state[1], failed) << int(end);
        EXPECT_EQ(a.tests.at("a2").state[1], idle) << int(end);
        EXPECT_EQ(a.tests.at("a3").state[1], idle) << int(end);
    }
}

TEST(SolutionStates, RepeatedSequenceSkipIsNoChange)
{
    Solution solution = Running();
    ASSERT_TRUE(solution.SetSequenceState(1, "B", disabled));
    EXPECT_FALSE(solution.SetSequenceState(1, "B", disabled));
    EXPECT_EQ(solution.sequences.at("B").tests.at("b3").state[1], disabled);
}

TEST(SolutionStates, UnknownTargetsIgnored)
{
    Solution solution = Running(1);
    EXPECT_FALSE(solution.SetSequenceState(1, "Z", running));
    EXPECT_FALSE(solution.SetTestState(1, "Z", "a1", running));
    EXPECT_FALSE(solution.SetTestState(1, "A", "z", running));
    EXPECT_FALSE(solution.SetSequenceState(2, "A", running));    // UUT out of range.
    EXPECT_FALSE(solution.SetTestState(2, "A", "a1", running));
    EXPECT_FALSE(solution.SetSequenceState(99, "A", skipped));

    Solution empty = FromJson(s_splitGeneration);    // States never sized.
    EXPECT_FALSE(empty.SetSequenceState(0, "A", running));
    EXPECT_FALSE(empty.SetTestState(0, "A", "a1", running));
}

// =============================================================================
// ApplyProgress
// =============================================================================

TEST(SolutionApplyProgress, MapsEveryEventType)
{
    using Frasy::Report::Result;
    struct Case {
        const char*    type;
        Result         result;
        bool           isTest;
        ExecutionState expected;
    };
    for (const auto& [type, result, isTest, expected] : std::initializer_list<Case> {
           {"sequence_start", Result::Pass, false, running},
           {"sequence_end", Result::Pass, false, passed},
           {"sequence_end", Result::Fail, false, failed},
           {"sequence_end", Result::Skipped, false, skipped},
           {"sequence_end", Result::Disabled, false, disabled},
           {"sequence_end", Result::Incomplete, false, incomplete},
           {"sequence_end", static_cast<Result>(0xFF), false, failed},    // Unknown: never a pass.
           {"test_start", Result::Pass, true, running},
           {"test_end", Result::Pass, true, passed},
           {"test_end", Result::Fail, true, failed},
           {"test_end", Result::Skipped, true, skipped},
           {"test_end", Result::Disabled, true, disabled},
           {"test_end", Result::Incomplete, true, incomplete},
           {"test_end", static_cast<Result>(0xFF), true, failed},
         }) {
        const auto name     = std::string(Frasy::Report::toString(result));
        Solution   solution = Running();
        if (isTest) {
            EXPECT_TRUE(solution.ApplyProgress(type, 2, "b2", "B", result)) << type << " " << name;
            EXPECT_EQ(solution.sequences.at("B").tests.at("b2").state[2], expected) << type << " " << name;
            EXPECT_EQ(solution.sequences.at("B").state[2], idle) << type;
        }
        else {
            EXPECT_TRUE(solution.ApplyProgress(type, 2, "B", "", result)) << type << " " << name;
            EXPECT_EQ(solution.sequences.at("B").state[2], expected) << type << " " << name;
        }
        EXPECT_EQ(solution.sequences.at("B").state[1], idle) << type;    // Other UUT untouched.
    }
}

TEST(SolutionApplyProgress, SequenceEndSkippedOrDisabledCascades)
{
    using Frasy::Report::Result;
    for (const auto& [result, expected] :
         {std::pair {Result::Skipped, skipped}, std::pair {Result::Disabled, disabled}}) {
        Solution solution = Running();
        ASSERT_TRUE(solution.ApplyProgress("sequence_start", 1, "B", "", Result::Pass));
        ASSERT_TRUE(solution.ApplyProgress("sequence_end", 1, "B", "", result));
        for (const auto& [tName, test] : solution.sequences.at("B").tests) {
            EXPECT_EQ(test.state[1], expected) << tName;
        }
    }
}

TEST(SolutionApplyProgress, IgnoresExpectationsAndUnknownTypes)
{
    using Frasy::Report::Result;
    Solution solution = Running();
    EXPECT_FALSE(solution.ApplyProgress("expectation", 1, "Voltage", "A", Result::Fail));
    EXPECT_FALSE(solution.ApplyProgress("", 1, "A", "", Result::Pass));
    EXPECT_FALSE(solution.ApplyProgress("Sequence_Start", 1, "A", "", Result::Pass));
    EXPECT_FALSE(solution.ApplyProgress("test_start", 1, "a1", "Z", Result::Pass));    // Unknown parent.
    // No longer sent: the end events carry skips.
    EXPECT_FALSE(solution.ApplyProgress("sequence_skipped", 1, "A", "", Result::Skipped));
    EXPECT_FALSE(solution.ApplyProgress("test_disabled", 1, "a1", "A", Result::Disabled));
    for (const auto& [sName, sequence] : solution.sequences) {
        EXPECT_EQ(sequence.state, (std::vector {idle, idle, idle})) << sName;
        for (const auto& [tName, test] : sequence.tests) {
            EXPECT_EQ(test.state, (std::vector {idle, idle, idle})) << tName;
        }
    }
}

// What Lua sends for a disabled test: its start, then its end with the disabled result.
TEST(SolutionApplyProgress, LuaDisabledTest)
{
    using Frasy::Report::Result;
    // Disabled from Lua only: it runs, then ends disabled.
    Solution solution = Running();
    EXPECT_TRUE(solution.ApplyProgress("test_start", 1, "a2", "A", Result::Pass));
    EXPECT_TRUE(solution.ApplyProgress("test_end", 1, "a2", "A", Result::Disabled));
    EXPECT_EQ(solution.sequences.at("A").tests.at("a2").state[1], disabled);

    // Disabled from C++: disabled from the start, which the start event doesn't change.
    Solution flagged = FromJson(s_splitGeneration);
    flagged.SetTestEnable("A", "a2", false);
    flagged.ResetStates(1);
    EXPECT_FALSE(flagged.ApplyProgress("test_start", 1, "a2", "A", Result::Pass));
    EXPECT_FALSE(flagged.ApplyProgress("test_end", 1, "a2", "A", Result::Disabled));
    EXPECT_EQ(flagged.sequences.at("A").tests.at("a2").state[1], disabled);
}

// =============================================================================
// DisableUut / FinishRun
// =============================================================================

TEST(SolutionStates, DisableUut)
{
    Solution solution = Running();
    solution.DisableUut(2);
    for (const auto& [sName, sequence] : solution.sequences) {
        EXPECT_EQ(sequence.state[1], idle) << sName;
        EXPECT_EQ(sequence.state[2], disabled) << sName;
        for (const auto& [tName, test] : sequence.tests) {
            EXPECT_EQ(test.state[1], idle) << tName;
            EXPECT_EQ(test.state[2], disabled) << tName;
        }
    }
    solution.DisableUut(99);    // Out of range: ignored.
}

TEST(SolutionStates, FinishRunAbortsOnlyRunning)
{
    Solution solution = Running();
    solution.SetSequenceState(1, "A", running);
    solution.SetTestState(1, "A", "a1", passed);
    solution.SetTestState(1, "A", "a2", running);
    solution.SetTestState(2, "A", "a1", failed);
    solution.SetSequenceState(2, "B", skipped);

    solution.FinishRun();

    const auto& a = solution.sequences.at("A");
    EXPECT_EQ(a.state[1], error);
    EXPECT_EQ(a.tests.at("a1").state[1], passed);
    EXPECT_EQ(a.tests.at("a2").state[1], error);
    EXPECT_EQ(a.tests.at("a3").state[1], idle);    // Never reached.
    EXPECT_EQ(a.tests.at("a1").state[2], failed);
    EXPECT_EQ(solution.sequences.at("B").state[2], skipped);
    EXPECT_EQ(solution.sequences.at("C").state[1], idle);
}

// =============================================================================
// DisabledScopes
// =============================================================================

using Frasy::Models::DisabledScope;

TEST(SolutionDisabledScopes, EmptyWhenAllEnabled)
{
    EXPECT_TRUE(FromJson(s_splitGeneration).DisabledScopes().empty());
    EXPECT_TRUE(Solution {}.DisabledScopes().empty());
}

TEST(SolutionDisabledScopes, ListsOnlyWhatIsDisabledInOrder)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.SetTestEnable("A", "a3", false);
    solution.SetTestEnable("A", "a1", false);
    solution.SetSequenceEnable("C", false);
    EXPECT_EQ(solution.DisabledScopes(),
              (std::vector<DisabledScope> {
                {.sequence = "A", .enabled = true, .disabledTests = {"a1", "a3"}},
                {.sequence = "C", .enabled = false, .disabledTests = {}},
              }));
}

TEST(SolutionDisabledScopes, DisabledSequenceKeepsItsTestFlags)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.SetTestEnable("B", "b2", false);
    solution.SetSequenceEnable("B", false);
    EXPECT_EQ(solution.DisabledScopes(),
              (std::vector<DisabledScope> {{.sequence = "B", .enabled = false, .disabledTests = {"b2"}}}));
}

TEST(SolutionDisabledScopes, ReEnabledIsGone)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.SetTestEnable("A", "a1", false);
    solution.SetSequenceEnable("C", false);
    solution.SetTestEnable("A", "a1", true);
    solution.SetSequenceEnable("C", true);
    EXPECT_TRUE(solution.DisabledScopes().empty());
}

// =============================================================================
// Value cascade: readers of a disabled value are disabled too
// =============================================================================

namespace {
/// `from` reads value "v" of `to`; an empty test is the sequence.
Dependency Reads(const std::string& fromSequence,
                 const std::string& fromTest,
                 const std::string& toSequence,
                 const std::string& toTest)
{
    return {fromSequence, fromTest, toSequence, toTest, Dependency::Kind::value, "v"};
}

Solution WithDependencies(std::vector<Dependency> dependencies)
{
    Solution solution     = FromJson(s_splitGeneration);
    solution.dependencies = std::move(dependencies);
    return solution;
}
}    // namespace

TEST(SolutionValueCascade, ReaderOfDisabledTest)
{
    Solution solution = WithDependencies({Reads("B", "b1", "A", "a1")});
    solution.SetTestEnable("A", "a1", false);
    EXPECT_EQ(solution.DisabledScopes(),
              (std::vector<DisabledScope> {{.sequence = "A", .enabled = true, .disabledTests = {"a1"}},
                                           {.sequence = "B", .enabled = true, .disabledTests = {"b1"}}}));
    EXPECT_EQ(solution.DisabledBy("B", "b1"), Reads("B", "b1", "A", "a1"));
    // The operator's own flags and enabled scopes have no cause.
    EXPECT_EQ(solution.DisabledBy("A", "a1"), std::nullopt);
    EXPECT_EQ(solution.DisabledBy("B", "b2"), std::nullopt);
    EXPECT_EQ(solution.DisabledBy("B"), std::nullopt);
    // The checkbox stays the operator's.
    EXPECT_TRUE(solution.sequences.at("B").tests.at("b1").enabled);
}

TEST(SolutionValueCascade, SourceInDisabledSequence)
{
    Solution solution = WithDependencies({Reads("B", "b1", "A", "a1")});
    solution.SetSequenceEnable("A", false);
    EXPECT_EQ(solution.DisabledScopes(),
              (std::vector<DisabledScope> {{.sequence = "A", .enabled = false, .disabledTests = {}},
                                           {.sequence = "B", .enabled = true, .disabledTests = {"b1"}}}));
}

TEST(SolutionValueCascade, SequenceReaderDisabledWhole)
{
    Solution solution = WithDependencies({Reads("C", "", "A", "a2")});
    solution.SetTestEnable("A", "a2", false);
    EXPECT_EQ(solution.DisabledScopes(),
              (std::vector<DisabledScope> {{.sequence = "A", .enabled = true, .disabledTests = {"a2"}},
                                           {.sequence = "C", .enabled = false, .disabledTests = {}}}));
    EXPECT_EQ(solution.DisabledBy("C"), Reads("C", "", "A", "a2"));
    EXPECT_EQ(solution.DisabledBy("C", "c1"), Reads("C", "", "A", "a2"));
}

TEST(SolutionValueCascade, AllTestsCascaded_SequenceStaysEnabled)
{
    Solution solution = WithDependencies({Reads("C", "c1", "A", "a1")});
    solution.SetTestEnable("A", "a1", false);
    EXPECT_EQ(solution.DisabledScopes().back(),
              (DisabledScope {.sequence = "C", .enabled = true, .disabledTests = {"c1"}}));
}

TEST(SolutionValueCascade, Transitive)
{
    // Listed reader first: the cascade doesn't depend on the order of the edges.
    Solution solution = WithDependencies({Reads("C", "c1", "B", "b1"), Reads("B", "b1", "A", "a1")});
    solution.SetTestEnable("A", "a1", false);
    EXPECT_EQ(solution.DisabledScopes(),
              (std::vector<DisabledScope> {{.sequence = "A", .enabled = true, .disabledTests = {"a1"}},
                                           {.sequence = "B", .enabled = true, .disabledTests = {"b1"}},
                                           {.sequence = "C", .enabled = true, .disabledTests = {"c1"}}}));
    EXPECT_EQ(solution.DisabledBy("C", "c1"), Reads("C", "c1", "B", "b1"));
}

TEST(SolutionValueCascade, Cycle)
{
    Solution solution = WithDependencies({Reads("B", "b1", "A", "a1"), Reads("A", "a1", "B", "b1")});
    EXPECT_TRUE(solution.DisabledScopes().empty());
    solution.SetTestEnable("A", "a1", false);
    EXPECT_EQ(solution.DisabledScopes(),
              (std::vector<DisabledScope> {{.sequence = "A", .enabled = true, .disabledTests = {"a1"}},
                                           {.sequence = "B", .enabled = true, .disabledTests = {"b1"}}}));
    EXPECT_EQ(solution.DisabledBy("A", "a1"), std::nullopt);
    EXPECT_EQ(solution.DisabledBy("B", "b1"), Reads("B", "b1", "A", "a1"));
}

// A reader sequence disabled by the cascade disables its tests, and so their readers.
TEST(SolutionValueCascade, ThroughCascadedSequence)
{
    Solution solution = WithDependencies({Reads("B", "b1", "C", "c1"), Reads("C", "", "A", "a1")});
    solution.SetTestEnable("A", "a1", false);
    EXPECT_EQ(solution.DisabledScopes(),
              (std::vector<DisabledScope> {{.sequence = "A", .enabled = true, .disabledTests = {"a1"}},
                                           {.sequence = "B", .enabled = true, .disabledTests = {"b1"}},
                                           {.sequence = "C", .enabled = false, .disabledTests = {}}}));
    EXPECT_EQ(solution.DisabledBy("B", "b1"), Reads("B", "b1", "C", "c1"));
}

// A test's own cause wins over its sequence's.
TEST(SolutionValueCascade, TestCauseWinsOverSequence)
{
    // Operator flag on the test, cascade on its sequence.
    Solution solution = WithDependencies({Reads("C", "", "A", "a1")});
    solution.SetTestEnable("A", "a1", false);
    solution.SetTestEnable("C", "c1", false);
    EXPECT_EQ(solution.DisabledBy("C", "c1"), std::nullopt);
    EXPECT_EQ(solution.DisabledBy("C"), Reads("C", "", "A", "a1"));

    // Cascade on both: the test keeps the read that disabled it.
    solution = WithDependencies({Reads("C", "c1", "A", "a1"), Reads("C", "", "A", "a2")});
    solution.SetTestEnable("A", "a1", false);
    solution.SetTestEnable("A", "a2", false);
    EXPECT_EQ(solution.DisabledBy("C", "c1"), Reads("C", "c1", "A", "a1"));
    EXPECT_EQ(solution.DisabledBy("C"), Reads("C", "", "A", "a2"));
}

TEST(SolutionValueCascade, ReEnablingSourceBringsReadersBack)
{
    Solution solution = WithDependencies({Reads("B", "b1", "A", "a1"), Reads("C", "", "B", "b1")});
    solution.SetTestEnable("A", "a1", false);
    ASSERT_EQ(solution.DisabledScopes().size(), 3u);
    solution.SetTestEnable("A", "a1", true);
    EXPECT_TRUE(solution.DisabledScopes().empty());
    EXPECT_EQ(solution.DisabledBy("C"), std::nullopt);
}

TEST(SolutionValueCascade, OperatorFlagWinsTheCause)
{
    Solution solution = WithDependencies({Reads("B", "b1", "A", "a1")});
    solution.SetTestEnable("A", "a1", false);
    solution.SetTestEnable("B", "b1", false);
    EXPECT_EQ(solution.DisabledBy("B", "b1"), std::nullopt);
}

TEST(SolutionValueCascade, ResetStatesGraysReaders)
{
    Solution solution = WithDependencies({Reads("B", "b1", "A", "a1"), Reads("C", "", "A", "a1")});
    solution.SetTestEnable("A", "a1", false);
    solution.ResetStates(1);
    EXPECT_EQ(solution.sequences.at("A").tests.at("a1").state[1], ExecutionState::disabled);
    EXPECT_EQ(solution.sequences.at("B").state[1], ExecutionState::idle);
    EXPECT_EQ(solution.sequences.at("B").tests.at("b1").state[1], ExecutionState::disabled);
    EXPECT_EQ(solution.sequences.at("B").tests.at("b2").state[1], ExecutionState::idle);
    EXPECT_EQ(solution.sequences.at("C").state[1], ExecutionState::disabled);
    EXPECT_EQ(solution.sequences.at("C").tests.at("c1").state[1], ExecutionState::disabled);
}

// The cascade follows value edges only.
TEST(SolutionValueCascade, IgnoresRunEdges)
{
    Solution solution = WithDependencies({{"A", "a1", "A", "a1", Dependency::Kind::run, ""}});
    solution.SetTestEnable("A", "a1", false);
    EXPECT_EQ(solution.DisabledScopes(),
              (std::vector<DisabledScope> {{.sequence = "A", .enabled = true, .disabledTests = {"a1"}}}));
}

// =============================================================================
// Mandatory scopes (ToBeEnabled): they, and what they need to run, can't be disabled
// =============================================================================

namespace {
/// A mandatory scope; an empty test is the sequence.
Dependency Mandatory(const std::string& sequence, const std::string& test)
{
    return {sequence, test, sequence, test, Dependency::Kind::run, ""};
}
}    // namespace

TEST(SolutionMandatory, Test)
{
    const Solution solution = WithDependencies({Mandatory("A", "a1")});
    EXPECT_EQ(solution.RequiredBy("A", "a1"), Mandatory("A", "a1"));
    // Its sequence holds it.
    EXPECT_EQ(solution.RequiredBy("A"), Mandatory("A", "a1"));
    EXPECT_EQ(solution.RequiredBy("A", "a2"), std::nullopt);
    EXPECT_EQ(solution.RequiredBy("B"), std::nullopt);
}

TEST(SolutionMandatory, SequenceLocksItsTests)
{
    const Solution solution = WithDependencies({Mandatory("A", "")});
    EXPECT_EQ(solution.RequiredBy("A"), Mandatory("A", ""));
    for (const auto* test : {"a1", "a2", "a3"}) {
        EXPECT_EQ(solution.RequiredBy("A", test), Mandatory("A", "")) << test;
    }
    EXPECT_EQ(solution.RequiredBy("C", "c1"), std::nullopt);
}

TEST(SolutionMandatory, ValueSourcesTransitively)
{
    const Solution solution =
      WithDependencies({Mandatory("B", "b1"), Reads("B", "b1", "A", "a1"), Reads("A", "a1", "C", "c1")});
    EXPECT_EQ(solution.RequiredBy("A", "a1"), Mandatory("B", "b1"));
    EXPECT_EQ(solution.RequiredBy("C", "c1"), Mandatory("B", "b1"));
    EXPECT_EQ(solution.RequiredBy("C"), Mandatory("B", "b1"));
    EXPECT_EQ(solution.RequiredBy("A", "a2"), std::nullopt);
    // A reader of a mandatory test isn't required.
    const Solution reader = WithDependencies({Mandatory("A", "a1"), Reads("B", "b1", "A", "a1")});
    EXPECT_EQ(reader.RequiredBy("B", "b1"), std::nullopt);
}

// Its sequence's body reads a value: that source holds the whole sequence, so the mandatory test.
TEST(SolutionMandatory, ThroughCascadedSequence)
{
    Solution solution = WithDependencies({Mandatory("C", "c1"), Reads("C", "", "A", "a2")});
    EXPECT_EQ(solution.RequiredBy("A", "a2"), Mandatory("C", "c1"));
    solution.SetTestEnable("A", "a2", false);
    EXPECT_EQ(solution.EnableRequired(), (Names {"A/a2"}));
}

TEST(SolutionMandatory, MandatorySequenceReaderSource)
{
    const Solution solution = WithDependencies({Mandatory("A", ""), Reads("A", "a2", "C", "c1")});
    EXPECT_EQ(solution.RequiredBy("C", "c1"), Mandatory("A", ""));
}

TEST(SolutionMandatory, CycleWithMandatory)
{
    Solution solution =
      WithDependencies({Mandatory("A", "a1"), Reads("A", "a1", "B", "b1"), Reads("B", "b1", "A", "a1")});
    EXPECT_EQ(solution.RequiredBy("B", "b1"), Mandatory("A", "a1"));
    solution.SetTestEnable("B", "b1", false);
    EXPECT_EQ(solution.EnableRequired(), (Names {"B/b1"}));
    EXPECT_TRUE(solution.DisabledScopes().empty());
}

TEST(SolutionMandatory, UnknownScopeThrows)
{
    const Solution solution = WithDependencies({Mandatory("A", "a1")});
    EXPECT_THROW((void)solution.RequiredBy("Z"), std::out_of_range);
    EXPECT_THROW((void)solution.RequiredBy("A", "zz"), std::out_of_range);
}

TEST(SolutionMandatory, EnableRequiredFollowsChains)
{
    // Two hops: b1 reads a1, which reads c1, in a disabled sequence.
    Solution chain =
      WithDependencies({Mandatory("B", "b1"), Reads("B", "b1", "A", "a1"), Reads("A", "a1", "C", "c1")});
    chain.SetSequenceEnable("C", false);
    EXPECT_EQ(chain.EnableRequired(), (Names {"C"}));

    // Two disabled sources: the second needs another pass.
    Solution sources =
      WithDependencies({Mandatory("B", "b1"), Reads("B", "b1", "A", "a1"), Reads("B", "b1", "C", "c1")});
    sources.SetTestEnable("A", "a1", false);
    sources.SetTestEnable("C", "c1", false);
    EXPECT_EQ(sources.EnableRequired(), (Names {"A/a1", "C/c1"}));
    EXPECT_TRUE(sources.DisabledScopes().empty());
}

TEST(SolutionMandatory, EnableRequired)
{
    Solution none = WithDependencies({Mandatory("A", "a1")});
    none.SetTestEnable("A", "a2", false);
    EXPECT_TRUE(none.EnableRequired().empty());

    Solution test = WithDependencies({Mandatory("A", "a1")});
    test.SetTestEnable("A", "a1", false);
    EXPECT_EQ(test.EnableRequired(), (Names {"A/a1"}));
    EXPECT_TRUE(test.sequences.at("A").tests.at("a1").enabled);

    // A mandatory sequence gets all its tests back.
    Solution sequence = WithDependencies({Mandatory("A", "")});
    sequence.SetSequenceEnable("A", false);
    sequence.SetTestEnable("A", "a2", false);
    EXPECT_EQ(sequence.EnableRequired(), (Names {"A", "A/a2"}));

    // Its sequence, and the value source that keeps it off.
    Solution source = WithDependencies({Mandatory("A", "a1"), Reads("A", "a1", "C", "c1")});
    source.SetSequenceEnable("A", false);
    source.SetTestEnable("C", "c1", false);
    EXPECT_EQ(source.EnableRequired(), (Names {"A", "C/c1"}));
    EXPECT_TRUE(source.DisabledScopes().empty());
}

TEST(SolutionMandatory, ReplaceWithEnablesRequired)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.SetTestEnable("A", "a1", false);
    Solution fresh     = FromJson(s_splitGeneration);
    fresh.dependencies = {Mandatory("A", "a1")};
    EXPECT_EQ(solution.ReplaceWith(std::move(fresh), 1), (Names {"A/a1"}));
    EXPECT_TRUE(solution.sequences.at("A").tests.at("a1").enabled);
    EXPECT_EQ(solution.sequences.at("A").tests.at("a1").state[1], ExecutionState::idle);
}

// =============================================================================
// ApplySelection: flags shown before a run
// =============================================================================

TEST(SolutionApplySelection, IdleAndDisabledFollowTheFlags)
{
    Solution solution = WithDependencies({Reads("B", "b1", "A", "a1")});
    solution.ResetStates(2);
    solution.SetTestEnable("A", "a1", false);
    solution.ApplySelection();
    for (std::size_t uut = 1; uut <= 2; ++uut) {
        EXPECT_EQ(solution.sequences.at("A").tests.at("a1").state[uut], ExecutionState::disabled);
        EXPECT_EQ(solution.sequences.at("B").tests.at("b1").state[uut], ExecutionState::disabled);    // Cascade.
        EXPECT_EQ(solution.sequences.at("A").tests.at("a2").state[uut], ExecutionState::idle);
        EXPECT_EQ(solution.sequences.at("A").state[uut], ExecutionState::idle);
    }

    solution.SetSequenceEnable("C", false);
    solution.ApplySelection();
    EXPECT_EQ(solution.sequences.at("C").state[1], ExecutionState::disabled);
    EXPECT_EQ(solution.sequences.at("C").tests.at("c1").state[1], ExecutionState::disabled);

    // Back on.
    solution.SetTestEnable("A", "a1", true);
    solution.SetSequenceEnable("C", true);
    solution.ApplySelection();
    EXPECT_EQ(solution.sequences.at("A").tests.at("a1").state[1], ExecutionState::idle);
    EXPECT_EQ(solution.sequences.at("B").tests.at("b1").state[1], ExecutionState::idle);
    EXPECT_EQ(solution.sequences.at("C").tests.at("c1").state[2], ExecutionState::idle);
}

TEST(SolutionApplySelection, KeepsRunResults)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.ResetStates(2);
    solution.sequences.at("A").tests.at("a1").state[1] = ExecutionState::passed;
    solution.sequences.at("A").tests.at("a1").state[2] = ExecutionState::failed;
    solution.SetTestEnable("A", "a1", false);
    solution.ApplySelection();
    EXPECT_EQ(solution.sequences.at("A").tests.at("a1").state[1], ExecutionState::passed);
    EXPECT_EQ(solution.sequences.at("A").tests.at("a1").state[2], ExecutionState::failed);
}

TEST(SolutionApplySelection, DisabledUuts)
{
    Solution solution = FromJson(s_splitGeneration);
    solution.ResetStates(2);
    solution.sequences.at("A").tests.at("a1").state[2] = ExecutionState::passed;
    solution.ApplySelection({2});
    EXPECT_EQ(solution.sequences.at("A").state[2], ExecutionState::disabled);
    EXPECT_EQ(solution.sequences.at("B").tests.at("b1").state[2], ExecutionState::disabled);
    EXPECT_EQ(solution.sequences.at("A").tests.at("a1").state[2], ExecutionState::passed);    // A result stays.
    EXPECT_EQ(solution.sequences.at("A").state[1], ExecutionState::idle);

    // Enabled again: what the flags say.
    solution.SetTestEnable("B", "b1", false);
    solution.ApplySelection();
    EXPECT_EQ(solution.sequences.at("A").state[2], ExecutionState::idle);
    EXPECT_EQ(solution.sequences.at("B").tests.at("b1").state[2], ExecutionState::disabled);
    EXPECT_EQ(solution.sequences.at("B").tests.at("b2").state[2], ExecutionState::idle);
}
