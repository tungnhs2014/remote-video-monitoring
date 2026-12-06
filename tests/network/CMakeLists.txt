FIND_PACKAGE(PkgConfig REQUIRED)
PKG_CHECK_MODULES(CAMSTREAM_NETWORK_GST_APP REQUIRED IMPORTED_TARGET gstreamer-app-1.0)

ADD_EXECUTABLE(camstream-network-pipeline-test network_pipeline_test.cpp)

TARGET_COMPILE_FEATURES(camstream-network-pipeline-test PRIVATE cxx_std_17)
TARGET_COMPILE_OPTIONS(camstream-network-pipeline-test PRIVATE -Wall -Wextra -Wpedantic)
TARGET_LINK_LIBRARIES(camstream-network-pipeline-test PRIVATE
    camstream::camera-service PkgConfig::CAMSTREAM_NETWORK_GST_APP)
ADD_DEPENDENCIES(camstream-network-pipeline-test camstream-camera-backend-simulated gstcamstreamsrc)

ADD_TEST(NAME network-pipeline-regressions
    COMMAND camstream-network-pipeline-test
        $<TARGET_FILE:camstream-camera-backend-simulated>
        $<TARGET_FILE:gstcamstreamsrc>)
SET_TESTS_PROPERTIES(network-pipeline-regressions PROPERTIES TIMEOUT 45)

ADD_TEST(NAME network-missing-encoder
    COMMAND camstream-network-pipeline-test
        $<TARGET_FILE:camstream-camera-backend-simulated>
        $<TARGET_FILE:gstcamstreamsrc>
        --missing-encoder)
SET_TESTS_PROPERTIES(network-missing-encoder PROPERTIES TIMEOUT 10)
