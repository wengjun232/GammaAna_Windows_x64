# Qt5 工程用 qmake 时，在 .pro 文件里加入 include(路径/specpipe.pri)。
# 该形式把实现作为单个 C 源文件加入工程，不链接预编译库。
# 库源码按 C11 编写，此处不改工程的 C 标准设置，避免影响其他源文件。

INCLUDEPATH += $$PWD
HEADERS += $$PWD/specpipe.h
SOURCES += $$PWD/specpipe.c

win32-msvc* {
    # MSVC 不需要单独的数学库参数
} else {
    LIBS += -lm
}
