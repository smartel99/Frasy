/**
 * @file    solution.cpp
 * @author  Paul Thomas
 * @date    5/7/2023
 * @brief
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

#include "solution.h"

#include "Brigerad/Core/Log.h"
#include "json.hpp"

#include <algorithm>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
#include <tuple>

namespace Frasy::Models {

void Solution::Clear()
{
    sections.clear();
    sequences.clear();
    sequenceOrder.clear();
    dependencies.clear();
}

Solution Solution::FromGeneration(std::istream& generation)
{
    // Solution
    // - Section
    // - - Section stage
    // - - - Sequence (Actually a subsequence)
    // - - - - Sequence name
    // - - - - Sequence stage
    // - - - - - Test
    const auto gSolution = nlohmann::json::parse(generation);

    Solution solution;
    solution.sections.reserve(gSolution.size());
    for (const auto& gSc : gSolution) {
        auto& sc = solution.sections.emplace_back();
        sc.reserve(gSc.size());
        for (const auto& gScS : gSc) {
            auto& scs = sc.emplace_back();
            scs.reserve(gScS.size());
            for (const auto& gSq : gScS) {
                auto& sq = scs.emplace_back();
                sq.first = gSq.at("name").get<std::string>();
                solution.AddSequence(sq.first);
                const auto& gTests = gSq.at("tests");
                sq.second.reserve(gTests.size());
                for (const auto& gSqS : gTests) {
                    auto& sqs = sq.second.emplace_back();
                    sqs.reserve(gSqS.size());
                    for (const auto& gT : gSqS) {
                        solution.AddTest(sq.first, sqs.emplace_back(gT.get<std::string>()));
                    }
                }
            }
        }
    }
    return solution;
}

void Solution::LoadDependencies(std::istream& generation)
{
    const auto gDependencies = nlohmann::json::parse(generation);
    if (gDependencies.is_null()) {
        dependencies.clear();
        return;
    }
    if (!gDependencies.is_array()) { throw std::runtime_error("Dependencies are not a list"); }

    const auto hasScope = [this](const std::string& sequence, const std::string& test) {
        const auto it = sequences.find(sequence);
        return it != sequences.end() && (test.empty() || it->second.tests.contains(test));
    };
    const auto scopeOf = [&hasScope](const nlohmann::json& gScope) {
        std::pair<std::string, std::string> scope {gScope.at("sequence").get<std::string>(),
                                                   gScope.value("test", std::string {})};
        if (!hasScope(scope.first, scope.second)) {
            throw std::runtime_error(std::format("Dependency on unknown scope {}/{}", scope.first, scope.second));
        }
        return scope;
    };

    std::vector<Dependency> fresh;
    fresh.reserve(gDependencies.size());
    for (const auto& gD : gDependencies) {
        const auto kind = gD.at("kind").get<std::string>();
        if (kind != "value" && kind != "run") {
            throw std::runtime_error(std::format("Unknown dependency kind '{}'", kind));
        }
        auto& d                              = fresh.emplace_back();
        std::tie(d.fromSequence, d.fromTest) = scopeOf(gD.at("from"));
        std::tie(d.toSequence, d.toTest)     = scopeOf(gD.at("to"));
        if (kind == "value") {
            d.kind = Dependency::Kind::value;
            d.name = gD.at("name").get<std::string>();
        }
        else {
            const auto edge = std::format("{}/{} -> {}/{}", d.fromSequence, d.fromTest, d.toSequence, d.toTest);
            if (gD.contains("name")) {
                throw std::runtime_error(std::format("Run dependency {} must not have a name", edge));
            }
            if (d.fromSequence != d.toSequence || d.fromTest != d.toTest) {
                throw std::runtime_error(std::format("Run dependency {} must target its own scope", edge));
            }
            d.kind = Dependency::Kind::run;
        }
    }
    dependencies = std::move(fresh);
}

std::vector<std::string> Solution::ReplaceWith(Solution&& fresh, std::size_t uutCount)
{
    // Everything that can throw runs on `fresh`, so `*this` is untouched on failure.
    fresh.CopyEnableStates(*this);
    auto enabled = fresh.EnableRequired();
    fresh.ResetStates(uutCount);
    *this = std::move(fresh);
    return enabled;
}

Sequence& Solution::AddSequence(const std::string& sequence)
{
    auto [it, inserted] = sequences.try_emplace(sequence);
    if (inserted) { sequenceOrder.push_back(sequence); }
    return it->second;
}

void Solution::AddTest(const std::string& sequence, const std::string& test)
{
    Sequence& sq = AddSequence(sequence);
    if (sq.tests.try_emplace(test).second) { sq.testOrder.push_back(test); }
}

void Solution::CopyEnableStates(const Solution& other)
{
    for (auto& [sName, sequence] : sequences) {
        auto oSq = other.sequences.find(sName);
        if (oSq == other.sequences.end()) { continue; }
        sequence.enabled = oSq->second.enabled;
        for (auto& [tName, test] : sequence.tests) {
            auto oT = oSq->second.tests.find(tName);
            if (oT != oSq->second.tests.end()) { test.enabled = oT->second.enabled; }
        }
    }
}

namespace {
using ScopeKey = std::pair<std::string, std::string>;    //!< Test empty for a sequence.

using DisabledMap = std::map<ScopeKey, std::optional<Dependency>>;

bool IsOff(const DisabledMap& off, const std::string& sequence, const std::string& test)
{ return off.contains({sequence, test}) || (!test.empty() && off.contains({sequence, ""})); }

/// Disabled scopes with their cause: nullopt for the operator's flags, else the value dependency that disabled it.
DisabledMap DisabledWithCause(const Solution& solution)
{
    DisabledMap off;
    for (const auto& [sName, sequence] : solution.sequences) {
        if (!sequence.enabled) { off.emplace(ScopeKey {sName, ""}, std::nullopt); }
        for (const auto& [tName, test] : sequence.tests) {
            if (!test.enabled) { off.emplace(ScopeKey {sName, tName}, std::nullopt); }
        }
    }
    const auto isOff = [&off](const std::string& sequence, const std::string& test) {
        return IsOff(off, sequence, test);
    };
    // Until nothing changes: a reader can be read in turn, cycles included.
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto& d : solution.dependencies) {
            if (d.kind != Dependency::Kind::value) { continue; }
            if (isOff(d.toSequence, d.toTest) && !isOff(d.fromSequence, d.fromTest)) {
                off.emplace(ScopeKey {d.fromSequence, d.fromTest}, d);
                changed = true;
            }
        }
    }
    return off;
}
}    // namespace

void Solution::ResetStates(std::size_t uutCount)
{
    const auto off = DisabledWithCause(*this);
    for (auto& [sName, sequence] : sequences) {
        const bool sOff = off.contains({sName, ""});
        sequence.state.assign(uutCount + 1, sOff ? disabled : idle);
        for (auto& [tName, test] : sequence.tests) {
            test.state.assign(uutCount + 1, sOff || off.contains({sName, tName}) ? disabled : idle);
        }
    }
}

namespace {
bool IsSkip(ExecutionState state)
{ return state == disabled || state == skipped; }

/// Apply the transition rules to one state, see Solution::SetSequenceState().
bool Transition(ExecutionState& current, ExecutionState next)
{
    if (current == next || (IsSkip(current) && next == running)) { return false; }
    current = next;
    return true;
}
}    // namespace

bool Solution::SetSequenceState(std::size_t uut, const std::string& sequence, ExecutionState state)
{
    const auto it = sequences.find(sequence);
    if (it == sequences.end() || uut >= it->second.state.size()) { return false; }
    bool changed = Transition(it->second.state[uut], state);
    if (IsSkip(state)) {
        for (auto& [tName, test] : it->second.tests) {
            if (uut < test.state.size() && test.state[uut] == idle) {
                test.state[uut] = state;
                changed         = true;
            }
        }
    }
    return changed;
}

bool Solution::SetTestState(std::size_t uut, const std::string& sequence, const std::string& test, ExecutionState state)
{
    const auto sq = sequences.find(sequence);
    if (sq == sequences.end()) { return false; }
    const auto t = sq->second.tests.find(test);
    if (t == sq->second.tests.end() || uut >= t->second.state.size()) { return false; }
    return Transition(t->second.state[uut], state);
}

namespace {
ExecutionState EndState(Report::Result result)
{
    switch (result) {
        case Report::Result::Pass: return passed;
        case Report::Result::Skipped: return skipped;
        case Report::Result::Disabled: return disabled;
        case Report::Result::Incomplete: return incomplete;
        case Report::Result::Fail: return failed;
    }
    return failed;    // Never shows an unknown result as a pass.
}
}    // namespace

bool Solution::ApplyProgress(
  std::string_view type, std::size_t uut, const std::string& name, const std::string& parent, Report::Result result)
{
    if (type == "sequence_start") { return SetSequenceState(uut, name, running); }
    if (type == "sequence_end") { return SetSequenceState(uut, name, EndState(result)); }
    if (type == "test_start") { return SetTestState(uut, parent, name, running); }
    if (type == "test_end") { return SetTestState(uut, parent, name, EndState(result)); }
    return false;
}

void Solution::ApplySelection(const std::vector<std::size_t>& disabledUuts)
{
    const auto off   = DisabledWithCause(*this);
    const auto apply = [&](std::vector<ExecutionState>& states, bool isOff) {
        for (std::size_t uut = 0; uut < states.size(); ++uut) {
            if (states[uut] != idle && states[uut] != disabled) { continue; }
            const bool uutOff = std::ranges::find(disabledUuts, uut) != disabledUuts.end();
            states[uut]       = isOff || uutOff ? disabled : idle;
        }
    };
    for (auto& [sName, sequence] : sequences) {
        const bool sOff = off.contains({sName, ""});
        apply(sequence.state, sOff);
        for (auto& [tName, test] : sequence.tests) {
            apply(test.state, sOff || off.contains({sName, tName}));
        }
    }
}

void Solution::DisableUut(std::size_t uut)
{
    for (auto& [sName, sequence] : sequences) {
        if (uut < sequence.state.size()) { sequence.state[uut] = disabled; }
        for (auto& [tName, test] : sequence.tests) {
            if (uut < test.state.size()) { test.state[uut] = disabled; }
        }
    }
}

void Solution::FinishRun()
{
    const auto abort = [](std::vector<ExecutionState>& states) {
        for (auto& state : states) {
            if (state == running) { state = error; }
        }
    };
    for (auto& [sName, sequence] : sequences) {
        abort(sequence.state);
        for (auto& [tName, test] : sequence.tests) {
            abort(test.state);
        }
    }
}

void Solution::SetSequenceEnable(const std::string& sequence, bool enabled)
{ sequences.at(sequence).enabled = enabled; }

void Solution::SetTestEnable(const std::string& sequence, const std::string& test, bool enabled)
{ sequences.at(sequence).tests.at(test).enabled = enabled; }

std::vector<DisabledScope> Solution::DisabledScopes() const
{
    const auto                 off = DisabledWithCause(*this);
    std::vector<DisabledScope> result;
    for (const auto& sName : sequenceOrder) {
        DisabledScope scope {.sequence = sName, .enabled = !off.contains({sName, ""})};
        for (const auto& tName : sequences.at(sName).testOrder) {
            if (off.contains({sName, tName})) { scope.disabledTests.push_back(tName); }
        }
        if (!scope.enabled || !scope.disabledTests.empty()) { result.push_back(std::move(scope)); }
    }
    return result;
}

std::optional<Dependency> Solution::DisabledBy(const std::string& sequence, const std::string& test) const
{
    const auto off = DisabledWithCause(*this);
    if (!test.empty()) {
        if (const auto it = off.find({sequence, test}); it != off.end()) { return it->second; }
    }
    if (const auto it = off.find({sequence, ""}); it != off.end()) { return it->second; }
    return std::nullopt;
}

namespace {
/// Mandatory scopes (run dependencies) that won't run with these flags; a mandatory sequence needs all its tests.
std::vector<Dependency> BrokenRuns(const Solution& solution)
{
    const auto              off = DisabledWithCause(solution);
    std::vector<Dependency> broken;
    for (const auto& d : solution.dependencies) {
        if (d.kind != Dependency::Kind::run) { continue; }
        bool targetOff = IsOff(off, d.toSequence, d.toTest);
        if (!targetOff && d.toTest.empty()) {
            targetOff = std::ranges::any_of(solution.sequences.at(d.toSequence).testOrder,
                                            [&](const auto& test) { return IsOff(off, d.toSequence, test); });
        }
        if (targetOff) { broken.push_back(d); }
    }
    return broken;
}

}    // namespace

std::optional<Dependency> Solution::RequiredBy(const std::string& sequence, const std::string& test) const
{
    Solution after = *this;
    if (test.empty()) { after.SetSequenceEnable(sequence, false); }
    else {
        after.SetTestEnable(sequence, test, false);
    }
    // The first mandatory scope this would stop.
    const auto before = BrokenRuns(*this);
    for (const auto& d : BrokenRuns(after)) {
        if (std::ranges::find(before, d) == before.end()) { return d; }
    }
    return std::nullopt;
}

std::vector<std::string> Solution::EnableRequired()
{
    std::vector<std::string> enabled;
    // Enable what keeps a scope from running: its sequence's flag, its own, or the value source that disabled it.
    const auto enableOne = [&](std::string sequence, std::string test) {
        for (bool progress = true; progress;) {
            progress  = false;
            auto& sq = sequences.at(sequence);
            if (!sq.enabled) {
                sq.enabled = true;
                enabled.push_back(sequence);
                progress = true;
            }
            else if (!test.empty() && !sq.tests.at(test).enabled) {
                sq.tests.at(test).enabled = true;
                enabled.push_back(sequence + "/" + test);
                progress = true;
            }
            else if (const auto cause = DisabledBy(sequence, test)) {
                sequence = cause->toSequence;
                test     = cause->toTest;
                progress = true;
            }
        }
    };
    for (auto broken = BrokenRuns(*this); !broken.empty();) {
        const auto& d    = broken.front();
        const auto  size = enabled.size();
        if (d.toTest.empty()) {
            enableOne(d.toSequence, "");
            for (const auto& test : sequences.at(d.toSequence).testOrder) {
                enableOne(d.toSequence, test);
            }
        }
        else {
            enableOne(d.toSequence, d.toTest);
        }
        if (enabled.size() == size) { break; }    // Nothing left to enable.
        broken = BrokenRuns(*this);
    }
    return enabled;
}
}    // namespace Frasy::Models