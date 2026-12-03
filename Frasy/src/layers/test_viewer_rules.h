/**
 * @file    test_viewer_rules.h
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
#ifndef FRASY_SRC_LAYERS_TEST_VIEWER_RULES_H
#define FRASY_SRC_LAYERS_TEST_VIEWER_RULES_H

#include "utils/models/execution_state.h"
#include "utils/models/solution.h"
#include "utils/UutState.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Frasy::TestViewerRules {
enum class Colour {
    text,    //!< The theme's text colour.
    gray,
    orange,
    green,
    red,
};

/// A status bullet: a ring, filled or hollow.
struct Bullet {
    Colour                ring;
    std::optional<Colour> fill;    //!< nullopt: hollow.
    const char*           name;    //!< Shown in the tooltip.

    bool operator==(const Bullet& other) const
    {
        return ring == other.ring && fill == other.fill && std::string_view(name) == other.name;
    }
};

[[nodiscard]] Bullet BulletOf(Models::ExecutionState state);
[[nodiscard]] Bullet BulletOf(UutState state);

enum class Fold {
    keep,
    open,
    close,
};

/**
 * What to do with a sequence's node when its state on the selected UUT changes from @p previous to @p current.
 * Opens when it starts running or fails, closes when it passes or ends incomplete; a failure stays open. Only on changes, so the
 * operator's own folding sticks. @p previous is nullopt the first time it's seen on this UUT (or after switching UUT):
 * open while running or after a failure, closed otherwise.
 */
[[nodiscard]] Fold FoldOf(std::optional<Models::ExecutionState> previous, Models::ExecutionState current);

/// Number of UUTs the solution's states are sized for (they're 1-based); 0 before a generation.
[[nodiscard]] std::size_t UutCountOf(const Models::Solution& solution);

/// The warning shown above the tree, from Solution::DisabledScopes(); empty when nothing is disabled.
[[nodiscard]] std::string BannerOf(const std::vector<Models::DisabledScope>& disabled);

/// A bullet's tooltip: the state, and for a scope disabled through a value it reads, which one.
[[nodiscard]] std::string TooltipOf(Models::ExecutionState state, const std::optional<Models::Dependency>& disabledBy);
}    // namespace Frasy::TestViewerRules

#endif    // FRASY_SRC_LAYERS_TEST_VIEWER_RULES_H
