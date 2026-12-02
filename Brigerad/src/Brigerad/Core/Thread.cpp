/**
 * @file    Thread.cpp
 * @author  Sam Martel
 * @date    2026-02-14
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
#include "Thread.h"

#include <Brigerad/Core/Log.h>
#include <Brigerad/Utils/dialogs/error.h>

#include <cpptrace/formatting.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <format>
#include <iostream>
#include <string>

namespace Brigerad {
namespace {
std::wstring utf8_to_wstring(std::string_view s)
{
    if (s.empty()) { return {}; }

    int needed = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) { return {}; }

    std::wstring out(static_cast<size_t>(needed), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}
}    // namespace

namespace _internalDoNotUse {
namespace {
constexpr std::string_view s_stacktraceHeader = "\nStack trace (most recent call first):\n";

/// Fixed storage: describing a crash never allocates nor overflows, whether initExceptionHandling() ran or not.
class CrashMessage {
public:
    template<typename... Args>
    void set(std::format_string<Args...> format, Args&&... args)
    {
        const auto result = std::format_to_n(m_text.data(), m_text.size(), format, std::forward<Args>(args)...);
        m_size            = std::min(static_cast<std::size_t>(result.size), m_text.size());
    }

    [[nodiscard]] std::string_view view() const { return {m_text.data(), m_size}; }

private:
    std::array<char, 1024> m_text {};
    std::size_t            m_size = 0;
};

//! Per thread: set while filtering or catching, before the crash is claimed.
thread_local CrashMessage  t_crashMessage;
std::ofstream              s_crashReportFile;
bool                       s_showDialog     = false;
std::atomic<unsigned long> s_crashingThread = 0;

/// Raw write to stderr: works while the C++ streams or the heap may be broken.
void writeStderr(std::string_view text)
{
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}

[[noreturn]] void terminate()
{
    // Without this, Debug builds show the CRT's "abort() has been called" dialog, which nobody closes off GUI.
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::abort();
}

/// The first crashing thread reports, then aborts. Called once unwound: others wait for the abort without holding
/// anything they faulted with.
void claimCrash()
{
    const unsigned long self     = GetCurrentThreadId();
    unsigned long       expected = 0;
    if (s_crashingThread.compare_exchange_strong(expected, self)) { return; }
    if (expected == self) {
        writeStderr("\nCrashed again while reporting a crash.\n");
        terminate();
    }
    Sleep(INFINITE);
}

void writeReport(const cpptrace::stacktrace& trace)
{
    auto formatter = cpptrace::formatter {}
                       .header(std::format("{}{}", t_crashMessage.view(), s_stacktraceHeader))
                       .hide_exception_machinery(true)
                       .symbols(cpptrace::formatter::symbol_mode::pretty)
                       .snippets(true);

    formatter.print(std::cerr, trace);
    std::cerr.flush();
    if (s_crashReportFile.is_open()) {
        formatter.print(s_crashReportFile, trace);
        s_crashReportFile.close();
    }
    // GUI only: elsewhere (headless, MCP, tests) a modal dialog would block the process with nobody to close it.
    if (s_showDialog) {
        FatalErrorDialog(
          "A crash occurred!", "{}, Please send the crash_report.txt file to the developers.", t_crashMessage.view());
    }
}

void setCrashMessage(std::string_view message)
{
    t_crashMessage.set("{}", message);
}
}    // namespace

bool initExceptionHandling(bool showDialog)
{
    s_crashReportFile = std::ofstream {"crash_report.txt"};
    BR_CORE_ASSERT(s_crashReportFile.is_open(), "Unable to open crash report file!");
    s_showDialog = showDialog;
    // Off GUI, a crash outside the guarded scopes must not wait on Windows' error dialog either.
    if (!showDialog) { SetErrorMode(GetErrorMode() | SEM_NOGPFAULTERRORBOX); }
    return true;
}

void addExceptionMessage(const std::exception& e)
{
    t_crashMessage.set("Unhandled exception: {}", e.what());
}

int parseFilter(unsigned long code)
{
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION: setCrashMessage("Access Violation"); return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
            setCrashMessage("Array Bounds Exceeded");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_BREAKPOINT: setCrashMessage("Breakpoint Hit"); return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_DATATYPE_MISALIGNMENT:
            setCrashMessage("Datatype Misalignment");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_FLT_DENORMAL_OPERAND:
            setCrashMessage("Floating Point Denormal Operand");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:
            setCrashMessage("Floating Point Divide by Zero");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_FLT_INEXACT_RESULT:
            setCrashMessage("Floating Point Inexact Result");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_FLT_INVALID_OPERATION:
            setCrashMessage("Floating Point Invalid Operation");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_FLT_OVERFLOW: setCrashMessage("Floating Point Overflow"); return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_FLT_STACK_CHECK:
            setCrashMessage("The stack overflowed or underflowed as the result of a floating-point operation.");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_FLT_UNDERFLOW:
            setCrashMessage(
              "The exponent of a floating-point operation is less than the magnitude allowed by the "
              "corresponding type.");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_ILLEGAL_INSTRUCTION: setCrashMessage("Illegal Instruction"); return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_IN_PAGE_ERROR:
            setCrashMessage(
              "Thread tried accessing a page that was not present, and the system was unable to load the page.");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
            setCrashMessage("Integer Division by Zero");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_INT_OVERFLOW:
            setCrashMessage(
              "The result of an integer operation cause a carry out of the most significant bit of the result");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_INVALID_DISPOSITION:
            setCrashMessage("EXCEPTION_INVALID_DISPOSITION (If you see this, good luck lmao)");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_NONCONTINUABLE_EXCEPTION:
            setCrashMessage("Thread tried to continue execution after a noncontinuable exception occurred.");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_PRIV_INSTRUCTION:
            setCrashMessage(
              "Thread tried to execute an instruction whose operation is not allowed in the current machine mode.");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_SINGLE_STEP:
            setCrashMessage(
              "A trace trap or other single-instruction mechanism signaled that one instruction has "
              "been executed. (If you see this, wtf?)");
            return EXCEPTION_EXECUTE_HANDLER;
        case EXCEPTION_STACK_OVERFLOW:
            setCrashMessage("The thread used up its stack");
            return EXCEPTION_EXECUTE_HANDLER;
        default: t_crashMessage.set("Unknown Exception: 0x{:x}", code); return EXCEPTION_EXECUTE_HANDLER;
    }
}

[[noreturn]] void printException(const cpptrace::stacktrace& trace)
{
    claimCrash();
    // No objects to unwind here (C2712): reporting lives in writeReport(). A crash while reporting still aborts.
    __try {
        writeReport(trace);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        writeStderr("\nCrashed again while reporting a crash.\n");
    }
    terminate();
}
}    // namespace _internalDoNotUse

bool SetThreadName(HANDLE thread, std::string_view name)
{
    if (thread == nullptr) { return false; }

    const std::wstring wname = utf8_to_wstring(name);
    if (wname.empty() && !name.empty()) { return false; }

    return SUCCEEDED(SetThreadDescription(thread, wname.c_str()));
}

bool SetThreadPriority(HANDLE thread, int priority)
{
    return ::SetThreadPriority(thread, priority) != 0;
}

bool CancelSynchronousIo(ThreadHandle_t thread)
{
#if __has_include(<pthread.h>)
    BR_CORE_WARN("CancelSynchronousIo not implemented for POSIX!");
    return false;
#else
    return ::CancelSynchronousIo(thread) == 0;
#endif
}

ThreadHandle_t GetCurrentThread()
{
#if __has_include(<pthread.h>)
    return pthread_self();
#else
    return ::GetCurrentThread();
#endif
}


#if __has_include(<pthread.h>)
bool SetThreadName(pthread_t thread, std::string_view name)
{
    // Many platforms limit to 16 bytes including null terminator (Linux).
    char buf[16] {};
    if (!name.empty()) {
        std::strncpy(&buf[0], name.data(), sizeof(buf) - 1);
        buf[sizeof(buf) - 1] = '\0';
    }

    return ::pthread_setname_np(thread, &buf[0]) == 0;
}

bool SetThreadPriority(pthread_t thread, int priority)
{
    return false;    // lmao
}
#endif
}    // namespace Brigerad
