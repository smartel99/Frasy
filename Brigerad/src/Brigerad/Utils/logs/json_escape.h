/**
 * @file    json_escape.h
 * @author  Sam Martel
 * @date    2026-12-08
 * @brief   Escapes text for a JSON string literal.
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
#ifndef BRIGERAD_UTILS_LOGS_JSON_ESCAPE_H
#define BRIGERAD_UTILS_LOGS_JSON_ESCAPE_H

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace Brigerad::Logs {

/**
 * @brief Escapes @p text so it can sit between the quotes of a JSON string.
 *
 * Quotes, backslashes and control characters are escaped. Other bytes, UTF-8 included, are copied as is.
 */
[[nodiscard]] inline std::string escapeJson(std::string_view text)
{
    static constexpr std::array<char, 16> s_hexDigits = {
      '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};

    std::string escaped;
    escaped.reserve(text.size());
    for (const char c : text) {
        const auto byte = static_cast<std::uint8_t>(c);
        switch (c) {
            case '"': escaped += "\\\""; break;
            case '\\': escaped += "\\\\"; break;
            case '\b': escaped += "\\b"; break;
            case '\f': escaped += "\\f"; break;
            case '\n': escaped += "\\n"; break;
            case '\r': escaped += "\\r"; break;
            case '\t': escaped += "\\t"; break;
            default:
                if (byte < 0x20 || byte == 0x7F) {
                    escaped += "\\u00";
                    escaped += s_hexDigits[byte >> 4];
                    escaped += s_hexDigits[byte & 0x0F];
                }
                else {
                    escaped += c;
                }
                break;
        }
    }
    return escaped;
}

}    // namespace Brigerad::Logs

#endif    // BRIGERAD_UTILS_LOGS_JSON_ESCAPE_H
