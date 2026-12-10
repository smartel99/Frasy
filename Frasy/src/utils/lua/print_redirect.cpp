/**
 * @file    print_redirect.cpp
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
#include "print_redirect.h"

#include <utility>

namespace Frasy::Lua {

namespace {
/// Joins the arguments like Lua 5.4's print. Pure Lua C API: its errors longjmp, so no C++ object lives here.
int joinPrintArgs(lua_State* state)
{
    const int   count = lua_gettop(state);
    luaL_Buffer buffer;
    luaL_buffinit(state, &buffer);
    for (int i = 1; i <= count; ++i) {
        if (i > 1) { luaL_addchar(&buffer, '\t'); }
        luaL_tolstring(state, i, nullptr);
        luaL_addvalue(&buffer);
    }
    luaL_pushresult(&buffer);
    return 1;
}
}    // namespace

void redirectPrint(sol::state_view lua, PrintSink sink)
{
    // Formatting stays in Lua so errors keep their value and traceback; only the finished line reaches C++.
    sol::function makePrint = lua.load("local join, sink = ... return function(...) sink(join(...)) end");
    lua["print"] = makePrint(&joinPrintArgs, [sink = std::move(sink)](const std::string& line) { sink(line); });
}

}    // namespace Frasy::Lua
