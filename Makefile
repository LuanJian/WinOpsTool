# WinOpsTool —— MinGW-w64 构建 Windows x64 exe
#
# 工具链需在 PATH 中：make、x86_64-w64-mingw32-gcc、x86_64-w64-mingw32-windres
#   Windows：双击 build.bat（自动挂接便携工具链）；macOS：brew install mingw-w64；Linux：包管理器装 mingw-w64
# 构建与出包：make dist
#
# 目录约定：build/ 仅中间产物（resource.o）；dist/ 唯一交付目录（exe + 配置）
# dist/Config/config.ini 已存在时出包不覆盖（避免冲掉已填写的现场配置），需重新生成请先删除

CC      = x86_64-w64-mingw32-gcc
WINDRES = x86_64-w64-mingw32-windres

SRC     = src/main.c src/gui.c src/util.c src/config.c src/join.c \
          src/fix.c src/sysmgmt.c src/report.c src/newpc.c src/softmgr.c \
          src/pcicon.c src/drvpage.c src/about.c
HEADERS = src/util.h src/gui.h src/pages.h src/config.h src/version.h
CFLAGS  = -Os -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type \
          -D_WIN32_WINNT=0x0601 -DUNICODE -D_UNICODE \
          -municode -mwindows
LDLIBS  = -lcomctl32 -lcomdlg32 -lshell32 -ladvapi32 -lws2_32 -liphlpapi \
          -lnetapi32 -ldnsapi -lgdi32 -lole32 -lsetupapi -lcfgmgr32 -lwinhttp
LDFLAGS = -static -static-libgcc -s

TARGET  = dist/WinOpsTool.exe

all: $(TARGET)

build/resource.o: src/resource.rc src/app.manifest src/app.ico
	@mkdir -p build
	$(WINDRES) -c 65001 -O coff -o $@ $<

$(TARGET): $(SRC) $(HEADERS) build/resource.o
	@mkdir -p dist
	$(CC) $(CFLAGS) $(SRC) build/resource.o -o $@ $(LDFLAGS) $(LDLIBS)
	@ls -lh $@

# 出包：exe 已直出 dist/；config.ini 转 UTF-16 LE BOM（GetPrivateProfileStringW 读取最可靠）放入 dist/Config/
dist: $(TARGET)
	mkdir -p dist/Config
	@if [ -f dist/Config/config.ini ]; then \
		echo "---- dist/Config/config.ini 已存在，保留不覆盖 ----"; \
	else \
		printf '\377\376' > dist/Config/config.ini && \
		iconv -f UTF-8 -t UTF-16LE config/config.ini >> dist/Config/config.ini; \
	fi
	@echo "---- dist ----"
	@ls -lhR dist/

clean:
	rm -rf build dist

.PHONY: all dist clean
