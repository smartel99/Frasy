---@file    test.lua
---@author  Sam Martel
---@date    2026-12-08
---@brief   Shows where Log and print output goes: the Log Window and logs/frasy/log.json.
---
---@copyright
--- This program is free software: you can redistribute it and/or modify it under the
--- terms of the GNU General Public License as published by the Free Software Foundation, either
--- version 3 of the License, or (at your option) any later version.
--- This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without
--- even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
--- General Public License for more details.
--- You should have received a copy of the GNU General Public License along with this program. If
--- not, see <a href=https://www.gnu.org/licenses/>https://www.gnu.org/licenses/</a>.

Sequence("Logging", function()
    Test("Log levels", function()
        Log.T("Trace message")
        Log.D("Debug message")
        Log.I("Info message")
        Log.W("Warning message")
        Log.E("Error message")
        Expect(true, "Logged"):ToBeTrue()
    end)

    Test("Print", function()
        -- print goes to the UUT's logger at info level, not to stdout.
        print("print() output", 42, true, nil)
        Print({channel = 1, voltage = 3.3})
        Expect(true, "Printed"):ToBeTrue()
    end)
end)
