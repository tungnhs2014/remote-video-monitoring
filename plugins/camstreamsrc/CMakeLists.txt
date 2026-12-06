FIND_PACKAGE(PkgConfig REQUIRED)
PKG_CHECK_MODULES(CAMSTREAM_GST REQUIRED IMPORTED_TARGET GLOBAL
    gobject-2.0
    gstreamer-1.0
    gstreamer-base-1.0)

ADD_LIBRARY(gstcamstreamsrc SHARED src/camstreamsrc.c)

TARGET_COMPILE_FEATURES(gstcamstreamsrc PRIVATE c_std_11)
TARGET_COMPILE_OPTIONS(gstcamstreamsrc PRIVATE -Wall -Wextra -Wpedantic)
TARGET_COMPILE_DEFINITIONS(gstcamstreamsrc PRIVATE PACKAGE="remote-video-monitoring")
TARGET_INCLUDE_DIRECTORIES(gstcamstreamsrc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
TARGET_LINK_LIBRARIES(gstcamstreamsrc PRIVATE
    PkgConfig::CAMSTREAM_GST camstream::camera-hal camstream::common-log)
SET_TARGET_PROPERTIES(gstcamstreamsrc PROPERTIES OUTPUT_NAME gstcamstreamsrc)

INSTALL(TARGETS gstcamstreamsrc LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/gstreamer-1.0 COMPONENT Runtime)
INSTALL(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

OPTION(CAMSTREAM_M4_SESSION_SMOKE "Build the optional session-owner diagnostic harness" OFF)
IF(CAMSTREAM_M4_SESSION_SMOKE)
    ADD_EXECUTABLE(camstream-session-diagnostic tests/session_diagnostic.c)

    TARGET_COMPILE_FEATURES(camstream-session-diagnostic PRIVATE c_std_11)
    TARGET_COMPILE_OPTIONS(camstream-session-diagnostic PRIVATE -Wall -Wextra -Wpedantic)
    TARGET_LINK_LIBRARIES(camstream-session-diagnostic PRIVATE
        gstcamstreamsrc PkgConfig::CAMSTREAM_GST camstream::camera-hal)

    INSTALL(TARGETS camstream-session-diagnostic RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
ENDIF()

IF(BUILD_TESTING)
    TARGET_COMPILE_DEFINITIONS(gstcamstreamsrc PRIVATE CAMSTREAM_SOURCE_TESTING)
    ADD_SUBDIRECTORY(tests)
ENDIF()
