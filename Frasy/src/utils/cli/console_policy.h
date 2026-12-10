/**
 * @file    console_policy.h
 * @author  Sam Martel
 * @date    2026-12-08
 * @brief   Decides how Frasy uses its console (log sink, console window) from the CLI arguments.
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
#ifndef FRASY_UTILS_CLI_CONSOLE_POLICY_H
#define FRASY_UTILS_CLI_CONSOLE_POLICY_H

#include "utils/cli/cli_args.h"

#include <cstdint>

namespace Frasy {

struct ConsolePolicy {
    bool logToConsole  = false;    //!< Add a console log sink.
    bool logToStderr   = false;    //!< Console sink on stderr, stdout carries the headless/MCP output.
    bool detachConsole = false;    //!< Free the console window, if Frasy owns it.
};

/**
 * @brief Console policy for a run.
 *
 * Logging to the console is slow, so the console only gets logs with --verbose. The GUI also frees the console
 * window it doesn't need. Headless and MCP modes keep their console: their output goes through it.
 */
[[nodiscard]] ConsolePolicy consolePolicy(const CliArgs& args);

enum class ConsoleDetach : std::uint8_t {
    Shared,        //!< Console shared (launched from a terminal) or absent: left alone.
    Windowless,    //!< Freed and replaced by a console without a window.
    Freed,         //!< Freed. No windowless console on this Windows: console children open their own window.
    Failed,        //!< Freeing the console or redirecting a std stream failed.
};

/**
 * @brief Frees the console if no other process shares it.
 *
 * The std streams that were on the console are pointed at NUL first; redirected ones (pipes, files) are kept.
 * A windowless console then replaces it where Windows supports it (11 24H2+), so console processes started
 * from Lua (os.execute, io.popen) share it instead of opening their own window.
 */
[[nodiscard]] ConsoleDetach detachOwnedConsole();

}    // namespace Frasy

#endif    // FRASY_UTILS_CLI_CONSOLE_POLICY_H
