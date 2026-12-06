ADD_LIBRARY(camstream-c11-linkage-probe STATIC c11_linkage_probe.c)

TARGET_COMPILE_FEATURES(camstream-c11-linkage-probe PRIVATE c_std_11)
TARGET_COMPILE_OPTIONS(camstream-c11-linkage-probe PRIVATE -Wall -Wextra -Wpedantic)

ADD_EXECUTABLE(camstream-language-linkage-test cpp17_linkage_test.cpp)

TARGET_COMPILE_FEATURES(camstream-language-linkage-test PRIVATE cxx_std_17)
TARGET_COMPILE_OPTIONS(camstream-language-linkage-test PRIVATE -Wall -Wextra -Wpedantic)
TARGET_LINK_LIBRARIES(camstream-language-linkage-test PRIVATE camstream-c11-linkage-probe)
ADD_TEST(NAME language-c11-cpp17-linkage COMMAND camstream-language-linkage-test)

IF(CAMSTREAM_M1_GSTREAMER_SMOKE)
    FIND_PACKAGE(PkgConfig REQUIRED)
    PKG_CHECK_MODULES(CAMSTREAM_TEST_GST REQUIRED IMPORTED_TARGET
        gobject-2.0
        gstreamer-1.0
        gstreamer-base-1.0
        gstreamer-video-1.0)

    ADD_EXECUTABLE(camstream-gstreamer-dependency-test gstreamer_dependency_test.c)

    TARGET_COMPILE_FEATURES(camstream-gstreamer-dependency-test PRIVATE c_std_11)
    TARGET_COMPILE_OPTIONS(camstream-gstreamer-dependency-test PRIVATE -Wall -Wextra -Wpedantic)
    TARGET_LINK_LIBRARIES(camstream-gstreamer-dependency-test PRIVATE PkgConfig::CAMSTREAM_TEST_GST)
    ADD_TEST(NAME gstreamer-dependency-smoke COMMAND camstream-gstreamer-dependency-test)
ENDIF()
