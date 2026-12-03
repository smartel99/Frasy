#include "execution_fixture.h"
#include "orchestrator_test_fixture.h"

#include <gtest/gtest.h>
#include <string>

// =============================================================================
// Enable / Disable: removed, only the operator's selection disables scopes
// =============================================================================

namespace {
/// What @p call raised: the `what` of a Frasy error, or the error itself.
std::string raised(sol::state& lua, const std::string& call)
{
    return lua
      .script("local ok, err = pcall(function() " + call +
              " end)\n"
              "if ok then return '<nothing raised>' end\n"
              "return type(err) == 'table' and tostring(err.what) or tostring(err)")
      .get<std::string>();
}
}    // namespace

TEST_F(OrchestratorTestFixture, EnableDisable_RaiseRemoved)
{
    createTest("Seq", "T1");
    for (const char* call : {"Orchestrator.Enable('Seq')",
                             "Orchestrator.Disable('Seq')",
                             "Orchestrator.Enable('Seq', 'T1')",
                             "Orchestrator.Disable('Seq', 'T1')",
                             "Orchestrator.Disable('NoSuch')",
                             "Orchestrator.Disable()"}) {
        SCOPED_TRACE(call);
        EXPECT_NE(raised(lua, call).find("Orchestrator.Enable / Disable were removed"), std::string::npos);
    }
    // Nothing was disabled.
    EXPECT_TRUE(lua.script("return next(Context.orchestrator.selection) == nil").get<bool>());
}

TEST_F(ExecutionTest, EnableDisable_FailTheRunWithTheReason)
{
    lua.script(R"(Define({ { name = 'S', tests = {
        { name = 'T1', func = function() Orchestrator.Disable('S', 'T2') end },
        { name = 'T2' },
    } } }))");
    EXPECT_FALSE(runSection());
    EXPECT_EQ(result("S", "T1"), "fail");
    // The operator sees why, not a call to a missing function.
    EXPECT_NE(reason("S", "T1").find("Orchestrator.Enable / Disable were removed"), std::string::npos);
    EXPECT_EQ(teamFailCount, 1);
    EXPECT_FALSE(ran("S", "T2"));
    EXPECT_NE(result("S", "T2"), "disabled");
}
