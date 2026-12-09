#!/usr/bin/env bash
# 从本套源码重新构建 Windows 绿色版上位机。
#
# 前置条件：Qt 5.14.2 MinGW 7.3 SDK 已解压，默认位置 E:/_mca_qt_sdk/root。该 SDK 由 Qt
# 在线仓库的 qtbase、qtcharts、qtserialport、qttools、d3dcompiler_47、
# opengl32sw、mingwruntime 与 tools_mingw 组件解压合并得到，解压后需把
# 5.14.2/mingw73_64/mkspecs/qconfig.pri 中的 QT_LICHECK 行注释掉，本脚本会自动处理。
#
# 运行方式，在 Git Bash 或 WSL 下均可：
#   bash build_windows_portable.sh
#   mingw32-make.exe -f Makefile portable
# Windows 命令行下可双击 build.bat。WSL 下自动转交 Windows Git Bash，
# 源码与构建产物都留在 WSL 目录。
#
# 源码包解压到任意目录都能构建，位置由脚本自身所在目录推导。以下环境变量可覆盖默认值：
#   MCA_QT_SDK     Qt SDK 根目录
#   MCA_BUILD_DIR  纯 ASCII 的临时编译目录，MinGW 对中文路径支持不稳
#   MCA_OUT_DIR    绿色版输出目录
#   MCA_ZIP_PATH   绿色版压缩包路径
#   MCA_PYTHON     打包步骤使用的 Python 解释器
set -euo pipefail

SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# WSL 原生 bash 下 qmake 无法解析 UNC 工作目录，会触发路径断言。源码与产物
# 都留在 WSL，这里只把执行权转交 Windows Git Bash，由它通过 UNC 路径读写
# 同一套源码。Git Bash 自身的 /proc/version 是 MINGW64_NT，不会重复转交。
if [ -r /proc/version ] && grep -qi microsoft /proc/version; then
    win_bash=""
    for cand in "/mnt/c/Program Files/Git/bin/bash.exe" \
                /mnt/c/Users/*/.workbuddy/binaries/PortableGit/versions/*/bin/bash.exe; do
        if [ -x "$cand" ]; then win_bash="$cand"; break; fi
    done
    if [ -z "$win_bash" ]; then
        echo "未找到 Windows Git Bash，无法构建 Windows 绿色版"
        exit 1
    fi
    # UNC 目录上 MSYS 的 mkdir -p 会逐级尝试创建 //wsl.localhost 而失败，
    # 产物先写到 Windows 本地暂存目录，再复制回 WSL 的 dist。
    stage_win=/e/_mca_wsl_out
    stage_wsl=/mnt/e/_mca_wsl_out
    mkdir -p "$stage_wsl"
    unc_src="$(wslpath -w "$SRC" | tr '\\' '/')"
    "$win_bash" -c "cd \"$unc_src\" && MCA_OUT_DIR=$stage_win/GammaSense_Windows_x64 MCA_ZIP_PATH=$stage_win/GammaSense_Windows_x64.zip bash build_windows_portable.sh" || exit $?
    mkdir -p "$SRC/dist"
    cp -a "$stage_wsl"/. "$SRC/dist/"
    echo "绿色包已同步到 $SRC/dist"
    exit 0
fi

SDK="${MCA_QT_SDK:-/e/_mca_qt_sdk/root}"
BUILD="${MCA_BUILD_DIR:-/e/_mca_win_build}"
OUT="${MCA_OUT_DIR:-$SRC/dist/GammaSense_Windows_x64}"
ZIP="${MCA_ZIP_PATH:-$SRC/dist/GammaSense_Windows_x64.zip}"
PYTHON="${MCA_PYTHON:-python}"

# 经 mingw32-make 调用时，环境变量里的路径会被转成 E:/ 盘符形式，而 PATH
# 查找只认 /e/ 形式。这里统一归一，两种调用方式得到同样的构建结果。
if command -v cygpath >/dev/null 2>&1; then
    SRC="$(cygpath -u "$SRC")"
    SDK="$(cygpath -u "$SDK")"
    BUILD="$(cygpath -u "$BUILD")"
    OUT="$(cygpath -u "$OUT")"
    ZIP="$(cygpath -u "$ZIP")"
    # 双击 build.bat 传入的 MCA_PYTHON 是 Windows 盘符路径，转成 MSYS 形式才能执行
    case "$PYTHON" in
        *:*) PYTHON="$(cygpath -u "$PYTHON" 2>/dev/null || printf '%s' "$PYTHON")" ;;
    esac
fi
QT="$SDK/5.14.2/mingw73_64"
MINGW="$SDK/Tools/mingw730_64"

mkdir -p "$(dirname "$OUT")" "$(dirname "$ZIP")"

for f in "$QT/bin/qmake.exe" "$MINGW/bin/g++.exe" "$QT/bin/Qt5Core.dll"; do
    [ -f "$f" ] || { echo "缺少 SDK 文件: $f"; echo "当前 shell: $(uname -s 2>/dev/null || echo unknown)"; echo "可用 MCA_QT_SDK 指定 SDK 根目录"; exit 1; }
done
command -v "$PYTHON" >/dev/null 2>&1 || { echo "找不到 Python 解释器: $PYTHON"; echo "可用 MCA_PYTHON 指定 python.exe 的完整路径"; exit 1; }
"$PYTHON" -c "import sys, zipfile" >/dev/null 2>&1 || { echo "Python 解释器不可用: $PYTHON"; echo "可用 MCA_PYTHON 指定 python.exe 的完整路径"; exit 1; }

# 离线解压包没有 licheck.exe，关闭 qmake 的许可证自检
if grep -q '^QT_LICHECK' "$QT/mkspecs/qconfig.pri"; then
    sed -i 's/^QT_LICHECK/# QT_LICHECK/' "$QT/mkspecs/qconfig.pri"
fi

# 源码副本放到纯 ASCII 目录，MinGW 对中文路径支持不稳
mkdir -p "$BUILD/models" "$BUILD/resources"
cp "$SRC"/*.cpp "$SRC"/*.h "$SRC"/*.hpp "$SRC"/specpipe.c "$BUILD"/
cp "$SRC"/GammaSense.qrc "$SRC"/GammaSense.rc "$BUILD"/
# 工具栏图标已预渲染成 PNG，qrc 只引用 PNG。PNG 由 QtGui 内置解码，
# 绿色版不再依赖 Qt5Svg.dll 与 imageformats/qsvg.dll，精简 SDK 也能正常显示图标。
cp "$SRC"/resources/*.png "$SRC"/resources/GammaSense.ico "$BUILD"/resources/
cp "$SRC"/models/*.txt "$BUILD"/models/
cp "$SRC/GammaSense.pro" "$BUILD/mca_win.pro"
# Qt 5.14.2 的 QSerialPort 枚举没有 Baud921600，构建副本换成等价数值，通讯参数不变
sed -i 's/QSerialPort::Baud921600/921600/' "$BUILD/mainwindow.cpp"
sed -i '/MainWindow w;/a\    w.resize(1360, 820);' "$BUILD/main.cpp"
sed -i 's/w\.show();/w.showMaximized();/' "$BUILD/main.cpp"

export PATH="$MINGW/bin:$QT/bin:$PATH"
cd "$BUILD"
qmake.exe mca_win.pro -config release -o Makefile.win
mingw32-make.exe -f Makefile.win -j"$(nproc 2>/dev/null || echo 2)" > "$BUILD/build.log" 2>&1 || {
    tail -60 "$BUILD/build.log"
    exit 1
}

# 手工组装运行库。windeployqt 会把该 SDK 的 release 版 qwindows.dll 误判为 debug 插件，
# 因此按 PE 导入表收集，不调用 windeployqt。
mkdir -p "$OUT/platforms" "$OUT/styles" "$OUT/imageformats" "$OUT/models" "$OUT/calibration"
cp "$BUILD/release/GammaSense.exe" "$OUT/GammaSense.exe"

# 绿色包里的运行库若与 SDK 完全一致就不再覆盖。旧版程序正在运行时，
# Windows 会锁住已加载的 DLL，重复复制会报 Device or resource busy。
copy_if_changed() {
    if [ -f "$2" ] && cmp -s "$1" "$2"; then return 0; fi
    cp -p "$1" "$2"
}
for d in Qt5Core Qt5Gui Qt5Widgets Qt5Charts Qt5SerialPort Qt5PrintSupport \
         libEGL libGLESv2 d3dcompiler_47 opengl32sw \
         libgcc_s_seh-1 libstdc++-6 libwinpthread-1; do
    copy_if_changed "$QT/bin/$d.dll" "$OUT/$d.dll"
done
copy_if_changed "$QT/plugins/platforms/qwindows.dll" "$OUT/platforms/qwindows.dll"
copy_if_changed "$QT/plugins/styles/qwindowsvistastyle.dll" "$OUT/styles/qwindowsvistastyle.dll"
for f in "$QT"/plugins/imageformats/*.dll; do
    copy_if_changed "$f" "$OUT/imageformats/$(basename "$f")"
done
cp "$SRC"/models/*.txt "$OUT/models/"
cp "$SRC"/resources/GammaSense.png "$SRC"/resources/GammaSense.ico "$OUT/"

# 说明文档随源码一起提供，仓库里叫 README 或使用说明.txt 都能识别，
# 绿色包内统一写成 使用说明.txt，内容变化时同步，重复构建不留下旧版说明。
for guide in "使用说明.txt" README; do
    if [ -f "$SRC/$guide" ]; then
        copy_if_changed "$SRC/$guide" "$OUT/使用说明.txt"
        break
    fi
done

# 生成启动脚本并打包，文本内容统一用 CRLF
"$PYTHON" - "$(cygpath -w "$OUT")" "$(cygpath -w "$ZIP")" <<'PY'
import os, sys, zipfile
out, zippath = sys.argv[1], sys.argv[2]
bat = (
    '@echo off\r\n'
    'cd /d "%~dp0"\r\n'
    'if not exist "GammaSense.exe" goto missing\r\n'
    'start "" "GammaSense.exe"\r\n'
    'exit /b 0\r\n'
    ':missing\r\n'
    'echo ERROR: GammaSense.exe was not found in this folder.\r\n'
    'pause\r\n'
    'exit /b 1\r\n'
)
with open(os.path.join(out, 'Run_GammaSense.bat'), 'wb') as f:
    f.write(bat.encode('ascii'))
readme = os.path.join(out, '使用说明.txt')
if not os.path.exists(readme):
    print('警告: 使用说明.txt 缺失，请从源码包中取回')
base = os.path.dirname(out)
# 绿色包只收运行时文件，源码目录、构建入口与仓库元数据一律不进包。
# 输出目录内若被解压进同名文件夹，该副本同样排除，避免打进一套旧运行库。
skip_dirs = {'.git', 'algo_src', 'source', 'build', os.path.basename(out)}
skip_files = {'Makefile', 'build_windows_portable.sh', 'build.bat',
              'GammaSense_源码.zip', 'specpipe_calibration.bin'}
# 旧版绿色包把刻度结果放在程序根目录，新版本一律放 calibration 子目录。
# 清理历史遗留文件，避免升级后同时出现两套结果。
old_cal = os.path.join(out, 'specpipe_calibration.bin')
if os.path.exists(old_cal):
    os.remove(old_cal)
# calibration 目录只保留空目录结构，测试或运行时写入的刻度结果不随包发布。
cal_dir = os.path.join(out, 'calibration')
if os.path.isdir(cal_dir):
    for name in os.listdir(cal_dir):
        p = os.path.join(cal_dir, name)
        if os.path.isfile(p):
            os.remove(p)
with zipfile.ZipFile(zippath, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
    # 空目录也要进包，保证解包后 calibration 路径存在
    z.writestr(os.path.basename(out) + '/calibration/', '')
    for root, dirs, files in os.walk(out):
        dirs[:] = [d for d in dirs if d not in skip_dirs]
        for name in sorted(files):
            if name in skip_files:
                continue
            p = os.path.join(root, name)
            z.write(p, os.path.relpath(p, base).replace('\\', '/'))
with zipfile.ZipFile(zippath) as z:
    assert z.testzip() is None
    print('打包完成: %s (%d 个文件)' % (zippath, len(z.namelist())))
PY

echo "完成: $ZIP"
