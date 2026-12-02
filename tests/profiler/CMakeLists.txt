add_executable(FrasyTest_Profiler test.cpp)
target_link_libraries(FrasyTest_Profiler PRIVATE Frasy GTest::gtest_main)
target_include_directories(FrasyTest_Profiler PRIVATE ${CMAKE_CURRENT_LIST_DIR}/..)
# Lock: Log::Init() rotates logs/frasy/log.json in the working directory. A failed rotation skips the tests.
gtest_discover_tests(FrasyTest_Profiler PROPERTIES RESOURCE_LOCK profiler_log)
