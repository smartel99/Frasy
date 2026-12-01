/**
 * @file    orchestrator.cpp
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
 * not, see <https://www.gnu.org/licenses/>.
 */

#include "orchestrator.h"

#include "../../communication/can_open/services/sdo.h"
#include "../../communication/serial/device_map.h"
#include "../args_checker.h"
#include "../dummy_table_deserializer.h"
#include "../ib_info.h"
#include "../object_dictionary_binding.h"
#include "../ode_deserializer.h"
#include "../ode_serializer.h"
#include "../team.h"
#include "utils/lua/save_as_json.h"

#include "Brigerad/Core/Thread.h"
#include <Brigerad/Utils/dialogs/warning.h>

#include <chrono>
#include <exception>
#include <filesystem>
#include <fstream>
#include <json.hpp>
#include <optional>
#include <regex>

#include "../../version.h"

#include <hashdir/hashdir.h>

#include <Windows.h>

#include <processthreadsapi.h>

namespace Frasy::Lua {
#pragma region Orchestrator

std::string Orchestrator::stage2str(Stage stage)
{
    switch (stage) {
        case Stage::generation: return "generation";
        case Stage::validation: return "validation";
        case Stage::execution: return "execution";
        case Stage::idle:
        default: return "Idle";
    }
}

#pragma region Test Related
namespace {
/// "Sequence" or "Sequence/Test".
std::string ScopeName(const std::string& sequence, const std::string& test)
{ return test.empty() ? sequence : sequence + "/" + test; }

int OnPanic(lua_State* lua)
{
    FRASY_PROFILE_FUNCTION();
    // Get the error message from the top of the stack.
    std::string msg;
    if (lua_isstring(lua, -1) != 0) { msg = lua_tostring(lua, -1); }
    else {
        msg = "[No message provided]";
    }
    BR_LUA_CRITICAL("An error occurred:");
    BR_LUA_ERROR("{}\n\r", msg);
    luaL_traceback(lua, lua, nullptr, 0);
    msg = lua_tostring(lua, -1);
    BR_LUA_ERROR("{}\n\r", msg);
    //    luaL_dostring(lua, "Log.Error(debug.traceback())");

    return 0;
}
}    // namespace


bool Orchestrator::loadUserFiles(const std::string& environment, const std::string& testsDir, const std::string& title)
{
    if (!Brigerad::SetThreadName(Brigerad::GetCurrentThread(), "Lua File Loader")) {
        BR_LOG_ERROR(s_tag, "Unable to set thread name");
    }
    FRASY_PROFILE_FUNCTION();
    // Generation reads the environment, tests folder and map reset below.
    std::lock_guard generateLock(m_generateMutex);
    m_map        = {};    // IBs contain a sol::table that needs to be released before the state is reset.
    m_popupMutex = std::make_unique<std::mutex>();
    m_state      = std::make_unique<sol::state>();
    m_state->set_panic(&OnPanic);
    m_generated = false;
    // Same product reloaded (MCP run_tests, F9, Reload): keep enable flags, regeneration merges them.
    if (environment != m_environment || testsDir != m_testsDir) {
        std::lock_guard solutionLock(m_solutionMutex);
        m_solution.Clear();
        ++m_solutionRevision;
    }
    m_environment = environment;
    m_testsDir    = testsDir;
    if (title.empty()) {
        static const std::regex titlePattern(R"([\\\/]([^\\\/]+)[\\\/]environment$)");
        if (std::smatch match; std::regex_search(environment, match, titlePattern)) { m_title = match.str(1); }
        else {
            m_title = "untitled";
        }
    }
    else {
        m_title = title;
    }
    initLua(sol::state_view(*m_state));
    if (!loadEnvironment(sol::state_view(*m_state), m_environment)) { return false; }
    if (!loadTests(sol::state_view(*m_state), m_testsDir)) { return false; }
    populateMap();
    m_expectationsMutexes.reserve(m_map.uuts.size() + 1);
    m_expectationsVectors.reserve(m_map.uuts.size() + 1);
    m_expectationsVectors.clear();
    m_expectationsVectors.clear();
    for (size_t i = 0; i < m_map.uuts.size() + 1; ++i) {
        m_expectationsMutexes.emplace_back(std::make_unique<std::mutex>());
        m_expectationsVectors.emplace_back();
    }
    m_uutStates.resize(m_map.uuts.size() + 1, UutState::Idle);

    ++m_loadId;
    return true;
}

bool Orchestrator::verifyHash(const std::filesystem::path& folder, const std::filesystem::path& hashfile)
{
#ifndef BR_DEBUG
    if (!exists(hashfile)) {
        BR_LOG_ERROR(s_tag, "Hash file not found");
        return false;
    }

    std::string   expectedHash;
    std::ifstream is(hashfile, std::ios::binary);
    is >> expectedHash;
    std::erase_if(expectedHash, [](const char c) { return c < 0 || !std::isalnum(c); });    // Handle Windows UTF16-LE
    expectedHash = std::string(expectedHash.begin(), expectedHash.end());
    if (expectedHash.length() != 64) {
        BR_LOG_ERROR(s_tag, "Hash has an invalid length ({})", expectedHash.length());
        return false;
    }

    if (const auto hash = HashDir::hashDir(folder); hash != expectedHash) {
        BR_LOG_ERROR(s_tag, "{} hash mismatch", folder.string());
        return false;
    }
#else
    (void)folder;
    (void)hashfile;
#endif
    return true;
}
#pragma endregion Test Related

void Orchestrator::runSolution(const std::string&              operatorName,
                               const std::vector<std::string>& serials,
                               bool                            regenerate,
                               bool                            skipVerification,
                               std::function<void()>           onDoneCallback)
{
    m_operator = operatorName;
    if (isRunning()) {
        Brigerad::warningDialog("Frasy", "Test is already running!");
        return;
    }
    if (m_map.uuts.empty()) {
        Brigerad::warningDialog("Frasy", "No UUTs to test!");
        return;
    }
    for (const auto& uut : m_map.uuts) {
        std::lock_guard lock(*m_expectationsMutexes[uut]);
        m_expectationsVectors[uut].clear();
    }
    m_running = std::async(std::launch::async, [this, &serials, regenerate, skipVerification, onDoneCallback] {
        BR_BEGIN_GUARDED_SCOPE
        {
            if (!Brigerad::SetThreadName(Brigerad::GetCurrentThread(), "Solution Runner")) {
                BR_LOG_ERROR(s_tag, "Unable to set thread name");
            }
            FRASY_PROFILE_FUNCTION();
            runTests(serials, regenerate, skipVerification);
        }
        BR_END_GUARDED_SCOPE
        onDoneCallback();
    });
}

Models::Solution Orchestrator::getSolution() const
{
    std::lock_guard lock(m_solutionMutex);
    return m_solution;
}

bool Orchestrator::createOutputDirs()
{
    FRASY_PROFILE_FUNCTION();
    namespace fs = std::filesystem;
    try {
        fs::create_directory(m_outputDirectory);
        fs::create_directory(std::format("{}/{}", m_outputDirectory, m_title));
        fs::create_directory(std::format("{}/{}/{}", m_outputDirectory, m_title, passSubdirectory));
        fs::create_directory(std::format("{}/{}/{}", m_outputDirectory, m_title, failSubdirectory));
        fs::create_directory(std::format("{}/{}/{}", m_outputDirectory, m_title, debugSubdirectory));
        const auto last = std::format("{}/{}", m_outputDirectory, lastSubdirectory);
        fs::remove_all(last);
        fs::create_directory(last);
    }
    catch (const fs::filesystem_error& e) {
        BR_LUA_ERROR(e.what());
        return false;
    }
    return true;
}

bool Orchestrator::initLua(sol::state_view lua, std::size_t uut, Stage stage)
{
    FRASY_PROFILE_FUNCTION();
    try {
        lua.open_libraries(sol::lib::debug,
                           sol::lib::base,
                           sol::lib::table,
                           sol::lib::io,
                           sol::lib::package,
                           sol::lib::string,
                           sol::lib::math,
                           sol::lib::os);

        // Profiling
        lua["__profileStartEvent"] = sol::overload(
          [](sol::this_state state, const std::string& name) {
              if (name.empty()) { throw sol::error("Name cannot be empty!"); }
              lua_Debug ar {};
              lua_getstack(state.lua_state(), 1, &ar);
              lua_getinfo(state.lua_state(), "nSl", &ar);
              Profiler::get().reportCallEvent({name, ar.source, ar.currentline});
          },
          [](const std::string& name, const std::string& source, int line) {
              if (name.empty()) { throw sol::error("Name cannot be empty!"); }
              if (source.empty()) { throw sol::error("Source cannot be empty!"); }
              Profiler::get().reportCallEvent({name, source, line});
          });

        lua["__profileEndEvent"] = sol::overload(
          [](sol::this_state state, const std::string& name) {
              if (name.empty()) { throw sol::error("Name cannot be empty!"); }
              lua_Debug ar {};
              lua_getstack(state.lua_state(), 2, &ar);
              lua_getinfo(state.lua_state(), "nSl", &ar);
              Profiler::get().reportReturnEvent({name, ar.source, ar.currentline});
          },
          [](const std::string& name, const std::string& source, int line) {
              if (name.empty()) { throw sol::error("Name cannot be empty!"); }
              if (source.empty()) { throw sol::error("Source cannot be empty!"); }
              Profiler::get().reportReturnEvent({name, source, line});
          });

        lua_sethook(
          lua.lua_state(),
          [](lua_State* state, lua_Debug* ar) {
              lua_getinfo(state, "nSl", ar);
              std::string name = std::format("{}", ar->name == nullptr ? "<unknown>" : ar->name, ar->namewhat);

              if (name == "__profileStartEvent" || name == "__profileEndEvent") { return; }
              if (ar->source == nullptr) { ar->source = &ar->short_src[0]; }
              if (ar->event == LUA_HOOKCALL) {
                  Profiler::get().reportCallEvent({std::move(name), ar->source, ar->currentline});
              }
              else if (ar->event == LUA_HOOKRET) {
                  Profiler::get().reportReturnEvent({std::move(name), ar->source, ar->currentline});
              }
          },
          LUA_MASKCALL | LUA_MASKRET,
          0);

        // Enums
        lua.script_file("lua/core/framework/stage.lua");

        // Variables
        lua.script_file("lua/core/framework/context.lua");

        lua["Context"]["info"]["stage"]   = lua["Stage"][stage2str(stage)];
        lua["Context"]["info"]["uut"]     = uut;
        lua["Context"]["info"]["version"] = lua.create_table();
        lua["Context"]["info"]["version"]["frasy"] =
          std::format("{}.{}.{}-{}", VERSION_MAJOR, VERSION_MINOR, VERSION_REVISION, VERSION_BUILD);
        lua["Context"]["info"]["version"]["application"]  = m_getApplicationVersion();
        lua["Context"]["info"]["version"]["orchestrator"] = "1.2.0";
        lua["Context"]["info"]["version"]["scripts"]      = "1.0.0";
        lua["Context"]["info"]["title"]                   = m_title;
        lua["Context"]["info"]["operator"]                = "";
        lua["Context"]["info"]["serial"]                  = "";
        std::atomic_thread_fence(std::memory_order_release);

        // Utils
        lua["__setExecutionPolicy"] = [&](bool parallel) { m_parallel = parallel; };
        lua["__getExecutionPolicy"] = [&] { return m_parallel; };

        lua.script_file("lua/core/utils/global.lua");
        lua["DirList"] = [](const std::string& path) {
            FRASY_PROFILE_FUNCTION();
            std::vector<std::string> files {};
            std::list<std::string>   directories {};
            directories.push_back(path);
            for (const auto& dir : directories) {
                for (const auto& entry : std::filesystem::directory_iterator {dir}) {
                    if (entry.is_directory()) {
                        directories.push_back(entry.path().string());
                        continue;
                    }
                    auto file = entry.path();
                    if (file.extension() == ".lua") {
                        file.replace_extension();
                        files.push_back(file.string());
                    }
                }
            }
            return sol::as_table(files);
        };
        lua["SleepFor"] =
            stage == Stage::execution
                ? [](int duration) {
                    FRASY_PROFILE_FUNCTION();
                    std::this_thread::sleep_for(std::chrono::milliseconds(duration));
                }
                : []([[maybe_unused]] int duration) { FRASY_PROFILE_FUNCTION(); };
        lua["CombineAndBitcast"] = [](std::span<uint8_t, 4> data) -> float {
            return std::bit_cast<float>(static_cast<uint32_t>(data[0]) | static_cast<uint32_t>(data[1]) << 8 |
                                        static_cast<uint32_t>(data[2]) << 16 | static_cast<uint32_t>(data[3]) << 24);
        };
        lua["SaveAsJson"] = [](sol::table table, const std::string& file) {
            FRASY_PROFILE_FUNCTION();
            SaveAsJson(std::move(table), file);
        };
        lua["Hash"] = [](std::string_view str) -> std::int64_t {
            FRASY_PROFILE_FUNCTION();
            return std::hash<std::string_view> {}(str);
        };
        lua["ShowExpectation"] = [this](const sol::table& expectation) {
            FRASY_PROFILE_FUNCTION();
            auto            lua = sol::state_view(expectation.lua_state());
            const int       uut = lua["Context"]["info"]["uut"].get<int>();
            std::lock_guard lock(*m_expectationsMutexes[uut]);
            m_expectationsVectors[uut].push_back(Expectation::fromTable(expectation));
        };
        lua.require_file("Json", "lua/core/vendor/json.lua");
        importLog(lua, uut, stage);
        if (m_popupImport) { m_popupImport(lua, uut, stage); }
        else {
            importPopup(lua, uut, stage);
        }
        importExclusive(lua, stage);
        importOnce(lua, stage);

        // Progress: tracked in the solution's states, then forwarded to the user callback if any.
        if (stage == Stage::execution) {
            lua["__progress"]           = lua.create_table();
            lua["__progress"]["report"] = [this](const std::string& type,
                                                 std::size_t        uut,
                                                 const std::string& name,
                                                 const std::string& parentA,
                                                 const std::string& parentB,
                                                 const sol::object& result) {
                const auto value = toProgressResult(name, result);
                // Expectations don't change states: skip the lock, they are the most frequent event.
                if (type != "expectation") {
                    std::lock_guard lock(m_solutionMutex);
                    if (m_solution.ApplyProgress(type, uut, name, parentA, value)) { ++m_solutionRevision; }
                }
                if (m_progressCallback) { m_progressCallback(type, uut, name, parentA, parentB, value); }
            };
        }
        else {
            lua["__progress"]           = lua.create_table();
            lua["__progress"]["report"] = [](const std::string&,
                                             std::size_t,
                                             const std::string&,
                                             const std::string&,
                                             const std::string&,
                                             const sol::object&) {};
        }
        lua.script_file("lua/core/framework/exception.lua");

        // Framework
        lua.script_file("lua/core/sdk/environment/team.lua");
        lua.script_file("lua/core/sdk/environment/environment.lua");
        lua.script_file("lua/core/framework/orchestrator.lua");
        lua.script_file("lua/core/sdk/test.lua");

        // Communication
        lua.script_file("lua/core/can_open/can_open.lua");

        auto getIndexAndSubIndex = [](const sol::table& ode) {
            FRASY_PROFILE_FUNCTION();
            int index = 0;
            try {
                index = std::stoi(ode["index"].get<std::string>(), nullptr, 16);
            }
            catch (std::exception& e) {
                throw sol::error(std::format("Error when reading index: {}", e.what()));
            }

            int subIndex = 0;
            try {
                subIndex = std::stoi(ode["subIndex"].get<std::string>(), nullptr, 16);
            }
            catch (std::exception& e) {
                throw sol::error(std::format("Error when reading subIndex: {}", e.what()));
            }

            return std::make_pair(index, subIndex);
        };

        lua["CanOpen"]["__upload"] = [this, &getIndexAndSubIndex](
                                       sol::this_state state, std::size_t nodeId, const sol::table& ode) {
            FRASY_PROFILE_FUNCTION();
            sol::state_view lua       = sol::state_view(state.lua_state());
            auto            maybeNode = m_canOpen->getNode(static_cast<uint8_t>(nodeId));
            if (!maybeNode.has_value()) { throw sol::error(std::format("Node '{}' not found!", nodeId)); }
            auto* interface        = (*maybeNode)->sdoInterface();
            auto [index, subIndex] = getIndexAndSubIndex(ode);

            auto tryRequest = [&] {
                auto request = interface->uploadData(static_cast<uint16_t>(index), static_cast<uint8_t>(subIndex), 200);
                request.future.wait();
                if (request.status() != CanOpen::SdoRequestStatus::Complete &&
                    request.status() != CanOpen::SdoRequestStatus::Cancelled) {
                    throw sol::error(std::format("Request failed: {}", request.status()));
                }
                auto result = request.future.get();
                if (!result.has_value()) {
                    throw sol::error(std::format("Request failed with code {}: {}\nExtra: {}",
                                                 static_cast<int>(result.error()),
                                                 result.error(),
                                                 request.abortCode()));
                }
                auto value = deserializeOdeValue(lua, ode, result.value());
                return value;
            };

            try {
                return tryRequest();
            }
            catch (sol::error&) {
                BR_LOG_WARN(s_tag, "Request failed, trying to re-open port...");
                m_canOpen->reopen();
                return tryRequest();
            }
        };

        lua["CanOpen"]["__download"] = [&](std::size_t nodeId, const sol::table& ode, sol::object value) {
            FRASY_PROFILE_FUNCTION();
            auto maybeNode = m_canOpen->getNode(static_cast<uint8_t>(nodeId));
            if (!maybeNode.has_value()) { throw sol::error(std::format("Node '{}' not found!", nodeId)); }
            auto* interface        = (*maybeNode)->sdoInterface();
            auto [index, subIndex] = getIndexAndSubIndex(ode);
            const auto sValue      = serializeOdeValue(ode, value);

            auto tryRequest = [&] {
                auto request =
                  interface->downloadData(static_cast<uint16_t>(index), static_cast<uint8_t>(subIndex), sValue, 200);
                request.future.wait();
                if (request.status() != CanOpen::SdoRequestStatus::Complete &&
                    request.status() != CanOpen::SdoRequestStatus::Cancelled) {
                    throw sol::error(std::format("Request failed: {}", request.status()));
                }
                if (auto result = request.future.get(); result != CO_SDO_RT_ok_communicationEnd) {
                    throw sol::error(std::format("Request failed with code {}: {}\nExtra: {}",
                                                 static_cast<int>(result),
                                                 result,
                                                 request.abortCode()));
                }
            };

            try {
                tryRequest();
            }
            catch (sol::error&) {
                BR_LOG_WARN(s_tag, "Request failed, trying to re-open port...");
                m_canOpen->reopen();
                tryRequest();
            }
        };

        lua["CanOpen"]["__reset"] = [&](std::size_t nodeId) { m_canOpen->resetNode(static_cast<uint8_t>(nodeId)); };

        IbInfo::registerLuaType(lua);
        registerObjectDictionary(lua);

        // Boards
        auto ibs    = lua.create_named_table("Ibs");
        auto cepIbs = lua.script_file("lua/core/cep/ibs.lua");
        for (auto& [k, v] : cepIbs.get<sol::table>()) {
            ibs[k] = v;
        }

        // Validation of hashes must happen after everything is loaded, in case code that is executed anyways uses our
        // stuff.
        if (!verifyHash("lua/core", "lua/core/hash")) { return false; }
        if (!verifyHash("lua/user", "lua/user/hash")) { return false; }

        // User content
        lua["Context"]["values"]["gui"] = m_loadUserValues(lua);
        m_loadUserFunctions(lua);
        auto userIbs = m_loadUserBoards(lua);
        for (auto& [k, v] : userIbs) {
            ibs[k] = v;
        }

        return true;
    }
    catch (std::exception& e) {
        BR_LUA_ERROR("An error occurred while loading the framework: {}", e.what());
        return false;
    }
}

bool Orchestrator::loadEnvironment(sol::state_view lua, const std::string& filename)
{
    sol::protected_function run = lua.script_file("lua/core/helper/load_environment.lua");
    run.set_error_handler(lua.script_file("lua/core/framework/error_handler.lua"));
    auto result = run(filename);
    if (!result.valid()) {
        sol::error err = result;
        lua["Log"]["E"](err.what());
    }
    else {
        lua["Log"]["I"]("Environment loaded successfully");
    }
    return result.valid();
}

bool Orchestrator::loadTests(sol::state_view lua, const std::string& filename)
{
    FRASY_PROFILE_FUNCTION();
    sol::protected_function run = lua.script_file("lua/core/helper/load_tests.lua");
    run.set_error_handler(lua.script_file("lua/core/framework/error_handler.lua"));
    auto result = run(filename);
    if (!result.valid()) {
        sol::error err = result;
        lua["Log"]["E"](err.what());
    }
    else {
        lua["Log"]["I"]("Tests loaded successfully");
    }
    return result.valid();
}

void Orchestrator::runTests(const std::vector<std::string>& serials, const bool regenerate, const bool skipVerification)
{
    // On every way out: whatever is still running was aborted.
    struct FinishRunStates {
        Orchestrator* self;
        ~FinishRunStates()
        {
            std::lock_guard lock(self->m_solutionMutex);
            self->m_solution.FinishRun();
            self->m_runActive = false;
            ++self->m_solutionRevision;
        }
    } finishRunStates {this};

    updateUutState(UutState::Waiting);
    {
        FRASY_PROFILE_SCOPE("Create Output Dir");
        if (!createOutputDirs()) {
            BR_LUA_ERROR("Failed to create logs directories");
            updateUutState(UutState::Idle);
            return;
        }
    }
    {
        FRASY_PROFILE_SCOPE("Generation");
        if (!runStageGenerate(regenerate)) {
            BR_LUA_ERROR("Generation failed");
            updateUutState(UutState::Error);
            return;
        }
    }
    resetRunStates();
    {
        FRASY_PROFILE_SCOPE("Verify");
        if (!skipVerification && !runStageVerify(*m_state)) {
            BR_LUA_ERROR("Verification failed");
            updateUutState(UutState::Error);
            return;
        }
    }
    {
        FRASY_PROFILE_SCOPE("Execute");
        runStageExecute(*m_state, serials);
    }
}

void Orchestrator::resetRunStates()
{
    std::lock_guard lock(m_solutionMutex);
    m_solution.ResetStates(m_map.uuts.size());
    for (const auto uut : m_map.uuts) {
        if (m_uutStates[uut] == UutState::Disabled) { m_solution.DisableUut(uut); }
    }
    // Read by the UUT threads, which start after this.
    m_runDisabledScopes = m_solution.DisabledScopes();
    m_runActive         = true;
    ++m_solutionRevision;
}

void Orchestrator::pushSelection(sol::state_view lua) const
{
    // After loadTests(), which resets it. Only what's disabled: a missing entry is enabled.
    sol::table list = lua.create_table();
    for (const auto& scope : m_runDisabledScopes) {
        sol::table tests = lua.create_table();
        for (const auto& test : scope.disabledTests) {
            tests[test] = lua.create_table_with("enabled", false);
        }
        list[scope.sequence] = lua.create_table_with("enabled", scope.enabled, "tests", tests);
    }
    lua["Context"]["orchestrator"]["selection"] = list;
}

bool Orchestrator::runStageGenerate(bool regenerate)
{
    FRASY_PROFILE_FUNCTION();
    // Serializes background generations, a run's own generation and loadUserFiles().
    std::lock_guard generateLock(m_generateMutex);
    try {
        if (m_generated && !regenerate) { return true; }
        // SaveAsJson() only logs a failed write: without the old files, it fails at parse instead of loading them.
        // Until this generation succeeds, nothing is generated, even if it throws.
        m_generated = false;
        std::error_code ec;
        std::filesystem::remove(solutionFile, ec);
        std::filesystem::remove(dependenciesFile, ec);

        sol::state lua;
        if (!initLua(sol::state_view(lua), 1)) { return false; }
        loadEnvironment(sol::state_view(lua), m_environment);
        loadTests(sol::state_view(lua), m_testsDir);
        sol::protected_function run = lua.script_file("lua/core/helper/generate.lua");
        run.set_error_handler(lua.script_file("lua/core/framework/error_handler.lua"));
        auto result = run(solutionFile, dependenciesFile);
        if (!result.valid()) {
            sol::error err = result;
            lua["Log"]["E"](err.what());
        }
        else {
            lua["Log"]["I"]("Success");
        }
        std::size_t sectionCount = 0;
        {
            // Parse outside the lock, readers only ever see the old or the complete new solution.
            std::optional<Models::Solution> fresh;
            if (result.valid()) {
                std::ifstream os = std::ifstream(std::string(solutionFile));
                fresh            = Models::Solution::FromGeneration(os);
                std::ifstream ds = std::ifstream(std::string(dependenciesFile));
                fresh->LoadDependencies(ds);
            }
            std::lock_guard solutionLock(m_solutionMutex);
            if (fresh) {
                const auto enabled = m_solution.ReplaceWith(std::move(*fresh), m_map.uuts.size());
                m_solution.ApplySelection(disabledUuts());
                for (const auto& scope : enabled) {
                    BR_LOG_WARN(s_tag,
                                "Enabled {} again{}: the product makes it mandatory, or needs it for a mandatory scope",
                                scope,
                                scope.find('/') == std::string::npos ? ", with its enabled tests" : "");
                }
                ++m_solutionRevision;
            }
            sectionCount = m_solution.sections.size();
        }
        if (!m_parallel) {
            if (sectionCount != 1) {
                throw std::runtime_error(
                  "Cannot have multiple sections (Sync) when using Sequential Execution Policy.");
            }
            if (lua["Context"]["team"]["hasTeam"].get<bool>()) {
                throw std::runtime_error("Cannot have a team when using Sequential Execution Policy.");
            }
        }

        m_generated = result.valid();
        // m_loadId only changes under m_generateMutex (loadUserFiles()), so this is the load generated from.
        if (m_generated) { m_generatedLoadId = m_loadId.load(); }
        return m_generated;
    }
    catch (const std::exception& err) {
        BR_LUA_ERROR("Exception during Generate stage. {}", err.what());
        return false;
    }
}

bool Orchestrator::runStageVerify(sol::state_view team)
{
    FRASY_PROFILE_FUNCTION();
    try {
        bool hasTeam = team["Team"]["HasTeam"]();
        auto stages  = team["Context"]["worker"]["stages"].get<std::vector<sol::object>>();

        for (sol::object& stage : stages) {
            std::map<std::size_t, Team> teams;
            auto                        devices = stage.as<std::vector<std::size_t>>();
            if (hasTeam) {
                for (auto& uut : devices) {
                    std::size_t leader      = team["Context"]["team"]["players"][uut]["leader"];
                    auto        teamPlayers = team["Context"]["team"]["teams"][leader].get<std::vector<std::size_t>>();
                    if (leader == uut) { teams[leader] = Team(teamPlayers.size()); }
                }
            }
            std::vector<std::jthread>   threads;
            std::mutex                  mutex;
            std::map<std::size_t, bool> results;
            for (auto& uut : devices) {
                if (m_uutStates[uut] == UutState::Disabled) { continue; }
                threads.emplace_back(Brigerad::MakeThread([&, uut, team] {
                    sol::state lua;
                    if (!initLua(sol::state_view(lua), uut, Stage::validation)) { return; }
                    loadEnvironment(sol::state_view(lua), m_environment);
                    loadTests(sol::state_view(lua), m_testsDir);
                    pushSelection(sol::state_view(lua));
                    if (hasTeam) {
                        std::lock_guard lock {mutex};
                        size_t          leader   = team["Context"]["team"]["players"][uut]["leader"];
                        size_t          position = team["Context"]["team"]["players"][uut]["position"];
                        teams[leader].InitializeState(sol::state_view(lua), uut, position, uut == leader);
                    }
                    sol::protected_function load_solution =
                      lua.script("return function(fp) Orchestrator.LoadSolution(fp) end");
                    load_solution.set_error_handler(lua.script_file("lua/core/framework/error_handler.lua"));
                    auto rls = load_solution(solutionFile);
                    if (!rls.valid()) {
                        sol::error err = rls;
                        lua["Log"]["e"](err.what());
                        std::lock_guard lock {mutex};
                        results[uut] = false;
                        return;
                    }

                    sol::protected_function verify = lua.script("return function() Orchestrator.Validate() end");
                    verify.set_error_handler(lua.script_file("lua/core/framework/error_handler.lua"));
                    auto rv = verify();
                    if (!rv.valid()) {
                        sol::error err = rv;
                        lua["Log"]["e"](err.what());
                        std::lock_guard lock {mutex};
                        results[uut] = false;
                        return;
                    }

                    std::lock_guard lock {mutex};
                    results[uut] = true;
                }));
            }
            for (auto& thread : threads) {
                thread.join();
            }
            size_t expectedResults =
              std::accumulate(devices.begin(), devices.end(), size_t(0), [&](size_t tot, const auto& uut) {
                  return tot + (m_uutStates[uut] == UutState::Disabled ? 0 : 1);
              });
            if (results.size() != expectedResults) {
                BR_LUA_ERROR("Missing results from validation");
                return false;
            }
            if (std::ranges::any_of(results, [](const auto entry) { return !entry.second; })) {
                BR_LUA_ERROR("Not all UUT passed validation");
                return false;
            }
        }
        return true;
    }
    catch (const std::exception& err) {
        BR_LUA_ERROR("Exception duration Verify stage. {}", err.what());
        return false;
    }
}

void Orchestrator::runStageExecute(sol::state_view team, const std::vector<std::string>& serials)
{
    try {
        FRASY_PROFILE_FUNCTION();
        bool        hasTeam  = team["Team"]["HasTeam"]();
        auto        stages   = team["Context"]["worker"]["stages"].get<std::vector<sol::object>>();
        std::size_t uutCount = team["Context"]["map"]["uuts"].get<sol::table>().size();

        std::map<std::size_t, Team>       teams;
        std::map<std::size_t, sol::state> states;
        std::mutex                        mutex;
        std::map<std::size_t, bool>       results;

        for (std::size_t uut = 0; uut <= uutCount; ++uut) {
            states[uut] = sol::state();
        }

        auto hasAnyUutCrashed = [&]() {
            FRASY_PROFILE_FUNCTION();
            if (std::ranges::any_of(results, [](const auto& kvp) { return !kvp.second; })) {
                for (std::size_t uut = 1; uut <= uutCount; ++uut) {
                    updateUutState(results[uut] ? UutState::Idle : UutState::Error, {uut}, false);
                }
                return true;
            }
            return false;
        };

        auto loadSolutions = [&]() {
            for (sol::object& stage : stages) {
                auto devices = stage.as<std::vector<std::size_t>>();
                updateUutState(UutState::Running, devices);
                if (hasTeam) {
                    for (auto& uut : devices) {
                        std::size_t leader = team["Context"]["team"]["players"][uut]["leader"];
                        auto teamPlayers   = team["Context"]["team"]["teams"][leader].get<std::vector<std::size_t>>();
                        if (leader == uut) { teams[leader] = Team(teamPlayers.size()); }
                    }
                }
                std::vector<std::jthread> threads;
                threads.reserve(devices.size());
                for (auto& uut : devices) {
                    threads.emplace_back(Brigerad::MakeThread([&, uut, team] {
                        if (!Brigerad::SetThreadName(Brigerad::GetCurrentThread(), std::format("UUT {}", uut))) {
                            BR_LOG_ERROR(s_tag, "Unable to set thread name");
                        }
                        if (m_uutStates[uut] == UutState::Disabled) { return; }
                        // states[] is not yet populated, each call will modify it
                        // thus, we must have a mutex here
                        mutex.lock();
                        sol::state_view lua = states[uut];
                        mutex.unlock();
                        if (!initLua(lua, uut, Stage::execution)) { return; }
                        lua["Context"]["info"]["operator"] = m_operator;
                        lua["Context"]["info"]["serial"]   = serials[uut];
                        // LoadIb(lua);
                        loadEnvironment(lua, m_environment);
                        loadTests(lua, m_testsDir);
                        pushSelection(lua);
                        if (hasTeam) {
                            std::lock_guard lock {mutex};
                            size_t          leader   = team["Context"]["team"]["players"][uut]["leader"];
                            size_t          position = team["Context"]["team"]["players"][uut]["position"];
                            teams[leader].InitializeState(lua, uut, position, uut == leader);
                        }

                        sol::protected_function run =
                          lua.script("return function(fp) Orchestrator.LoadSolution(fp) end");
                        run.set_error_handler(lua.script_file("lua/core/framework/error_handler.lua"));
                        auto result = run(solutionFile);
                        if (!result.valid()) {
                            sol::error err = result;
                            lua["Log"]["E"](err.what());
                        }
                        results[uut] = result.valid();
                    }));
                }
                for (auto& thread : threads) {
                    thread.join();
                }
                updateUutState(UutState::Waiting, devices);
            }
        };

        const std::size_t sectionCount = [this] {
            std::lock_guard lock(m_solutionMutex);
            return m_solution.sections.size();
        }();
        auto runSections = [&]() {
            for (std::size_t is = 1; is <= sectionCount; ++is) {
                if (hasAnyUutCrashed()) { return; }
                for (sol::object& stage : stages) {
                    auto                      devices = stage.as<std::vector<std::size_t>>();
                    std::vector<std::jthread> threads;
                    threads.reserve(devices.size());
                    for (auto& uut : devices) {
                        threads.emplace_back(Brigerad::MakeThread([&, uut] {
                            if (!Brigerad::SetThreadName(Brigerad::GetCurrentThread(), std::format("UUT {}", uut))) {
                                BR_LOG_ERROR(s_tag, "Unable to set thread name");
                            }
                            if (m_uutStates[uut] == UutState::Disabled) { return; }
                            mutex.lock();
                            sol::state_view lua = states[uut];
                            updateUutState(UutState::Running, std::vector {uut});
                            mutex.unlock();
                            sol::protected_function run =
                              lua.script("return function(is) Orchestrator.ExecuteSection(is) end");
                            run.set_error_handler(lua.script_file("lua/core/framework/error_handler.lua"));
                            auto result = run(is);
                            if (!result.valid()) {
                                sol::error err = result;
                                BR_LUA_ERROR(err.what());
                                lua["Log"]["e"](err.what());
                            }
                            results[uut] = result.valid();
                        }));
                        if (!m_parallel) {
                            threads.back().join();
                            updateUutState(UutState::Waiting, std::vector {uut});
                        }
                    }
                    if (m_parallel) {
                        for (auto& thread : threads) {
                            thread.join();
                        }
                    }
                    updateUutState(UutState::Waiting, devices);
                }
            }
        };

        auto compileResults = [&]() {
            for (sol::object& stage : stages) {
                auto devices = stage.as<std::vector<std::size_t>>();
                updateUutState(UutState::Running, devices);
                std::vector<std::jthread> threads;
                threads.reserve(devices.size());
                for (auto& uut : devices) {
                    threads.emplace_back(Brigerad::MakeThread([&, uut] {
                        if (!Brigerad::SetThreadName(Brigerad::GetCurrentThread(), std::format("UUT {}", uut))) {
                            BR_LOG_ERROR(s_tag, "Unable to set thread name");
                        }
                        if (m_uutStates[uut] == UutState::Disabled) { return; }
                        mutex.lock();
                        sol::state& lua = states[uut];
                        mutex.unlock();
                        sol::protected_function run =
                          lua.script("return function(dir) Orchestrator.CompileExecutionResults(dir) end");
                        run.set_error_handler(lua.script_file("lua/core/framework/error_handler.lua"));
                        auto result = run(std::format("{}/{}", m_outputDirectory, lastSubdirectory));
                        if (!result.valid()) {
                            try {
                                sol::error err = result;
                                lua["Log"]["E"](err.what());
                            }
                            catch (...) {
                                lua["Log"]["E"](
                                  "That's a tough one...");    // TODO find why sol::error throw an exception
                            }
                        }
                        results[uut] = result.valid();
                    }));
                }
                for (auto& thread : threads) {
                    thread.join();
                }
            }
        };

        auto checkAllResults = [&] {
            for (sol::object& stage : stages) {
                auto devices = stage.as<std::vector<std::size_t>>();
                checkResults(devices);
            }
        };

        loadSolutions();
        runSections();
        compileResults();
        checkAllResults();

        // Clear all popups in case some somehow got stuck?
        m_popups.clear();
    }
    catch (const std::exception& e) {
        BR_LOG_ERROR(s_tag, "Exception during Execute stage: {}", e.what());
    }
}

Orchestrator::ReportOutcome Orchestrator::getReportOutcome(Report::Result result, bool hasFailedScope) noexcept
{
    switch (result) {
        case Report::Result::Pass: return {.state = UutState::Passed, .subdirectory = passSubdirectory};
        case Report::Result::Fail: return {.state = UutState::Failed, .subdirectory = failSubdirectory};
        case Report::Result::Incomplete:
        case Report::Result::Skipped:
        case Report::Result::Disabled: break;
    }
    return {.state        = hasFailedScope ? UutState::IncompleteFailed : UutState::IncompletePassed,
            .subdirectory = debugSubdirectory};
}

UutState Orchestrator::fileReport(const std::filesystem::path& reportFile,
                                  const std::filesystem::path& archiveRoot,
                                  std::size_t                  uut)
{
    ReportOutcome outcome;
    std::string   serial;
    try {
        std::ifstream              ifs {reportFile};
        const nlohmann::json       data = nlohmann::json::parse(ifs);
        const Report::ResultReader reader(data);
        outcome = getReportOutcome(reader.getInfo(), Report::hasFailedScope(data));
        serial  = data.at("info").value("serial", std::string {});
    }
    catch (const std::exception& e) {
        BR_LUA_ERROR("Unreadable report for UUT {} in '{}': {}", uut, reportFile.string(), e.what());
        return UutState::Error;
    }

    const auto archive = archiveRoot / outcome.subdirectory /
                         std::format("{}_{}.json", std::chrono::system_clock::now().time_since_epoch().count(), serial);
    try {
        std::filesystem::copy(reportFile, archive);
    }
    catch (const std::filesystem::filesystem_error& e) {
        // The board's result stands; only its copy is missing.
        BR_LUA_ERROR("Couldn't archive the report of UUT {} to '{}': {}", uut, archive.string(), e.what());
    }
    return outcome.state;
}

void Orchestrator::checkResults(const std::vector<std::size_t>& devices)
{
    FRASY_PROFILE_FUNCTION();
    const auto archiveRoot = std::filesystem::path(m_outputDirectory) / m_title;
    for (const auto& uut : devices) {
        if (const auto resultFile =
              std::filesystem::path(m_outputDirectory) / lastSubdirectory / std::format("{}.json", uut);
            std::filesystem::exists(resultFile)) {
            m_uutStates[uut] = fileReport(resultFile, archiveRoot, uut);
        }
        else if (m_uutStates[uut] != UutState::Disabled) {
            m_uutStates[uut] = UutState::Error;
            BR_LUA_ERROR("Missing report for UUT {}, files '{}' does not exist.", uut, resultFile.string());
        }
    }
}

void Orchestrator::toggleUut(std::size_t index)
{
    if (isRunning()) { return; }
    auto state   = m_uutStates.at(index) == UutState::Disabled ? UutState::Idle : UutState::Disabled;
    bool hasTeam = (*m_state)["Context"]["team"]["hasTeam"].get<bool>();
    if (hasTeam) {
        std::size_t leader = (*m_state)["Context"]["team"]["players"][index]["leader"];
        auto        team   = (*m_state)["Context"]["team"]["teams"][leader].get<std::vector<std::size_t>>();
        updateUutState(state, team, true);
    }
    else {
        m_uutStates.at(index) = state;
    }
    applySelection();
}

void Orchestrator::setUutState(std::size_t index, UutState state)
{
    if (isRunning()) { return; }
    m_uutStates.at(index) = state;
    applySelection();
}

void Orchestrator::applySelection()
{
    std::lock_guard lock(m_solutionMutex);
    if (m_runActive) { return; }
    m_solution.ApplySelection(disabledUuts());
    ++m_solutionRevision;
}


bool Orchestrator::generate()
{
    if (isRunning() || isGenerating()) {
        BR_LOG_WARN(s_tag, "Orchestrator is busy, generation request ignored");
        return false;
    }

    m_generating = std::async(std::launch::async, [this] {
        BR_BEGIN_GUARDED_SCOPE
        {
            if (!Brigerad::SetThreadName(Brigerad::GetCurrentThread(), "Solution Generator")) {
                BR_LOG_ERROR(s_tag, "Unable to set thread name");
            }
            runStageGenerate(true);
        }
        BR_END_GUARDED_SCOPE
    });
    return true;
}

std::vector<std::size_t> Orchestrator::disabledUuts() const
{
    std::vector<std::size_t> uuts;
    for (std::size_t uut = 0; uut < m_uutStates.size(); ++uut) {
        if (m_uutStates[uut] == UutState::Disabled) { uuts.push_back(uut); }
    }
    return uuts;
}

bool Orchestrator::setTestEnable(const std::string& sequence, const std::string& test, bool enable)
{
    if (isRunning()) { return false; }
    std::lock_guard lock(m_solutionMutex);
    if (m_runActive) { return false; }    // The run already took its snapshot.
    const auto it = m_solution.sequences.find(sequence);
    if (it == m_solution.sequences.end() || !it->second.tests.contains(test)) { return false; }
    if (const auto by = enable ? std::nullopt : m_solution.RequiredBy(sequence, test)) {
        BR_LOG_INFO(s_tag,
                    "{} can't be disabled: mandatory {} needs it",
                    ScopeName(sequence, test),
                    ScopeName(by->fromSequence, by->fromTest));
        return false;
    }
    m_solution.SetTestEnable(sequence, test, enable);
    m_solution.ApplySelection(disabledUuts());
    ++m_solutionRevision;
    return true;
}

bool Orchestrator::setSequenceEnable(const std::string& sequence, bool enable)
{
    if (isRunning()) { return false; }
    std::lock_guard lock(m_solutionMutex);
    if (m_runActive) { return false; }
    if (!m_solution.sequences.contains(sequence)) { return false; }
    if (const auto by = enable ? std::nullopt : m_solution.RequiredBy(sequence)) {
        BR_LOG_INFO(s_tag,
                    "{} can't be disabled: mandatory {} needs it",
                    sequence,
                    ScopeName(by->fromSequence, by->fromTest));
        return false;
    }
    m_solution.SetSequenceEnable(sequence, enable);
    m_solution.ApplySelection(disabledUuts());
    ++m_solutionRevision;
    return true;
}

bool Orchestrator::isRunning() const
{
    using namespace std::chrono_literals;
    return m_running.valid() && m_running.wait_for(10us) == std::future_status::timeout;
}

bool Orchestrator::isGenerating() const
{
    using namespace std::chrono_literals;
    return m_generating.valid() && m_generating.wait_for(0s) == std::future_status::timeout;
}

[[nodiscard]] UutState Orchestrator::getUutState(std::size_t uut) const
{ return uut < m_uutStates.size() ? m_uutStates[uut] : UutState::Idle; }

// Callback setters wait for an in-flight generation, which may be calling the callback being replaced.
void Orchestrator::setLoadUserFunctions(const std::function<void(sol::state_view)>& callback)
{
    std::lock_guard lock(m_generateMutex);
    m_loadUserFunctions = callback;
}

void Orchestrator::setLoadUserBoards(const std::function<sol::table(sol::state_view)>& callback)
{
    std::lock_guard lock(m_generateMutex);
    m_loadUserBoards = callback;
}

void Orchestrator::setLoadUserValues(const std::function<sol::table(sol::state_view)>& callback)
{
    std::lock_guard lock(m_generateMutex);
    m_loadUserValues = callback;
}

void Orchestrator::setPopupImport(std::function<void(sol::state_view, std::size_t, Stage)> callback)
{
    std::lock_guard lock(m_generateMutex);
    m_popupImport = std::move(callback);
}

Report::Result Orchestrator::toProgressResult(std::string_view name, const sol::object& result)
{
    if (const auto text = result.as<std::optional<std::string>>()) {
        if (const auto value = Report::resultFromString(*text)) { return *value; }
    }
    // Never report an unknown result as a pass.
    BR_LOG_ERROR(s_tag, "Progress of '{}' has an unknown result", name);
    return Report::Result::Fail;
}

void Orchestrator::setProgressCallback(ProgressCallback callback)
{
    std::lock_guard lock(m_generateMutex);
    m_progressCallback = std::move(callback);
}
#pragma endregion

#pragma region Exclusive
void Orchestrator::importExclusive(sol::state_view lua, [[maybe_unused]] Stage stage)
{
    if (!m_exclusiveLock) { m_exclusiveLock = std::make_unique<std::mutex>(); }
    lua["__exclusive"] = [&](std::size_t index, sol::unsafe_function func) {
        FRASY_PROFILE_FUNCTION();
        m_exclusiveLock->lock();
        auto& mutex = m_exclusiveLockMap[index];
        m_exclusiveLock->unlock();
        std::lock_guard lock {mutex};
        return func();
    };
}
#pragma endregion

void Orchestrator::importOnce(sol::state_view lua, [[maybe_unused]] Stage stage)
{
    // Reset all the flags.
    {
        std::lock_guard lock {m_onceLock};
        m_onceFlagMap.clear();
    }
    lua["__once"] = [&](std::size_t index, sol::unsafe_function func) {
        FRASY_PROFILE_FUNCTION();
        std::lock_guard lock {m_onceLock};
        std::call_once(m_onceFlagMap[index], [&] { (void)func(); });
    };
}

#pragma region Log
void Orchestrator::importLog(sol::state_view lua, std::size_t uut, [[maybe_unused]] Stage stage)
{
    lua.script_file("lua/core/sdk/log.lua");
    lua["Log"]["C"] = [uut](const std::string& message) { BR_LOG_CRITICAL(std::format("UUT{}", uut), message); };
    lua["Log"]["E"] = [uut](const std::string& message) { BR_LOG_ERROR(std::format("UUT{}", uut), message); };
    lua["Log"]["W"] = [uut](const std::string& message) { BR_LOG_WARN(std::format("UUT{}", uut), message); };
    lua["Log"]["I"] = [uut](const std::string& message) { BR_LOG_INFO(std::format("UUT{}", uut), message); };
    lua["Log"]["D"] = [uut](const std::string& message) { BR_LOG_DEBUG(std::format("UUT{}", uut), message); };
    lua["Log"]["T"] = [uut](const std::string& message) { BR_LOG_TRACE(std::format("UUT{}", uut), message); };
}
#pragma endregion

#pragma region Populate Map
void Orchestrator::populateMap()
{
    m_map = {};
    for (auto& [k, v] : (*m_state)["Context"]["map"]["ibs"].get<sol::table>()) {
        // IBs defined in C++ (exposing a Lua::IbInfo as their `ib` field) are usertypes, not tables. They are not
        // CANopen nodes, so they are not part of the map.
        if (!v.is<sol::table>() || v.as<sol::table>()["ib"].get_type() != sol::type::table) {
            BR_LUA_DEBUG("Entry '{}' is not a Lua instrumentation board, skipping",
                         (*m_state)["tostring"](k).get<std::string>());
            continue;
        }
        auto ib         = v.as<sol::table>();
        auto name       = ib["ib"]["name"].get<std::string>();
        m_map.ibs[name] = IbView(static_cast<int>(ib["ib"]["kind"].get<std::size_t>()),
                                 static_cast<int>(ib["ib"]["nodeId"].get<std::size_t>()),
                                 ib["ib"]["name"].get<std::string>(),
                                 ib["ib"]["odPath"].get<std::string>(),
                                 ib["ib"]["od"].get<sol::table>());
    }

    for (auto& [k, v] : (*m_state)["Context"]["map"]["uuts"].get<sol::table>()) {
        m_map.uuts.emplace_back(v.as<std::size_t>());
    }

    if ((*m_state)["Context"]["team"]["hasTeam"].get<bool>()) {
        for (auto& [k, v] : (*m_state)["Context"]["team"]["teams"].get<sol::table>()) {
            auto team = v.as<std::vector<std::size_t>>();
            m_map.teams.emplace_back(team);
        }
    }
}
#pragma endregion

#pragma region Popup
void Orchestrator::renderPopups()
{
    std::lock_guard lock {(*m_popupMutex)};
    for (auto& [name, popup] : m_popups) {
        popup.Render();
    }
}

void Orchestrator::importPopup(sol::state_view lua, std::size_t uut, Stage stage)
{
    lua.new_usertype<ImPlotPoint>("ImPlotPoint",
                                  sol::call_constructor,
                                  sol::factories([](double x, double y) { return ImPlotPoint(x, y); }),
                                  "x",
                                  &ImPlotPoint::x,
                                  "y",
                                  &ImPlotPoint::y);
    lua.script_file("lua/core/sdk/popup.lua");
    lua["__popup"]            = lua.create_table();
    lua["__popup"]["Consume"] = [&, uut](sol::table builder) { m_popups[Popup::GetName(uut, builder)].Consume(); };
    if (stage == Stage::execution) {
        lua["__popup"]["Show"] = [&, uut](sol::table builder) {
            m_popupMutex->lock();
            auto [popup, success] = m_popups.try_emplace(Popup::GetName(uut, builder), uut, builder);
            m_popupMutex->unlock();
            popup->second.Routine();
            m_popupMutex->lock();
            auto inputs = popup->second.GetInputs();
            m_popups.erase(popup->first);
            m_popupMutex->unlock();
            return inputs;
        };
    }
    else if (stage == Stage::validation) {
        lua["__popup"]["Show"] = [&, uut](sol::table builder) {
            Popup popup = Popup(uut, builder);
            popup.Routine();
            auto inputs = popup.GetInputs();
            return inputs;
        };
    }
    else {
        lua["__popup"]["Show"] = [&, uut](sol::table builder) {
            Popup popup  = Popup(uut, builder);
            auto  inputs = popup.GetInputs();
            return inputs;
        };
    }
}
#pragma endregion

#pragma region Update UUT State
void Orchestrator::updateUutState(UutState state, bool force)
{
    std::vector<std::size_t> uuts;
    updateUutState(state, m_map.uuts, force);
}

void Orchestrator::updateUutState(UutState state, const std::vector<std::size_t>& uuts, bool force)
{
    for (auto uut : uuts) {
        if (m_uutStates[uut] == UutState::Disabled && !force) { continue; }
        m_uutStates[uut] = state;
    }
}
#pragma endregion
}    // namespace Frasy::Lua
