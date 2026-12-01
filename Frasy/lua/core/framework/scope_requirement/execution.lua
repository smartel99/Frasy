--- @file    execution.lua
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

local RuntimeRequirement = require("lua/core/framework/runtime_requirement")
local ScopeResult        = require("lua/core/framework/scope_result")

--- @class ScopeRequirement
--- @field orchestrator Orchestrator
--- @field scope Scope
local ScopeRequirement   = {}
ScopeRequirement.__index = ScopeRequirement

--- The scope as written in skip reasons: `Sequence "S"` or `Test "T" of sequence "S"`.
---@param scope Scope
---@return string
local function Describe(scope)
    if scope.test == nil then return string.format('Sequence "%s"', tostring(scope.sequence)) end
    return string.format('Test "%s" of sequence "%s"', tostring(scope.test), tostring(scope.sequence))
end

function ScopeRequirement:New(orchestrator, scope)
    return setmetatable({ orchestrator = orchestrator, scope = scope }, ScopeRequirement)
end

function ScopeRequirement:Test(name)
    self.scope.test = name
    if not self.orchestrator.HasTest(self.scope) then error(NotFound()) end
    return self
end

function ScopeRequirement:Value(name)
    return self.orchestrator.GetValue(self.scope, name)
end

function ScopeRequirement:ToBeFirst()
    -- Order requirement are ignored when executing
    return RuntimeRequirement:New(function() return true end)
end

function ScopeRequirement:ToBeLast()
    -- Order requirement are ignored when executing
    return RuntimeRequirement:New(function() return true end)
end

function ScopeRequirement:ToBeBefore(other)
    -- Order requirement are ignore when executing
    return RuntimeRequirement:New(function() return true end)
end

function ScopeRequirement:ToBeAfter(other)
    -- Order requirement are ignore when executing
    return RuntimeRequirement:New(function() return true end)
end

function ScopeRequirement:ToBeRightBefore(other)
    -- Order requirement are ignore when executing
    return RuntimeRequirement:New(function() return true end)
end

function ScopeRequirement:ToBeRightAfter(other)
    -- Order requirement are ignore when executing
    return RuntimeRequirement:New(function() return true end)
end

function ScopeRequirement:HasPassed()
    return self.orchestrator.HasPassed(self.scope)
end

--- For ToPass / ToFail, a disabled scope counts as passed, so its dependents still run. So does a sequence that is
--- incomplete because some of its tests are disabled. HasPassed / HasFailed keep the real result.
---@param requirement ScopeRequirement
local function CountsAsPassed(requirement)
    local result = requirement.orchestrator.GetResult(requirement.scope)
    return result == ScopeResult.Value.Pass or result == ScopeResult.Value.Disabled
               or result == ScopeResult.Value.Incomplete
end

function ScopeRequirement:ToPass()
    return RuntimeRequirement:New(function() return CountsAsPassed(self) end,
        string.format("%s has not passed", Describe(self.scope)))
end

function ScopeRequirement:HasFailed()
    return not self.orchestrator.HasPassed(self.scope)
end

function ScopeRequirement:ToFail()
    return RuntimeRequirement:New(function() return not CountsAsPassed(self) end,
        string.format("%s has not failed", Describe(self.scope)))
end

--- Unmet only for a skipped scope: a disabled one counts as passed.
function ScopeRequirement:ToBeComplete()
    return RuntimeRequirement:New(function()
        return self.orchestrator.GetResult(self.scope) ~= ScopeResult.Value.Skipped
    end, string.format("%s has been skipped", Describe(self.scope)))
end

return ScopeRequirement
