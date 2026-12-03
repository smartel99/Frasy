/**
 * @file    generation.cpp
 * @brief   End to end: generate.lua -> SaveAsJson() -> Solution::FromGeneration() and LoadDependencies(),
 *          the same path as Orchestrator::runStageGenerate().
 */
#include "orchestrator_test_fixture.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <utils/lua/save_as_json.h>
#include <utils/models/solution.h>

using Frasy::Models::Dependency;
using Frasy::Models::Solution;
using Names = std::vector<std::string>;

class SolutionGenerationTest : public OrchestratorTestFixture {
protected:
    std::filesystem::path m_file;
    std::filesystem::path m_dependenciesFile;

    void SetUp() override
    {
        OrchestratorTestFixture::SetUp();
        // The real one: the base fixture mocks it.
        lua.set_function("SaveAsJson",
                         [](sol::table table, const std::string& file) { Frasy::Lua::SaveAsJson(table, file); });
        // Under the test binary directory, so runs from different build trees don't share it.
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        m_file =
          std::filesystem::current_path() / std::format("models_{}_{}.json", info->test_suite_name(), info->name());
        m_dependenciesFile = m_file;
        m_dependenciesFile.replace_extension(".dependencies.json");
    }

    void TearDown() override
    {
        std::error_code ec;
        std::filesystem::remove(m_file, ec);
        std::filesystem::remove(m_dependenciesFile, ec);
        OrchestratorTestFixture::TearDown();
    }

    Solution generate()
    {
        // As runStageGenerate() does, through generate.lua.
        sol::function run = lua.script_file(getLuaBaseDir() + "/lua/core/helper/generate.lua");
        run(m_file.string(), m_dependenciesFile.string());
        std::ifstream is(m_file);
        Solution      solution = Solution::FromGeneration(is);
        std::ifstream ds(m_dependenciesFile);
        solution.LoadDependencies(ds);
        return solution;
    }

    /// Number of sections in which `sequence` has a subsequence.
    static std::size_t sectionsWith(const Solution& solution, const std::string& sequence)
    {
        std::size_t count = 0;
        for (const auto& section : solution.sections) {
            bool found = false;
            for (const auto& stage : section) {
                for (const auto& [name, tests] : stage) {
                    found = found || name == sequence;
                }
            }
            if (found) { ++count; }
        }
        return count;
    }
};

TEST_F(SolutionGenerationTest, OrderFollowsSequenceRequirements)
{
    lua.script(R"(
        Sequence("C", function()
            Requires(Sequence("B"):ToPass())
            Test("T", function() end)
        end)
        Sequence("B", function()
            Requires(Sequence("A"):ToPass())
            Test("T", function() end)
        end)
        Sequence("A", function()
            Test("T", function() end)
        end)
    )");
    const Solution solution = generate();
    EXPECT_EQ(solution.sequenceOrder, (Names {"A", "B", "C"}));
}

TEST_F(SolutionGenerationTest, OrderFollowsTestRequirements)
{
    lua.script(R"(
        Sequence("Seq", function()
            Test("T3", function()
                Requires(Test("T2"):ToPass())
            end)
            Test("T2", function()
                Requires(Test("T1"):ToPass())
            end)
            Test("T1", function() end)
        end)
    )");
    const Solution solution = generate();
    EXPECT_EQ(solution.sequences.at("Seq").testOrder, (Names {"T1", "T2", "T3"}));
}

TEST_F(SolutionGenerationTest, FirstAndLast)
{
    lua.script(R"(
        Sequence("Middle", function() Test("T", function() end) end)
        Sequence("End", function()
            Requires(Sequence():ToBeLast())
            Test("T", function() end)
        end)
        Sequence("Start", function()
            Requires(Sequence():ToBeFirst())
            Test("T", function() end)
        end)
    )");
    const Solution solution = generate();
    ASSERT_EQ(solution.sequenceOrder.size(), 3u);
    EXPECT_EQ(solution.sequenceOrder.front(), "Start");
    EXPECT_EQ(solution.sequenceOrder.back(), "End");
}

TEST_F(SolutionGenerationTest, SyncSplitKeepsOrderAcrossSections)
{
    // Sync marks SeqA, which is sectioned after the unsynced SeqB; inside SeqA, unsynced T2 runs before T1.
    lua.script(R"(
        Sequence("SeqA", function()
            Test("T1", function() Sync() end)
            Test("T2", function() end)
        end)
        Sequence("SeqB", function()
            Test("T1", function() end)
        end)
    )");
    const Solution solution = generate();
    EXPECT_EQ(solution.sections.size(), 3u);
    EXPECT_EQ(sectionsWith(solution, "SeqA"), 2u);
    EXPECT_EQ(solution.sequenceOrder, (Names {"SeqB", "SeqA"}));
    EXPECT_EQ(solution.sequences.at("SeqA").testOrder, (Names {"T2", "T1"}));
    EXPECT_EQ(solution.sequences.at("SeqB").testOrder, (Names {"T1"}));
}

TEST_F(SolutionGenerationTest, NoValueReadsNoDependencies)
{
    lua.script(R"(Sequence("A", function() Test("T", function() end) end))");
    const Solution solution = generate();
    EXPECT_TRUE(solution.dependencies.empty());
}

TEST_F(SolutionGenerationTest, ValueReadsBecomeDependencies)
{
    lua.script(R"(
        Sequence("Cal", function()
            Test("Ref", function() Expect(5, "ref"):ToBeEqual(5):ExportAs("ref") end)
        end)
        Sequence("Check", function()
            Test("Use", function() Sequence("Cal"):Test("Ref"):Value("ref") end)
        end)
    )");
    const Solution solution = generate();
    EXPECT_EQ(solution.dependencies,
              (std::vector<Dependency> {{"Check", "Use", "Cal", "Ref", Dependency::Kind::value, "ref"}}));
}

TEST_F(SolutionGenerationTest, ToBeEnabledBecomesRunDependency)
{
    lua.script(R"(
        Sequence("Cal", function()
            Test("Ref", function() Requires(Test():ToBeEnabled()) end)
        end)
        Sequence("Check", function()
            Requires(Sequence():ToBeEnabled())
            Test("Use", function() end)
        end)
    )");
    const Solution solution = generate();
    auto           dependencies = solution.dependencies;
    std::ranges::sort(dependencies, {}, &Dependency::fromSequence);
    EXPECT_EQ(dependencies,
              (std::vector<Dependency> {{"Cal", "Ref", "Cal", "Ref", Dependency::Kind::run, ""},
                                        {"Check", "", "Check", "", Dependency::Kind::run, ""}}));
}
