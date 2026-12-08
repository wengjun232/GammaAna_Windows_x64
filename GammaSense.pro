#QT       += core gui
QT       += core gui widgets charts serialport printsupport

greaterThan(QT_MAJOR_VERSION, 4): QT += widgets

TARGET = GammaSense
RESOURCES += GammaSense.qrc
win32: RC_FILE = GammaSense.rc

CONFIG += c++17

# The following define makes your compiler emit warnings if you use
# any Qt feature that has been marked deprecated (the exact warnings
# depend on your compiler). Please consult the documentation of the
# deprecated API in order to know how to port your code away from it.
DEFINES += QT_DEPRECATED_WARNINGS

# You can also make your code fail to compile if it uses deprecated APIs.
# In order to do so, uncomment the following line.
# You can also select to disable deprecated APIs only up to a certain version of Qt.
#DEFINES += QT_DISABLE_DEPRECATED_BEFORE=0x060000    # disables all the APIs deprecated before Qt 6.0.0

SOURCES += \
    deviceinfopage.cpp \
    main.cpp \
    mainwindow.cpp \
    mdssettingpage.cpp \
    protocolhelper.cpp \
    zoomchartview.cpp \
    specpipe.c \
    SpectrumEngine.cpp \
    SpectrumView.cpp \
    AnalysisPage.cpp \
    CalibrationDialog.cpp

HEADERS += \
    CztPeakFit.hpp \
    deviceinfopage.h \
    fitworker.h \
    mainwindow.h \
    mdssettingpage.h \
    protocolhelper.h \
    zoomchartview.h \
    specpipe.h \
    SpectrumEngine.h \
    SpectrumView.h \
    AnalysisPage.h \
    CalibrationDialog.h \
    spectrum_io.h

# 能谱分析内核为单个 C11 源文件，不改动工程原有的 C++ 标准设置。
# MinGW 的数学函数随运行时提供，只有 Linux 下需要显式链接 libm。
INCLUDEPATH += $$PWD
unix: LIBS += -lm

# Default rules for deployment.
qnx: target.path = /tmp/$${TARGET}/bin
else: unix:!android: target.path = /opt/$${TARGET}/bin
!isEmpty(target.path): INSTALLS += target
