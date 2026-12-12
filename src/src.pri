# Qt SVG supplies the SVG image-format plugin used by QImageReader.
QT += core gui network widgets svg
linux:QT += dbus

# Reserve 4 MiB of stack for deeply nested script evaluation
win32 {
    msvc: QMAKE_LFLAGS += /STACK:4194304
    mingw: QMAKE_LFLAGS += -Wl,--stack,4194304
}

SOURCES += \
    $$PWD/main.cpp \
    $$PWD/mainwindow.cpp \
    $$PWD/openwith.cpp \
    $$PWD/qvfileenumerator.cpp \
    $$PWD/qvgraphicsview.cpp \
    $$PWD/qvmenu.cpp \
    $$PWD/qvoptionsdialog.cpp \
    $$PWD/qvapplication.cpp \
    $$PWD/qvaboutdialog.cpp \
    $$PWD/qvrenamedialog.cpp \
    $$PWD/qvwelcomedialog.cpp \
    $$PWD/qvinfodialog.cpp \
    $$PWD/qvimagecore.cpp \
    $$PWD/qvimageloader.cpp \
    $$PWD/qvmovie.cpp \
    $$PWD/qvshortcutdialog.cpp \
    $$PWD/qvwindows11style.cpp \
    $$PWD/actionmanager.cpp \
    $$PWD/axislocker.cpp \
    $$PWD/logicalpixelfitter.cpp \
    $$PWD/scrollhelper.cpp \
    $$PWD/settingsmanager.cpp \
    $$PWD/shortcutmanager.cpp \
    $$PWD/simplefonticonengine.cpp \
    $$PWD/qvscriptrunner.cpp \
    $$PWD/simpscript.cpp \
    $$PWD/updatechecker.cpp

macx:!CONFIG(NO_COCOA):SOURCES += $$PWD/qvcocoafunctions.mm
win32:!CONFIG(NO_WIN32):SOURCES += $$PWD/qvwin32functions.cpp
linux:!CONFIG(NO_X11):SOURCES += $$PWD/qvlinuxx11functions.cpp

HEADERS += \
    $$PWD/mainwindow.h \
    $$PWD/openwith.h \
    $$PWD/qvfileenumerator.h \
    $$PWD/qvgraphicsview.h \
    $$PWD/qvmenu.h \
    $$PWD/qvnamespace.h \
    $$PWD/qvoptionsdialog.h \
    $$PWD/qvapplication.h \
    $$PWD/qvaboutdialog.h \
    $$PWD/qvrenamedialog.h \
    $$PWD/qvwelcomedialog.h \
    $$PWD/qvinfodialog.h \
    $$PWD/qvimagecore.h \
    $$PWD/qvimageloader.h \
    $$PWD/qvmovie.h \
    $$PWD/qvshortcutdialog.h \
    $$PWD/qvwindows11style.h \
    $$PWD/actionmanager.h \
    $$PWD/customcommand.h \
    $$PWD/axislocker.h \
    $$PWD/logicalpixelfitter.h \
    $$PWD/scrollhelper.h \
    $$PWD/settingsmanager.h \
    $$PWD/shortcutmanager.h \
    $$PWD/simplefonticonengine.h \
    $$PWD/qvscriptrunner.h \
    $$PWD/simpscript.h \
    $$PWD/updatechecker.h

macx:!CONFIG(NO_COCOA):HEADERS += $$PWD/qvcocoafunctions.h
win32:!CONFIG(NO_WIN32):HEADERS += $$PWD/qvwin32functions.h
linux:!CONFIG(NO_X11):HEADERS += $$PWD/qvlinuxx11functions.h

FORMS += \
    $$PWD/mainwindow.ui \
    $$PWD/qvopenwithdialog.ui \
    $$PWD/qvoptionsdialog.ui \
    $$PWD/qvaboutdialog.ui \
    $$PWD/qvwelcomedialog.ui \
    $$PWD/qvinfodialog.ui \
    $$PWD/qvshortcutdialog.ui
