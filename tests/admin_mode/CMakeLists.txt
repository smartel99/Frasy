add_executable(FrasyTest_AdminMode
    admin_mode.cpp
)
target_link_libraries(FrasyTest_AdminMode PRIVATE Frasy GTest::gtest_main)
target_include_directories(FrasyTest_AdminMode PRIVATE ${CMAKE_CURRENT_LIST_DIR}/..)
gtest_discover_tests(FrasyTest_AdminMode)
