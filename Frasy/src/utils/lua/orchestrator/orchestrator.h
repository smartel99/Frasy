/**
 * @file    orchestrator.h
 * @author  Paul Thomas
 * @date    2023-02-27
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
 * not, see <https://www.gnu.org/licenses>
 */
#ifndef BRIGERAD_FRASY_LUA_INTERPRETER_H
#define BRIGERAD_FRASY_LUA_INTERPRETER_H

#include "../../commands/type/struct.h"
#include "../../communication/can_open/can_open.h"
#include "../../communication/serial/device.h"
#include "../../UutState.h"
#include "../map.h"
#include "utils/lua/popup.h"
#include "utils/models/solution.h"
#include "utils/report/result.h"

#include "../expectation.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <future>
#include <hashdir/hashdir.h>
#include <map>
#include <memory>
#include <mutex>
#include <sol/sol.hpp>
#include <string>
#include <vector>

namespace Frasy::Lua {
/** Progress of an execution: event type, UUT, name, parent sequence, parent test, result. */
using ProgressCallback = std::function<void(const std::string& type,
                                            std::size_t        uut,
                                            const std::string& name,
                                            const std::string& parentA,
                                            const std::string& parentB,
                                            Report::Result     result)>;

class Orchestrator {
public:
    class Interface;

    enum class Stage {
        idle       = 0,
        generation = 1,
        validation = 2,
        execution  = 3,
    };

    static std::string stage2str(Stage stage);

    static constexpr std::string_view passSubdirectory = "pass";
    static constexpr std::string_view failSubdirectory = "fail";
    //! Incomplete boards: neither passed nor failed, kept apart for debugging.
    static constexpr std::string_view debugSubdirectory = "debug";
    static constexpr std::string_view lastSubdirectory  = "last";
    static constexpr std::string_view solutionFile      = "lua/solution.json";
    static constexpr std::string_view dependenciesFile  = "lua/dependencies.json";

    /** Where a finished board ends up, given its report. */
    struct ReportOutcome {
        UutState         state        = UutState::Error;
        std::string_view subdirectory = failSubdirectory;
    };

    /**
     * @brief State and output folder of a board.
     * @param result         The report's `info` result. `incomplete` means something was disabled: the board is a
     *                       debug run, filed apart from production results whether what ran passed or failed.
     * @param hasFailedScope Whether any sequence or test failed, which tells IncompleteFailed from IncompletePassed.
     * Anything that isn't a clear pass or fail is filed as incomplete, never as passed.
     * @return The board's state and the folder its report is archived to.
     */
    [[nodiscard]] static ReportOutcome getReportOutcome(Report::Result result, bool hasFailedScope) noexcept;

    /**
     * @brief Read a finished board's report, decide its state and archive the report.
     * @param reportFile  The report, in the last folder. It stays there whatever happens.
     * @param archiveRoot Folder holding the pass, fail and debug folders.
     * @param uut         The board, for logging.
     * @return The board's state, or Error if the report can't be read. Failing to archive it is logged and doesn't
     *         change the state.
     */
    [[nodiscard]] static UutState fileReport(const std::filesystem::path& reportFile,
                                             const std::filesystem::path& archiveRoot,
                                             std::size_t                  uut);

    Orchestrator() = default;

    void setCanOpen(CanOpen::CanOpen* instance) { m_canOpen = instance; }

    /**
     * Load the user environment files
     * @param environment path to the environment file
     * @param testsDir path the folder containing the test files
     * Waits for an in-flight generation first. Enable flags are kept when the same environment and tests
     * folder are loaded again, cleared otherwise. getLoadId() is bumped on success.
     * @return true if the orchestrator successfully loaded the files, false otherwise
     */
    bool loadUserFiles(const std::string& environment, const std::string& testsDir, const std::string& title = "");

    /**
     * Async request to (re)generate the solution, see getSolutionRevision() for the result.
     * Doesn't count as running: isRunning() stays false, and runSolution() waits for it instead of being rejected.
     * @return false (and logs a warning) if a run or a generation is already in progress
     */
    bool generate();

    /**
     * Toggle the enable state of a uut
     * @param index the index of the UUT (start at 1)
     */
    void toggleUut(std::size_t index);

    /**
     * Force update the state of a UUT
     * Should not be used unless you are performing operation outside lua
     * @param index uut to update
     * @param state
     */
    void setUutState(std::size_t index, UutState state);

    /**
     * Enable or disable a test from running
     * Use getSolution() to know a test state
     * @param sequence name of the sequence that hold the test
     * @param test name of the test
     * @param enable state of the test
     * @return false if a run is in progress (it uses the flags of its start), the test is unknown (e.g. name
     *         from a copy taken before a regeneration), or disabling it would keep a mandatory scope
     *         (`ToBeEnabled()`) from running (see Models::Solution::RequiredBy()); nothing changed
     */
    bool setTestEnable(const std::string& sequence, const std::string& test, bool enable);

    /**
     * Enable or disable a sequence from running
     * Use getSolution() to know a sequence state
     * @param sequence name of the sequence
     * @param enable state of the sequence
     * @return false if a run is in progress, the sequence is unknown, or disabling it would keep a mandatory scope
     *         from running; nothing changed
     */
    bool setSequenceEnable(const std::string& sequence, bool enable);

    /**
     * Execute the solution asynchronously
     * Will generate if no solution was computed
     * Will validate then execute the solution at each run
     * Request will be ignored if a solution is already being run
     * Use isRunning() to know if a solution is already being run
     * Use UutState() to know the state of the UUT
     * @param operatorName
     * @param serials list of UUT serial, must match the number of UUTs
     * @param regenerate if true, will force the generation of the solution
     * @param skipVerification if true, will skip the validation step
     * @param onDoneCallback void callback invoked when done
     */
    void runSolution(
      const std::string&              operatorName,
      const std::vector<std::string>& serials,
      bool                            regenerate,
      bool                            skipVerification,
      std::function<void()>           onDoneCallback = [] {});

    /// Copy of the calculated solution, taken under lock.
    [[nodiscard]] Models::Solution getSolution() const;

    /**
     * Bumped on every change of the solution (generation, enable flags, states).
     * Read it before getSolution(): a change in between then only costs one extra copy.
     */
    [[nodiscard]] std::uint64_t getSolutionRevision() const { return m_solutionRevision.load(); }

    /// Bumped after each successful loadUserFiles().
    [[nodiscard]] std::uint64_t getLoadId() const { return m_loadId.load(); }

    /// getLoadId() value the last successful generation was built from (by generate() or a run).
    [[nodiscard]] std::uint64_t getGeneratedLoadId() const { return m_generatedLoadId.load(); }

    /**
     * Allows orchestrator to display Lua popups
     * Already call by Frasy::MainLayer::OnGuiRender()
     */
    void renderPopups();

    [[nodiscard]] const Map& getMap() const { return m_map; }

    [[nodiscard]] bool     isRunning() const;
    [[nodiscard]] bool     isGenerating() const;
    [[nodiscard]] UutState getUutState(std::size_t uut) const;
    // Callback setters wait for an in-flight generation. Don't call them from inside these callbacks.
    void setLoadUserFunctions(const std::function<void(sol::state_view)>& callback);
    void setLoadUserBoards(const std::function<sol::table(sol::state_view)>& callback);
    void setLoadUserValues(const std::function<sol::table(sol::state_view)>& callback);
    void setPopupImport(std::function<void(sol::state_view, std::size_t, Stage)> callback);
    /**
     * @brief Receive the progress of the execution stage: sequences and tests starting and ending, expectations.
     * The result is Pass for start events.
     */
    void setProgressCallback(ProgressCallback callback);

    /**
     * @brief Result of a progress event sent by Lua.
     * @param result A result name ("pass", "fail", ...).
     * @return The result, or Fail (logged) for anything else, so an unknown result never reads as a pass.
     */
    [[nodiscard]] static Report::Result toProgressResult(std::string_view name, const sol::object& result);
    [[nodiscard]] std::string           getTitle() const { return m_title; }
    void setGetApplicationVersion(const char* (*callback)()) { m_getApplicationVersion = callback; }

    [[nodiscard]] std::mutex* getExpectationsMutex(std::size_t uut)
    {
        if (m_expectationsMutexes.size() <= uut) { throw std::runtime_error("Invalid uut"); }
        return m_expectationsMutexes[uut].get();
    }

    [[nodiscard]] const std::vector<Expectation>& getExpectationsVector(std::size_t uut)
    {
        if (m_expectationsVectors.size() <= uut) { throw std::runtime_error("Invalid uut"); }
        return m_expectationsVectors[uut];
    }

    /// Access the popup map (for MCP dual-path popup handling).
    [[nodiscard]] std::map<std::string, Popup>& getPopups() { return m_popups; }

    /// Access the popup mutex (for MCP dual-path popup handling).
    [[nodiscard]] std::mutex* getPopupMutex() { return m_popupMutex.get(); }

private:
    bool        createOutputDirs();
    bool        initLua(sol::state_view lua, std::size_t uut = 0, Stage stage = Stage::generation);
    void        importExclusive(sol::state_view lua, Stage stage);
    void        importOnce(sol::state_view lua, Stage stage);
    static void importLog(sol::state_view lua, std::size_t uut, Stage stage);
    void        importPopup(sol::state_view lua, std::size_t uut, Stage stage);
    static bool loadEnvironment(sol::state_view lua, const std::string& filename);
    static bool loadTests(sol::state_view lua, const std::string& filename);
    void        runTests(const std::vector<std::string>& serials, bool regenerate, bool skipVerification);

    void populateMap();
    void updateUutState(UutState state, bool force = false);
    void updateUutState(UutState state, const std::vector<std::size_t>& uuts, bool force = false);

    /// Start of a run: states back to idle (or disabled), disabled UUTs disabled everywhere.
    void resetRunStates();
    /// UUTs the operator disabled, whose states show `disabled` whatever the enable flags.
    [[nodiscard]] std::vector<std::size_t> disabledUuts() const;
    /// Show the enable flags and disabled UUTs in the states, outside a run (Solution::ApplySelection()).
    void applySelection();
    /// Write the run's disabled scopes into a validation or execution state's operator selection.
    void pushSelection(sol::state_view lua) const;
    bool runStageGenerate(bool regenerate = false);
    bool runStageVerify(sol::state_view team);
    void runStageExecute(sol::state_view team, const std::vector<std::string>& serials);
    void checkResults(const std::vector<std::size_t>& devices);

    static bool verifyHash(const std::filesystem::path& folder, const std::filesystem::path& hashfile);

    std::unique_ptr<sol::state> m_state = nullptr;
    std::vector<UutState>       m_uutStates;
    Map                         m_map;
    bool                        m_generated = false;
    std::string                 m_title;
    std::string                 m_environment;
    std::string                 m_testsDir;
    std::string                 m_outputDirectory = "logs";
    std::string                 m_operator;
    bool                        m_parallel  = true;
    bool                        m_ibEnabled = true;

    std::map<std::string, Popup> m_popups;
    std::unique_ptr<std::mutex>  m_popupMutex = nullptr;

    std::unique_ptr<std::mutex>                 m_exclusiveLock = nullptr;
    std::map<std::size_t, std::recursive_mutex> m_exclusiveLockMap;
    std::mutex                                  m_onceLock;
    std::map<std::size_t, std::once_flag>       m_onceFlagMap;

    std::function<void(sol::state_view lua)>       m_loadUserFunctions = []([[maybe_unused]] sol::state_view lua) {};
    std::function<sol::table(sol::state_view lua)> m_loadUserBoards    = [](sol::state_view lua) {
        return lua.create_table();
    };
    std::function<sol::table(sol::state_view lua)> m_loadUserValues = [](sol::state_view lua) {
        // Values will be available at Context.values.gui
        return lua.create_table();
    };
    std::function<void(sol::state_view, std::size_t, Stage)> m_popupImport;
    ProgressCallback                                         m_progressCallback;
    std::vector<std::vector<Expectation>>                    m_expectationsVectors;
    std::vector<std::unique_ptr<std::mutex>>                 m_expectationsMutexes;

    CanOpen::CanOpen* m_canOpen = nullptr;

    const char* (*m_getApplicationVersion)() = [] { return "1.0.0"; };

    // Lock order: m_generateMutex, then m_solutionMutex.
    std::mutex                 m_generateMutex;    //!< Held by generation and loadUserFiles().
    mutable std::mutex         m_solutionMutex;    //!< Guards m_solution.
    Models::Solution           m_solution         = {};
    std::atomic<std::uint64_t> m_solutionRevision = 0;
    std::atomic<std::uint64_t> m_loadId           = 0;
    std::atomic<std::uint64_t> m_generatedLoadId  = 0;
    //! Disabled scopes at the start of the current run, pushed to each Lua state. Written by the run thread before the
    //! UUT threads start, read-only afterwards.
    std::vector<Models::DisabledScope> m_runDisabledScopes;
    bool m_runActive = false;    //!< Guarded by m_solutionMutex. From the snapshot to the end of the run.
    // Last members: destroyed first, so they wait for their thread while everything it uses still exists.
    std::future<void> m_running;
    std::future<void> m_generating;

    static constexpr auto s_tag = "Orchestrator";
};
}    // namespace Frasy::Lua

#endif    // BRIGERAD_FRASY_LUA_INTERPRETER_H
