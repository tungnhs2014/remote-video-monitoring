ADD_EXECUTABLE(camstream-camera-service-regression-test service_regression.cpp)

TARGET_COMPILE_FEATURES(camstream-camera-service-regression-test PRIVATE cxx_std_17)
TARGET_COMPILE_OPTIONS(camstream-camera-service-regression-test PRIVATE -Wall -Wextra -Wpedantic)
TARGET_LINK_LIBRARIES(camstream-camera-service-regression-test PRIVATE
    camstream::camera-service ${CMAKE_DL_LIBS})

ADD_TEST(NAME camera-service-regressions
    COMMAND camstream-camera-service-regression-test
        $<TARGET_FILE:camstream-camera-backend-simulated>
        $<TARGET_FILE:camstream-camera-backend-faults>
        $<TARGET_FILE:gstcamstreamsrc>)

ADD_TEST(NAME camera-service-diagnostic-simulated
    COMMAND camstream-service-diagnostic
        $<TARGET_FILE:camstream-camera-backend-simulated>
        $<TARGET_FILE:gstcamstreamsrc>
        simulated0 64 48 30 1 3 2)
