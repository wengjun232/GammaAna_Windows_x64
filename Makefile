# GammaSense 完整源码构建入口。
#
# 默认目标 portable 从本目录源码产出整套 Windows 绿色版，包含 exe、Qt 运行库、
# 插件、模型表、图标、启动脚本、使用说明与同名压缩包。
# 构建脚本 build_windows_portable.sh 需要 Git Bash 与 Qt 5.14.2 MinGW 7.3 SDK，
# SDK 默认解压在 /e/_mca_qt_sdk/root，可用 MCA_QT_SDK 覆盖。
# 算法内核可脱离 Qt 单独编译，完整规则在 algo_src/Makefile。

SHELL := /bin/sh
IS_WSL := $(shell grep -qi microsoft /proc/version 2>/dev/null && echo yes || echo no)

TARGETS := all algo lib check single single-check upstream-check \
	python-check pipeline pipeline-help simdata dist clean

.PHONY: portable $(TARGETS) help

.DEFAULT_GOAL := portable

portable:
	@if [ "$(IS_WSL)" = yes ]; then \
		echo "Windows 绿色版需在 Git Bash 下构建，WSL 下请执行 make algo 或 make check"; exit 1; fi
	bash ./build_windows_portable.sh

all: algo

$(TARGETS):
	@$(MAKE) -C algo_src $@

help:
	@echo "GammaSense complete source build"
	@echo ""
	@echo "Build the full portable package, pick one:"
	@echo "  Windows       double click build.bat"
	@echo "  Git Bash      bash build_windows_portable.sh"
	@echo "  Git Bash      mingw32-make.exe -f Makefile portable"
	@echo "  make portable is also the default goal"
	@echo ""
	@echo "Requires Qt 5.14.2 MinGW 7.3 64-bit SDK at /e/_mca_qt_sdk/root"
	@echo "  components: qtbase qtcharts qtserialport qttools"
	@echo "              d3dcompiler_47 opengl32sw mingwruntime tools_mingw"
	@echo "  plus Git Bash and Python 3, standard library only"
	@echo ""
	@echo "Overrides: MCA_QT_SDK MCA_BUILD_DIR MCA_OUT_DIR MCA_ZIP_PATH MCA_PYTHON"
	@echo ""
	@echo "Algorithm core builds without Qt, usable on WSL and Linux:"
	@echo "  make algo            static and shared libraries plus three binaries"
	@echo "  make check           end-to-end comparison for both source forms"
	@echo "  make single          rebuild the amalgamated single file"
	@echo "  make single-check    verify the single file is current"
	@echo "  make upstream-check  diff against the host specpipe.c"
	@echo "  make python-check    syntax check all Python sources"
	@echo "  make simdata         regenerate spectra in Simdatas"
	@echo "  make dist            repack the complete source zip"
	@echo "  make clean           remove build products"
	@echo ""
	@echo "Full build notes are in the shipped user guide, section 10"
