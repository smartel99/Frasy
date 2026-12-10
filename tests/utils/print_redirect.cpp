/**
 * @file    print_redirect.cpp
 * @author  Sam Martel
 * @date    2026-12-08
 * @brief   Unit tests for Frasy::Lua::redirectPrint.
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
#include "utils/lua/print_redirect.h"
#include "lua_test_fixture.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

class PrintRedirectTest : public LuaTestFixture {
protected:
    std::vector<std::string> lines;

    void SetUp() override
    {
        LuaTestFixture::SetUp();
        Frasy::Lua::redirectPrint(lua, [this](const std::string& line) { lines.push_back(line); });
    }
};

TEST_F(PrintRedirectTest, SingleString)
{
    lua.script("print('hello')");

    ASSERT_EQ(lines.size(), 1);
    EXPECT_EQ(lines[0], "hello");
}

TEST_F(PrintRedirectTest, ArgumentsAreTabSeparated)
{
    lua.script("print('a', 1, 2.5, true, nil, 'b')");

    ASSERT_EQ(lines.size(), 1);
    EXPECT_EQ(lines[0], "a\t1\t2.5\ttrue\tnil\tb");
}

TEST_F(PrintRedirectTest, NoArgumentsGivesEmptyLine)
{
    lua.script("print()");

    ASSERT_EQ(lines.size(), 1);
    EXPECT_EQ(lines[0], "");
}

TEST_F(PrintRedirectTest, TrailingNilIsPrinted)
{
    lua.script("print('a', nil)");

    ASSERT_EQ(lines.size(), 1);
    EXPECT_EQ(lines[0], "a\tnil");
}

TEST_F(PrintRedirectTest, EachCallIsOneLine)
{
    lua.script("print('first') print('second')");

    ASSERT_EQ(lines.size(), 2);
    EXPECT_EQ(lines[0], "first");
    EXPECT_EQ(lines[1], "second");
}

TEST_F(PrintRedirectTest, UsesTostringMetamethod)
{
    lua.script("print(setmetatable({}, {__tostring = function() return 'custom' end}))");

    ASSERT_EQ(lines.size(), 1);
    EXPECT_EQ(lines[0], "custom");
}

TEST_F(PrintRedirectTest, FailingTostringRaisesLuaError)
{
    auto result = lua.safe_script("print('a', setmetatable({}, {__tostring = function() error('boom') end}))",
                                  sol::script_pass_on_error);

    EXPECT_FALSE(result.valid());
    EXPECT_NE(std::string(result.get<sol::error>().what()).find("boom"), std::string::npos);
    EXPECT_TRUE(lines.empty());
}

TEST_F(PrintRedirectTest, NumberFromTostringIsConverted)
{
    lua.script("print(setmetatable({}, {__tostring = function() return 42 end}))");

    ASSERT_EQ(lines.size(), 1);
    EXPECT_EQ(lines[0], "42");
}

TEST_F(PrintRedirectTest, NonStringTostringRaisesLuaError)
{
    auto result =
      lua.safe_script("print(setmetatable({}, {__tostring = function() return {} end}))", sol::script_pass_on_error);

    EXPECT_FALSE(result.valid());
    EXPECT_TRUE(lines.empty());
}

TEST_F(PrintRedirectTest, GlobalTostringIsNotUsed)
{
    lua.script("tostring = function() return {} end print(1)");

    ASSERT_EQ(lines.size(), 1);
    EXPECT_EQ(lines[0], "1");
}

TEST_F(PrintRedirectTest, ErrorValueIsKept)
{
    lua.script(R"(
        local ok, err = pcall(print, setmetatable({}, {__tostring = function() error({code = 7}) end}))
        print(ok, type(err), err.code)
    )");

    ASSERT_EQ(lines.size(), 1);
    EXPECT_EQ(lines[0], "false\ttable\t7");
}

TEST_F(PrintRedirectTest, SinkGetsEmbeddedZeros)
{
    lua.script(R"(print("a\0b"))");

    ASSERT_EQ(lines.size(), 1);
    EXPECT_EQ(lines[0], std::string("a\0b", 3));
}

TEST_F(PrintRedirectTest, ErrorCanBeCaughtByPcall)
{
    lua.script(R"(
        local ok = pcall(print, setmetatable({}, {__tostring = function() error('boom') end}))
        print(ok)
    )");

    ASSERT_EQ(lines.size(), 1);
    EXPECT_EQ(lines[0], "false");
}

TEST_F(PrintRedirectTest, GlobalPrintHelperIsRedirected)
{
    lua.script("Print({1})");

    ASSERT_EQ(lines.size(), 1);
    EXPECT_NE(lines[0].find('1'), std::string::npos);
}
