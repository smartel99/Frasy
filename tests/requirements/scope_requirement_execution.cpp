#include "orchestrator_test_fixture.h"

#include <format>
#include <gtest/gtest.h>
#include <string>
#include <utility>

// =============================================================================
// ScopeRequirement — Execution stage
// =============================================================================

class ScopeRequirementExecutionTest : public OrchestratorTestFixture {
protected:
    void SetUp() override
    {
        OrchestratorTestFixture::SetUp();
        // Create sequences and tests using low-level API (not SDK)
        // so they actually exist without needing Generate()
        createTest("SeqA", "T1");
        createTest("SeqB", "T1");
        // Switch to execution stage
        setStage("execution");
        // Set scope to SeqB.T1
        lua.script("Context.orchestrator.scope = require('lua/core/framework/scope'):New('SeqB', 'T1')");
        // Clear module cache so execution variant is loaded
        lua.script("package.loaded['lua/core/framework/scope_requirement/module'] = nil");
    }
};

TEST_F(ScopeRequirementExecutionTest, ToPass_ChecksHasPassed)
{
    // SeqA has not passed yet (default pass=false)
    lua.script("local ScopeReq = require('lua/core/framework/scope_requirement/execution')");
    auto isMet = lua
                   .script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local req = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New('SeqA'))
        local rt = req:ToPass()
        return rt:IsMet()
    )")
                   .get<bool>();
    EXPECT_FALSE(isMet);

    // Mark SeqA as passed
    lua.script("Context.orchestrator.sequences['SeqA'].result:Set('pass')");
    auto isMetNow = lua
                      .script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local req = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New('SeqA'))
        local rt = req:ToPass()
        return rt:IsMet()
    )")
                      .get<bool>();
    EXPECT_TRUE(isMetNow);
}

TEST_F(ScopeRequirementExecutionTest, ToFail_ChecksNotPassed)
{
    // SeqA has not passed (default)
    auto isMet = lua
                   .script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local req = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New('SeqA'))
        local rt = req:ToFail()
        return rt:IsMet()
    )")
                   .get<bool>();
    EXPECT_TRUE(isMet);    // not passed = "failed"

    // Mark SeqA as passed
    lua.script("Context.orchestrator.sequences['SeqA'].result:Set('pass')");
    auto isMetNow = lua
                      .script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local req = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New('SeqA'))
        local rt = req:ToFail()
        return rt:IsMet()
    )")
                      .get<bool>();
    EXPECT_FALSE(isMetNow);
}

TEST_F(ScopeRequirementExecutionTest, ToBeComplete_ChecksNotSkipped)
{
    auto isMet = lua
                   .script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local req = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New('SeqA'))
        local rt = req:ToBeComplete()
        return rt:IsMet()
    )")
                   .get<bool>();
    EXPECT_TRUE(isMet);    // not skipped by default

    lua.script("Context.orchestrator.sequences['SeqA'].result:Set('skipped')");
    auto isMetNow = lua
                      .script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local req = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New('SeqA'))
        local rt = req:ToBeComplete()
        return rt:IsMet()
    )")
                      .get<bool>();
    EXPECT_FALSE(isMetNow);
}

// Every result against every requirement, on a sequence and on a test. Disabled (and a sequence incomplete
// because of it) counts as passed for the requirements; the queries keep the real result.
TEST_F(ScopeRequirementExecutionTest, EveryResult_EveryRequirement)
{
    struct Row {
        const char* result;
        bool        toPass;
        bool        toFail;
        bool        toBeComplete;
        bool        hasPassed;
    };
    const Row rows[] = {
      {"pass", true, false, true, true},
      {"fail", false, true, true, false},
      {"skipped", false, true, false, false},
      {"disabled", true, false, true, false},
      {"incomplete", true, false, true, false},
    };
    // { Scope:New arguments, where its result lives }
    const std::pair<const char*, const char*> scopes[] = {
      {"'SeqA'", "sequences['SeqA']"},
      {"'SeqA', 'T1'", "sequences['SeqA'].tests['T1']"},
    };
    for (const auto& [scope, target] : scopes) {
        for (const Row& row : rows) {
            SCOPED_TRACE(std::format("{} {}", scope, row.result));
            lua.script(std::format("Context.orchestrator.{}.result:Set('{}')", target, row.result));
            const auto check = [&](const std::string& expression) {
                return lua
                  .script("local ScopeReq = require('lua/core/framework/scope_requirement/execution')\n"
                          "local req = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New(" +
                          std::string(scope) + "))\nreturn " + expression)
                  .get<bool>();
            };
            EXPECT_EQ(check("req:ToPass():IsMet()"), row.toPass);
            EXPECT_EQ(check("req:ToFail():IsMet()"), row.toFail);
            EXPECT_EQ(check("req:ToBeComplete():IsMet()"), row.toBeComplete);
            EXPECT_EQ(check("req:HasPassed()"), row.hasPassed);
            EXPECT_EQ(check("req:HasFailed()"), !row.hasPassed);
        }
    }
}

// The requirement reads the result when checked, not when created.
TEST_F(ScopeRequirementExecutionTest, ReadsResultWhenChecked)
{
    EXPECT_TRUE(lua
                  .script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local rt = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New('SeqA')):ToPass()
        Context.orchestrator.sequences['SeqA'].result:Set('disabled')
        return rt:IsMet()
    )")
                  .get<bool>());
}

TEST_F(ScopeRequirementExecutionTest, OrderMethods_ReturnAlwaysTrue)
{
    // In execution, ordering is already resolved — these always return true
    EXPECT_TRUE(lua
                  .script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local req = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New('SeqA'))
        return req:ToBeFirst():IsMet()
    )")
                  .get<bool>());

    EXPECT_TRUE(lua
                  .script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local req = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New('SeqA'))
        return req:ToBeLast():IsMet()
    )")
                  .get<bool>());
}

TEST_F(ScopeRequirementExecutionTest, HasPassed_ReflectsActualResult)
{
    EXPECT_FALSE(lua
                   .script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local req = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New('SeqA'))
        return req:HasPassed()
    )")
                   .get<bool>());

    lua.script("Context.orchestrator.sequences['SeqA'].result:Set('pass')");
    EXPECT_TRUE(lua
                  .script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local req = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New('SeqA'))
        return req:HasPassed()
    )")
                  .get<bool>());
}

TEST_F(ScopeRequirementExecutionTest, Value_RetrievesExportedValue)
{
    // Set a value for SeqA.T1
    lua.script(R"(
        Context.orchestrator.values['SeqA']['T1']['voltage'] = 3.3
    )");
    auto val = lua
                 .script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local req = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New('SeqA', 'T1'))
        return req:Value('voltage')
    )")
                 .get<double>();
    EXPECT_DOUBLE_EQ(val, 3.3);
}

TEST_F(ScopeRequirementExecutionTest, Test_SetsTestOnScope)
{
    // Should not throw for existing test
    lua.script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local req = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New('SeqA'))
        req:Test('T1')
    )");
    SUCCEED();
}

TEST_F(ScopeRequirementExecutionTest, Test_NonExistentThrows)
{
    sol::protected_function_result result = lua.safe_script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local req = ScopeReq:New(Orchestrator, require('lua/core/framework/scope'):New('SeqA'))
        req:Test('NoSuchTest')
    )",
                                                            sol::script_pass_on_error);
    EXPECT_FALSE(result.valid());
}

TEST_F(ScopeRequirementExecutionTest, Reasons_NameTheScope)
{
    const auto reason = [this](const std::string& scope, const std::string& method) {
        return lua
          .script(
            "local ScopeReq = require('lua/core/framework/scope_requirement/execution')\n"
            "local Scope = require('lua/core/framework/scope')\n"
            "return ScopeReq:New(Orchestrator, Scope:New(" +
            scope + ")):" + method + "().reason")
          .get<std::string>();
    };
    EXPECT_EQ(reason("'SeqA'", "ToPass"), "Sequence \"SeqA\" has not passed");
    EXPECT_EQ(reason("'SeqA', 'T1'", "ToPass"), "Test \"T1\" of sequence \"SeqA\" has not passed");
    EXPECT_EQ(reason("'SeqA'", "ToFail"), "Sequence \"SeqA\" has not failed");
    EXPECT_EQ(reason("'SeqA', 'T1'", "ToBeComplete"), "Test \"T1\" of sequence \"SeqA\" has been skipped");
}

TEST_F(ScopeRequirementExecutionTest, RequiresTestToFail_UnmetReason)
{
    lua.script("Context.orchestrator.sequences['SeqA'].tests['T1'].result:Set('pass')");
    const auto what = lua
                        .script(R"(
        local ScopeReq = require('lua/core/framework/scope_requirement/execution')
        local Scope = require('lua/core/framework/scope')
        local ok, err = pcall(Requires, ScopeReq:New(Orchestrator, Scope:New('SeqA', 'T1')):ToFail())
        assert(not ok, 'requirement was met')
        return err.what
    )")
                        .get<std::string>();
    EXPECT_EQ(what, "UnmetRequirement: Test \"T1\" of sequence \"SeqA\" has not failed");
}
