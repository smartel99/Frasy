/**
 * @file    test.cpp
 * @brief   Integration tests of the C++ Orchestrator's solution handling: background generation, load
 *          serialization, enable flags across reloads, revisions and thread-safe copies.
 *
 * Products are written to disk under the test working directory. Marker files make generation slow or broken
 * on demand, after the product is loaded.
 *
 * Debug only: other configurations verify the hash of `lua/user`, which the test directory doesn't have.
 */
#include <Brigerad/Core/Log.h>
#include <gtest/gtest.h>
#include <utils/lua/orchestrator/generate_on_load.h>
#include <utils/lua/orchestrator/orchestrator.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using Frasy::Lua::Orchestrator;
using Frasy::Models::ExecutionState;
using Frasy::Models::Solution;
using Frasy::Report::Result;
using Names = std::vector<std::string>;
using namespace std::chrono_literals;

namespace {
constexpr std::size_t s_uutCount = 2;

// Product A: two sequences, ordered by requirements.
constexpr auto s_productA = R"(
Sequence("Validation", function()
    Requires(Sequence("Basic"):ToPass())
    Test("V1", function() end)
end)
Sequence("Basic", function()
    Test("T2", function() Requires(Test("T1"):ToPass()) end)
    Test("T1", function() end)
end)
)";

// Product B: different sequences.
constexpr auto s_productB = R"(
Sequence("Other", function()
    Test("O1", function() end)
end)
)";

// Runs: one passing sequence, one with a failing test.
constexpr auto s_productRun = R"(
Sequence("Good", function()
    Test("G1", function() Expect(1, "One"):ToBeEqual(1) end)
    Test("G2", function()
        Requires(Test("G1"):ToPass())
        Expect(true, "Truth"):ToBeTrue()
    end)
end)
Sequence("Bad", function()
    Requires(Sequence("Good"):ToPass())
    Test("B1", function() Expect(false, "Falsehood"):ToBeTrue() end)
    Test("B2", function() Expect(2, "Two"):ToBeEqual(2) end)
end)
)";

// Runs: X2 aborts the UUT (stopAll) when the "abort_now" marker exists. X2 and its sequence still end, failed.
constexpr auto s_productAbort = R"(
Sequence("Abort", function()
    Test("X1", function() end)
    Test("X2", function()
        Requires(Test("X1"):ToPass())
        if exists("abort_now") then Expect(false, "Abort", { policy = ErrorPolicy.stopAll }):ToBeTrue() end
    end)
    Test("X3", function() Requires(Test("X2"):ToPass()) end)
end)
)";

// Runs: during execution, L2 waits for the "release" marker, after writing "started_<uut>".
constexpr auto s_productLive = R"(
Sequence("Live", function()
    Test("L1", function() end)
    Test("L2", function()
        Requires(Test("L1"):ToPass())
        -- Test bodies also run during generation (to collect requirements): wait only when executing.
        if Context.info.stage ~= Stage.execution then return end
        mark("started_" .. Context.info.uut)
        while not exists("release") do SleepFor(5) end
    end)
end)
)";

// Runs: Sync splits "Split" across sections (S2 first, then S1). During execution, S1 waits for "release".
constexpr auto s_productSplit = R"(
Sequence("Split", function()
    Test("S1", function()
        Sync()
        if Context.info.stage ~= Stage.execution then return end
        mark("started_" .. Context.info.uut)
        while not exists("release") do SleepFor(5) end
    end)
    Test("S2", function() end)
end)
Sequence("Other", function()
    Test("O1", function() end)
end)
)";

// Runs: "Split" is split by Sync(). Its first-section test aborts UUT 1, which stops every UUT before the second
// section: on UUT 2, "Split" is left running.
constexpr auto s_productSplitAbort = R"(
Sequence("Split", function()
    Test("S1", function() Sync() end)
    Test("S2", function()
        if Context.info.uut == 1 then Expect(false, "Abort", { policy = ErrorPolicy.stopAll }):ToBeTrue() end
    end)
end)
)";

// Runs: R1 still calls the removed Orchestrator.Disable when executing. R2 leaves a marker when it runs.
constexpr auto s_productRemoved = R"(
Sequence("Re", function()
    Test("R1", function()
        if Context.info.stage == Stage.execution then Orchestrator.Disable("Re", "R2") end
    end)
    Test("R2", function()
        Requires(Test("R1"):ToBeBefore())
        if Context.info.stage == Stage.execution then mark("ran_r2") end
    end)
end)
)";

// Runs: gated by the C++ enable flags. D1 and M2 fail, and leave a marker when they run.
constexpr auto s_productFlags = R"(
Sequence("Keep", function()
    Test("K1", function() end)
end)
Sequence("Drop", function()
    Test("D1", function()
        if Context.info.stage ~= Stage.execution then return end
        mark("ran_d1")
        Expect(false, "Falsehood"):ToBeTrue()
    end)
end)
Sequence("Mix", function()
    Test("M1", function() end)
    Test("M2", function()
        if Context.info.stage ~= Stage.execution then return end
        mark("ran_m2")
        Expect(false, "Falsehood"):ToBeTrue()
    end)
end)
)";

// Runs: skipped and disabled scopes. The test disables "Off" and "Partial"'s P2 from C++.
constexpr auto s_productSkips = R"(
Sequence("Setup", function()
    Requires(Sequence():ToBeFirst())
    Test("S1", function() end)
end)
Sequence("Gate", function()
    Test("G1", function() Expect(false, "Falsehood"):ToBeTrue() end)
end)
Sequence("Gated", function()
    Requires(Sequence("Gate"):ToPass())
    Test("D1", function() end)
end)
Sequence("Inner", function()
    Test("T1", function() Expect(false, "Falsehood"):ToBeTrue() end)
    Test("T2", function() Requires(Test("T1"):ToPass()) end)
end)
Sequence("Off", function()
    Test("O1", function() end)
end)
Sequence("Partial", function()
    Test("P1", function() end)
    Test("P2", function() end)
end)
)";

// Runs: the sequence body raises a string error when executing, so its tests never run.
constexpr auto s_productCrash = R"(
Sequence("Crash", function()
    if Context.info.stage == Stage.execution then error("Crash on purpose") end
    Test("K1", function() end)
end)
)";

// Folder names: also the run titles, so they must not match a marker name.
// Values: "Check" reads a value "Cal" exports.
constexpr auto s_productValues = R"(
Sequence("Cal", function()
    Test("Ref", function() Expect(5, "ref"):ToBeEqual(5):ExportAs("ref") end)
end)
Sequence("Check", function()
    Test("Use", function() Expect(Sequence("Cal"):Test("Ref"):Value("ref"), "same"):ToBeEqual(5) end)
end)
)";

// Cascade: "Check" requires "Cal" to pass and reads its "Ref" value.
constexpr auto s_productCascade = R"(
Sequence("Cal", function()
    Test("Ref", function() Expect(5, "ref"):ToBeEqual(5):ExportAs("ref") end)
    Test("Gain", function() end)
end)
Sequence("Check", function()
    Requires(Sequence("Cal"):ToPass())
    Test("Use", function() Expect(Sequence("Cal"):Test("Ref"):Value("ref"), "same"):ToBeEqual(5) end)
    Test("Other", function() end)
end)
Sequence("After", function()
    Test("Last", function() end)
end)
)";

// Undetected: "Late" reads "Src"'s value only after generation, which therefore records no dependency.
constexpr auto s_productUndetected = R"(
Sequence("Src", function()
    Test("Ref", function() Expect(5, "ref"):ToBeEqual(5):ExportAs("ref") end)
end)
Sequence("Use", function()
    Test("Late", function()
        if Context.info.stage ~= Stage.generation then Sequence("Src"):Test("Ref"):Value("ref") end
    end)
end)
)";

// Mandatory: Base/Core, and Check/Use, which reads Base/Src's value; Base/Ref too with the "strict" marker.
constexpr auto s_productRequired = R"(
Sequence("Base", function()
    Test("Core", function() Requires(Test():ToBeEnabled()) end)
    Test("Ref", function() if exists("strict") then Requires(Test():ToBeEnabled()) end end)
    Test("Src", function() Expect(5, "src"):ToBeEqual(5):ExportAs("src") end)
    Test("Extra", function() end)
end)
Sequence("Check", function()
    Requires(Sequence("Base"):ToPass())
    Test("Use", function()
        Requires(Test():ToBeEnabled())
        Expect(Sequence("Base"):Test("Src"):Value("src"), "same"):ToBeEqual(5)
    end)
    Test("Other", function() end)
end)
)";

const std::vector<std::pair<std::string, const char*>> s_products = {
  {"a", s_productA},
  {"b", s_productB},
  {"run", s_productRun},
  {"abort", s_productAbort},
  {"live", s_productLive},
  {"split", s_productSplit},
  {"crash", s_productCrash},
  {"skips", s_productSkips},
  {"flags", s_productFlags},
  {"split_abort", s_productSplitAbort},
  {"removed", s_productRemoved},
  {"values", s_productValues},
  {"cascade", s_productCascade},
  {"undetected", s_productUndetected},
  {"required", s_productRequired},
};
}    // namespace

class OrchestratorSolutionTest : public ::testing::Test {
protected:
    struct Event {
        std::string type;
        std::size_t uut;
        std::string name;
        std::string parent;
        Result      result;
    };

    std::filesystem::path    m_root;
    std::vector<std::string> m_serials = {"S1", "S1", "S2"};    // Index 0 is a copy of UUT 1, as in the apps.
    // Progress callback storage, declared before m_orchestrator so it outlives a run (its destructor waits).
    std::mutex         m_eventsMutex;
    std::vector<Event> m_events;
    Orchestrator       m_orchestrator;

    static void SetUpTestSuite()
    {
        // Once per process: a second Init() makes the rotating file sink rename its own open file.
        static std::once_flag once;
        std::call_once(once, [] { Brigerad::Log::Init(true, true); });
    }

    void SetUp() override
    {
#ifndef BR_DEBUG
        GTEST_SKIP() << "Debug only: loadUserFiles() verifies the lua/user hash in other configurations.";
#endif
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        // Relative and dot-free: products are loaded with Lua's require().
        m_root = std::filesystem::path("orchestrator_solution_products") / info->name();
        std::filesystem::remove_all(m_root);
        for (const auto& [name, tests] : s_products) {
            writeProduct(name, tests);
        }
    }

    void TearDown() override
    {
        if (m_root.empty()) { return; }    // Skipped.
        // Let a pending run or generation finish before the files go away.
        setMarker("release");
        waitRun();
        waitGeneration();
        std::error_code ec;
        std::filesystem::remove_all(m_root, ec);
        // Run outputs: logs/last and logs/<title>, the title being the product's folder name.
        // Not logs/ itself, which holds the logger's open file.
        std::filesystem::remove_all("logs/last", ec);
        for (const auto& [name, tests] : s_products) {
            std::filesystem::remove_all("logs/" + name, ec);
        }
    }

    void writeProduct(const std::string& name, const std::string& tests) const
    {
        const auto dir = m_root / name;
        std::filesystem::create_directories(dir / "tests");
        std::ofstream(dir / "environment.lua")
          << std::format("Environment.Make(function() Environment.Uut.Count({}) end)\n", s_uutCount);
        // Markers are checked when the tests are loaded: "broken" by every Lua state, "slow" by generation only.
        // `root`, `exists` and `mark` are visible to the product's tests (same chunk).
        std::ofstream(dir / "tests" / "tests.lua") << std::format(R"(
local root = "{0}"
local function exists(name)
    local f = io.open(root .. "/" .. name, "r")
    if f then f:close() return true end
    return false
end
local function mark(name) io.open(root .. "/" .. name, "w"):close() end
-- Generation only: loadUserFiles() loads as UUT 0, generation as UUT 1.
if exists("slow") and Context.info.uut ~= 0 and Context.info.stage == Stage.generation then
    mark("started")
    local start = os.clock()
    while os.clock() - start < 0.5 do end
end
if exists("broken") then error("Broken on purpose") end
{1})",
                                                                  m_root.generic_string(),
                                                                  tests);
    }

    void setMarker(const std::string& name) const { std::ofstream(m_root / name) << ""; }

    [[nodiscard]] std::string env(const std::string& name) const
    { return (m_root / name / "environment").generic_string(); }
    [[nodiscard]] std::string tests(const std::string& name) const
    { return (m_root / name / "tests").generic_string(); }

    bool load(const std::string& name) { return m_orchestrator.loadUserFiles(env(name), tests(name)); }

    /// Wait for a marker written by Lua. "started": a slow generation reached its busy loop, so it holds its lock.
    [[nodiscard]] bool waitStarted(const std::string& marker = "started") const
    {
        const auto deadline = std::chrono::steady_clock::now() + 30s;
        while (!std::filesystem::exists(m_root / marker)) {
            if (std::chrono::steady_clock::now() > deadline) { return false; }
            std::this_thread::sleep_for(1ms);
        }
        return true;
    }

    bool waitRun()
    {
        const auto deadline = std::chrono::steady_clock::now() + 60s;
        while (m_orchestrator.isRunning()) {
            if (std::chrono::steady_clock::now() > deadline) { return false; }
            std::this_thread::sleep_for(5ms);
        }
        return true;
    }

    /// Run the loaded product on every UUT, without verification by default. Doesn't wait.
    void run(bool verify = false) { m_orchestrator.runSolution("operator", m_serials, false, !verify); }

    [[nodiscard]] bool runAndWait(bool verify = false)
    {
        run(verify);
        return waitRun();
    }

    /// State of a sequence (`test` empty) or test for a UUT.
    [[nodiscard]] static ExecutionState stateOf(const Solution&    solution,
                                                std::size_t        uut,
                                                const std::string& sequence,
                                                const std::string& test = "")
    {
        const auto& sq = solution.sequences.at(sequence);
        return test.empty() ? sq.state.at(uut) : sq.tests.at(test).state.at(uut);
    }

    /// Record the progress callback's events in m_events. Captures fixture members only: they outlive a run.
    void recordEvents()
    {
        m_orchestrator.setProgressCallback([this](const std::string& type,
                                                  std::size_t        uut,
                                                  const std::string& name,
                                                  const std::string& parentA,
                                                  const std::string&,
                                                  Result result) {
            std::lock_guard lock(m_eventsMutex);
            m_events.push_back({type, uut, name, parentA, result});
        });
    }

    /// Result of the `sequence_end` of @p sequence on @p uut, if any. A sequence ends once per run: more is a failure.
    [[nodiscard]] std::optional<Result> sequenceEnd(std::size_t uut, const std::string& sequence)
    {
        std::lock_guard       lock(m_eventsMutex);
        std::optional<Result> end;
        for (const auto& e : m_events) {
            if (e.type != "sequence_end" || e.uut != uut || e.name != sequence) { continue; }
            if (end) { ADD_FAILURE() << sequence << " ended more than once on UUT " << uut; }
            end = e.result;
        }
        return end;
    }

    bool waitGeneration()
    {
        const auto deadline = std::chrono::steady_clock::now() + 30s;
        while (m_orchestrator.isGenerating()) {
            if (std::chrono::steady_clock::now() > deadline) { return false; }
            std::this_thread::sleep_for(5ms);
        }
        return true;
    }

    void generateAndWait()
    {
        ASSERT_TRUE(m_orchestrator.generate());
        ASSERT_TRUE(waitGeneration());
    }
};

// =============================================================================
// Generation
// =============================================================================

TEST_F(OrchestratorSolutionTest, GenerateFillsOrderedSolution)
{
    ASSERT_TRUE(load("a"));
    EXPECT_TRUE(m_orchestrator.getSolution().sequences.empty());

    generateAndWait();
    const Solution solution = m_orchestrator.getSolution();
    EXPECT_EQ(solution.sequenceOrder, (Names {"Basic", "Validation"}));
    EXPECT_EQ(solution.sequences.at("Basic").testOrder, (Names {"T1", "T2"}));
    for (const auto& [sName, sequence] : solution.sequences) {
        EXPECT_TRUE(sequence.enabled) << sName;
        EXPECT_EQ(sequence.state.size(), s_uutCount + 1) << sName;
        for (const auto& [tName, test] : sequence.tests) {
            EXPECT_EQ(test.state.size(), s_uutCount + 1) << tName;
        }
    }
}

TEST_F(OrchestratorSolutionTest, GenerateLoadsDependencies)
{
    using Frasy::Models::Dependency;
    ASSERT_TRUE(load("values"));
    generateAndWait();
    EXPECT_EQ(m_orchestrator.getSolution().dependencies,
              (std::vector<Dependency> {{"Check", "Use", "Cal", "Ref", Dependency::Kind::value, "ref"}}));

    // Another product without reads: none left over.
    ASSERT_TRUE(load("a"));
    generateAndWait();
    EXPECT_TRUE(m_orchestrator.getSolution().dependencies.empty());
}

TEST_F(OrchestratorSolutionTest, GenerationIsNotARun)
{
    ASSERT_TRUE(load("a"));
    setMarker("slow");
    ASSERT_TRUE(m_orchestrator.generate());
    EXPECT_TRUE(m_orchestrator.isGenerating());
    EXPECT_FALSE(m_orchestrator.isRunning());
    ASSERT_TRUE(waitGeneration());
}

TEST_F(OrchestratorSolutionTest, GenerateRefusedWhileGenerating)
{
    ASSERT_TRUE(load("a"));
    setMarker("slow");
    ASSERT_TRUE(m_orchestrator.generate());
    EXPECT_FALSE(m_orchestrator.generate());
    ASSERT_TRUE(waitGeneration());
    EXPECT_TRUE(m_orchestrator.generate());
}

TEST_F(OrchestratorSolutionTest, FailedGenerationKeepsSolution)
{
    ASSERT_TRUE(load("a"));
    generateAndWait();
    m_orchestrator.setSequenceEnable("Basic", false);
    const auto revision = m_orchestrator.getSolutionRevision();

    setMarker("broken");
    generateAndWait();
    EXPECT_EQ(m_orchestrator.getSolutionRevision(), revision);
    const Solution solution = m_orchestrator.getSolution();
    EXPECT_EQ(solution.sequenceOrder, (Names {"Basic", "Validation"}));
    EXPECT_FALSE(solution.sequences.at("Basic").enabled);
}

// =============================================================================
// Load id and revision
// =============================================================================

TEST_F(OrchestratorSolutionTest, LoadIdBumpedOnSuccessfulLoadOnly)
{
    EXPECT_EQ(m_orchestrator.getLoadId(), 0u);
    ASSERT_TRUE(load("a"));
    EXPECT_EQ(m_orchestrator.getLoadId(), 1u);
    ASSERT_TRUE(load("a"));
    EXPECT_EQ(m_orchestrator.getLoadId(), 2u);

    setMarker("broken");
    EXPECT_FALSE(load("a"));
    EXPECT_EQ(m_orchestrator.getLoadId(), 2u);
}

TEST_F(OrchestratorSolutionTest, RevisionBumpedOnEveryChange)
{
    ASSERT_TRUE(load("a"));
    auto revision = m_orchestrator.getSolutionRevision();

    generateAndWait();
    EXPECT_GT(m_orchestrator.getSolutionRevision(), revision);
    revision = m_orchestrator.getSolutionRevision();

    m_orchestrator.setSequenceEnable("Basic", false);
    EXPECT_GT(m_orchestrator.getSolutionRevision(), revision);
    revision = m_orchestrator.getSolutionRevision();

    m_orchestrator.setTestEnable("Basic", "T1", false);
    EXPECT_GT(m_orchestrator.getSolutionRevision(), revision);
    revision = m_orchestrator.getSolutionRevision();

    ASSERT_TRUE(load("b"));    // Product switch clears the solution.
    EXPECT_GT(m_orchestrator.getSolutionRevision(), revision);
}

TEST_F(OrchestratorSolutionTest, UnknownEnableTargetIgnored)
{
    ASSERT_TRUE(load("a"));
    // Nothing generated yet: everything is unknown.
    EXPECT_FALSE(m_orchestrator.setSequenceEnable("Basic", false));
    generateAndWait();

    const auto revision = m_orchestrator.getSolutionRevision();
    EXPECT_FALSE(m_orchestrator.setSequenceEnable("Nope", false));
    EXPECT_FALSE(m_orchestrator.setTestEnable("Basic", "Nope", false));
    EXPECT_FALSE(m_orchestrator.setTestEnable("Nope", "T1", false));
    EXPECT_EQ(m_orchestrator.getSolutionRevision(), revision);
    EXPECT_TRUE(m_orchestrator.getSolution().sequences.at("Basic").enabled);

    EXPECT_TRUE(m_orchestrator.setTestEnable("Basic", "T1", false));
    EXPECT_FALSE(m_orchestrator.getSolution().sequences.at("Basic").tests.at("T1").enabled);
}

// =============================================================================
// Enable flags across loads
// =============================================================================

TEST_F(OrchestratorSolutionTest, SameProductReloadKeepsFlags)
{
    ASSERT_TRUE(load("a"));
    generateAndWait();
    m_orchestrator.setSequenceEnable("Validation", false);
    m_orchestrator.setTestEnable("Basic", "T2", false);

    ASSERT_TRUE(load("a"));
    // Kept even before regenerating.
    EXPECT_FALSE(m_orchestrator.getSolution().sequences.at("Validation").enabled);
    generateAndWait();

    const Solution solution = m_orchestrator.getSolution();
    EXPECT_FALSE(solution.sequences.at("Validation").enabled);
    EXPECT_FALSE(solution.sequences.at("Basic").tests.at("T2").enabled);
    EXPECT_TRUE(solution.sequences.at("Basic").tests.at("T1").enabled);
}

TEST_F(OrchestratorSolutionTest, ProductSwitchClearsFlags)
{
    ASSERT_TRUE(load("a"));
    generateAndWait();
    m_orchestrator.setSequenceEnable("Basic", false);

    ASSERT_TRUE(load("b"));
    EXPECT_TRUE(m_orchestrator.getSolution().sequences.empty());
    generateAndWait();
    EXPECT_EQ(m_orchestrator.getSolution().sequenceOrder, (Names {"Other"}));

    // Back to A: nothing carried over.
    ASSERT_TRUE(load("a"));
    generateAndWait();
    EXPECT_TRUE(m_orchestrator.getSolution().sequences.at("Basic").enabled);
}

// =============================================================================
// Concurrency
// =============================================================================

TEST_F(OrchestratorSolutionTest, CallbackSetterWaitsForGeneration)
{
    ASSERT_TRUE(load("a"));
    const auto revision = m_orchestrator.getSolutionRevision();
    setMarker("slow");
    ASSERT_TRUE(m_orchestrator.generate());
    ASSERT_TRUE(waitStarted());

    // The generation may be calling the callback being replaced: the setter must wait for it.
    m_orchestrator.setLoadUserValues([](sol::state_view lua) { return lua.create_table(); });
    EXPECT_EQ(m_orchestrator.getSolutionRevision(), revision + 1);
}

TEST_F(OrchestratorSolutionTest, LoadWaitsForGeneration)
{
    ASSERT_TRUE(load("a"));
    const auto revision = m_orchestrator.getSolutionRevision();
    setMarker("slow");
    ASSERT_TRUE(m_orchestrator.generate());
    ASSERT_TRUE(waitStarted());

    // Same product: no clear, so the only bump comes from the generation, which must be done by now.
    ASSERT_TRUE(load("a"));
    EXPECT_EQ(m_orchestrator.getSolutionRevision(), revision + 1);
    EXPECT_EQ(m_orchestrator.getSolution().sequenceOrder, (Names {"Basic", "Validation"}));
}

TEST_F(OrchestratorSolutionTest, CopiesAreNeverHalfBuilt)
{
    std::atomic<bool> stop       = false;
    std::atomic<int>  copies     = 0;
    std::atomic<int>  violations = 0;
    std::thread       reader([&] {
        while (!stop) {
            const Solution solution = m_orchestrator.getSolution();
            ++copies;
            bool ok = solution.sequenceOrder.size() == solution.sequences.size();
            for (const auto& name : solution.sequenceOrder) {
                const auto it = solution.sequences.find(name);
                if (it == solution.sequences.end()) {
                    ok = false;
                    continue;
                }
                ok = ok && it->second.state.size() == s_uutCount + 1;
                ok = ok && it->second.testOrder.size() == it->second.tests.size();
                for (const auto& [tName, test] : it->second.tests) {
                    ok = ok && test.state.size() == s_uutCount + 1;
                }
            }
            if (!ok) { ++violations; }
        }
    });

    // No ASSERT in the test body here: the reader must always be stopped and joined.
    for (const auto* product : {"a", "b", "a", "a", "b"}) {
        EXPECT_TRUE(load(product));
        generateAndWait();
    }
    stop = true;
    reader.join();

    EXPECT_GT(copies.load(), 0);
    EXPECT_EQ(violations.load(), 0);
}

// =============================================================================
// GenerateOnLoad
// =============================================================================

TEST_F(OrchestratorSolutionTest, GenerateOnLoadOncePerLoad)
{
    Frasy::Lua::GenerateOnLoad generateOnLoad;
    EXPECT_FALSE(generateOnLoad.update(m_orchestrator));    // Nothing loaded.

    ASSERT_TRUE(load("a"));
    EXPECT_TRUE(generateOnLoad.update(m_orchestrator));
    ASSERT_TRUE(waitGeneration());
    EXPECT_EQ(m_orchestrator.getSolution().sequenceOrder, (Names {"Basic", "Validation"}));
    EXPECT_FALSE(generateOnLoad.update(m_orchestrator));    // Already handled.

    ASSERT_TRUE(load("b"));
    EXPECT_TRUE(generateOnLoad.update(m_orchestrator));
    ASSERT_TRUE(waitGeneration());
    EXPECT_EQ(m_orchestrator.getSolution().sequenceOrder, (Names {"Other"}));
}

TEST_F(OrchestratorSolutionTest, GenerateOnLoadRetriesWhenBusy)
{
    Frasy::Lua::GenerateOnLoad generateOnLoad;
    ASSERT_TRUE(load("a"));
    // Busy with another generation, which fails: the load is still not generated afterwards.
    setMarker("slow");
    setMarker("broken");
    ASSERT_TRUE(m_orchestrator.generate());

    EXPECT_FALSE(generateOnLoad.update(m_orchestrator));
    ASSERT_TRUE(waitGeneration());
    std::filesystem::remove(m_root / "slow");
    std::filesystem::remove(m_root / "broken");

    // The load wasn't consumed while busy.
    EXPECT_TRUE(generateOnLoad.update(m_orchestrator));
    ASSERT_TRUE(waitGeneration());
    EXPECT_EQ(m_orchestrator.getSolution().sequenceOrder, (Names {"Basic", "Validation"}));
    EXPECT_FALSE(generateOnLoad.update(m_orchestrator));
}

TEST_F(OrchestratorSolutionTest, GenerateOnLoadSkipsGeneratedLoad)
{
    Frasy::Lua::GenerateOnLoad generateOnLoad;
    ASSERT_TRUE(load("a"));
    generateAndWait();    // Generated by someone else (viewer button, run).
    const auto revision = m_orchestrator.getSolutionRevision();

    EXPECT_FALSE(generateOnLoad.update(m_orchestrator));
    EXPECT_FALSE(m_orchestrator.isGenerating());
    EXPECT_EQ(m_orchestrator.getSolutionRevision(), revision);
}

// =============================================================================
// Runs: live states
// =============================================================================

TEST_F(OrchestratorSolutionTest, RunTracksPassAndFail)
{
    ASSERT_TRUE(load("run"));
    ASSERT_TRUE(runAndWait());

    const Solution solution = m_orchestrator.getSolution();
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        SCOPED_TRACE(std::format("UUT {}", uut));
        EXPECT_EQ(stateOf(solution, uut, "Good"), ExecutionState::passed);
        EXPECT_EQ(stateOf(solution, uut, "Good", "G1"), ExecutionState::passed);
        EXPECT_EQ(stateOf(solution, uut, "Good", "G2"), ExecutionState::passed);
        EXPECT_EQ(stateOf(solution, uut, "Bad"), ExecutionState::failed);
        EXPECT_EQ(stateOf(solution, uut, "Bad", "B1"), ExecutionState::failed);
        EXPECT_EQ(stateOf(solution, uut, "Bad", "B2"), ExecutionState::passed);
    }
}

TEST_F(OrchestratorSolutionTest, RunShowsLiveStates)
{
    ASSERT_TRUE(load("live"));
    run();
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        ASSERT_TRUE(waitStarted(std::format("started_{}", uut)));
    }

    // Both UUTs are inside L2. The report precedes the marker, so the state is already there.
    const Solution live = m_orchestrator.getSolution();
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        SCOPED_TRACE(std::format("UUT {}", uut));
        EXPECT_EQ(stateOf(live, uut, "Live"), ExecutionState::running);
        EXPECT_EQ(stateOf(live, uut, "Live", "L1"), ExecutionState::passed);
        EXPECT_EQ(stateOf(live, uut, "Live", "L2"), ExecutionState::running);
    }
    EXPECT_TRUE(m_orchestrator.isRunning());

    const auto revision = m_orchestrator.getSolutionRevision();
    setMarker("release");
    ASSERT_TRUE(waitRun());
    EXPECT_GT(m_orchestrator.getSolutionRevision(), revision);
    const Solution done = m_orchestrator.getSolution();
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        SCOPED_TRACE(std::format("UUT {}", uut));
        EXPECT_EQ(stateOf(done, uut, "Live"), ExecutionState::passed);
        EXPECT_EQ(stateOf(done, uut, "Live", "L2"), ExecutionState::passed);
    }
}

TEST_F(OrchestratorSolutionTest, RunAbortEndsAsFailed)
{
    ASSERT_TRUE(load("abort"));
    setMarker("abort_now");
    ASSERT_TRUE(runAndWait());

    const Solution solution = m_orchestrator.getSolution();
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        SCOPED_TRACE(std::format("UUT {}", uut));
        // The aborting test and its sequence end failed: nothing is left running, so nothing is an error.
        EXPECT_EQ(stateOf(solution, uut, "Abort"), ExecutionState::failed);
        EXPECT_EQ(stateOf(solution, uut, "Abort", "X1"), ExecutionState::passed);
        EXPECT_EQ(stateOf(solution, uut, "Abort", "X2"), ExecutionState::failed);
        // Never reached: idle here, although the report counts it as failed.
        EXPECT_EQ(stateOf(solution, uut, "Abort", "X3"), ExecutionState::idle);
    }
}

TEST_F(OrchestratorSolutionTest, RunAbortLeavesSplitSequenceAsError)
{
    ASSERT_TRUE(load("split_abort"));
    ASSERT_TRUE(runAndWait());

    using enum ExecutionState;
    const Solution solution = m_orchestrator.getSolution();
    ASSERT_EQ(solution.sections.size(), 2u);    // S2 in the first section, S1 in the second.
    // UUT 1 aborted in S2: it ends failed, with its sequence.
    EXPECT_EQ(stateOf(solution, 1, "Split", "S2"), failed);
    EXPECT_EQ(stateOf(solution, 1, "Split"), failed);
    EXPECT_EQ(stateOf(solution, 1, "Split", "S1"), idle);
    // UUT 2 is stopped too, its sequence still running: aborted.
    EXPECT_EQ(stateOf(solution, 2, "Split", "S2"), passed);
    EXPECT_EQ(stateOf(solution, 2, "Split"), error);
    EXPECT_EQ(stateOf(solution, 2, "Split", "S1"), idle);
}

TEST_F(OrchestratorSolutionTest, RunResetsPreviousStates)
{
    ASSERT_TRUE(load("abort"));
    ASSERT_TRUE(runAndWait());
    ASSERT_EQ(stateOf(m_orchestrator.getSolution(), 1, "Abort", "X3"), ExecutionState::passed);

    // Same product, no reload: X3 isn't reached this time and must not keep the previous result.
    setMarker("abort_now");
    ASSERT_TRUE(runAndWait());
    EXPECT_EQ(stateOf(m_orchestrator.getSolution(), 1, "Abort", "X3"), ExecutionState::idle);
}

TEST_F(OrchestratorSolutionTest, RunDisabledUut)
{
    ASSERT_TRUE(load("run"));
    m_orchestrator.toggleUut(2);
    ASSERT_TRUE(runAndWait());

    const Solution solution = m_orchestrator.getSolution();
    EXPECT_EQ(stateOf(solution, 1, "Good"), ExecutionState::passed);
    for (const auto& [sName, sequence] : solution.sequences) {
        EXPECT_EQ(sequence.state.at(2), ExecutionState::disabled) << sName;
        for (const auto& [tName, test] : sequence.tests) {
            EXPECT_EQ(test.state.at(2), ExecutionState::disabled) << tName;
        }
    }
}

TEST_F(OrchestratorSolutionTest, RunStillForwardsProgressCallback)
{
    recordEvents();
    ASSERT_TRUE(load("run"));
    ASSERT_TRUE(runAndWait());
    m_orchestrator.setProgressCallback({});

    std::lock_guard lock(m_eventsMutex);
    const auto      has = [&](const std::string& type, std::size_t uut, const std::string& name, Result result) {
        return std::ranges::any_of(m_events, [&](const Event& e) {
            return e.type == type && e.uut == uut && e.name == name && e.result == result;
        });
    };
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        EXPECT_TRUE(has("sequence_start", uut, "Good", Result::Pass)) << uut;
        EXPECT_TRUE(has("test_end", uut, "B1", Result::Fail)) << uut;
        EXPECT_TRUE(has("sequence_end", uut, "Bad", Result::Fail)) << uut;
        EXPECT_TRUE(has("expectation", uut, "Falsehood", Result::Fail)) << uut;
    }
    // States are tracked as well.
    EXPECT_EQ(stateOf(m_orchestrator.getSolution(), 1, "Bad"), ExecutionState::failed);
}

TEST_F(OrchestratorSolutionTest, RunSplitSequenceStaysRunningBetweenSections)
{
    ASSERT_TRUE(load("split"));
    run();
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        ASSERT_TRUE(waitStarted(std::format("started_{}", uut)));
    }

    // The scenario must really split "Split" across sections.
    const Solution live     = m_orchestrator.getSolution();
    std::size_t    sections = 0;
    for (const auto& section : live.sections) {
        bool found = false;
        for (const auto& stage : section) {
            for (const auto& [name, tests] : stage) {
                found = found || name == "Split";
            }
        }
        if (found) { ++sections; }
    }
    ASSERT_EQ(sections, 2u);

    // S2 ran in an earlier section, S1 holds in the last one: no end reported in between.
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        SCOPED_TRACE(std::format("UUT {}", uut));
        EXPECT_EQ(stateOf(live, uut, "Split", "S2"), ExecutionState::passed);
        EXPECT_EQ(stateOf(live, uut, "Split", "S1"), ExecutionState::running);
        EXPECT_EQ(stateOf(live, uut, "Split"), ExecutionState::running);
    }

    setMarker("release");
    ASSERT_TRUE(waitRun());
    const Solution done = m_orchestrator.getSolution();
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        SCOPED_TRACE(std::format("UUT {}", uut));
        EXPECT_EQ(stateOf(done, uut, "Split"), ExecutionState::passed);
        EXPECT_EQ(stateOf(done, uut, "Split", "S1"), ExecutionState::passed);
        EXPECT_EQ(stateOf(done, uut, "Other"), ExecutionState::passed);
    }
}

TEST_F(OrchestratorSolutionTest, RunSequenceStringErrorFails)
{
    ASSERT_TRUE(load("crash"));
    ASSERT_TRUE(runAndWait());

    const Solution solution = m_orchestrator.getSolution();
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        SCOPED_TRACE(std::format("UUT {}", uut));
        EXPECT_EQ(stateOf(solution, uut, "Crash"), ExecutionState::failed);
        // Never ran: idle here, although the report fails it with its sequence.
        EXPECT_EQ(stateOf(solution, uut, "Crash", "K1"), ExecutionState::idle);
    }
}

TEST_F(OrchestratorSolutionTest, GenerateOnLoadKeepsRunResults)
{
    // MCP run_tests order: load, run in the same frame, GenerateOnLoad only sees the load afterwards.
    Frasy::Lua::GenerateOnLoad generateOnLoad;
    ASSERT_TRUE(load("live"));
    run();
    ASSERT_TRUE(waitStarted("started_1"));
    EXPECT_FALSE(generateOnLoad.update(m_orchestrator));    // Running.

    setMarker("release");
    ASSERT_TRUE(waitRun());
    const auto revision = m_orchestrator.getSolutionRevision();
    EXPECT_FALSE(generateOnLoad.update(m_orchestrator));    // The run already generated this load.
    EXPECT_FALSE(m_orchestrator.isGenerating());
    EXPECT_EQ(m_orchestrator.getSolutionRevision(), revision);
    EXPECT_EQ(stateOf(m_orchestrator.getSolution(), 1, "Live"), ExecutionState::passed);

    // A new load is still generated.
    ASSERT_TRUE(load("live"));
    EXPECT_TRUE(generateOnLoad.update(m_orchestrator));
    ASSERT_TRUE(waitGeneration());
}

TEST_F(OrchestratorSolutionTest, RunReportsSkipsAndDisables)
{
    recordEvents();
    ASSERT_TRUE(load("skips"));
    generateAndWait();
    ASSERT_TRUE(m_orchestrator.setSequenceEnable("Off", false));
    ASSERT_TRUE(m_orchestrator.setTestEnable("Partial", "P2", false));
    ASSERT_TRUE(runAndWait());
    m_orchestrator.setProgressCallback({});

    using enum ExecutionState;
    const Solution solution = m_orchestrator.getSolution();
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        SCOPED_TRACE(std::format("UUT {}", uut));
        EXPECT_EQ(stateOf(solution, uut, "Setup"), passed);
        EXPECT_EQ(stateOf(solution, uut, "Gate"), failed);
        // Skipped by an unmet sequence requirement, with its tests: not an error.
        EXPECT_EQ(stateOf(solution, uut, "Gated"), skipped);
        EXPECT_EQ(stateOf(solution, uut, "Gated", "D1"), skipped);
        EXPECT_EQ(sequenceEnd(uut, "Gated"), Result::Skipped);
        // Skipped by an unmet test requirement: not shown as passed. The failed T1 fails the sequence.
        EXPECT_EQ(stateOf(solution, uut, "Inner", "T1"), failed);
        EXPECT_EQ(stateOf(solution, uut, "Inner", "T2"), skipped);
        EXPECT_EQ(stateOf(solution, uut, "Inner"), failed);
        EXPECT_EQ(sequenceEnd(uut, "Inner"), Result::Fail);
        // Disabled by the operator.
        EXPECT_EQ(stateOf(solution, uut, "Off"), disabled);
        EXPECT_EQ(stateOf(solution, uut, "Off", "O1"), disabled);
        EXPECT_EQ(sequenceEnd(uut, "Off"), Result::Disabled);
        EXPECT_EQ(stateOf(solution, uut, "Partial", "P1"), passed);
        EXPECT_EQ(stateOf(solution, uut, "Partial", "P2"), disabled);
        // A disabled test makes its sequence incomplete.
        EXPECT_EQ(sequenceEnd(uut, "Partial"), Result::Incomplete);
        EXPECT_EQ(stateOf(solution, uut, "Partial"), incomplete);
    }

    // Skips reach the user callback through the end events.
    std::lock_guard lock(m_eventsMutex);
    const auto      has = [&](const std::string& type, const std::string& name, Result result) {
        return std::ranges::any_of(
          m_events, [&](const Event& e) { return e.type == type && e.name == name && e.result == result; });
    };
    EXPECT_TRUE(has("test_end", "T2", Result::Skipped));
    EXPECT_TRUE(has("test_end", "P2", Result::Disabled));
}

// =============================================================================
// Enable flags (C++) gate the run
// =============================================================================

TEST_F(OrchestratorSolutionTest, RunHonoursEnableFlags)
{
    recordEvents();
    ASSERT_TRUE(load("flags"));
    generateAndWait();
    ASSERT_TRUE(m_orchestrator.setSequenceEnable("Drop", false));
    ASSERT_TRUE(m_orchestrator.setTestEnable("Mix", "M2", false));
    ASSERT_TRUE(runAndWait());

    using enum ExecutionState;
    const Solution solution = m_orchestrator.getSolution();
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        SCOPED_TRACE(std::format("UUT {}", uut));
        EXPECT_EQ(stateOf(solution, uut, "Keep"), passed);
        EXPECT_EQ(stateOf(solution, uut, "Drop"), disabled);
        EXPECT_EQ(stateOf(solution, uut, "Drop", "D1"), disabled);
        EXPECT_EQ(stateOf(solution, uut, "Mix", "M1"), passed);
        EXPECT_EQ(stateOf(solution, uut, "Mix", "M2"), disabled);
        EXPECT_EQ(sequenceEnd(uut, "Mix"), Result::Incomplete);
        EXPECT_EQ(stateOf(solution, uut, "Mix"), incomplete);
    }
    // Lua really didn't run them: they would have left a marker.
    EXPECT_FALSE(std::filesystem::exists(m_root / "ran_d1"));
    EXPECT_FALSE(std::filesystem::exists(m_root / "ran_m2"));

    // Enabled again: they run (and fail) on the next run.
    ASSERT_TRUE(m_orchestrator.setSequenceEnable("Drop", true));
    ASSERT_TRUE(m_orchestrator.setTestEnable("Mix", "M2", true));
    ASSERT_TRUE(runAndWait());
    const Solution again = m_orchestrator.getSolution();
    EXPECT_EQ(stateOf(again, 1, "Drop", "D1"), failed);
    EXPECT_EQ(stateOf(again, 1, "Mix", "M2"), failed);
    EXPECT_TRUE(std::filesystem::exists(m_root / "ran_d1"));
    EXPECT_TRUE(std::filesystem::exists(m_root / "ran_m2"));
}

// Only the operator disables: a product still calling Orchestrator.Disable fails loudly instead of running on.
TEST_F(OrchestratorSolutionTest, RunFailsOnRemovedDisable)
{
    recordEvents();
    ASSERT_TRUE(load("removed"));
    ASSERT_TRUE(runAndWait());

    const Solution solution = m_orchestrator.getSolution();
    EXPECT_FALSE(std::filesystem::exists(m_root / "ran_r2"));
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        SCOPED_TRACE(std::format("UUT {}", uut));
        EXPECT_EQ(stateOf(solution, uut, "Re", "R1"), ExecutionState::failed);
        EXPECT_EQ(stateOf(solution, uut, "Re", "R2"), ExecutionState::idle);
        EXPECT_EQ(sequenceEnd(uut, "Re"), Result::Fail);
    }
}

// A deselected value source disables its reader, which a ToPass on the source alone would let run.
TEST_F(OrchestratorSolutionTest, DisabledValueSourceDisablesReader)
{
    using Frasy::Models::Dependency;
    for (const bool verify : {false, true}) {
        SCOPED_TRACE(verify ? "with verification" : "without verification");
        recordEvents();
        ASSERT_TRUE(load("cascade"));
        generateAndWait();
        ASSERT_TRUE(m_orchestrator.setTestEnable("Cal", "Ref", false));
        ASSERT_TRUE(runAndWait(verify));

        const Solution solution = m_orchestrator.getSolution();
        EXPECT_EQ(solution.DisabledBy("Check", "Use"),
                  (Dependency {"Check", "Use", "Cal", "Ref", Dependency::Kind::value, "ref"}));
        for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
            SCOPED_TRACE(std::format("UUT {}", uut));
            EXPECT_EQ(stateOf(solution, uut, "Cal", "Ref"), ExecutionState::disabled);
            EXPECT_EQ(stateOf(solution, uut, "Check", "Use"), ExecutionState::disabled);
            EXPECT_EQ(stateOf(solution, uut, "Check", "Other"), ExecutionState::passed);
            EXPECT_EQ(stateOf(solution, uut, "After", "Last"), ExecutionState::passed);
            EXPECT_EQ(sequenceEnd(uut, "Check"), Result::Incomplete);
            EXPECT_EQ(m_orchestrator.getUutState(uut), Frasy::UutState::IncompletePassed);
        }
        ASSERT_TRUE(m_orchestrator.setTestEnable("Cal", "Ref", true));
        std::lock_guard lock(m_eventsMutex);
        m_events.clear();
    }
}

// An undetected read of a disabled scope fails validation, so no UUT executes; without it, it fails the reader.
TEST_F(OrchestratorSolutionTest, UndetectedDependency)
{
    ASSERT_TRUE(load("undetected"));
    generateAndWait();
    ASSERT_TRUE(m_orchestrator.getSolution().dependencies.empty());
    ASSERT_TRUE(m_orchestrator.setTestEnable("Src", "Ref", false));

    ASSERT_TRUE(runAndWait(true));
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        SCOPED_TRACE(std::format("UUT {}", uut));
        EXPECT_EQ(m_orchestrator.getUutState(uut), Frasy::UutState::Error);
        EXPECT_EQ(stateOf(m_orchestrator.getSolution(), uut, "Use", "Late"), ExecutionState::idle);
    }

    ASSERT_TRUE(runAndWait(false));
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        SCOPED_TRACE(std::format("UUT {}", uut));
        EXPECT_EQ(stateOf(m_orchestrator.getSolution(), uut, "Use", "Late"), ExecutionState::failed);
    }
}

TEST_F(OrchestratorSolutionTest, SettersKeepMandatoryScopes)
{
    setMarker("strict");
    ASSERT_TRUE(load("required"));
    generateAndWait();

    // Mandatory, holding a mandatory test, or read by one.
    for (const auto& [sequence, test] : std::vector<std::pair<std::string, std::string>> {
           {"Base", "Core"}, {"Base", "Ref"}, {"Base", "Src"}, {"Base", ""}, {"Check", "Use"}, {"Check", ""}}) {
        SCOPED_TRACE(sequence + "/" + test);
        EXPECT_FALSE(test.empty() ? m_orchestrator.setSequenceEnable(sequence, false)
                                  : m_orchestrator.setTestEnable(sequence, test, false));
    }
    EXPECT_TRUE(m_orchestrator.setTestEnable("Base", "Extra", false));
    EXPECT_TRUE(m_orchestrator.setTestEnable("Check", "Other", false));
    EXPECT_TRUE(m_orchestrator.setTestEnable("Check", "Other", true));

    // Met at validation and execution.
    ASSERT_TRUE(runAndWait(true));
    const Solution solution = m_orchestrator.getSolution();
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        SCOPED_TRACE(std::format("UUT {}", uut));
        EXPECT_EQ(stateOf(solution, uut, "Check", "Use"), ExecutionState::passed);
        EXPECT_EQ(stateOf(solution, uut, "Base", "Core"), ExecutionState::passed);
        EXPECT_EQ(stateOf(solution, uut, "Base", "Extra"), ExecutionState::disabled);
        EXPECT_EQ(m_orchestrator.getUutState(uut), Frasy::UutState::IncompletePassed);
    }
}

TEST_F(OrchestratorSolutionTest, RegenerationEnablesMandatory)
{
    ASSERT_TRUE(load("required"));
    generateAndWait();
    ASSERT_TRUE(m_orchestrator.setTestEnable("Base", "Ref", false));
    ASSERT_TRUE(m_orchestrator.setTestEnable("Base", "Extra", false));

    // Now mandatory: generation enables it again, and only it.
    setMarker("strict");
    generateAndWait();
    const Solution solution = m_orchestrator.getSolution();
    EXPECT_TRUE(solution.sequences.at("Base").tests.at("Ref").enabled);
    EXPECT_FALSE(solution.sequences.at("Base").tests.at("Extra").enabled);
    EXPECT_FALSE(m_orchestrator.setTestEnable("Base", "Ref", false));
}

TEST_F(OrchestratorSolutionTest, EnableSettersRefusedDuringRun)
{
    ASSERT_TRUE(load("live"));
    run();
    // Both UUTs inside L2: no progress event left to bump the revision.
    for (std::size_t uut = 1; uut <= s_uutCount; ++uut) {
        ASSERT_TRUE(waitStarted(std::format("started_{}", uut)));
    }
    const auto revision = m_orchestrator.getSolutionRevision();
    EXPECT_FALSE(m_orchestrator.setSequenceEnable("Live", false));
    EXPECT_FALSE(m_orchestrator.setTestEnable("Live", "L2", false));
    EXPECT_EQ(m_orchestrator.getSolutionRevision(), revision);

    setMarker("release");
    ASSERT_TRUE(waitRun());
    EXPECT_TRUE(m_orchestrator.getSolution().sequences.at("Live").enabled);
    EXPECT_TRUE(m_orchestrator.setSequenceEnable("Live", false));
}

// =============================================================================
// Demo product: demo_mode/src/lua/user/test_viewer
// =============================================================================

class DemoTestViewerTest : public OrchestratorSolutionTest {
protected:
    struct Expected {
        std::string                   sequence;
        std::string                   test;      // Empty: the sequence itself.
        std::array<ExecutionState, 3> states;    // UUT 1, 2, 3.
    };

    struct ExpectedEnd {
        std::string           sequence;
        std::array<Result, 3> results;    // UUT 1, 2, 3.
    };

    void SetUp() override
    {
        OrchestratorSolutionTest::SetUp();
        if (IsSkipped()) { return; }
        std::filesystem::copy(FRASY_DEMO_TEST_VIEWER_DIR, m_root / "test_viewer");
        m_serials = {"S1", "S1", "S2", "S3"};    // 3 UUTs, index 0 a copy of UUT 1.
        recordEvents();
        // No pause between tests.
        m_orchestrator.setLoadUserValues([](sol::state_view lua) { return lua.create_table_with("pace", 0); });
    }

    void TearDown() override
    {
        OrchestratorSolutionTest::TearDown();
        std::error_code ec;
        std::filesystem::remove_all("logs/test_viewer", ec);
    }

    /// As the demo does: the tests folder is the product folder itself.
    bool loadDemo()
    {
        const auto dir = m_root / "test_viewer";
        return m_orchestrator.loadUserFiles((dir / "environment").generic_string(), dir.generic_string());
    }

    void expectStates(const std::vector<Expected>& expected)
    {
        const Solution solution = m_orchestrator.getSolution();
        for (const auto& [sequence, test, states] : expected) {
            for (std::size_t uut = 1; uut <= 3; ++uut) {
                EXPECT_EQ(stateOf(solution, uut, sequence, test), states[uut - 1])
                  << sequence << (test.empty() ? "" : "/" + test) << ", UUT " << uut;
            }
        }
    }

    /// Results sent with each sequence's last `sequence_end`.
    void expectSequenceEnds(const std::vector<ExpectedEnd>& expected)
    {
        for (const auto& [sequence, results] : expected) {
            for (std::size_t uut = 1; uut <= 3; ++uut) {
                EXPECT_EQ(sequenceEnd(uut, sequence), results[uut - 1]) << sequence << ", UUT " << uut;
            }
        }
    }
};

// Without toggles: disabled and incomplete are reached in TogglesFromCpp.
TEST_F(DemoTestViewerTest, StatesWithoutToggles)
{
    ASSERT_TRUE(loadDemo());
    ASSERT_EQ(m_orchestrator.getMap().uuts.size(), 3u);
    ASSERT_TRUE(runAndWait());

    using enum ExecutionState;
    expectStates({
      {"Power", "", {passed, passed, passed}},
      {"Power", "Supply", {passed, passed, passed}},
      {"Power", "Current", {passed, passed, passed}},
      {"Power", "Reset", {passed, passed, passed}},
      // Fails on UUT 2.
      {"Measurements", "", {passed, failed, passed}},
      {"Measurements", "Voltage", {passed, passed, passed}},
      {"Measurements", "Frequency", {passed, failed, passed}},
      {"Measurements", "Temperature", {passed, passed, passed}},
      // Skipped on UUT 2, with its tests.
      {"Calibration", "", {passed, skipped, passed}},
      {"Calibration", "Offset", {passed, skipped, passed}},
      {"Calibration", "Gain", {passed, skipped, passed}},
      // Last. UUT 2: handshake fails, transfer skipped. UUT 3: aborts at the link check, which still ends failed,
      // and never reaches the report.
      {"Communication", "", {passed, failed, failed}},
      {"Communication", "Handshake", {passed, failed, passed}},
      {"Communication", "Transfer", {passed, skipped, passed}},
      {"Communication", "Link", {passed, passed, failed}},
      {"Communication", "Report", {passed, passed, idle}},
    });
    using enum Result;
    expectSequenceEnds({
      {"Measurements", {Pass, Fail, Pass}},
      {"Calibration", {Pass, Skipped, Pass}},
      {"Communication", {Pass, Fail, Fail}},
    });
}

TEST_F(DemoTestViewerTest, TogglesFromCpp)
{
    ASSERT_TRUE(loadDemo());
    generateAndWait();
    ASSERT_TRUE(m_orchestrator.setSequenceEnable("Calibration", false));
    ASSERT_TRUE(m_orchestrator.setTestEnable("Measurements", "Temperature", false));
    ASSERT_TRUE(runAndWait());

    using enum ExecutionState;
    expectStates({
      {"Power", "", {passed, passed, passed}},
      // A disabled test makes its sequence incomplete, unless a failure wins (UUT 2).
      {"Measurements", "", {incomplete, failed, incomplete}},
      {"Measurements", "Temperature", {disabled, disabled, disabled}},
      {"Measurements", "Frequency", {passed, failed, passed}},
      {"Calibration", "", {disabled, disabled, disabled}},
      {"Calibration", "Offset", {disabled, disabled, disabled}},
      {"Calibration", "Gain", {disabled, disabled, disabled}},
      // The rest behaves as without toggles.
      {"Communication", "", {passed, failed, failed}},
      {"Communication", "Handshake", {passed, failed, passed}},
      {"Communication", "Report", {passed, passed, idle}},
    });
    using enum Result;
    expectSequenceEnds({
      {"Measurements", {Incomplete, Fail, Incomplete}},
      {"Calibration", {Disabled, Disabled, Disabled}},
    });
}

// Gain reads Voltage's value: toggling Voltage off disables Gain from the start, on every UUT.
TEST_F(DemoTestViewerTest, ToggledValueSourceDisablesReader)
{
    ASSERT_TRUE(loadDemo());
    generateAndWait();
    ASSERT_TRUE(m_orchestrator.setTestEnable("Measurements", "Voltage", false));
    ASSERT_TRUE(runAndWait());

    using enum ExecutionState;
    expectStates({
      {"Measurements", "", {incomplete, failed, incomplete}},
      {"Measurements", "Voltage", {disabled, disabled, disabled}},
      {"Calibration", "", {incomplete, skipped, incomplete}},
      {"Calibration", "Offset", {passed, skipped, passed}},
      {"Calibration", "Gain", {disabled, disabled, disabled}},
    });
    using enum Result;
    expectSequenceEnds({
      {"Measurements", {Incomplete, Fail, Incomplete}},
      {"Calibration", {Incomplete, Skipped, Incomplete}},
    });
}

// Before a run, unticking shows at once: Voltage, and Gain, which reads its value. Ticking back restores them.
TEST_F(DemoTestViewerTest, TogglesShowBeforeRun)
{
    ASSERT_TRUE(loadDemo());
    generateAndWait();
    ASSERT_TRUE(m_orchestrator.setTestEnable("Measurements", "Voltage", false));
    using enum ExecutionState;
    expectStates({
      {"Measurements", "Voltage", {disabled, disabled, disabled}},
      {"Calibration", "Gain", {disabled, disabled, disabled}},
      {"Calibration", "Offset", {idle, idle, idle}},
    });
    ASSERT_TRUE(m_orchestrator.setTestEnable("Measurements", "Voltage", true));
    expectStates({
      {"Measurements", "Voltage", {idle, idle, idle}},
      {"Calibration", "Gain", {idle, idle, idle}},
    });
}

// A disabled UUT shows disabled at once, and the selection again once enabled.
TEST_F(DemoTestViewerTest, DisabledUutShowsBeforeRun)
{
    ASSERT_TRUE(loadDemo());
    generateAndWait();
    m_orchestrator.toggleUut(2);
    ASSERT_TRUE(m_orchestrator.setTestEnable("Measurements", "Voltage", false));
    using enum ExecutionState;
    expectStates({
      {"Power", "", {idle, disabled, idle}},
      {"Power", "Supply", {idle, disabled, idle}},
      {"Measurements", "Voltage", {disabled, disabled, disabled}},
    });
    m_orchestrator.toggleUut(2);
    expectStates({
      {"Power", "", {idle, idle, idle}},
      {"Power", "Supply", {idle, idle, idle}},
      {"Measurements", "Voltage", {disabled, disabled, disabled}},
      {"Calibration", "Gain", {disabled, disabled, disabled}},
    });
}

// Supply is mandatory: neither it nor Power can be unticked.
TEST_F(DemoTestViewerTest, MandatoryTestKeepsItsCheckbox)
{
    ASSERT_TRUE(loadDemo());
    generateAndWait();
    EXPECT_FALSE(m_orchestrator.setTestEnable("Power", "Supply", false));
    EXPECT_FALSE(m_orchestrator.setSequenceEnable("Power", false));
    EXPECT_TRUE(m_orchestrator.setTestEnable("Power", "Reset", false));
    ASSERT_TRUE(runAndWait());

    using enum ExecutionState;
    expectStates({
      {"Power", "", {incomplete, incomplete, incomplete}},
      {"Power", "Supply", {passed, passed, passed}},
      {"Power", "Reset", {disabled, disabled, disabled}},
    });
}

// A disabled test counts as passed: the sequence requiring its incomplete sequence to pass still runs.
TEST_F(DemoTestViewerTest, ToggledTestKeepsDependentsRunning)
{
    ASSERT_TRUE(loadDemo());
    generateAndWait();
    ASSERT_TRUE(m_orchestrator.setTestEnable("Measurements", "Temperature", false));
    ASSERT_TRUE(runAndWait());

    using enum ExecutionState;
    expectStates({
      {"Measurements", "", {incomplete, failed, incomplete}},
      {"Calibration", "", {passed, skipped, passed}},
      {"Calibration", "Offset", {passed, skipped, passed}},
      {"Calibration", "Gain", {passed, skipped, passed}},
    });
    using enum Result;
    expectSequenceEnds({
      {"Measurements", {Incomplete, Fail, Incomplete}},
      {"Calibration", {Pass, Skipped, Pass}},
    });
}
