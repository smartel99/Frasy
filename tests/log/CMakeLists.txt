add_executable(FrasyTest_Log
    log.cpp
)
target_link_libraries(FrasyTest_Log PRIVATE Frasy GTest::gtest_main)
target_include_directories(FrasyTest_Log PRIVATE ${CMAKE_CURRENT_LIST_DIR}/..)
gtest_discover_tests(FrasyTest_Log)
