#!/usr/bin/env bash
# 在 WSL 下编译并运行 GammaSense。
# 依赖的 QtCharts / QtSerialPort 只下载解压到用户缓存，不写入系统目录，不需要 sudo。
set -euo pipefail

SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CACHE="$HOME/.cache/qt5extra"
ROOT="$CACHE/root"
BUILD="$HOME/.cache/mca_linux_build"
QTINC="$ROOT/usr/include/x86_64-linux-gnu/qt5"
QTLIB="$ROOT/usr/lib/x86_64-linux-gnu"
MODE="${1:-run}"

# 补齐 Qt 模块。deb 包只下载到缓存目录，再用 dpkg-deb 解包，不执行安装。
if [ ! -f "$QTLIB/libQt5Charts.so.5.15.3" ] || [ ! -f "$QTINC/QtCharts/QChartView" ]; then
    echo "Extracting QtCharts and QtSerialPort into $CACHE"
    mkdir -p "$CACHE/debs" "$ROOT"
    (
        cd "$CACHE/debs"
        apt-get download libqt5charts5 libqt5charts5-dev \
                         libqt5serialport5 libqt5serialport5-dev
    )
    for f in "$CACHE"/debs/*.deb; do
        dpkg-deb -x "$f" "$ROOT"
    done
fi

# 源码复制到纯 ASCII 路径，避开中文目录对 qmake 与 make 的影响。
mkdir -p "$BUILD/models" "$BUILD/resources"
cp -u "$SRC"/*.cpp "$SRC"/*.h "$SRC"/*.hpp "$SRC"/specpipe.c "$BUILD"/
cp -u "$SRC"/GammaSense.qrc "$BUILD"/
cp -u "$SRC"/resources/*.png "$BUILD"/resources/
cp -u "$SRC"/models/*.txt "$BUILD"/models/

# QtSerialPort 在 Linux 下没有 Windows 扩展的 Baud921600 枚举，
# 构建副本里换成等价数值，通讯参数保持一致。
sed -i 's/QSerialPort::Baud921600/921600/' "$BUILD/mainwindow.cpp"

# WSLg 虚拟屏幕为 1440x900，原窗口默认 1800x1200 会裁掉右侧按钮，
# 构建副本里改为适配屏幕的尺寸并最大化。
grep -q 'w.resize(1360' "$BUILD/main.cpp" || \
    sed -i '/MainWindow w;/a\    w.resize(1360, 820);' "$BUILD/main.cpp"
grep -q 'w.showMaximized' "$BUILD/main.cpp" || \
    sed -i 's/w\.show();/w.showMaximized();/' "$BUILD/main.cpp"

cat > "$BUILD/mca_linux.pro" <<EOF
QT += core gui widgets
TEMPLATE = app
CONFIG += c++17
TARGET = GammaSense
RESOURCES += GammaSense.qrc
INCLUDEPATH += $BUILD
INCLUDEPATH += $QTINC $QTINC/QtCharts $QTINC/QtSerialPort
LIBS += -L$QTLIB -lQt5Charts -lQt5SerialPort -lm
DEFINES += QT_DEPRECATED_WARNINGS
SOURCES += deviceinfopage.cpp main.cpp mainwindow.cpp mdssettingpage.cpp \\
           protocolhelper.cpp zoomchartview.cpp SpectrumEngine.cpp \\
           SpectrumView.cpp AnalysisPage.cpp CalibrationDialog.cpp specpipe.c
HEADERS += CztPeakFit.hpp deviceinfopage.h fitworker.h mainwindow.h \\
           mdssettingpage.h protocolhelper.h zoomchartview.h specpipe.h \\
           SpectrumEngine.h SpectrumView.h AnalysisPage.h \\
           CalibrationDialog.h spectrum_io.h
EOF

cd "$BUILD"
qmake mca_linux.pro -o Makefile > /dev/null
make -j"$(nproc)" > "$BUILD/build.log" 2>&1 || {
    tail -60 "$BUILD/build.log"
    exit 1
}
echo "Build OK: $BUILD/GammaSense"

if [ "$MODE" = "--build" ]; then
    exit 0
fi

export LD_LIBRARY_PATH="$QTLIB${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

if [ -z "${DISPLAY:-}" ] || [ "$MODE" = "--check" ]; then
    echo "Verifying startup with the offscreen platform"
    export QT_QPA_PLATFORM=offscreen
    timeout -s INT 5 ./GammaSense || true
    echo "Startup check finished"
    exit 0
fi

exec ./GammaSense
