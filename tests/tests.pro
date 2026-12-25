QT += core testlib gui network widgets svg concurrent

!macx: error("Fovelle tests require macOS.")
!isEmpty(QMAKE_APPLE_DEVICE_ARCHS):!equals(QMAKE_APPLE_DEVICE_ARCHS, arm64): error("Fovelle tests require arm64.")
QMAKE_APPLE_DEVICE_ARCHS = arm64
QMAKE_MACOSX_DEPLOYMENT_TARGET = 15.0

LIBS += -framework Cocoa -framework CoreGraphics -framework ImageIO -framework CoreImage -framework Metal -framework QuartzCore -framework IOSurface -framework ColorSync -framework CoreServices -framework UniformTypeIdentifiers -framework ScreenCaptureKit -framework CoreMedia -framework CoreVideo

VERSION_FILE = $$clean_path($$PWD/../VERSION)
!exists($$VERSION_FILE) {
    error("Missing project version file: $$VERSION_FILE")
}
VERSION = $$cat($$VERSION_FILE, lines)
!contains(VERSION, ^[0-9]+\.[0-9]+\.[0-9]+$) {
    error("VERSION must contain exactly MAJOR.MINOR.PATCH without a v prefix")
}
DISTFILES += $$VERSION_FILE
DEFINES += "VERSION=$$VERSION"
DEFINES += VERSION_STRING=\\\"$$VERSION\\\"

CONFIG += qt console warn_on depend_includepath testcase c++17
DEFINES += FOVELLE_HDR_SURFACE_TESTING FOVELLE_MOVIE_TEST_METRICS
DEFINES += FOVELLE_TEST_FIXTURE_DIR=\\\"$$PWD/data\\\"
CONFIG -= app_bundle

TEMPLATE = app
OBJECTS_DIR = .obj
RESOURCES += ../resources/resources.qrc
HEADERS += remediation_tests.h

SOURCES += tst_qviewtests.cpp about_update_tests.mm trackpad_input.mm native_titlebar_probe.mm native_color_fixtures.mm performance_display_probe.mm

INCLUDEPATH += ../src
include( ../src/src.pri )

SOURCES -= $$absolute_path(../src/main.cpp)
