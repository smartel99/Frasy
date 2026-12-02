/**
 * @file    Thread.h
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


#ifndef BRIGERAD_CORE_THREAD_H
#define BRIGERAD_CORE_THREAD_H

#ifdef _WIN32

#    include <fstream>
#    include <string_view>
#    include <thread>
#    include <utility>

#    include <cpptrace/from_current.hpp>

#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <processthreadsapi.h>
#    include <windows.h>

#    if __has_include(<pthread.h>)
#        include <pthread.h>
#    endif

#    define BR_BEGIN_GUARDED_SCOPE [&] {      \
    CPPTRACE_SEH_TRY {\
        [&] {\
            CPPTRACE_TRY

#    define BR_END_GUARDED_SCOPE                                                                                       \
        CPPTRACE_CATCH(std::exception& e)                                                                              \
        {                                                                                                              \
            ::Brigerad::_internalDoNotUse::addExceptionMessage(e);                                                     \
            ::Brigerad::_internalDoNotUse::printException(cpptrace::from_current_exception());                         \
        }                                                                                                              \
        }                                                                                                              \
        ();                                                                                                            \
        }                                                                                                              \
        CPPTRACE_SEH_EXCEPT(::Brigerad::_internalDoNotUse::parseFilter(GetExceptionCode()))                            \
        {                                                                                                              \
            ::Brigerad::_internalDoNotUse::printException(cpptrace::from_current_exception());                         \
        }                                                                                                              \
        }                                                                                                              \
        ();

namespace Brigerad {
constexpr bool IsPthread()
{
    return !std::same_as<decltype(std::declval<std::jthread>().native_handle()), HANDLE>;
}
#    if __has_include(<pthread.h>)
using ThreadHandle_t = pthread_t;
#    else
using ThreadHandle_t = HANDLE;
#    endif

bool SetThreadName(HANDLE thread, std::string_view name);
bool SetThreadPriority(HANDLE thread, int priority);
bool CancelSynchronousIo(ThreadHandle_t thread);

ThreadHandle_t GetCurrentThread();

namespace _internalDoNotUse {
/**
 * @brief Write crash reports to crash_report.txt. Without this call, a crash is only printed to stderr.
 * @param showDialog Show a modal dialog on a crash, before aborting. GUI only: nobody closes it elsewhere.
 */
bool initExceptionHandling(bool showDialog);
void addExceptionMessage(const std::exception& e);

int parseFilter(unsigned long code);
/// The first crashing thread prints the crash to stderr (and the report file), shows the dialog if enabled, then
/// aborts. Other crashing threads wait for that.
[[noreturn]] void printException(const cpptrace::stacktrace& trace);
}

/**
 * Creates a guarded thread that (should) catch all exceptions, including SEH exceptions.
 *
 * Demo code and explanation: https://rald.godbolt.org/z/sbWjPhqv7
 *
 * @tparam F Thread function
 * @tparam Args Arguments to pass to the thread function
 * @param f Thread function
 * @param args Arguments to pass to the thread function
 * @return The created thread object
 */
template<typename F, typename... Args>
std::jthread MakeThread(F&& f, Args&&... args)
{
    // If f takes a stop_token:
    if constexpr (std::is_invocable_v<F, std::stop_token, Args...>) {
        return std::jthread(
          [func = std::forward<F>(f), ... fargs = std::forward<Args>(args)](std::stop_token st) mutable {
              BR_BEGIN_GUARDED_SCOPE
              {
                  std::invoke(std::forward<F>(func), st, std::forward<Args>(fargs)...);
              }
              BR_END_GUARDED_SCOPE
          });
    }
    else {
        return std::jthread([func = std::forward<F>(f), ... fargs = std::forward<Args>(args)]() mutable {
            BR_BEGIN_GUARDED_SCOPE
            {
                std::invoke(std::forward<F>(func), std::forward<Args>(fargs)...);
            }
            BR_END_GUARDED_SCOPE
        });
    }
}

#    if __has_include(<pthread.h>)
bool SetThreadName(pthread_t thread, std::string_view name);
bool SetThreadPriority(pthread_t thread, int priority);
#    endif
}
#else
#    error Only supported on Windows!
#endif
#endif    // BRIGERAD_CORE_THREAD_H
