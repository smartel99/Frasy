/**
 * @file    console_policy.cpp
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
#include "console_policy.h"

#include <Windows.h>

#include <array>
#include <cstdio>

namespace Frasy {

namespace {
// AllocConsoleWithOptions (Windows 11 24H2+) is only declared for that SDK target: mirror it and load it at runtime.
constexpr int s_allocConsoleModeNoWindow     = 2;
constexpr int s_allocConsoleResultNewConsole = 1;

struct AllocConsoleOptions {
    int  mode          = s_allocConsoleModeNoWindow;
    BOOL useShowWindow = FALSE;
    WORD showWindow    = 0;
};

using AllocConsoleWithOptionsFn = HRESULT(WINAPI*)(AllocConsoleOptions*, int*);

bool allocWindowlessConsole()
{
    const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    if (kernel == nullptr) { return false; }
    // NOLINTNEXTLINE(*-reinterpret-cast): GetProcAddress returns a generic FARPROC.
    const auto allocConsole =
      reinterpret_cast<AllocConsoleWithOptionsFn>(GetProcAddress(kernel, "AllocConsoleWithOptions"));
    if (allocConsole == nullptr) { return false; }

    AllocConsoleOptions options {};
    int                 result = 0;
    return SUCCEEDED(allocConsole(&options, &result)) && result == s_allocConsoleResultNewConsole;
}

bool isConsoleHandle(DWORD stdHandle)
{
    DWORD mode = 0;
    return GetConsoleMode(GetStdHandle(stdHandle), &mode) != 0;
}

bool reopenOnNul(std::FILE* stream, const char* mode)
{
    std::FILE* reopened = nullptr;
    return freopen_s(&reopened, "NUL", mode, stream) == 0;
}
}    // namespace

ConsolePolicy consolePolicy(const CliArgs& args)
{
    const bool gui = !args.headless && !args.mcpServer && !args.mcpClient;
    return {
      .logToConsole  = args.verbose,
      .logToStderr   = !gui,
      .detachConsole = gui && !args.verbose,
    };
}

ConsoleDetach detachOwnedConsole()
{
    // 0: no console, >1: shared with the terminal that launched us.
    std::array<DWORD, 2> processes {};
    if (GetConsoleProcessList(processes.data(), static_cast<DWORD>(processes.size())) != 1) {
        return ConsoleDetach::Shared;
    }

    // Done while attached: once freed, the console's handle values can be reused by other handles.
    bool ok = true;
    if (isConsoleHandle(STD_INPUT_HANDLE)) { ok = reopenOnNul(stdin, "r") && ok; }
    if (isConsoleHandle(STD_OUTPUT_HANDLE)) { ok = reopenOnNul(stdout, "w") && ok; }
    if (isConsoleHandle(STD_ERROR_HANDLE)) { ok = reopenOnNul(stderr, "w") && ok; }

    if (FreeConsole() == 0 || !ok) { return ConsoleDetach::Failed; }
    return allocWindowlessConsole() ? ConsoleDetach::Windowless : ConsoleDetach::Freed;
}

}    // namespace Frasy
