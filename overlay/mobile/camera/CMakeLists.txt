# OmarchyCamera is a QML module with a portable libcamera backend and
# an optional socket bridge to the OnePlus 13 camera service. Building it
# on a host requires no Android vendor libraries.
cmake_minimum_required(VERSION 3.21)
project(omarchy-camera LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Quick Qml Concurrent)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBCAMERA REQUIRED IMPORTED_TARGET libcamera)
pkg_check_modules(GLES REQUIRED IMPORTED_TARGET egl glesv2)
pkg_check_modules(EXIV2 IMPORTED_TARGET exiv2)
# Photos cut to a shape without decoding them (libjpeg-turbo 3's transform).
pkg_check_modules(TURBOJPEG REQUIRED IMPORTED_TARGET libturbojpeg>=3.0)
# Video recording, when GStreamer is there; its encoders are found at run time.
pkg_check_modules(GSTREAMER IMPORTED_TARGET gstreamer-1.0 gstreamer-app-1.0 gstreamer-tag-1.0
                  gstreamer-video-1.0 gstreamer-allocators-1.0)

qt_standard_project_setup(REQUIRES 6.5)

qt_add_qml_module(omarchycamera
    URI OmarchyCamera
    VERSION 1.0
    PLUGIN_TARGET omarchycamera
    SOURCES
        src/framequeue.h
        src/camerabackend.h
        src/camerasession.h src/camerasession.cpp
        src/stockbridge.h
        src/stockcamera.h src/stockcamera.cpp
        src/stockapsjob.h src/stockapsjob.cpp
        src/viewfinder.h src/viewfinder.cpp
        src/stillwriter.h src/stillwriter.cpp
        src/dngwriter.h src/dngwriter.cpp
        src/longexposure.h src/longexposure.cpp
        src/panorama.h src/panorama.cpp
        src/documentscanner.h src/documentscanner.cpp
        src/imageblur.h
        src/portrait.h src/portrait.cpp
        src/tiltshift.h src/tiltshift.cpp
        src/idphoto.h src/idphoto.cpp
        src/motionphoto.h src/motionphoto.cpp
        src/watermark.h src/watermark.cpp
        src/hires.h src/hires.cpp
        src/gpuawake.h
        src/codescanner.h src/codescanner.cpp
        src/dualcamera.h src/dualcamera.cpp
        src/dualcompose.h src/dualcompose.cpp
        src/rawmerge.h src/rawmerge.cpp
        src/videorecorder.h src/videorecorder.cpp
        src/videoplayer.h src/videoplayer.cpp
)

# The viewfinder's two-plane YUV shaders, compiled with qsb (see the sources).
qt_add_resources(omarchycamera "shaders"
    PREFIX "/omarchycamera"
    FILES shaders/yuv.vert.qsb shaders/yuv.frag.qsb
)

# QR codes in the viewfinder: quirc (ISC, src/quirc/README.md), as it came.
add_library(quirc STATIC src/quirc/decode.c src/quirc/identify.c src/quirc/quirc.c src/quirc/version_db.c)
set_target_properties(quirc PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(quirc PUBLIC src/quirc)

target_link_libraries(omarchycamera PRIVATE
    Qt6::Core Qt6::Gui Qt6::Quick Qt6::Qml Qt6::Concurrent
    PkgConfig::LIBCAMERA PkgConfig::GLES PkgConfig::TURBOJPEG quirc)

# The generated QML type registrations include the headers by bare name.
target_include_directories(omarchycamera PRIVATE src)

# libcamera's Signal has a member named emit, which Qt's keyword macros break.
target_compile_definitions(omarchycamera PRIVATE QT_NO_KEYWORDS)

if(EXIV2_FOUND)
    target_link_libraries(omarchycamera PRIVATE PkgConfig::EXIV2)
    target_compile_definitions(omarchycamera PRIVATE HAVE_EXIV2)
endif()

if(GSTREAMER_FOUND)
    target_link_libraries(omarchycamera PRIVATE PkgConfig::GSTREAMER)
    target_compile_definitions(omarchycamera PRIVATE HAVE_GSTREAMER)
endif()
