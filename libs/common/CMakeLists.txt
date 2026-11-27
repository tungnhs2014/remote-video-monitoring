ADD_LIBRARY(camstream-common-log STATIC src/log.c)
ADD_LIBRARY(camstream::common-log ALIAS camstream-common-log)

SET_TARGET_PROPERTIES(camstream-common-log PROPERTIES POSITION_INDEPENDENT_CODE ON)
TARGET_COMPILE_FEATURES(camstream-common-log PUBLIC c_std_11)
TARGET_COMPILE_OPTIONS(camstream-common-log PRIVATE -Wall -Wextra -Wpedantic)
TARGET_INCLUDE_DIRECTORIES(camstream-common-log PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

INSTALL(TARGETS camstream-common-log ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
INSTALL(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

IF(BUILD_TESTING)
    FIND_PACKAGE(Threads REQUIRED)

    ADD_EXECUTABLE(camstream-common-log-regression tests/log_regression.c)
    TARGET_COMPILE_OPTIONS(camstream-common-log-regression PRIVATE -Wall -Wextra -Wpedantic)
    TARGET_LINK_LIBRARIES(camstream-common-log-regression PRIVATE camstream::common-log Threads::Threads)
    ADD_TEST(NAME common-log-regressions COMMAND camstream-common-log-regression)

    ADD_EXECUTABLE(camstream-common-log-debug-regression tests/log_regression.c)
    TARGET_COMPILE_DEFINITIONS(camstream-common-log-debug-regression PRIVATE CAMSTREAM_ENABLE_DEBUG_LOG)
    TARGET_COMPILE_OPTIONS(camstream-common-log-debug-regression PRIVATE -Wall -Wextra -Wpedantic)
    TARGET_LINK_LIBRARIES(camstream-common-log-debug-regression PRIVATE camstream::common-log Threads::Threads)
    ADD_TEST(NAME common-log-debug-regressions COMMAND camstream-common-log-debug-regression)

    # Compile a test-only copy of the sink with a failing clock; production targets use the real clock.
    ADD_EXECUTABLE(camstream-common-log-clock-failure tests/log_regression.c src/log.c)
    TARGET_COMPILE_DEFINITIONS(camstream-common-log-clock-failure PRIVATE
        CAMSTREAM_TEST_CLOCK_FAILURE clock_gettime=camstream_test_clock_gettime)
    TARGET_COMPILE_OPTIONS(camstream-common-log-clock-failure PRIVATE -Wall -Wextra -Wpedantic)
    TARGET_LINK_LIBRARIES(camstream-common-log-clock-failure PRIVATE Threads::Threads)
    TARGET_INCLUDE_DIRECTORIES(camstream-common-log-clock-failure PRIVATE include)
    ADD_TEST(NAME common-log-clock-failure COMMAND camstream-common-log-clock-failure)
ENDIF()
