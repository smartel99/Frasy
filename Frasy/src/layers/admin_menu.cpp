/**
 * @file    admin_menu.cpp
 * @brief   The "Admin" menu and its password dialogs, over an AdminMode.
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
#include "admin_menu.h"

#include <Brigerad/Core/Log.h>
#include <imgui.h>

#include <array>
#include <string_view>
#include <utility>

namespace Frasy {
namespace {
constexpr auto s_unlockPopup = "Unlock admin mode";
constexpr auto s_changePopup = "Change admin password";

void Clear(std::array<char, 128>& buffer)
{
    buffer.fill('\0');
}

void ErrorText(const char* text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(220, 50, 50, 255));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
}
}    // namespace

void AdminMenu::RenderMenu()
{
    // Same ID whatever the label.
    if (!ImGui::BeginMenu(m_admin.IsUnlocked() ? "Admin (unlocked)###Admin" : "Admin###Admin")) { return; }
    if (!m_admin.IsUnlocked()) {
        if (ImGui::MenuItem("Unlock admin mode...")) { Request(); }
    }
    else {
        if (ImGui::MenuItem("Change password...")) { m_openChange = true; }
        if (ImGui::MenuItem("Lock admin mode")) {
            m_admin.Lock();
            BR_APP_INFO("Admin mode locked.");
        }
    }
    ImGui::EndMenu();
}

void AdminMenu::Request(std::function<void()> onUnlock)
{
    m_admin.Request(std::move(onUnlock));
    if (!m_admin.IsUnlocked()) { m_openUnlock = true; }
}

void AdminMenu::RenderPopups()
{
    // Opened here, not from the menu, whose ID stack the popups wouldn't share.
    if (m_openUnlock) {
        m_openUnlock    = false;
        m_wrongPassword = false;
        m_focusPassword = true;
        ImGui::OpenPopup(s_unlockPopup);
    }
    if (m_openChange) {
        m_openChange = false;
        m_changeError.clear();
        ImGui::OpenPopup(s_changePopup);
    }
    RenderUnlock();
    RenderChangePassword();
    // Out of the dialog, which would take back the focus or close a popup the request opens.
    if (auto request = m_admin.TakeRequest(); request && *request) { (*request)(); }
}

void AdminMenu::RenderUnlock()
{
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, {0.5f, 0.5f});
    if (!ImGui::BeginPopupModal(s_unlockPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) { return; }
    if (std::exchange(m_focusPassword, false)) { ImGui::SetKeyboardFocusHere(); }
    const bool entered = ImGui::InputText("Password",
                                          m_password.data(),
                                          m_password.size(),
                                          ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
    if (m_wrongPassword) { ErrorText("Wrong password"); }

    bool close = false;
    if (ImGui::Button("Unlock") || entered) {
        if (m_admin.Unlock(m_password.data())) {
            BR_APP_INFO("Admin mode unlocked.");
            close = true;
        }
        else {
            m_wrongPassword = true;
            m_focusPassword = true;    // Back to the field next frame, to try again.
        }
        Clear(m_password);
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        Clear(m_password);
        m_admin.CancelRequest();
        close = true;
    }
    if (close) { ImGui::CloseCurrentPopup(); }
    ImGui::EndPopup();
}

void AdminMenu::RenderChangePassword()
{
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, {0.5f, 0.5f});
    if (!ImGui::BeginPopupModal(s_changePopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) { return; }
    if (ImGui::IsWindowAppearing()) { ImGui::SetKeyboardFocusHere(); }
    ImGui::InputText("New password", m_newPassword.data(), m_newPassword.size(), ImGuiInputTextFlags_Password);
    const bool entered = ImGui::InputText("Confirm",
                                          m_confirm.data(),
                                          m_confirm.size(),
                                          ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
    if (!m_changeError.empty()) { ErrorText(m_changeError.c_str()); }

    bool close = false;
    if (ImGui::Button("Change") || entered) {
        const std::string_view password = m_newPassword.data();
        if (password.empty()) { m_changeError = "The password can't be empty"; }
        else if (password != std::string_view(m_confirm.data())) {
            m_changeError = "The passwords don't match";
        }
        else if (!m_admin.SetPassword(password)) {
            m_changeError = "Can't save the password, it is unchanged: see the log";
        }
        else {
            BR_APP_INFO("Admin password changed.");
            close = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) { close = true; }
    if (close) {
        Clear(m_newPassword);
        Clear(m_confirm);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
}    // namespace Frasy
