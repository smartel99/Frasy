/**
 * @file    test_console_policy.cpp
 * @author  Sam Martel
 * @date    2026-12-08
 * @brief   Unit tests for Frasy::consolePolicy.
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
#include "utils/cli/cli_args.h"
#include "utils/cli/console_policy.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {
struct PolicyCase {
    std::string          name;
    Frasy::CliArgs       args;
    Frasy::ConsolePolicy expected;
};

Frasy::CliArgs makeArgs(bool headless, bool mcpServer, bool mcpClient, bool verbose, int mcpPort = -1)
{
    Frasy::CliArgs args;
    args.headless  = headless;
    args.mcpServer = mcpServer;
    args.mcpClient = mcpClient;
    args.verbose   = verbose;
    args.mcpPort   = mcpPort;
    return args;
}

std::vector<PolicyCase> policyCases()
{
    // clang-format off: keep the table aligned
    return {
      {"Gui",                makeArgs(false, false, false, false),     {.logToConsole = false, .logToStderr = false, .detachConsole = true}},
      {"GuiVerbose",         makeArgs(false, false, false, true),      {.logToConsole = true,  .logToStderr = false, .detachConsole = false}},
      {"GuiMcpPort",         makeArgs(false, false, false, false, 0),  {.logToConsole = false, .logToStderr = false, .detachConsole = true}},
      {"Headless",           makeArgs(true,  false, false, false),     {.logToConsole = false, .logToStderr = true,  .detachConsole = false}},
      {"HeadlessVerbose",    makeArgs(true,  false, false, true),      {.logToConsole = true,  .logToStderr = true,  .detachConsole = false}},
      {"McpServer",          makeArgs(false, true,  false, false),     {.logToConsole = false, .logToStderr = true,  .detachConsole = false}},
      {"McpServerVerbose",   makeArgs(false, true,  false, true),      {.logToConsole = true,  .logToStderr = true,  .detachConsole = false}},
      {"McpClient",          makeArgs(false, false, true,  false),     {.logToConsole = false, .logToStderr = true,  .detachConsole = false}},
      {"McpClientVerbose",   makeArgs(false, false, true,  true),      {.logToConsole = true,  .logToStderr = true,  .detachConsole = false}},
    };
    // clang-format on
}

class ConsolePolicyTest : public ::testing::TestWithParam<PolicyCase> {};
}    // namespace

TEST_P(ConsolePolicyTest, MatchesMode)
{
    const auto& [name, args, expected] = GetParam();
    const auto policy                  = Frasy::consolePolicy(args);

    EXPECT_EQ(policy.logToConsole, expected.logToConsole);
    EXPECT_EQ(policy.logToStderr, expected.logToStderr);
    EXPECT_EQ(policy.detachConsole, expected.detachConsole);
}

INSTANTIATE_TEST_SUITE_P(Modes,
                         ConsolePolicyTest,
                         ::testing::ValuesIn(policyCases()),
                         [](const ::testing::TestParamInfo<PolicyCase>& info) { return info.param.name; });

TEST(ConsolePolicy, DefaultArgsAreSilentGui)
{
    const auto policy = Frasy::consolePolicy(Frasy::CliArgs {});

    EXPECT_FALSE(policy.logToConsole);
    EXPECT_TRUE(policy.detachConsole);
}

TEST(ConsolePolicy, VerboseFromCommandLineKeepsConsole)
{
    std::string        program = "frasy.exe";
    std::string        verbose = "--verbose";
    std::vector<char*> argv    = {program.data(), verbose.data()};

    const auto policy = Frasy::consolePolicy(Frasy::CliArgs::parse(static_cast<int>(argv.size()), argv.data()));

    EXPECT_TRUE(policy.logToConsole);
    EXPECT_FALSE(policy.logToStderr);
    EXPECT_FALSE(policy.detachConsole);
}
