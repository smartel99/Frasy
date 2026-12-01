/**
 * @file    test_viewer.cpp
 * @author  Paul Thomas
 * @date    5/2/2023
 * @brief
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

#include "test_viewer.h"

#include "imgui.h"
#include "test_viewer_rules.h"

#include <format>
#include <functional>
#include <optional>

namespace Frasy {
namespace {
using TestViewerRules::Bullet;
using TestViewerRules::Colour;

ImU32 ColourOf(Colour colour)
{
    switch (colour) {
        case Colour::text: return ImGui::GetColorU32(ImGuiCol_Text);
        case Colour::gray: return IM_COL32(128, 128, 128, 255);
        case Colour::orange: return IM_COL32(255, 165, 0, 255);
        case Colour::green: return IM_COL32(60, 180, 75, 255);
        case Colour::red: return IM_COL32(220, 50, 50, 255);
    }
    return ImGui::GetColorU32(ImGuiCol_Text);
}

/// A bullet on the current line, followed by SameLine(). The tooltip is only built while hovered.
void DrawBullet(const Bullet& bullet, const std::function<std::string()>& tooltip)
{
    const float  size   = ImGui::GetTextLineHeight();
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    const ImVec2 centre {corner.x + size * 0.5f, corner.y + size * 0.5f};
    const float  radius = size * 0.35f;
    auto*        draw   = ImGui::GetWindowDrawList();
    if (bullet.fill) { draw->AddCircleFilled(centre, radius, ColourOf(*bullet.fill)); }
    draw->AddCircle(centre, radius, ColourOf(bullet.ring), 0, 2.0f);
    ImGui::Dummy({size, size});
    if (ImGui::IsItemHovered()) { ImGui::SetTooltip("%s", tooltip().c_str()); }
    ImGui::SameLine();
}

Models::ExecutionState StateOf(const std::vector<Models::ExecutionState>& states, std::size_t uut)
{
    return uut < states.size() ? states[uut] : Models::ExecutionState::idle;
}
}    // namespace

TestViewer::TestViewer() : m_interface(Interface::GetDefault())
{
}

void TestViewer::onImGuiRender()
{
    if (!m_isVisible) { return; }
    UpdateSolution();
    if (ImGui::Begin("Test Viewer", &m_isVisible, ImGuiWindowFlags_NoDocking)) {
        if (m_solution.sequences.empty()) {
            ImGui::Text("Not loaded, is the test sequence generated?");
            if (ImGui::Button("generate")) { m_interface->generate(); }
        }
        else {
            RenderUutSelector();
            if (!m_banner.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, ColourOf(Colour::orange));
                ImGui::TextWrapped("%s", m_banner.c_str());
                ImGui::PopStyleColor();
            }
            ImGui::Separator();
            const bool running = m_interface->IsRunning();
            if (ImGui::BeginTable("##tree", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY)) {
                ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("##enabled", ImGuiTableColumnFlags_WidthFixed);
                for (const auto& name : m_solution.sequenceOrder) {
                    RenderSequence(name, m_solution.sequences.at(name), running);
                }
                ImGui::EndTable();
            }
        }
    }
    ImGui::End();
}

void TestViewer::UpdateSolution()
{
    if (const auto revision = m_interface->GetSolutionRevision(); revision != m_lastRevision) {
        m_lastRevision = revision;    // Read before copying: a change in between only costs one extra copy.
        m_solution     = m_interface->GetSolution();
        m_uutCount     = TestViewerRules::UutCountOf(m_solution);
        m_banner       = TestViewerRules::BannerOf(m_solution.DisabledScopes());
        if (m_uut > m_uutCount && m_uutCount != 0) { SelectUut(m_uutCount); }
    }
}

void TestViewer::SelectUut(std::size_t uut)
{
    if (uut == m_uut) { return; }
    m_uut = uut;
    // Fold from scratch for this UUT.
    m_seenStates.clear();
    m_runningTest = {};
}

void TestViewer::RenderUutSelector()
{
    if (m_uutCount == 0) {
        ImGui::TextUnformatted("No UUT");
        return;
    }
    const auto bulletOf = [this](std::size_t uut) { return TestViewerRules::BulletOf(m_interface->GetUutState(uut)); };
    if (ImGui::ArrowButton("##previous", ImGuiDir_Left) && m_uut > 1) { SelectUut(m_uut - 1); }
    ImGui::SameLine();
    const auto selected = bulletOf(m_uut);
    DrawBullet(selected, [&] { return std::string(selected.name); });
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("UUT 0000").x + ImGui::GetFrameHeight() * 2.0f);
    if (ImGui::BeginCombo("##uut", std::format("UUT {}", m_uut).c_str())) {
        for (std::size_t uut = 1; uut <= m_uutCount; ++uut) {
            ImGui::PushID(static_cast<int>(uut));
            const auto bullet = bulletOf(uut);
            DrawBullet(bullet, [&] { return std::string(bullet.name); });
            if (ImGui::Selectable(std::format("UUT {}", uut).c_str(), uut == m_uut)) { SelectUut(uut); }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::ArrowButton("##next", ImGuiDir_Right) && m_uut < m_uutCount) { SelectUut(m_uut + 1); }
}

void TestViewer::RenderSequence(const std::string& sName, const Models::Sequence& sequence, bool running)
{
    ImGui::PushID(sName.c_str());
    ImGui::TableNextRow();
    ImGui::TableNextColumn();

    const auto state     = StateOf(sequence.state, m_uut);
    auto [seen, isFirst] = m_seenStates.try_emplace(sName, state);
    const auto previous  = isFirst ? std::nullopt : std::optional {seen->second};
    seen->second         = state;
    const auto fold      = TestViewerRules::FoldOf(previous, state);

    const auto tooltip = [&] {
        return TestViewerRules::TooltipOf(
          state, state == Models::ExecutionState::disabled ? m_solution.DisabledBy(sName) : std::nullopt);
    };
    DrawBullet(TestViewerRules::BulletOf(state), tooltip);
    // Right before the node: any item in between (the bullet's Dummy) clears SetNextItemOpen().
    if (fold != TestViewerRules::Fold::keep) { ImGui::SetNextItemOpen(fold == TestViewerRules::Fold::open); }
    const bool open = ImGui::TreeNodeEx(sName.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
    if (ImGui::IsItemHovered()) { ImGui::SetTooltip("%s", tooltip().c_str()); }

    ImGui::TableNextColumn();
    bool enabled = sequence.enabled;
    ImGui::BeginDisabled(running);
    if (ImGui::Checkbox("##enable", &enabled)) { m_interface->setSequenceEnable(sName, enabled); }
    ImGui::EndDisabled();

    if (open) {
        for (const auto& tName : sequence.testOrder) {
            RenderTest(sName, tName, sequence.tests.at(tName), running);
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
}

void TestViewer::RenderTest(const std::string& sName, const std::string& tName, const Models::Test& test, bool running)
{
    ImGui::PushID(tName.c_str());
    ImGui::TableNextRow();
    ImGui::TableNextColumn();

    const auto state   = StateOf(test.state, m_uut);
    const auto tooltip = [&] {
        return TestViewerRules::TooltipOf(
          state, state == Models::ExecutionState::disabled ? m_solution.DisabledBy(sName, tName) : std::nullopt);
    };
    DrawBullet(TestViewerRules::BulletOf(state), tooltip);
    ImGui::TreeNodeEx(
      tName.c_str(), ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth);
    if (ImGui::IsItemHovered()) { ImGui::SetTooltip("%s", tooltip().c_str()); }
    if (state == Models::ExecutionState::running && m_runningTest != std::pair {sName, tName}) {
        m_runningTest = {sName, tName};
        ImGui::SetScrollHereY();
    }

    ImGui::TableNextColumn();
    bool enabled = test.enabled;
    ImGui::BeginDisabled(running);
    if (ImGui::Checkbox("##enable", &enabled)) { m_interface->setTestEnable(sName, tName, enabled); }
    ImGui::EndDisabled();
    ImGui::PopID();
}

TestViewer::Interface* TestViewer::Interface::GetDefault()
{
    static Interface interface;
    return &interface;
}

Frasy::Models::Solution TestViewer::Interface::GetSolution()
{
    return {};
}

std::uint64_t TestViewer::Interface::GetSolutionRevision()
{
    return 0;
}

UutState TestViewer::Interface::GetUutState([[maybe_unused]] std::size_t uut)
{
    return UutState::Idle;
}

bool TestViewer::Interface::IsRunning()
{
    return false;
}

void TestViewer::Interface::generate()
{
    // Default empty call
}

void TestViewer::Interface::setSequenceEnable([[maybe_unused]] const std::string& sequence,
                                              [[maybe_unused]] bool               enable)
{
    // Default empty call
}

void TestViewer::Interface::setTestEnable([[maybe_unused]] const std::string& sequence,
                                          [[maybe_unused]] const std::string& test,
                                          [[maybe_unused]] bool               enable)
{
    // Default empty call
}

}    // namespace Frasy
