/**
 * @file    admin_menu.h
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
#ifndef FRASY_SRC_LAYERS_ADMIN_MENU_H
#define FRASY_SRC_LAYERS_ADMIN_MENU_H

#include "utils/admin_mode.h"

#include <array>
#include <functional>
#include <string>

namespace Frasy {
class AdminMenu {
public:
    /// @p admin must outlive this.
    explicit AdminMenu(AdminMode& admin) : m_admin(admin) {}

    /// The menu, inside the main menu bar.
    void RenderMenu();
    /// The dialogs, then a request ready to run. Called outside any window.
    void RenderPopups();

    /**
     * Asks for the password unless unlocked, then calls @p onUnlock from RenderPopups(), outside any window. A cancelled
     * prompt drops it; a second request replaces it.
     */
    void Request(std::function<void()> onUnlock = {});

private:
    void RenderUnlock();
    void RenderChangePassword();

    using Buffer = std::array<char, 128>;

    AdminMode&  m_admin;
    bool        m_openUnlock    = false;
    bool        m_openChange    = false;
    bool        m_focusPassword = false;
    bool        m_wrongPassword = false;
    std::string m_changeError;
    Buffer      m_password {};
    Buffer      m_newPassword {};
    Buffer      m_confirm {};
};
}    // namespace Frasy

#endif    // FRASY_SRC_LAYERS_ADMIN_MENU_H
