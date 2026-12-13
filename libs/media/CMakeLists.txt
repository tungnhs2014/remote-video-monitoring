FIND_PACKAGE(PkgConfig REQUIRED)
PKG_CHECK_MODULES(CAMSTREAM_GST_APP REQUIRED IMPORTED_TARGET GLOBAL gstreamer-app-1.0)

ADD_LIBRARY(camstream-media STATIC
    src/media_controller.cpp
    src/capture/capture.cpp
    src/scaler/scaler.cpp
    src/streaming/streaming.cpp)
ADD_LIBRARY(camstream::media ALIAS camstream-media)

TARGET_COMPILE_FEATURES(camstream-media PUBLIC cxx_std_17)
TARGET_COMPILE_OPTIONS(camstream-media PRIVATE -Wall -Wextra -Wpedantic)
# CameraService and the network tests consume the internal controller in this build tree.
TARGET_INCLUDE_DIRECTORIES(camstream-media PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>)
TARGET_LINK_LIBRARIES(camstream-media PUBLIC
    camstream::camera-hal gstcamstreamsrc PkgConfig::CAMSTREAM_GST
    PRIVATE camstream::common-log PkgConfig::CAMSTREAM_GST_APP)

IF(BUILD_TESTING)
    TARGET_COMPILE_DEFINITIONS(camstream-media PUBLIC CAMSTREAM_CONTROLLER_TESTING)
    TARGET_COMPILE_DEFINITIONS(camstream-media PUBLIC CAMSTREAM_PIPELINE_TESTING)
ENDIF()
