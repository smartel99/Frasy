/**
 * @file    rules.cpp
 * @brief   Unit tests for the Test Viewer's rules: bullets, folding, banner and tooltips.
 */
#include <gtest/gtest.h>
#include <layers/test_viewer_rules.h>

#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace Frasy::TestViewerRules;
using Frasy::UutState;
using Frasy::Models::Dependency;
using Frasy::Models::DisabledScope;
using Frasy::Models::ExecutionState;
using Frasy::Models::Solution;

namespace {
constexpr ExecutionState s_states[] = {
  ExecutionState::idle,
  ExecutionState::disabled,
  ExecutionState::waiting,
  ExecutionState::running,
  ExecutionState::passed,
  ExecutionState::failed,
  ExecutionState::error,
  ExecutionState::skipped,
  ExecutionState::incomplete,
};
}    // namespace

// =============================================================================
// Bullets
// =============================================================================

TEST(TestViewerBullets, ExecutionStates)
{
    EXPECT_EQ(BulletOf(ExecutionState::idle), (Bullet {Colour::text, std::nullopt, "Not run yet"}));
    EXPECT_EQ(BulletOf(ExecutionState::disabled), (Bullet {Colour::gray, Colour::gray, "Disabled"}));
    EXPECT_EQ(BulletOf(ExecutionState::skipped), (Bullet {Colour::gray, std::nullopt, "Skipped"}));
    EXPECT_EQ(BulletOf(ExecutionState::running), (Bullet {Colour::orange, Colour::orange, "Running"}));
    EXPECT_EQ(BulletOf(ExecutionState::passed), (Bullet {Colour::green, Colour::green, "Passed"}));
    EXPECT_EQ(BulletOf(ExecutionState::failed), (Bullet {Colour::red, Colour::red, "Failed"}));
    EXPECT_EQ(BulletOf(ExecutionState::error), (Bullet {Colour::red, Colour::red, "Error"}));
    // Passed, but part of it was disabled.
    EXPECT_EQ(BulletOf(ExecutionState::incomplete), (Bullet {Colour::green, Colour::gray, "Incomplete"}));
}

// No two states look the same, except failed and error (both red, told apart by the tooltip) and the not-run ones.
TEST(TestViewerBullets, ExecutionStatesAreDistinct)
{
    std::set<std::tuple<Colour, std::optional<Colour>>> seen;
    for (const auto state : s_states) {
        if (state == ExecutionState::error || state == ExecutionState::waiting) { continue; }
        const auto bullet = BulletOf(state);
        EXPECT_TRUE(seen.emplace(bullet.ring, bullet.fill).second) << bullet.name;
        EXPECT_STRNE(bullet.name, "Unknown");
    }
}

TEST(TestViewerBullets, UutStates)
{
    EXPECT_EQ(BulletOf(UutState::Idle), (Bullet {Colour::text, std::nullopt, "Idle"}));
    EXPECT_EQ(BulletOf(UutState::Disabled), (Bullet {Colour::gray, Colour::gray, "Disabled"}));
    EXPECT_EQ(BulletOf(UutState::Running), (Bullet {Colour::orange, Colour::orange, "Running"}));
    EXPECT_EQ(BulletOf(UutState::Passed), (Bullet {Colour::green, Colour::green, "Passed"}));
    EXPECT_EQ(BulletOf(UutState::Failed), (Bullet {Colour::red, Colour::red, "Failed"}));
    EXPECT_EQ(BulletOf(UutState::Error), (Bullet {Colour::red, Colour::red, "Error"}));
    // Like an incomplete sequence when nothing failed; a failure wins.
    EXPECT_EQ(BulletOf(UutState::IncompletePassed).ring, Colour::green);
    EXPECT_EQ(BulletOf(UutState::IncompletePassed).fill, Colour::gray);
    EXPECT_EQ(BulletOf(UutState::IncompleteFailed).fill, Colour::red);
}

// =============================================================================
// Folding
// =============================================================================

TEST(TestViewerFold, FirstSightOpensOnlyRunningOrFailed)
{
    for (const auto state : s_states) {
        const bool open =
          state == ExecutionState::running || state == ExecutionState::failed || state == ExecutionState::error;
        EXPECT_EQ(FoldOf(std::nullopt, state), open ? Fold::open : Fold::close) << BulletOf(state).name;
    }
}

TEST(TestViewerFold, UnchangedStateKeepsTheOperatorsFolding)
{
    for (const auto state : s_states) {
        EXPECT_EQ(FoldOf(state, state), Fold::keep) << BulletOf(state).name;
    }
}

TEST(TestViewerFold, OpensWhenItStartsRunning)
{
    for (const auto state : s_states) {
        if (state == ExecutionState::running) { continue; }
        EXPECT_EQ(FoldOf(state, ExecutionState::running), Fold::open) << BulletOf(state).name;
    }
}

TEST(TestViewerFold, ClosesWhenItPassesOrEndsIncomplete)
{
    EXPECT_EQ(FoldOf(ExecutionState::running, ExecutionState::passed), Fold::close);
    EXPECT_EQ(FoldOf(ExecutionState::running, ExecutionState::incomplete), Fold::close);
    EXPECT_EQ(FoldOf(ExecutionState::running, ExecutionState::skipped), Fold::keep);
}

// A failure opens, even seen without its run (it ran between two frames), and stays open.
TEST(TestViewerFold, OpensOnFailure)
{
    for (const auto previous : {ExecutionState::idle, ExecutionState::running}) {
        EXPECT_EQ(FoldOf(previous, ExecutionState::failed), Fold::open) << BulletOf(previous).name;
        EXPECT_EQ(FoldOf(previous, ExecutionState::error), Fold::open) << BulletOf(previous).name;
    }
    EXPECT_EQ(FoldOf(ExecutionState::failed, ExecutionState::error), Fold::open);
}

TEST(TestViewerFold, OtherChangesKeep)
{
    // A new run resets to idle; a pass seen without its run (too fast) doesn't close what the operator opened.
    EXPECT_EQ(FoldOf(ExecutionState::failed, ExecutionState::idle), Fold::keep);
    EXPECT_EQ(FoldOf(ExecutionState::passed, ExecutionState::idle), Fold::keep);
    EXPECT_EQ(FoldOf(ExecutionState::idle, ExecutionState::passed), Fold::keep);
    EXPECT_EQ(FoldOf(ExecutionState::idle, ExecutionState::skipped), Fold::keep);
    EXPECT_EQ(FoldOf(ExecutionState::idle, ExecutionState::disabled), Fold::keep);
}

// =============================================================================
// UUT count, banner, tooltip
// =============================================================================

TEST(TestViewerSolution, UutCount)
{
    EXPECT_EQ(UutCountOf(Solution {}), 0u);
    Solution solution;
    solution.AddTest("A", "a1");
    EXPECT_EQ(UutCountOf(solution), 0u);    // Not sized yet.
    solution.ResetStates(3);
    EXPECT_EQ(UutCountOf(solution), 3u);
    solution.ResetStates(0);
    EXPECT_EQ(UutCountOf(solution), 0u);
}

TEST(TestViewerSolution, Banner)
{
    EXPECT_EQ(BannerOf({}), "");
    EXPECT_EQ(BannerOf({{.sequence = "A", .enabled = true, .disabledTests = {"a1"}}}),
              "1 test disabled: boards will end incomplete, not passed.");
    EXPECT_EQ(BannerOf({{.sequence = "A", .enabled = false, .disabledTests = {}}}),
              "1 sequence disabled: boards will end incomplete, not passed.");
    EXPECT_EQ(BannerOf({{.sequence = "A", .enabled = false, .disabledTests = {"a1"}},
                        {.sequence = "B", .enabled = false, .disabledTests = {}},
                        {.sequence = "C", .enabled = true, .disabledTests = {"c1", "c2"}}}),
              "2 sequences and 3 tests disabled: boards will end incomplete, not passed.");
}

TEST(TestViewerSolution, Tooltip)
{
    const Dependency reads {"B", "b1", "A", "a1", Dependency::Kind::value, "ref"};
    EXPECT_EQ(TooltipOf(ExecutionState::passed, std::nullopt), "Passed");
    EXPECT_EQ(TooltipOf(ExecutionState::disabled, std::nullopt), "Disabled");
    EXPECT_EQ(TooltipOf(ExecutionState::disabled, reads), "Disabled: reads \"ref\" of A/a1");
    // Only a disabled scope gives its cause.
    EXPECT_EQ(TooltipOf(ExecutionState::running, reads), "Running");
}
