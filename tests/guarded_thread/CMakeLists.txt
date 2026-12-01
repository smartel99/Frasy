add_executable(FrasyTest_GuardedThread test.cpp)
target_link_libraries(FrasyTest_GuardedThread PRIVATE Frasy GTest::gmock GTest::gtest_main)
target_include_directories(FrasyTest_GuardedThread PRIVATE ${CMAKE_CURRENT_LIST_DIR}/..)
# Timeout: a crash handler that blocks hangs the death test instead of failing it.
gtest_discover_tests(FrasyTest_GuardedThread PROPERTIES TIMEOUT 120)
