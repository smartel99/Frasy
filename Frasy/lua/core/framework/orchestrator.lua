--- @file    orchestrator.lua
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
local Scope = require("lua/core/framework/scope")
local ScopeResult = require("lua/core/framework/scope_result")
local ReportFormat = require("lua/core/framework/report_format")
local Sequence = require("lua/core/framework/sequence")
local Test = require("lua/core/framework/test")
local ScopeRequirement = require("lua/core/framework/scope_requirement/module")
local OrderRequirement = require("lua/core/framework/order_requirement")
local SyncRequirement = require("lua/core/framework/sync_requirement")
local Sort = require("lua/core/framework/sort_utils")
local Json = require("lua/core/vendor/json")

---@class Orchestrator
Orchestrator = {}

if Context.orchestrator == nil then
    Context.orchestrator = {
        sequences = {},
        scope = nil,
        solution = {},
        values = {},
        order_requirements = {},
        sync_requirements = {},
        dependencies = {},
    }
end

--- Scope.Describe(), mid-sentence.
local function Describe(scope) return (Scope.Describe(scope):gsub("^%u", string.lower)) end

local function ErrorHandler(err)
    if type(err) ~= "table" then
        err = GenericError(tostring(err))
    end
    -- An unmet requirement is a skip, not a bug: its reason is enough.
    if err.code ~= UnmetRequirement().code then
        err.what = tostring(err.what) .. "\r\n" .. debug.traceback(nil, 2)
    end
    return err
end

--- Adds where @p err was raised, unless it already says so, before it is raised again elsewhere.
local function KeepTraceback(err)
    local traceback = debug.traceback(nil, 2)
    if type(err) == "table" then
        if not string.find(tostring(err.what), "stack traceback:", 1, true) then
            err.what = tostring(err.what) .. "\r\n" .. traceback
        end
        return err
    end
    if string.find(tostring(err), "stack traceback:", 1, true) then return err end
    return tostring(err) .. "\r\n" .. traceback
end

--- Whether @p scope is enabled in the selection, written by the host (read-only here): the operator's choice plus the
--- readers of a disabled value. { [sequence] = { enabled = boolean, tests = { [test] = { enabled = boolean } } } }.
--- A missing selection, sequence or test entry is enabled.
local function IsScopeEnabled(scope)
    if not Orchestrator.HasScope(scope) then
        error(NotFound())
    end
    local sequence = Context.orchestrator.selection and Context.orchestrator.selection[scope.sequence]
    if sequence == nil then
        return true
    end
    if sequence.enabled == false or scope.test == nil then
        return sequence.enabled ~= false
    end
    local test = sequence.tests and sequence.tests[scope.test]
    return test == nil or test.enabled ~= false
end

--- Copy of a scope or expectation result holding only the fields of @p format.
---@param entry table
---@param format ReportFormatValue
---@return table
local function ToReportLayout(entry, format)
    local copy = {}
    for k, v in pairs(entry) do copy[k] = v end
    if type(entry.time) == "table" then
        copy.time = {}
        for k, v in pairs(entry.time) do copy.time[k] = v end
    end
    if format == ReportFormat.v2 then
        copy.pass, copy.skipped, copy.enabled = nil, nil, nil
    else
        if copy.pass == nil then copy.pass = copy.result == ScopeResult.Value.Pass end
        copy.result = nil
    end
    return copy
end

--- Log wording of each result.
local Verdict = {
    [ScopeResult.Value.Pass] = "PASSED",
    [ScopeResult.Value.Fail] = "FAILED",
    [ScopeResult.Value.Skipped] = "SKIPPED",
    [ScopeResult.Value.Disabled] = "DISABLED",
    [ScopeResult.Value.Incomplete] = "INCOMPLETE",
}

---@param test Test
---@return boolean
local function HasFailedExpectation(test)
    for _, expectation in ipairs(test.expectations) do
        if expectation.result ~= ScopeResult.Value.Pass then return true end
    end
    return false
end

--- Declares the tests the solution lists for a sequence that its body didn't declare: a disabled sequence never runs
--- its body, a skipped one stops at its `Requires`, and one whose body raises stops there.
---@param name string
---@param sequence Sequence
local function DeclareListedTests(name, sequence)
    local values = Context.orchestrator.values
    values[name] = values[name] or {}
    for _, section in pairs(Context.orchestrator.solution or {}) do
        for _, sqStage in ipairs(section) do
            for _, sq in ipairs(sqStage) do
                if sq.name == name then
                    for _, tStage in ipairs(sq.tests) do
                        for _, test in ipairs(tStage) do
                            if sequence.tests[test] == nil then
                                sequence.tests[test] = Test:New(nil, test)
                                values[name][test] = values[name][test] or {}
                            end
                        end
                    end
                end
            end
        end
    end
end

--- A sequence whose body doesn't complete takes its tests along with it, including those it didn't get to declare.
---@param name string
---@param sequence Sequence
---@param value ScopeResultValue
---@param reason string
---@param testReason string? Reason of its tests, `reason` by default.
local function SetSequenceResult(name, sequence, value, reason, testReason)
    DeclareListedTests(name, sequence)
    sequence.result:Set(value, reason)
    for _, test in pairs(sequence.tests) do
        test.result:Set(value, testReason or reason)
    end
end

function Orchestrator.RunSequence(sIndex, scope)
    local sequence = Context.orchestrator.sequences[scope.sequence]
    Context.orchestrator.scope = scope
    __profileStartEvent(scope.sequence, sequence.source, sequence.line)

    local start = os.clock()

    local reportEnd = function()
        if sequence.time == nil then
            sequence.time = { { start = start, stop = os.clock() } }
        else
            table.insert(sequence.time, { start = start, stop = os.clock() })
        end
    end

    -- Ends the sequence as failed and raises @p err: the run stops.
    local stop = function(err)
        reportEnd()
        __profileEndEvent(scope.sequence, sequence.source, sequence.line)
        Log.E(string.format("Sequence %s %s", scope.sequence, Verdict[ScopeResult.Value.Fail]))
        __progress.report("sequence_end", Context.info.uut, scope.sequence, "", "", ScopeResult.Value.Fail)
        error(err, 0)
    end

    if sequence.time == nil then
        Context.orchestrator.values[scope.sequence] = {}
        Log.I("Start sequence: " .. scope.sequence)
        __progress.report("sequence_start", Context.info.uut, scope.sequence, "", "", ScopeResult.Value.Pass)
        if IsScopeEnabled(scope) then
            local status, err = xpcall(sequence.func, ErrorHandler)
            if not status then
                if err.code ~= UnmetRequirement().code then
                    -- Its tests never run: they fail with it, even those its body didn't get to declare. The
                    -- traceback stays on the sequence.
                    local what = tostring(err.what)
                    SetSequenceResult(scope.sequence, sequence, ScopeResult.Value.Fail, what, string.match(what, "^[^\r\n]*"))
                    stop(err)
                end
                SetSequenceResult(scope.sequence, sequence, ScopeResult.Value.Skipped, err.what)
            end
        else
            SetSequenceResult(scope.sequence, sequence, ScopeResult.Value.Disabled, "Disabled")
        end
    end

    if not sequence.result:IsSkipped() then
        -- A test that stops the run stops its sequence too. Its result keeps what earlier sections gave.
        local status, err = xpcall(function()
            for _, sqStage in ipairs(Context.orchestrator.solution[sIndex]) do
                for _, sq in ipairs(sqStage) do
                    if sq.name == scope.sequence then
                        for _, tStage in ipairs(sq.tests) do
                            for _, test in ipairs(tStage) do
                                Orchestrator.RunTest(Scope:New(scope.sequence, test))
                            end
                        end
                    end
                end
            end
        end, KeepTraceback)
        if not status then stop(err) end

        -- Tests of later sections have not run yet and don't count until they do.
        local hasPendingTests = false
        local testResults = {}
        for _, test in pairs(sequence.tests) do
            if test.result.time.stop == 0 then
                hasPendingTests = true
            else
                table.insert(testResults, test.result.result)
            end
        end
        sequence.result:Set(ScopeResult.Aggregate(testResults))
        if not hasPendingTests then
            local verdict = string.format("Sequence %s %s", scope.sequence, Verdict[sequence.result.result])
            if sequence.result:HasPassed() then
                Log.I(verdict)
            elseif sequence.result.result == ScopeResult.Value.Incomplete then
                Log.W(verdict)
            else
                Log.E(verdict)
            end
            __progress.report("sequence_end", Context.info.uut, scope.sequence, "", "", sequence.result.result)
        end
    elseif sequence.time == nil then
        Log.W(string.format("Sequence %s %s. Reason: %s", scope.sequence, Verdict[sequence.result.result],
            sequence.result.reason))
        __progress.report("sequence_end", Context.info.uut, scope.sequence, "", "", sequence.result.result)
    else
        -- Nothing, we already warned that this sequence was skipped or disabled
    end

    reportEnd()

    __profileEndEvent(scope.sequence, sequence.source, sequence.line)
end

function Orchestrator.RunTest(scope)
    local test = Context.orchestrator.sequences[scope.sequence].tests[scope.test]
    local isEnabled = IsScopeEnabled(scope)
    Context.orchestrator.values[scope.sequence][scope.test] = {}
    Context.orchestrator.scope = scope
    Log.I("Start test: " .. scope.test)
    __progress.report("test_start", Context.info.uut, scope.test, scope.sequence, "", ScopeResult.Value.Pass)
    test.expectations = {}
    test.result.time = {}
    test.result.time.start = os.clock()

    -- Also called before raising, so a test that stops the run still ends.
    local finish = function()
        __profileEndEvent(scope.test, test.source, test.line)
        test.result.time.stop = os.clock()
        test.result.time.elapsed = test.result.time.stop - test.result.time.start -- Might change in the future
        test.result.time.process = test.result.time.stop - test.result.time.start
        -- A teammate's critical failure raises; the test still ends first.
        local synced, syncErr = xpcall(Team.Sync, KeepTraceback, test.result)
        local verdict = Verdict[test.result.result]
        if test.result:IsSkipped() then
            Log.W(string.format("Test %s %s\r\nReason: %s", scope.test, verdict, test.result.reason))
        elseif not test.result:HasPassed() then
            Log.E(string.format("Test %s %s\r\nReason: %s", scope.test, verdict, test.result.reason))
        else
            Log.I(string.format("Test %s %s", scope.test, verdict))
        end
        __progress.report("test_end", Context.info.uut, scope.test, scope.sequence, "", test.result.result)
        if not synced then error(syncErr, 0) end
    end

    __profileStartEvent(scope.test, test.source, test.line)
    if isEnabled then
        local status, err = xpcall(test.func, ErrorHandler)
        if not status then
            Team.Fail()
            if type(err) == "string" then
                test.result:Set(ScopeResult.Value.Fail, err)
                finish()
                error(GenericError(err))
            elseif err.code == UnmetExpectation().code then
                test.result:Set(ScopeResult.Value.Fail, err.what)
                if err.policy == ErrorPolicy.stopAll then
                    finish()
                    error(err)
                end
            elseif err.code == UnmetRequirement().code then
                -- A failure recorded before the requirement still counts.
                if HasFailedExpectation(test) then
                    test.result:Set(ScopeResult.Value.Fail, "Unmet expectation")
                else
                    test.result:Set(ScopeResult.Value.Skipped, err.what)
                end
            else
                test.result:Set(ScopeResult.Value.Fail, tostring(err.what))
                finish()
                error(err)
            end
        elseif HasFailedExpectation(test) then
            test.result:Set(ScopeResult.Value.Fail, "Unmet expectation")
        else
            test.result:Set(ScopeResult.Value.Pass)
        end
    else
        test.result:Set(ScopeResult.Value.Disabled, "Disabled")
    end
    finish()
end

function Orchestrator.Generate()
    Log.D("Generation")
    Context.orchestrator.dependencies = {}
    local sd = {} -- sequences dependencies
    local td = {} -- tests dependencies
    local ss = {} -- sequences synchronization
    local ts = {} -- tests synchronization
    local sn = {} -- sequence names
    local tn = {} -- test names
    local hasFailedSequences = true
    local completedSequences = {}
    while hasFailedSequences do
        hasFailedSequences = false
        local hasProgressOnSequences = false
        hasSequences = false
        for _, __ in pairs(Context.orchestrator.sequences) do
            hasSequences = true
            break
        end
        if not hasSequences then
            error(GenerationError("No sequences were found!"))
        end
        for sName, sequence in pairs(Context.orchestrator.sequences) do
            if completedSequences[sName] ~= nil then
                Log.D("Sequence " .. sName .. " already generated, skipping")
            else
                Context.orchestrator.scope = Scope:New(sName)
                Log.D("Generating sequence " .. sName)
                sequence.func()
                sd[sName] = {}
                td[sName] = {}
                tn[sName] = {}
                local _, err = xpcall(function()
                    local hasFailedTests = true
                    local completedTests = {}
                    while hasFailedTests do
                        hasFailedTests = false
                        local hasProgressOnTests = false
                        for tName, test in pairs(sequence.tests) do
                            if completedTests[tName] ~= nil then
                                Log.D("Test " .. tName .. " already generated, skipping")
                            else
                                Log.D("Generating test " .. tName)
                                Context.orchestrator.scope = Scope:New(sName, tName)
                                local _, err = xpcall(test.func, ErrorHandler)
                                if err == nil then
                                    td[sName][tName] = {}
                                    ts[sName] = {}
                                    table.insert(tn[sName], tName)
                                    completedTests[tName] = 0
                                    hasProgressOnTests = true
                                else
                                    local what = "Failure, but no information returned"
                                    if type(err) == "string" then
                                        what = err
                                    elseif type(err) == "table" then
                                        if type(err.what) == "string" then
                                            what = err.what
                                        else
                                            what = "Failure, but return type is odd: \n" .. ToString(err)
                                        end
                                    end
                                    Log.D(what)
                                    hasFailedTests = true
                                end
                            end
                        end
                        if hasProgressOnTests == false then
                            error(GenerationError("Stuck on tests generation"))
                        end
                    end
                end, ErrorHandler)
                if err == nil then
                    table.insert(sn, sName)
                    hasProgressOnSequences = true
                    completedSequences[sName] = 0
                else
                    if type(err) == "string" or err.code ~= GenerationError().code then
                        error(err)
                    else
                        Log.D(err.what)
                        hasFailedSequences = true
                    end
                end
            end
        end
        if hasProgressOnSequences == false then
            error(GenerationError("Stuck on sequence generation"))
        end
    end
    Context.orchestrator.scope = nil
    for _, d in ipairs(Context.orchestrator.dependencies) do
        if d.kind == "run" and (d.from.sequence ~= d.to.sequence or d.from.test ~= d.to.test) then
            error(GenerationError(string.format(
                "ToBeEnabled() only applies to the current scope, but %s asks it of %s. Use "
                    .. "Requires(Test():ToBeEnabled()) in a test, Requires(Sequence():ToBeEnabled()) in a sequence body.",
                Describe(d.from), Describe(d.to))))
        end
    end
    local edges = { first = { sequence = nil, tests = {} }, last = { sequence = nil, tests = {} } }

    for _, requirement in ipairs(Context.orchestrator.order_requirements) do
        if not Orchestrator.HasScope(requirement.scope) then
            error(InvalidRequirement("scope not found", requirement))
        end
        if requirement.kind == OrderRequirement.Kind.first then
            Sort.AddEdgeRequirement(edges.first, requirement)
        elseif requirement.kind == OrderRequirement.Kind.last then
            Sort.AddEdgeRequirement(edges.last, requirement)
        elseif requirement.kind == OrderRequirement.Kind.after then
            if requirement.reference == nil then error(InvalidRequirement("no reference", requirement)) end
            if requirement.reference.sequence == nil then
                error(InvalidRequirement("no reference sequence", requirement))
            end
            if requirement.scope.sequence == nil then error(InvalidRequirement("no scope sequence", requirement)) end
            if not Orchestrator.HasScope(requirement.reference) then
                error(InvalidRequirement("Requested scope not found", requirement))
            end
            if requirement.scope.sequence == requirement.reference.sequence then
                if requirement.scope.test == nil then error(InvalidRequirement("scope test not found", requirement)) end
                if requirement.reference.test == nil then
                    error(InvalidRequirement("reference test no found", requirement))
                end
                td[requirement.scope.sequence][requirement.scope.test][requirement.reference.test] = 0
            else
                sd[requirement.scope.sequence][requirement.reference.sequence] = 0
            end
        else
            error(InvalidRequirement("generic error", requirement))
        end
    end

    for _, requirement in pairs(Context.orchestrator.sync_requirements) do
        if requirement.scope.sequence == nil then error(InvalidRequirement("no scope sequence", requirement)) end
        if not Orchestrator.HasScope(requirement.scope) then
            error(InvalidRequirement("scope not found", requirement))
        end
        if requirement.scope.test ~= nil then
            ss[requirement.scope.sequence] = 0
            ts[requirement.scope.sequence][requirement.scope.test] = 0
        else
            ss[requirement.scope.sequence] = 0
        end
    end

    local ordered = {}
    ordered.sequences = Sort.SortScopes(sn, edges.first.sequence, edges.last.sequence, sd)
    ordered.tests = {}
    for sequence, tests in pairs(tn) do
        ordered.tests[sequence] = Sort.SortScopes(tests, edges.first.tests[sequence], edges.last.tests[sequence],
            td[sequence])
    end

    local sectionized = {}
    sectionized.sequences = Sort.Sectionize(ordered.sequences, ss)
    sectionized.tests = {}
    for sequence, tests in pairs(ordered.tests) do
        sectionized.tests[sequence] = Sort.Sectionize(tests, ts[sequence])
    end

    Context.orchestrator.solution = Sort.CombineSectionized(sectionized.sequences, sectionized.tests)
    return Context.orchestrator.solution
end

function Orchestrator.Validate()
    Log.D("Validation")
    for sIndex, section in ipairs(Context.orchestrator.solution) do
        Context.orchestrator.section = section
        for _, sequenceStage in ipairs(section) do
            for _, sequence in ipairs(sequenceStage) do
                Orchestrator.RunSequence(sIndex, Scope:New(sequence.name))
            end
        end
    end
end

function Orchestrator.ExecuteSection(index)
    Log.D("Section execution : " .. tostring(index))
    local section = Context.orchestrator.solution[index]
    local results = { time = {} }
    if index == 1 then
        Context.orchestrator.section = {}
        Context.orchestrator.section = {}
        Context.orchestrator.section.results = {}
        Context.info.time.start = os.clock()
        results.time.start = os.clock()
    end
    for _, sequenceStage in ipairs(section) do
        for _, sequence in ipairs(sequenceStage) do
            Orchestrator.RunSequence(index, Scope:New(sequence.name))
        end
    end
    results.time.stop = os.clock()
    Context.orchestrator.section.results[index] = results
end

function Orchestrator.CompileExecutionResults(outputDir)
    local report = {}
    report.info = {
        version = {
            frasy = Context.info.version.frasy,
            orchestrator = Context.info.version.orchestrator,
            scripts = Context.info.version.scripts,
            application = Context.info.version.application,
        },
        title = Context.info.title,
        operator = Context.info.operator,
        serial = Context.info.serial,
        uut = Context.info.uut,
        date = os.date(),
        time = {
            start = Context.info.time.start,
            stop = os.clock(),
            elapsed = os.clock() - Context.info.time.start,
            process = 0,
        },
    }
    report.ib = {}
    for k, ib in pairs(Context.map.ibs) do
        report.ib[k] = {
            kind = ib.ib.kind,
            nodeId = ib.ib.nodeId,
            odPath = ib.ib.odPath,
            software = ib.ib:SoftwareVersion(),
            hardware = ib.ib:HardwareVersion(),
            serial = ib.ib:Serial(),
        }
    end

    local format = Context.map.reportFormat or ReportFormat.default
    report.sequences = {}
    local sequenceResults = {}
    local testResults = {}
    for sName, sequence in pairs(Context.orchestrator.sequences) do
        table.insert(sequenceResults, sequence.result.result)
        report.sequences[sName] = ToReportLayout(sequence.result, format)
        report.sequences[sName].tests = {}
        for tName, test in pairs(sequence.tests) do
            table.insert(testResults, test.result.result)
            report.sequences[sName].tests[tName] = ToReportLayout(test.result, format)
            report.sequences[sName].tests[tName].expectations = {}
            for _, expectation in pairs(test.expectations) do
                table.insert(report.sequences[sName].tests[tName].expectations, ToReportLayout(expectation, format))
            end
        end
        report.sequences[sName].time = { start = 0, stop = 0, elapsed = 0, process = 0 }
        if sequence.time ~= nil then
            report.sequences[sName].time.start = sequence.time[1].start
            for _, time in ipairs(sequence.time) do
                report.sequences[sName].time.stop = time.stop
                report.sequences[sName].time.process = report.sequences[sName].time.process + time.stop - time.start
            end
            report.sequences[sName].time.elapsed = report.sequences[sName].time.stop -
                report.sequences[sName].time.start
            report.info.time.process = report.info.time.process + report.sequences[sName].time.process
        end
    end
    local result = ScopeResult.AggregateBoard(sequenceResults, testResults)
    if format == ReportFormat.v2 then
        report.info.format_version = ReportFormat.v2
        report.info.result = result
    else
        -- An incomplete board reads as a failure; readers find it from its disabled scopes.
        report.info.pass = result == ScopeResult.Value.Pass
    end
    xpcall(function() Context.map.onReport(report) end, function(error)
        Log.E("On Report failed")
        Log.E(ToString(error))
        Log.E(debug.traceback())
    end) -- report passed as pointer, careful
    SaveAsJson(report, string.format("%s/%s.json", outputDir, Context.info.uut))
end

function Orchestrator.SaveSolution(path)
    SaveAsJson(Context.orchestrator.solution, path)
end

function Orchestrator.LoadSolution(path)
    local file = io.open(path, "r")
    Context.orchestrator.solution = Json.decode(file:read("*all"))
end

function Orchestrator.CreateSequence(name, func, source, line)
    if Orchestrator.IsInSequence() then
        error(NestedScope())
    end
    if Orchestrator.HasSequence(Scope:New(name)) then
        error(AlreadyDefined())
    end
    Context.orchestrator.sequences[name] = Sequence:New(func, source, line)
    Context.orchestrator.values[name] = {}
end

function Orchestrator.CreateTest(name, func, source, line)
    if not Orchestrator.IsInSequence() then
        error(BadScope())
    end
    if Orchestrator.IsInTest() then
        error(NestedScope())
    end
    Context.orchestrator.sequences[Context.orchestrator.scope.sequence].tests[name] = Test:New(func, name, source, line)
    Context.orchestrator.values[Context.orchestrator.scope.sequence][name] = {}
end

function Orchestrator.GetSequenceScopeRequirement(name)
    if not Orchestrator.IsInSequence() then
        error(BadScope())
    end
    if name == nil then
        name = Context.orchestrator.scope.sequence
    end
    return ScopeRequirement:New(Orchestrator, Scope:New(name, nil))
end

function Orchestrator.GetTestScopeRequirement(name)
    if not Orchestrator.IsInSequence() then
        error(BadScope())
    end
    if name == nil then
        if not Orchestrator.IsInTest() then
            error(BadScope())
        end
        name = Context.orchestrator.scope.test
    end
    return ScopeRequirement:New(Orchestrator, Scope:New(Context.orchestrator.scope.sequence, name))
end

function Orchestrator.GetSyncRequirement()
    if not Orchestrator.IsInSequence() then
        error(BadScope())
    end
    return SyncRequirement:New(Context.orchestrator.scope)
end

function Orchestrator.IsInSequence()
    return Context.orchestrator.scope ~= nil
end

function Orchestrator.IsInTest()
    return Context.orchestrator.scope ~= nil and Context.orchestrator.scope.test ~= nil
end

function Orchestrator.HasSequence(scope)
    return Context.orchestrator.sequences[scope.sequence] ~= nil
end

function Orchestrator.HasTest(scope)
    return Orchestrator.HasSequence(scope) and Context.orchestrator.sequences[scope.sequence].tests[scope.test] ~= nil
end

function Orchestrator.HasScope(scope)
    return scope.test == nil and Orchestrator.HasSequence(scope) or Orchestrator.HasTest(scope)
end

function Orchestrator.HasValue(scope, name)
    if not Orchestrator.HasScope(scope) then
        error(BadScope())
    end
    return Context.orchestrator.values[scope.sequence][scope.test][name] ~= nil
end

function Orchestrator.SetValue(scope, name, value)
    if Orchestrator.HasValue(scope, name) and Context.info.stage ~= Stage.generation then
        error(AlreadyDefined())
    end
    Context.orchestrator.values[scope.sequence][scope.test][name] = value
end

function Orchestrator.GetValue(scope, name)
    -- The host disables the readers generation saw; any other read of a disabled scope is a bug of the product.
    if Context.info.stage ~= Stage.generation and Orchestrator.HasScope(scope) and not IsScopeEnabled(scope) then
        local reader = Orchestrator.GetScope()
        error(GenericError(string.format(
            "Undetected dependency: %s reads \"%s\" of %s, which is disabled. Generation didn't see this read, so "
                .. "the reader wasn't disabled with it: make the read unconditional.",
            reader and Describe(reader) or "a script", tostring(name), Describe(scope))))
    end
    if not Orchestrator.HasValue(scope, name) then
        error(NotFound())
    end
    return Context.orchestrator.values[scope.sequence][scope.test][name]
end

--- Record that @p from depends on @p to, once. Nothing is recorded outside a scope, nor a scope reading its own
--- value.
---@param kind string "value" (reads a value of) or "run" (to itself: the scope is mandatory)
---@param name any The value read, for "value"; kept as a string
function Orchestrator.AddDependency(from, to, kind, name)
    if from == nil then return end
    if kind == "value" and from.sequence == to.sequence and from.test == to.test then return end
    if name ~= nil then name = tostring(name) end
    for _, d in ipairs(Context.orchestrator.dependencies) do
        if d.from.sequence == from.sequence and d.from.test == from.test and d.to.sequence == to.sequence
            and d.to.test == to.test and d.kind == kind and d.name == name then
            return
        end
    end
    -- Copies: scopes can change after the call (ScopeRequirement:Test()).
    table.insert(Context.orchestrator.dependencies, {
        from = { sequence = from.sequence, test = from.test },
        to = { sequence = to.sequence, test = to.test },
        kind = kind,
        name = name,
    })
end

--- The dependencies recorded by the last Generate().
function Orchestrator.GetDependencies()
    return Context.orchestrator.dependencies
end

function Orchestrator.AddOrderRequirement(requirement)
    if not Orchestrator.IsInSequence() then
        error(BadScope())
    end
    table.insert(Context.orchestrator.order_requirements, requirement)
end

function Orchestrator.AddSyncRequirement(requirement)
    if not Orchestrator.IsInSequence() then
        error(BadScope())
    end
    table.insert(Context.orchestrator.sync_requirements, requirement)
end

---@param result ExpectationResult
function Orchestrator.AddExpectationResult(result)
    if not Orchestrator.IsInTest() then
        error(BadScope())
    end
    local scope = Context.orchestrator.scope
    -- Entries built by hand may only carry the deprecated `pass`.
    if result.result == nil then
        result.result = result.pass and ScopeResult.Value.Pass or ScopeResult.Value.Fail
    end
    table.insert(Context.orchestrator.sequences[scope.sequence].tests[scope.test].expectations, result)

    local function getName()
        if result.note ~= nil and result.note ~= result.name then
            return string.format("%s - %s", result.name, result.note)
        else
            return result.name
        end
    end
    local hasPassed = result.result == ScopeResult.Value.Pass
    if hasPassed then
        Log.I(string.format("%s - %s", getName(), Verdict[ScopeResult.Value.Pass]))
    else
        Log.E(string.format("%s - %s", getName(), Verdict[ScopeResult.Value.Fail]))
    end
    local result = hasPassed and ScopeResult.Value.Pass or ScopeResult.Value.Fail
    __progress.report("expectation", Context.info.uut, getName(), scope.sequence, scope.test, result)
end

function Orchestrator.GetScope()
    return Context.orchestrator.scope
end

---@return ScopeResult
local function ResultOf(scope)
    if not Orchestrator.HasScope(scope) then
        error(NotFound(scope:ToString()))
    end
    local s = Context.orchestrator.sequences[scope.sequence]
    if scope.test ~= nil then
        s = s.tests[scope.test]
    end
    return s.result
end

--- Internal: the scope's result value (ScopeResult.Value).
function Orchestrator.GetResult(scope)
    return ResultOf(scope).result
end

function Orchestrator.HasPassed(scope)
    return ResultOf(scope):HasPassed()
end

function Orchestrator.HasBeenSkipped(scope)
    return ResultOf(scope):IsSkipped()
end

-- Removed: only the operator enables and disables scopes. Kept so that products still calling them get told why.
local removedEnable = "Orchestrator.Enable / Disable were removed: only the operator enables and disables "
                          .. "sequences and tests. Use Requires() to skip a scope from a script."

function Orchestrator.Enable()
    error(GenericError(removedEnable))
end

function Orchestrator.Disable()
    error(GenericError(removedEnable))
end
