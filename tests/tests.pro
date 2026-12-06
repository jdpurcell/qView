QT += testlib

# The offscreen platform has no native NSView/QWindow handles.
macx {
    CONFIG += NO_COCOA
    DEFINES -= COCOA_LOADED
}

VERSION = 1.0
DEFINES += "VERSION=$$VERSION"

CONFIG += qt console warn_on depend_includepath testcase
CONFIG -= app_bundle

TEMPLATE = app

SOURCES += tst_qviewtests.cpp

INCLUDEPATH += ../src
include( ../src/src.pri )

SOURCES -= $$absolute_path(../src/main.cpp)
