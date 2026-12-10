/**
 * @file    admin_mode.cpp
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
#include "admin_mode.h"

#include <Brigerad/Core/Log.h>

#include <Windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <stdexcept>
#include <utility>

namespace Frasy {
namespace {
void Check(NTSTATUS status, const char* what)
{
    if (!BCRYPT_SUCCESS(status)) {
        throw std::runtime_error(std::format("{} failed: 0x{:08X}", what, static_cast<unsigned long>(status)));
    }
}

bool IsHash(std::string_view text)
{
    return text.size() == 64 &&
           std::ranges::all_of(text, [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
}
}    // namespace

std::string Sha256Hex(std::string_view text)
{
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    Check(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0), "BCryptOpenAlgorithmProvider");
    std::array<UCHAR, 32> digest {};
    BCRYPT_HASH_HANDLE    hash   = nullptr;
    NTSTATUS              status = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0);
    if (BCRYPT_SUCCESS(status)) {
        // BCryptHashData takes a non-const pointer but doesn't write through it.
        status = BCryptHashData(hash,
                                reinterpret_cast<PUCHAR>(const_cast<char*>(text.data())),
                                static_cast<ULONG>(text.size()),
                                0);
        if (BCRYPT_SUCCESS(status)) {
            status = BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0);
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    Check(status, "SHA-256");

    std::string hex;
    hex.reserve(digest.size() * 2);
    for (const auto byte : digest) { hex += std::format("{:02x}", byte); }
    return hex;
}

AdminMode::AdminMode(nlohmann::json& config, std::function<bool()> save) : m_config(config), m_save(std::move(save))
{
}

bool AdminMode::Unlock(std::string_view password)
{
    if (m_unlocked) { return true; }
    try {
        m_unlocked = Sha256Hex(password) == ExpectedHash();
    }
    catch (const std::exception& e) {
        BR_APP_ERROR("Admin mode: can't hash the password: {}", e.what());
    }
    return m_unlocked;
}

void AdminMode::Lock()
{
    m_unlocked = false;
    m_request.reset();
}

bool AdminMode::SetPassword(std::string_view password)
{
    if (!m_unlocked || password.empty()) { return false; }
    if (!m_config.is_object() && !m_config.is_null()) {
        BR_APP_ERROR("Admin mode: the config isn't a JSON object, can't store the password.");
        return false;
    }
    std::string hash;
    try {
        hash = Sha256Hex(password);
    }
    catch (const std::exception& e) {
        BR_APP_ERROR("Admin mode: can't hash the password: {}", e.what());
        return false;
    }

    const std::string key {s_configKey};
    std::optional<nlohmann::json> previous;
    if (m_config.is_object() && m_config.contains(key)) { previous = m_config.at(key); }
    m_config[key] = std::move(hash);
    bool saved    = true;
    try {
        saved = !m_save || m_save();
    }
    catch (const std::exception& e) {
        BR_APP_ERROR("Admin mode: can't save the config: {}", e.what());
        saved = false;
    }
    if (!saved) {
        // Keep memory and disk in agreement: the password is unchanged.
        if (previous) { m_config[key] = std::move(*previous); }
        else {
            m_config.erase(key);
        }
    }
    return saved;
}

void AdminMode::Request(std::function<void()> onUnlock)
{
    m_request = std::move(onUnlock);
}

std::optional<std::function<void()>> AdminMode::TakeRequest()
{
    if (!m_unlocked) { return std::nullopt; }
    return std::exchange(m_request, std::nullopt);
}

std::string AdminMode::ExpectedHash() const
{
    const auto it = m_config.is_object() ? m_config.find(s_configKey) : m_config.end();
    if (it != m_config.end()) {
        if (it->is_string() && IsHash(it->get_ref<const std::string&>())) {
            auto hash = it->get<std::string>();
            std::ranges::transform(hash, hash.begin(), [](char c) {
                return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            });
            return hash;
        }
        BR_APP_WARN("Admin mode: \"{}\" in config.json isn't a SHA-256 hash, the default password applies.",
                    s_configKey);
    }
    return Sha256Hex(s_defaultPassword);
}
}    // namespace Frasy
