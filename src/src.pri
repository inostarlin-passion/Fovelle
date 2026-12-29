INCLUDEPATH += $$PWD
LIBS += -framework Accelerate -framework MetalPerformanceShaders -framework VideoToolbox -framework CoreMedia -framework CoreVideo
SOURCES += $$PWD/videotrack.mm $$PWD/metalvector.mm

SOURCES += \
    $$PWD/main.cpp \
    $$PWD/mainwindow.cpp \
    $$PWD/openwith.cpp \
    $$PWD/qvfileenumerator.cpp \
    $$PWD/qvgraphicsview.cpp \
    $$PWD/qvcomparison.cpp \
    $$PWD/qvpngthumbnail.cpp \
    $$PWD/qvthumbnailstrip.cpp \
    $$PWD/qvgraphicsimageitem.cpp \
    $$PWD/qvmenu.cpp \
    $$PWD/qvoptionsdialog.cpp \
    $$PWD/qvapplication.cpp \
    $$PWD/qvaboutdialog.cpp \
    $$PWD/qvrenamedialog.cpp \
    $$PWD/qvinfodialog.cpp \
    $$PWD/colorinformation.cpp \
    $$PWD/svgcolor.cpp \
    $$PWD/qvimagecore.cpp \
    $$PWD/qvimageloader.cpp \
    $$PWD/gifpreview.cpp \
    $$PWD/qvmovie.cpp \
    $$PWD/qvshortcutdialog.cpp \
    $$PWD/actionmanager.cpp \
    $$PWD/axislocker.cpp \
    $$PWD/logicalpixelfitter.cpp \
    $$PWD/scrollhelper.cpp \
    $$PWD/settingsmanager.cpp \
    $$PWD/shortcutmanager.cpp \
    $$PWD/simplefonticonengine.cpp \
    $$PWD/updatechecker.cpp \
    $$PWD/nativedialogs.cpp

SOURCES += \
    $$PWD/axrpreview.mm \
    $$PWD/cocoahdr.mm \
    $$PWD/cocoaimagedecoder.mm \
    $$PWD/cocoaimageutils.mm \
    $$PWD/cocoametalrenderer.mm \
    $$PWD/cocoatrackpad.mm \
    $$PWD/cocoawindow.mm \
    $$PWD/heifsequence.mm \
    $$PWD/rawpreview.mm

FOVELLE_HEIF_CODEC_PRI = $$(FOVELLE_HEIF_CODEC_PRI)
isEmpty(FOVELLE_HEIF_CODEC_PRI): FOVELLE_HEIF_CODEC_PRI = $$clean_path($$PWD/../build/FovelleHeifCodecs-Release.pri)
!include($$FOVELLE_HEIF_CODEC_PRI): error("Build the CMake heif target first and set FOVELLE_HEIF_CODEC_PRI to the generated codec include file.")

HEADERS += \
    $$PWD/mainwindow.h \
    $$PWD/openwith.h \
    $$PWD/qvfileenumerator.h \
    $$PWD/cocoatrackpad.h \
    $$PWD/panframetiming.h \
    $$PWD/qvgraphicsview.h \
    $$PWD/qvcomparison.h \
    $$PWD/qvpngthumbnail.h \
    $$PWD/qvthumbnailstrip.h \
    $$PWD/qvgraphicsimageitem.h \
    $$PWD/qvmenu.h \
    $$PWD/qvnamespace.h \
    $$PWD/qvoptionsdialog.h \
    $$PWD/qvapplication.h \
    $$PWD/qvaboutdialog.h \
    $$PWD/fileversion.h \
    $$PWD/qvrenamedialog.h \
    $$PWD/qvinfodialog.h \
    $$PWD/colorinformation.h \
    $$PWD/svgcolor.h \
    $$PWD/qvimagecore.h \
    $$PWD/qvimageloader.h \
    $$PWD/gifpreview.h \
    $$PWD/qvmovie.h \
    $$PWD/qvshortcutdialog.h \
    $$PWD/actionmanager.h \
    $$PWD/axislocker.h \
    $$PWD/logicalpixelfitter.h \
    $$PWD/scrollhelper.h \
    $$PWD/settingsmanager.h \
    $$PWD/shortcutmanager.h \
    $$PWD/simplefonticonengine.h \
    $$PWD/updatechecker.h \
    $$PWD/nativedialogs.h

HEADERS += $$PWD/qvcocoafunctions.h

FORMS += \
    $$PWD/mainwindow.ui \
    $$PWD/qvoptionsdialog.ui \
    $$PWD/qvaboutdialog.ui \
    $$PWD/qvinfodialog.ui \
    $$PWD/qvshortcutdialog.ui

include($$PWD/../dist/mac/sparkle.pri)

CONFIG += link_pkgconfig
PKGCONFIG += libpng libwebp libwebpdemux libwebpmux libraw_r
INCLUDEPATH += $$system(pkg-config --variable=includedir libraw_r)
LIBS += -lz

SOURCES += \
    $$PWD/urldownload.cpp \
    $$PWD/asyncwork.cpp \
    $$PWD/conversiondialog.cpp \
    $$PWD/conversioncommand.cpp \
    $$PWD/conversionexecution.cpp \
    $$PWD/conversioninternals.cpp \
    $$PWD/conversionlimits.cpp \
    $$PWD/conversionplanning.cpp \
    $$PWD/conversionprocess.cpp \
    $$PWD/conversionprotocol.cpp \
    $$PWD/fileoperations.cpp \
    $$PWD/filenavigation.cpp \
    $$PWD/iconcache.cpp \
    $$PWD/imagecoresettings.cpp \
    $$PWD/imagedecoding.cpp \
    $$PWD/imageformats.cpp \
    $$PWD/nativeimagepresentation.cpp \
    $$PWD/viewportpolicy.cpp \
    $$PWD/windowsession.cpp
CONVERSION_CODEC_SOURCE = $$PWD/imageconversioncodecs.mm
conversion_codec.input = CONVERSION_CODEC_SOURCE
conversion_codec.output = $$OBJECTS_DIR/imageconversioncodecs.o
conversion_codec.commands = $$QMAKE_CXX -c -x objective-c++ -fobjc-arc $(CXXFLAGS) $(INCPATH) ${QMAKE_FILE_IN} -o ${QMAKE_FILE_OUT}
conversion_codec.variable_out = OBJECTS
conversion_codec.CONFIG += target_predeps
QMAKE_EXTRA_COMPILERS += conversion_codec
HEADERS += $$PWD/urldownload.h $$PWD/asyncwork.h $$PWD/imageconversion.h $$PWD/conversiondialog.h
