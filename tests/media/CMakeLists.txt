ADD_TEST(NAME media-scaler-regressions
    COMMAND camstream-network-pipeline-test
        $<TARGET_FILE:camstream-camera-backend-simulated>
        $<TARGET_FILE:gstcamstreamsrc>
        --scaler)
SET_TESTS_PROPERTIES(media-scaler-regressions PROPERTIES TIMEOUT 20)

ADD_TEST(NAME media-capture-pipeline-regressions
    COMMAND camstream-network-pipeline-test
        $<TARGET_FILE:camstream-camera-backend-simulated>
        $<TARGET_FILE:gstcamstreamsrc>
        --capture)
SET_TESTS_PROPERTIES(media-capture-pipeline-regressions PROPERTIES TIMEOUT 20)

ADD_TEST(NAME media-scaler-negotiation-timeout
    COMMAND camstream-network-pipeline-test
        $<TARGET_FILE:camstream-camera-backend-faults>
        $<TARGET_FILE:gstcamstreamsrc>
        --scaler-timeout)
ADD_TEST(NAME media-scaler-missing-factory
    COMMAND camstream-network-pipeline-test
        $<TARGET_FILE:camstream-camera-backend-simulated>
        $<TARGET_FILE:gstcamstreamsrc>
        --scaler-missing)
ADD_TEST(NAME media-capture-missing-factory
    COMMAND camstream-network-pipeline-test
        $<TARGET_FILE:camstream-camera-backend-simulated>
        $<TARGET_FILE:gstcamstreamsrc>
        --capture-missing-sink)
SET_TESTS_PROPERTIES(media-scaler-negotiation-timeout media-scaler-missing-factory
    media-capture-missing-factory PROPERTIES TIMEOUT 10)

FIND_PACKAGE(PkgConfig REQUIRED)
PKG_CHECK_MODULES(CAMSTREAM_MEDIA_TEST_GST_APP REQUIRED IMPORTED_TARGET gstreamer-app-1.0)

ADD_EXECUTABLE(camstream-capture-request-test capture_request_test.cpp)
TARGET_COMPILE_OPTIONS(camstream-capture-request-test PRIVATE -Wall -Wextra -Wpedantic)
TARGET_LINK_LIBRARIES(camstream-capture-request-test PRIVATE
    camstream::media PkgConfig::CAMSTREAM_MEDIA_TEST_GST_APP)

ADD_TEST(NAME media-capture-request-regressions COMMAND camstream-capture-request-test)
SET_TESTS_PROPERTIES(media-capture-request-regressions PROPERTIES TIMEOUT 20)

IF(CAMSTREAM_ENABLE_GRPC)
    ADD_TEST(NAME media-grpc-loopback
        COMMAND camstream-grpc-integration-test
            $<TARGET_FILE:camstream-camera-backend-simulated>
            $<TARGET_FILE:gstcamstreamsrc>
            --media)
    SET_TESTS_PROPERTIES(media-grpc-loopback PROPERTIES TIMEOUT 25)

    ADD_EXECUTABLE(camstream-grpc-snapshot-test grpc_snapshot_test.cpp)
    TARGET_COMPILE_OPTIONS(camstream-grpc-snapshot-test PRIVATE -Wall -Wextra -Wpedantic)
    TARGET_LINK_LIBRARIES(camstream-grpc-snapshot-test PRIVATE
        camstream-grpc-adapter PkgConfig::CAMSTREAM_MEDIA_TEST_GST_APP ${CMAKE_DL_LIBS})
    FOREACH(scenario admission deadlines)
        ADD_TEST(NAME media-grpc-snapshot-${scenario}
            COMMAND camstream-grpc-snapshot-test
                $<TARGET_FILE:camstream-camera-backend-simulated>
                $<TARGET_FILE:gstcamstreamsrc>
                $<TARGET_FILE:camstream-camera-backend-faults>
                ${scenario})
        SET_TESTS_PROPERTIES(media-grpc-snapshot-${scenario} PROPERTIES TIMEOUT 25)
    ENDFOREACH()
ENDIF()
