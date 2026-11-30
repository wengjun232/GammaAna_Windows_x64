# GammaSense 算法源码编译入口。
#
# 本目录保存能谱处理算法的开发态源码。c_port 是 C 语言实现，single 是合并后的
# 单文件形式，specpipe 与 scripts 是 Python 原型，config 是参数与核素线表，
# models 是效率与活度表，simdata 是模拟谱生成脚本。上位机工程在本目录的上一级，
# 界面编译时用的是 ../specpipe.c 与 ../specpipe.h。
#
# 构建 C 库只需要 GNU make、支持 C11 的 C 编译器与 Python 3，不需要 Qt 与 CMake。
# 命令行可覆盖 CC、CFLAGS、PYTHON、QMAKE 等变量。默认目标只在本目录 build 下写产物。
# 完整目标清单执行 make help 查看。

ifeq ($(origin CC),default)
  CC := gcc
endif
ifeq ($(origin AR),default)
  AR := ar
endif
ifeq ($(origin QMAKE),default)
  QMAKE := qmake
endif
PYTHON ?= python3
CFLAGS ?= -O2 -std=gnu11 -Wall -Wextra -Wno-unused-parameter -fPIC
CPPFLAGS ?=

BUILD ?= build
# 源码可能放在上位机工程内，也可能随绿色包放在发布仓库里，逐级向上找工程描述文件。
PARENT := $(abspath ..)
ifneq ($(wildcard $(PARENT)/GammaSense.pro),)
  APP_ROOT := $(PARENT)
else ifneq ($(wildcard $(PARENT)/../GammaSense.pro),)
  APP_ROOT := $(abspath $(PARENT)/..)
else ifneq ($(wildcard $(PARENT)/../../GammaSense.pro),)
  APP_ROOT := $(abspath $(PARENT)/../..)
else
  APP_ROOT := $(PARENT)
endif
APP_BUILD := $(BUILD)/app
JOBS := $(shell nproc 2>/dev/null || echo 2)

UNAME_S := $(shell uname -s 2>/dev/null || echo Unknown)
IS_WSL := $(shell grep -qi microsoft /proc/version 2>/dev/null && echo yes || echo no)

ifneq (,$(filter MINGW% MSYS% CYGWIN%,$(UNAME_S)))
  SHLIB := $(BUILD)/specpipe.dll
  SHLDFLAGS := -shared -Wl,--out-implib,$(BUILD)/libspecpipe.dll.a
  LM :=
  EXE := .exe
else
  SHLIB := $(BUILD)/libspecpipe.so
  SHLDFLAGS := -shared
  LM := -lm
  EXE :=
endif

INC := -Ic_port/include -Ic_port/src
C_SRCS := $(wildcard c_port/src/*.c)
C_OBJS := $(patsubst c_port/src/%.c,$(BUILD)/%.o,$(C_SRCS))
C_HDRS := c_port/include/specpipe.h c_port/src/sp_internal.h c_port/src/sp_nuclides_data.h

STATIC := $(BUILD)/libspecpipe.a
TEST_BIN := $(BUILD)/sp_test$(EXE)
SINGLE_TEST_BIN := $(BUILD)/sp_single_test$(EXE)
DEMO_BIN := $(BUILD)/sp_demo$(EXE)
SOURCE_ZIP ?= $(APP_ROOT)/dist/GammaSense_源码.zip

ifeq ($(IS_WSL),yes)
  SIM_SPE ?= /mnt/e/CZT_test/2026-10-20/Imdetek.Spe
  SIM_CSV ?= /mnt/c/Users/wengjun/WorkBuddy/2026-11-09-10-02-13/data/export/csv
else
  SIM_SPE ?= E:/CZT_test/2026-10-20/Imdetek.Spe
  SIM_CSV ?= C:/Users/wengjun/WorkBuddy/2026-11-09-10-02-13/data/export/csv
endif
SIM_OUT ?= $(APP_ROOT)/dist/Simdatas
SIM_PYTHON ?= $(PYTHON)

.PHONY: all lib check single single-check upstream-check \
	app app-local portable pipeline pipeline-help python-check \
	simdata dist clean help

.DEFAULT_GOAL := all

all: lib $(TEST_BIN) $(SINGLE_TEST_BIN) $(DEMO_BIN)
	@echo "构建完成，产物在 $(BUILD) 下。执行 make check 运行端到端对标"

lib: $(STATIC) $(SHLIB)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: c_port/src/%.c $(C_HDRS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(INC) -c $< -o $@

$(STATIC): $(C_OBJS) | $(BUILD)
	$(AR) rcs $@ $(C_OBJS)

$(SHLIB): $(C_OBJS) | $(BUILD)
	$(CC) $(SHLDFLAGS) -o $@ $(C_OBJS) $(LM)

$(TEST_BIN): c_port/tests/test_pipeline.c $(STATIC) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Ic_port/include -o $@ $< $(STATIC) $(LM)

$(SINGLE_TEST_BIN): c_port/tests/test_pipeline.c c_port/single/specpipe.c c_port/single/specpipe.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Ic_port/single -o $@ c_port/tests/test_pipeline.c c_port/single/specpipe.c $(LM)

$(DEMO_BIN): c_port/examples/console/main.c $(STATIC) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Ic_port/include -o $@ $< $(STATIC) $(LM)

# 两种源码形式各跑一遍端到端对标，输入是 c_port/tests/data 下的纯文本谱。
check: all
	@echo "分模块库端到端对标"
	./$(TEST_BIN) c_port/tests/data
	@echo "单文件形式端到端对标"
	./$(SINGLE_TEST_BIN) c_port/tests/data

# 修改 c_port/src 下的实现后用它重建 single，不要直接编辑生成结果。
single:
	$(PYTHON) c_port/tools/amalgamate.py

single-check:
	$(PYTHON) c_port/tools/amalgamate.py --check

# 上位机的 specpipe.c 含独立改动，只报告差异，不自动覆盖。
upstream-check:
	@src=$(APP_ROOT)/specpipe.c; \
	if [ ! -f "$$src" ]; then echo "找不到上位机 specpipe.c，跳过比对"; exit 0; fi; \
	n=$$(diff c_port/single/specpipe.c "$$src" 2>/dev/null | grep -c '^[<>]' || true); \
	echo "single 与 $$src 差异行数 $$n"; \
	if [ "$$n" -gt 0 ]; then echo "上位机版本含独立改动，合并前先逐项比对，不要整份覆盖"; fi

# Windows 绿色版沿用已验证的构建脚本，该脚本使用 Git Bash 路径，需在 Git Bash 下运行。
app:
	@if [ "$(IS_WSL)" = yes ]; then \
		echo "Windows 绿色版需在 Git Bash 下构建，WSL 环境请改用 make app-local"; exit 1; fi
	@test -f /e/_mca_qt_sdk/root/5.14.2/mingw73_64/bin/qmake.exe || { \
		echo "缺少 Windows Qt SDK /e/_mca_qt_sdk/root，或改用 make app-local"; exit 1; }
	bash $(APP_ROOT)/build_windows_portable.sh
	@echo "绿色版已生成在 dist/GammaSense_Windows_x64 与同名 zip"

portable: app

# 本机 Qt5 编译，需 Qt5Widgets、Qt5Charts 与 Qt5SerialPort 开发包。
app-local:
	@command -v $(QMAKE) >/dev/null 2>&1 || { echo "找不到 qmake: $(QMAKE)"; exit 1; }
	@if command -v pkg-config >/dev/null 2>&1; then \
		for m in Qt5Widgets Qt5Charts Qt5SerialPort; do \
			pkg-config --exists $$m || { echo "当前 Qt5 缺少 $$m，无法编译上位机"; exit 1; }; \
		done; \
	fi
	mkdir -p $(APP_BUILD)
	cd $(APP_BUILD) && $(QMAKE) $(APP_ROOT)/GammaSense.pro -config release -o Makefile.app
	$(MAKE) -C $(APP_BUILD) -f Makefile.app -j$(JOBS)
	@echo "可执行文件在 $(APP_BUILD)/GammaSense"

# Python 原型流水线。全量重跑需要外部 Geant4 谱目录 data/Geant4sim，
# 该目录不随源码分发，缺失时只可用 pipeline-help 查看目标说明。
pipeline:
	$(MAKE) -f Makefile.pipeline all

pipeline-help:
	$(MAKE) -f Makefile.pipeline help

# 纯语法检查，不写 pyc，不污染源码目录。
python-check:
	$(PYTHON) -c "import ast,pathlib; ds=('specpipe','scripts','simdata','c_port/tools'); fs=[p for d in ds for p in pathlib.Path(d).glob('*.py')]; [ast.parse(p.read_text(encoding='utf-8'),filename=str(p)) for p in fs]; print('Python 语法检查通过，共 %d 个文件' % len(fs))"

# 重新生成刻度谱与场景谱。脚本内三个绝对路径可由环境变量覆盖，
# WSL 下默认用 /mnt 挂载路径，Git Bash 下需传入盘符形式。
simdata:
	GAMMASENSE_MEASURED_SPE="$(SIM_SPE)" GAMMASENSE_CSV_ROOT="$(SIM_CSV)" \
	GAMMASENSE_SIM_OUT="$(SIM_OUT)" $(SIM_PYTHON) simdata/make_simdata.py

# 源码压缩包包含本目录与工程根的转发 Makefile，排除全部编译产物。
dist: python-check
	$(PYTHON) tools/pack_source.py --root $(APP_ROOT) --out "$(SOURCE_ZIP)"

clean:
	rm -rf $(BUILD)
	@echo "编译产物已清空，源码与配置保留"

help:
	@echo "GammaSense 算法源码构建"
	@echo ""
	@echo "目录  c_port     C 库开发态源码与单文件形式，含对标数据与接入示例"
	@echo "      specpipe  Python 四阶段原型，scripts 为分步驱动，config 为参数"
	@echo "      models    效率曲线与刻度源活度表"
	@echo "      simdata   模拟谱生成脚本与生成说明"
	@echo ""
	@echo "环境  WSL 与 Linux 可编译 C 库并运行对标；Windows 绿色版在 Git Bash 下构建"
	@echo "      依赖 GNU make、C11 编译器、Python 3；编译 C 库不需要 Qt 与 CMake"
	@echo ""
	@echo "  make                 编译静态库、共享库与三个可执行程序"
	@echo "  make lib             只编译静态库与共享库"
	@echo "  make check           两种源码形式各跑一次端到端对标"
	@echo "  make single          改动 src 后重建 single 下的合并文件"
	@echo "  make single-check    校验 single 与开发态源码是否一致"
	@echo "  make upstream-check  报告 single 与上位机 specpipe.c 的差异行数"
	@echo "  make python-check    检查全部 Python 源码语法"
	@echo "  make app             Git Bash 下重建 Windows 绿色版与 zip"
	@echo "  make app-local       用本机 Qt5 编译上位机，需 Charts 与 SerialPort"
	@echo "  make pipeline        运行 Python 四阶段流水线，需 data/Geant4sim"
	@echo "  make pipeline-help   查看 Python 流水线全部目标"
	@echo "  make simdata         重新生成 dist/Simdatas 下的谱文件"
	@echo "  make dist            打包源码到 dist/GammaSense_源码.zip"
	@echo "  make clean           清空 build 下的编译产物"
	@echo ""
	@echo "变量  make CC=clang check            更换编译器"
	@echo "      make CFLAGS='-O0 -g' check    更换编译选项"
	@echo "      make PYTHON=/path/python3 dist 更换解释器"
	@echo "      make SIM_OUT=/path/Simdatas simdata  更换模拟谱输出目录"
	@echo ""
	@echo "原有 CMake 构建方式保留在 c_port/CMakeLists.txt，接口契约见 c_port/DELIVERY.md"
	@echo "上位机工程由 GammaSense.pro 描述，工程根或发布仓库根的 Makefile 转发到本文件"
