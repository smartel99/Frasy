/**
 * @file    test_viewer_rules.cpp
 * @brief   What the Test Viewer shows, without ImGui: bullets, folding, banner and tooltips.
 *
 * @copyright
 * This program is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation, either
 * version 3 of the License, or (at your option) any later version.
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without
 * even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 * You should have received a copy of the GNU General Public License along with this program. If
 * not, see <https://www.gnu.org/licenses/>.
 */
#include "test_viewer_rules.h"

#include <format>

namespace Frasy::TestViewerRules {
using Models::ExecutionState;

Bullet BulletOf(ExecutionState state)
{
    switch (state) {
        case ExecutionState::idle: return {Colour::text, std::nullopt, "Not run yet"};
        case ExecutionState::waiting: return {Colour::text, std::nullopt, "Waiting"};
        case ExecutionState::disabled: return {Colour::gray, Colour::gray, "Disabled"};
        case ExecutionState::skipped: return {Colour::gray, std::nullopt, "Skipped"};
        case ExecutionState::running: return {Colour::orange, Colour::orange, "Running"};
        case ExecutionState::passed: return {Colour::green, Colour::green, "Passed"};
        case ExecutionState::failed: return {Colour::red, Colour::red, "Failed"};
        case ExecutionState::error: return {Colour::red, Colour::red, "Error"};
        case ExecutionState::incomplete: return {Colour::green, Colour::gray, "Incomplete"};
    }
    return {Colour::text, std::nullopt, "Unknown"};
}

Bullet BulletOf(UutState state)
{
    switch (state) {
        case UutState::Disabled: return {Colour::gray, Colour::gray, "Disabled"};
        case UutState::Idle: return {Colour::text, std::nullopt, "Idle"};
        case UutState::Waiting: return {Colour::text, std::nullopt, "Waiting"};
        case UutState::Running: return {Colour::orange, Colour::orange, "Running"};
        case UutState::Passed: return {Colour::green, Colour::green, "Passed"};
        case UutState::Failed: return {Colour::red, Colour::red, "Failed"};
        case UutState::Error: return {Colour::red, Colour::red, "Error"};
        case UutState::IncompletePassed: return {Colour::green, Colour::gray, "Incomplete, nothing failed"};
        case UutState::IncompleteFailed: return {Colour::red, Colour::red, "Incomplete, something failed"};
    }
    return {Colour::text, std::nullopt, "Unknown"};
}

Fold FoldOf(std::optional<ExecutionState> previous, ExecutionState current)
{
    const auto isOpen = [](ExecutionState state) {
        return state == ExecutionState::running || state == ExecutionState::failed || state == ExecutionState::error;
    };
    if (!previous) { return isOpen(current) ? Fold::open : Fold::close; }
    if (*previous == current) { return Fold::keep; }
    // Also a failure seen without its run (it ran between two frames).
    if (isOpen(current)) { return Fold::open; }
    if (*previous == ExecutionState::running &&
        (current == ExecutionState::passed || current == ExecutionState::incomplete)) {
        return Fold::close;
    }
    return Fold::keep;
}

std::size_t UutCountOf(const Models::Solution& solution)
{
    if (solution.sequenceOrder.empty()) { return 0; }
    const auto& state = solution.sequences.at(solution.sequenceOrder.front()).state;
    return state.empty() ? 0 : state.size() - 1;
}

std::string BannerOf(const std::vector<Models::DisabledScope>& disabled)
{
    std::size_t sequences = 0;
    std::size_t tests     = 0;
    for (const auto& scope : disabled) {
        if (!scope.enabled) { ++sequences; }
        tests += scope.disabledTests.size();
    }
    if (sequences == 0 && tests == 0) { return {}; }
    const auto count = [](std::size_t n, const char* what) {
        return std::format("{} {}{}", n, what, n == 1 ? "" : "s");
    };
    std::string what;
    if (sequences != 0) { what = count(sequences, "sequence"); }
    if (tests != 0) { what += (what.empty() ? "" : " and ") + count(tests, "test"); }
    return std::format("{} disabled: boards will end incomplete, not passed.", what);
}

std::string TooltipOf(ExecutionState state, const std::optional<Models::Dependency>& disabledBy)
{
    std::string tooltip = BulletOf(state).name;
    if (state == ExecutionState::disabled && disabledBy) {
        tooltip += std::format(": reads \"{}\" of {}{}",
                               disabledBy->name,
                               disabledBy->toSequence,
                               disabledBy->toTest.empty() ? "" : "/" + disabledBy->toTest);
    }
    return tooltip;
}
}    // namespace Frasy::TestViewerRules
