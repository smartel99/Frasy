--- @file    scope.lua
--- @author  Paul Thomas
--- @date    2023-03-15
--- @brief
---
--- @copyright
--- This program is free software: you can redistribute it and/or modify it under the
--- terms of the GNU General Public License as published by the Free Software Foundation, either
--- version 3 of the License, or (at your option) any later version.
--- This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without
--- even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
--- General Public License for more details.
--- You should have received a copy of the GNU General Public License along with this program. If
--- not, see <a href=https://www.gnu.org/licenses/>https://www.gnu.org/licenses/</a>.

---@class Scope
---@field sequence string?
---@field test string?

local Scope = {sequence = nil, test = nil}
Scope.__index = Scope;

function Scope:New(sequence, test)
    return setmetatable({sequence = sequence, test = test}, Scope)
end

--- The scope as written in messages: `Sequence "S"` or `Test "T" of sequence "S"`. Takes plain tables too.
---@param scope Scope
---@return string
function Scope.Describe(scope)
    if scope.test == nil then return string.format('Sequence "%s"', tostring(scope.sequence)) end
    return string.format('Test "%s" of sequence "%s"', tostring(scope.test), tostring(scope.sequence))
end

function Scope:ToString()
    return "{S:" .. tostring(self.sequence) .. ", T: " .. tostring(self.test) ..
               "}"
end

return Scope
