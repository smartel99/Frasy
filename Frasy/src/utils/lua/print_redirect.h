/**
 * @file    print_redirect.h
 * @author  Sam Martel
 * @date    2026-12-08
 * @brief   Replaces Lua's print so its output goes to a sink (e.g. the logger) instead of stdout.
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
#ifndef FRASY_UTILS_LUA_PRINT_REDIRECT_H
#define FRASY_UTILS_LUA_PRINT_REDIRECT_H

#include <sol/sol.hpp>

#include <functional>
#include <string>

namespace Frasy::Lua {

using PrintSink = std::function<void(const std::string&)>;

/**
 * @brief Replaces the global print of @p lua.
 *
 * Formats like Lua's print: each argument through tostring, separated by tabs. The line goes to @p sink.
 */
void redirectPrint(sol::state_view lua, PrintSink sink);

}    // namespace Frasy::Lua

#endif    // FRASY_UTILS_LUA_PRINT_REDIRECT_H
