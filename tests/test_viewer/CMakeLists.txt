add_executable(FrasyTest_TestViewer
    rules.cpp
)
target_link_libraries(FrasyTest_TestViewer PRIVATE Frasy GTest::gtest_main)
target_include_directories(FrasyTest_TestViewer PRIVATE ${CMAKE_CURRENT_LIST_DIR}/..)
gtest_discover_tests(FrasyTest_TestViewer)
