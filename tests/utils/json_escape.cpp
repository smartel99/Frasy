/**
 * @file    json_escape.cpp
 * @author  Sam Martel
 * @date    2026-12-08
 * @brief   Unit tests for Brigerad::Logs::escapeJson.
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
#include "Brigerad/Utils/logs/json_escape.h"

#include <gtest/gtest.h>
#include <json.hpp>

#include <string>

using Brigerad::Logs::escapeJson;

TEST(JsonEscape, PlainTextIsUnchanged)
{
    EXPECT_EQ(escapeJson("Voltage 3.3 V"), "Voltage 3.3 V");
    EXPECT_EQ(escapeJson(""), "");
}

TEST(JsonEscape, QuotesAndBackslashes)
{
    EXPECT_EQ(escapeJson(R"(say "hi")"), R"(say \"hi\")");
    EXPECT_EQ(escapeJson(R"(C:\path)"), R"(C:\\path)");
}

TEST(JsonEscape, ShortFormsForCommonControls)
{ EXPECT_EQ(escapeJson("a\tb\nc\rd\be\ff"), R"(a\tb\nc\rd\be\ff)"); }

TEST(JsonEscape, OtherControlsUseUnicodeEscape)
{
    EXPECT_EQ(escapeJson(std::string("a\0b", 3)), R"(a\u0000b)");
    EXPECT_EQ(escapeJson("\x01\x1f\x7f"), R"(\u0001\u001f\u007f)");
}

TEST(JsonEscape, Utf8IsCopied)
{
    EXPECT_EQ(escapeJson("25.0 \xC2\xB0"
                         "C"),
              "25.0 \xC2\xB0"
              "C");
}

TEST(JsonEscape, EveryByteRoundTripsThroughAJsonParser)
{
    std::string all;
    for (int c = 1; c < 0x80; ++c) {
        all += static_cast<char>(c);
    }
    all += std::string("\0", 1);

    const auto parsed = nlohmann::json::parse("\"" + escapeJson(all) + "\"");

    EXPECT_EQ(parsed.get<std::string>(), all);
}
