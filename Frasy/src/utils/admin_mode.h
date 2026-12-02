/**
 * @file    admin_mode.h
 * @brief   Password-gated admin mode: a hurdle that keeps operators out of setup features, not security.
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
#ifndef FRASY_SRC_UTILS_ADMIN_MODE_H
#define FRASY_SRC_UTILS_ADMIN_MODE_H

#include <json.hpp>

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace Frasy {
/// SHA-256 of @p text, as 64 lowercase hex digits. Throws std::runtime_error if Windows CNG fails.
[[nodiscard]] std::string Sha256Hex(std::string_view text);

/**
 * Admin mode, locked at start. The password's SHA-256 is kept in the config under s_configKey; without one (or with a
 * malformed one), s_defaultPassword applies. Used from the UI thread only.
 */
class AdminMode {
public:
    static constexpr std::string_view s_configKey       = "admin_password_hash";
    static constexpr std::string_view s_defaultPassword = "frasy";

    /**
     * @p config must outlive this. @p save writes it to disk after the hash changed, and returns false if it couldn't;
     * without it, changes stay in memory.
     */
    explicit AdminMode(nlohmann::json& config, std::function<bool()> save = {});

    /// Unlocks if @p password matches. Already unlocked: stays unlocked, whatever the password.
    [[nodiscard]] bool Unlock(std::string_view password);
    /// Locks, and drops a pending request.
    void               Lock();
    [[nodiscard]] bool IsUnlocked() const { return m_unlocked; }

    /**
     * Stores the hash of @p password and saves the config. Refused while locked, for an empty password, or when the
     * config isn't an object. If the save fails, the previous password is kept.
     */
    [[nodiscard]] bool SetPassword(std::string_view password);

    /// Something to do once unlocked (may be empty). Replaces a pending one.
    void Request(std::function<void()> onUnlock);
    /// Drops the pending request (the prompt was cancelled).
    void CancelRequest() { m_request.reset(); }
    [[nodiscard]] bool HasRequest() const { return m_request.has_value(); }
    /// The pending request once unlocked, handed out once; nullopt while locked or with none.
    [[nodiscard]] std::optional<std::function<void()>> TakeRequest();

private:
    /// The stored hash in lowercase, or the default password's hash when missing or malformed.
    [[nodiscard]] std::string ExpectedHash() const;

    nlohmann::json&                      m_config;
    std::function<bool()>                m_save;
    bool                                 m_unlocked = false;
    std::optional<std::function<void()>> m_request;
};
}    // namespace Frasy

#endif    // FRASY_SRC_UTILS_ADMIN_MODE_H
