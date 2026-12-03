#include "orchestrator_test_fixture.h"

#include <gtest/gtest.h>
#include <string>
#include <utility>
#include <vector>

// =============================================================================
// Helper: extract sequence names from the solution in order
// The solution structure is: [ section[ stage[ {name, tests} ] ] ]
// =============================================================================

class GenerateTest : public OrchestratorTestFixture
{
protected:
    /// Define sequences/tests via Lua script, then call Generate()
    void generate()
    {
        lua.script("Orchestrator.Generate()");
    }

    /// Get the number of sections in the solution
    int sectionCount()
    {
        return lua.script("return #Context.orchestrator.solution").get<int>();
    }

    /// Get flattened sequence execution order from the solution
    /// Returns a Lua table (array) of sequence names in execution order
    void buildOrderList()
    {
        lua.script(R"(
            __order = {}
            for _, section in ipairs(Context.orchestrator.solution) do
                for _, stage in ipairs(section) do
                    for _, seq in ipairs(stage) do
                        table.insert(__order, seq.name)
                    end
                end
            end
        )");
    }

    /// Get the position (1-indexed) of a sequence in the flattened order
    int positionOf(const std::string& name)
    {
        return lua.script(
            "for i, n in ipairs(__order) do if n == '" + name + "' then return i end end; return -1"
        ).get<int>();
    }

    /// Get total number of sequences in the flattened order
    int orderSize()
    {
        return lua.script("return #__order").get<int>();
    }

    /// Get flattened test execution order for a given sequence
    void buildTestOrderList(const std::string& seqName)
    {
        lua.script(R"(
            __test_order = {}
            for _, section in ipairs(Context.orchestrator.solution) do
                for _, stage in ipairs(section) do
                    for _, seq in ipairs(stage) do
                        if seq.name == ')" + seqName + R"(' then
                            for _, tstage in ipairs(seq.tests) do
                                for _, t in ipairs(tstage) do
                                    table.insert(__test_order, t)
                                end
                            end
                        end
                    end
                end
            end
        )");
    }

    int testPositionOf(const std::string& name)
    {
        return lua.script(
            "for i, n in ipairs(__test_order) do if n == '" + name + "' then return i end end; return -1"
        ).get<int>();
    }

    /// Recorded dependencies as "from -> to kind:name", sorted.
    std::vector<std::string> dependencies()
    {
        return lua
          .script(R"(
            local function Name(scope) return scope.sequence .. (scope.test and ('/' .. scope.test) or '') end
            local out = {}
            for _, d in ipairs(Orchestrator.GetDependencies()) do
                table.insert(out, Name(d.from) .. ' -> ' .. Name(d.to) .. ' ' .. d.kind .. ':' .. tostring(d.name))
            end
            table.sort(out)
            return out
          )")
          .get<std::vector<std::string>>();
    }
};

/// Sequence "A" whose test "Ref" exports "ref" and "gain".
static const char* const s_source = R"(
    Sequence("A", function()
        Test("Ref", function()
            Expect(5, "ref"):ToBeEqual(5):ExportAs("ref")
            Expect(2, "gain"):ToBeEqual(2):ExportAs("gain")
        end)
    end)
)";

// =============================================================================
// Simple case — sequences and tests with no requirements
// =============================================================================

TEST_F(GenerateTest, SimpleSequenceWithTests)
{
    lua.script(R"(
        Sequence("Power", function()
            Test("CheckVoltage", function() end)
            Test("CheckCurrent", function() end)
        end)
    )");
    generate();
    buildOrderList();
    EXPECT_EQ(orderSize(), 1);
    EXPECT_EQ(positionOf("Power"), 1);

    // Verify tests are present in the solution
    buildTestOrderList("Power");
    EXPECT_NE(testPositionOf("CheckVoltage"), -1);
    EXPECT_NE(testPositionOf("CheckCurrent"), -1);
}

TEST_F(GenerateTest, MultipleIndependentSequences)
{
    lua.script(R"(
        Sequence("SeqA", function()
            Test("T1", function() end)
        end)
        Sequence("SeqB", function()
            Test("T1", function() end)
        end)
        Sequence("SeqC", function()
            Test("T1", function() end)
        end)
    )");
    generate();
    buildOrderList();
    EXPECT_EQ(orderSize(), 3);
    // All should be present (order may vary since no dependencies)
    EXPECT_NE(positionOf("SeqA"), -1);
    EXPECT_NE(positionOf("SeqB"), -1);
    EXPECT_NE(positionOf("SeqC"), -1);
}

// =============================================================================
// Sequence ordering via ToPass (dependency)
// =============================================================================

TEST_F(GenerateTest, SequenceOrdering_ToPass)
{
    lua.script(R"(
        Sequence("Init", function()
            Test("Setup", function() end)
        end)
        Sequence("Run", function()
            Requires(Sequence("Init"):ToPass())
            Test("Execute", function() end)
        end)
    )");
    generate();
    buildOrderList();
    EXPECT_EQ(orderSize(), 2);
    EXPECT_LT(positionOf("Init"), positionOf("Run"));
}

TEST_F(GenerateTest, ThreeSequenceChain)
{
    lua.script(R"(
        Sequence("A", function()
            Test("T", function() end)
        end)
        Sequence("B", function()
            Requires(Sequence("A"):ToPass())
            Test("T", function() end)
        end)
        Sequence("C", function()
            Requires(Sequence("B"):ToPass())
            Test("T", function() end)
        end)
    )");
    generate();
    buildOrderList();
    EXPECT_EQ(orderSize(), 3);
    EXPECT_LT(positionOf("A"), positionOf("B"));
    EXPECT_LT(positionOf("B"), positionOf("C"));
}

// =============================================================================
// Test ordering within a sequence
// =============================================================================

TEST_F(GenerateTest, TestOrdering_ToPass)
{
    lua.script(R"(
        Sequence("Seq", function()
            Test("T1", function() end)
            Test("T2", function()
                Requires(Test("T1"):ToPass())
            end)
            Test("T3", function()
                Requires(Test("T2"):ToPass())
            end)
        end)
    )");
    generate();
    buildTestOrderList("Seq");
    EXPECT_LT(testPositionOf("T1"), testPositionOf("T2"));
    EXPECT_LT(testPositionOf("T2"), testPositionOf("T3"));
}

// =============================================================================
// First / Last edge requirements
// =============================================================================

TEST_F(GenerateTest, SequenceFirst)
{
    lua.script(R"(
        Sequence("Middle", function()
            Test("T", function() end)
        end)
        Sequence("First", function()
            Requires(Sequence():ToBeFirst())
            Test("T", function() end)
        end)
        Sequence("Last", function()
            Test("T", function() end)
        end)
    )");
    generate();
    buildOrderList();
    EXPECT_EQ(positionOf("First"), 1);
}

TEST_F(GenerateTest, SequenceLast)
{
    lua.script(R"(
        Sequence("First", function()
            Test("T", function() end)
        end)
        Sequence("Last", function()
            Requires(Sequence():ToBeLast())
            Test("T", function() end)
        end)
        Sequence("Middle", function()
            Test("T", function() end)
        end)
    )");
    generate();
    buildOrderList();
    EXPECT_EQ(positionOf("Last"), orderSize());
}

TEST_F(GenerateTest, TestFirst)
{
    lua.script(R"(
        Sequence("Seq", function()
            Test("Middle", function() end)
            Test("First", function()
                Requires(Test():ToBeFirst())
            end)
            Test("Last", function() end)
        end)
    )");
    generate();
    buildTestOrderList("Seq");
    EXPECT_EQ(testPositionOf("First"), 1);
}

TEST_F(GenerateTest, TestLast)
{
    lua.script(R"(
        Sequence("Seq", function()
            Test("First", function() end)
            Test("Last", function()
                Requires(Test():ToBeLast())
            end)
            Test("Middle", function() end)
        end)
    )");
    generate();
    buildTestOrderList("Seq");
    auto size = lua.script("return #__test_order").get<int>();
    EXPECT_EQ(testPositionOf("Last"), size);
}

// =============================================================================
// Sync requirements — splits solution into sections
// =============================================================================

TEST_F(GenerateTest, SyncSplitsSections)
{
    lua.script(R"(
        Sequence("SeqA", function()
            Test("T1", function()
                Sync()
            end)
        end)
        Sequence("SeqB", function()
            Test("T1", function() end)
        end)
    )");
    generate();
    // The sync should cause the solution to have more than one section
    EXPECT_GT(sectionCount(), 1);
}

// =============================================================================
// Error cases
// =============================================================================

TEST_F(GenerateTest, NoSequencesThrows)
{
    // Don't define any sequences
    sol::protected_function_result result = lua.safe_script(
        "Orchestrator.Generate()", sol::script_pass_on_error);
    EXPECT_FALSE(result.valid());
}

TEST_F(GenerateTest, CircularDependencyThrows)
{
    lua.script(R"(
        Sequence("A", function()
            Requires(Sequence("B"):ToPass())
            Test("T", function() end)
        end)
        Sequence("B", function()
            Requires(Sequence("A"):ToPass())
            Test("T", function() end)
        end)
    )");
    sol::protected_function_result result = lua.safe_script(
        "Orchestrator.Generate()", sol::script_pass_on_error);
    EXPECT_FALSE(result.valid());
}

// =============================================================================
// Forward references — generation retries and succeeds
// =============================================================================

TEST_F(GenerateTest, ForwardReferenceSucceeds)
{
    // B references A, but B is defined first
    // Generate should retry and succeed once A is defined
    lua.script(R"(
        Sequence("B", function()
            Requires(Sequence("A"):ToPass())
            Test("T", function() end)
        end)
        Sequence("A", function()
            Test("T", function() end)
        end)
    )");
    generate(); // Should not throw
    buildOrderList();
    EXPECT_EQ(orderSize(), 2);
    EXPECT_LT(positionOf("A"), positionOf("B"));
}

TEST_F(GenerateTest, ForwardReferenceTestLevel)
{
    // T2 references T1, but T2 is defined first in the function body
    lua.script(R"(
        Sequence("Seq", function()
            Test("T2", function()
                Requires(Test("T1"):ToPass())
            end)
            Test("T1", function() end)
        end)
    )");
    generate();
    buildTestOrderList("Seq");
    EXPECT_LT(testPositionOf("T1"), testPositionOf("T2"));
}

TEST_F(GenerateTest, UnmetCustomRequirement_FailsGeneration)
{
    // Custom requirements are evaluated during generation too.
    lua.script(R"(
        Sequence("Seq", function()
            Test("T1", function()
                Requires(RequirementSpecifier(function() return false end, "never met"))
            end)
        end)
    )");
    auto result = lua.safe_script("Orchestrator.Generate()", sol::script_pass_on_error);
    EXPECT_FALSE(result.valid());
}

TEST_F(GenerateTest, CustomRequirementGuardedByStage_Generates)
{
    lua.script(R"(
        Sequence("Seq", function()
            Test("T1", function()
                Requires(RequirementSpecifier(function() return Context.info.stage ~= Stage.execution end))
            end)
        end)
    )");
    generate();
    buildTestOrderList("Seq");
    EXPECT_NE(testPositionOf("T1"), -1);
}

// =============================================================================
// Dependencies — Value() reads recorded at generation
// =============================================================================

using Edges = std::vector<std::string>;

TEST_F(GenerateTest, Dependencies_NoReads_Empty)
{
    lua.script(s_source);
    generate();
    EXPECT_TRUE(dependencies().empty());
}

TEST_F(GenerateTest, Dependencies_TestReadsTest)
{
    lua.script(s_source);
    lua.script(R"(
        Sequence("B", function()
            Test("Use", function() Sequence("A"):Test("Ref"):Value("ref") end)
        end)
    )");
    generate();
    EXPECT_EQ(dependencies(), Edges{"B/Use -> A/Ref value:ref"});
}

// A sequence body that raises aborts generation, so a real read there depends on the order sequences generate in.
TEST_F(GenerateTest, Dependencies_FromSequenceScope)
{
    lua.script(s_source);
    lua.script(R"(
        local Scope = require('lua/core/framework/scope')
        Sequence("B", function()
            Orchestrator.AddDependency(Orchestrator.GetScope(), Scope:New('A', 'Ref'), 'value', 'ref')
            Test("T", function() end)
        end)
    )");
    generate();
    EXPECT_EQ(dependencies(), Edges{"B -> A/Ref value:ref"});
}

TEST_F(GenerateTest, Dependencies_SameSequence)
{
    lua.script(R"(
        Sequence("A", function()
            Test("Ref", function() Expect(5, "ref"):ToBeEqual(5):ExportAs("ref") end)
            Test("Use", function() Test("Ref"):Value("ref") end)
        end)
    )");
    generate();
    EXPECT_EQ(dependencies(), Edges{"A/Use -> A/Ref value:ref"});
}

TEST_F(GenerateTest, Dependencies_RepeatedRead_Once)
{
    lua.script(s_source);
    lua.script(R"(
        calls = 0
        Sequence("B", function()
            Test("Use", function()
                Sequence("A"):Test("Ref"):Value("ref")
                Sequence("A"):Test("Ref"):Value("ref")
                calls = calls + 1
                -- Generation retries a failed test: the read happens again.
                if calls == 1 then error("retry") end
            end)
            -- Progress for the retry, whichever sequence generates first.
            Test("Other", function() end)
        end)
    )");
    generate();
    EXPECT_GE(lua["calls"].get<int>(), 2);
    EXPECT_EQ(dependencies(), Edges{"B/Use -> A/Ref value:ref"});
}

TEST_F(GenerateTest, Dependencies_EachNameRecorded)
{
    lua.script(s_source);
    lua.script(R"(
        Sequence("B", function()
            Test("Use", function()
                Sequence("A"):Test("Ref"):Value("ref")
                Sequence("A"):Test("Ref"):Value("gain")
            end)
            Test("Other", function() Sequence("A"):Test("Ref"):Value("ref") end)
        end)
    )");
    generate();
    EXPECT_EQ(dependencies(),
              (Edges{"B/Other -> A/Ref value:ref", "B/Use -> A/Ref value:gain", "B/Use -> A/Ref value:ref"}));
}

TEST_F(GenerateTest, Dependencies_FailedReadNotRecorded)
{
    lua.script(s_source);
    lua.script(R"(
        Sequence("B", function()
            Test("Use", function() pcall(function() return Sequence("A"):Test("Ref"):Value("missing") end) end)
        end)
    )");
    generate();
    EXPECT_TRUE(dependencies().empty());
}

TEST_F(GenerateTest, Dependencies_OutsideScopeNotRecorded)
{
    lua.script(R"(
        local Scope = require('lua/core/framework/scope')
        Orchestrator.AddDependency(nil, Scope:New('A', 'Ref'), 'value', 'ref')
    )");
    EXPECT_TRUE(dependencies().empty());
}

TEST_F(GenerateTest, Dependencies_ResetByGenerate)
{
    lua.script(s_source);
    lua.script(R"(
        local Scope = require('lua/core/framework/scope')
        Orchestrator.AddDependency(Scope:New('Old'), Scope:New('A', 'Ref'), 'value', 'ref')
    )");
    ASSERT_EQ(dependencies().size(), 1u);
    generate();
    EXPECT_TRUE(dependencies().empty());
}

// ExportAs() takes strings only; Orchestrator.SetValue() takes any key.
TEST_F(GenerateTest, Dependencies_NumericNameKeptAsString)
{
    lua.script(R"(
        Sequence("A", function()
            Test("Ref", function() Orchestrator.SetValue(Orchestrator.GetScope(), 1, 5) end)
        end)
        Sequence("B", function()
            Test("Use", function() Sequence("A"):Test("Ref"):Value(1) end)
        end)
    )");
    generate();
    EXPECT_EQ(dependencies(), Edges{"B/Use -> A/Ref value:1"});
    EXPECT_TRUE(lua.script("return type(Orchestrator.GetDependencies()[1].name) == 'string'").get<bool>());
}

TEST_F(GenerateTest, Dependencies_OwnValueNotRecorded)
{
    lua.script(R"(
        Sequence("A", function()
            Test("Ref", function()
                Expect(5, "ref"):ToBeEqual(5):ExportAs("ref")
                Test("Ref"):Value("ref")
            end)
        end)
    )");
    generate();
    EXPECT_TRUE(dependencies().empty());
}

// ScopeRequirement:Test() changes its scope: the edge keeps the one that was read.
TEST_F(GenerateTest, Dependencies_TargetCopied)
{
    lua.script(s_source);
    lua.script(R"(
        Sequence("B", function()
            Test("Use", function()
                local requirement = Sequence("A"):Test("Ref")
                requirement:Value("ref")
                requirement:Test("Other")
            end)
        end)
    )");
    generate();
    EXPECT_EQ(dependencies(), Edges{"B/Use -> A/Ref value:ref"});
}

// =============================================================================
// Dependencies — ToBeEnabled() on the current scope, recorded as a "run" edge to itself, without ordering
// =============================================================================

TEST_F(GenerateTest, Dependencies_RunSelfEdges)
{
    lua.script(R"(
        Sequence("A", function()
            Requires(Sequence():ToBeEnabled())
            Test("T", function() Requires(Test():ToBeEnabled()) end)
            Test("Named", function() Requires(Test("Named"):ToBeEnabled()) end)
        end)
        Sequence("B", function()
            Requires(Sequence("B"):ToBeEnabled())
            Test("T", function() end)
        end)
    )");
    generate();
    EXPECT_EQ(dependencies(), (Edges{"A -> A run:nil", "A/Named -> A/Named run:nil", "A/T -> A/T run:nil",
                                     "B -> B run:nil"}));
    EXPECT_EQ(lua.script("return #Context.orchestrator.order_requirements").get<int>(), 0);
}

TEST_F(GenerateTest, Dependencies_RunAndValueKeptApart)
{
    lua.script(s_source);
    lua.script(R"(
        Sequence("B", function()
            Test("Use", function()
                Requires(Test():ToBeEnabled())
                Requires(Test():ToBeEnabled())
                Sequence("A"):Test("Ref"):Value("ref")
            end)
        end)
    )");
    generate();
    EXPECT_EQ(dependencies(), (Edges{"B/Use -> A/Ref value:ref", "B/Use -> B/Use run:nil"}));
}

TEST_F(GenerateTest, ToBeEnabled_OtherScopeFailsGeneration)
{
    const std::pair<const char*, const char*> cases[] = {
      {R"(Test("Use", function() Requires(Sequence("A"):Test("Ref"):ToBeEnabled()) end))",
       R"(but test "Use" of sequence "B" asks it of test "Ref" of sequence "A".)"},
      {R"(Test("Use", function() Requires(Sequence():ToBeEnabled()) end))",
       R"(but test "Use" of sequence "B" asks it of sequence "B".)"},
      {R"(Requires(Sequence("A"):ToBeEnabled()) Test("Use", function() end))",
       R"(but sequence "B" asks it of sequence "A".)"},
    };
    for (const auto& [body, expected] : cases) {
        SCOPED_TRACE(body);
        resetOrchestrator();
        lua.script(s_source);
        lua.script(std::string("Sequence('B', function() ") + body + " end)");
        auto result = lua.safe_script("Orchestrator.Generate()", sol::script_pass_on_error);
        ASSERT_FALSE(result.valid());
        const std::string what = lua.script(R"(
            local ok, err = pcall(Orchestrator.Generate)
            return type(err) == 'table' and tostring(err.what) or tostring(err)
        )").get<std::string>();
        EXPECT_NE(what.find("ToBeEnabled() only applies to the current scope, "), std::string::npos) << what;
        EXPECT_NE(what.find(expected), std::string::npos) << what;
    }
}
