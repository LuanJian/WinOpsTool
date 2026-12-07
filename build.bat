@echo off
REM ============================================================
REM  WinOpsTool 一键构建出包（Windows + MinGW-w64）
REM  项目唯一构建脚本：Makefile 是唯一构建定义，
REM  本脚本只负责设置 PATH 后调用 make dist
REM  工具链目录可用环境变量 WINOPS_TOOLCHAIN / WINOPS_MSYS 覆盖；
REM  变量未设置时直接使用系统 PATH 中的 MinGW-w64，
REM  此时要求 make.exe 与 x86_64-w64-mingw32-gcc 已在系统 PATH 中
REM  工具链位置与配置说明见 README 第四章
REM ============================================================
setlocal
cd /d "%~dp0"
if defined WINOPS_TOOLCHAIN if exist "%WINOPS_TOOLCHAIN%\" set "PATH=%WINOPS_TOOLCHAIN%;%PATH%"
if defined WINOPS_MSYS if exist "%WINOPS_MSYS%\" set "PATH=%WINOPS_MSYS%;%PATH%"

where make.exe >nul 2>nul
if errorlevel 1 (
    echo [错误] 未找到 make.exe，请安装 MinGW-w64 并把 bin 目录加入 PATH，
    echo 或设置环境变量 WINOPS_TOOLCHAIN 指向工具链 bin 目录。
    echo 安装与配置步骤见 README 第四章。
    exit /b 1
)

call make.exe dist
if errorlevel 1 (
    echo [失败] 出包未完成，请查看上方编译输出。
    exit /b 1
)
echo.
echo [完成] dist\WinOpsTool.exe 已更新；dist\Config\config.ini 仅在不存在时按模板生成
exit /b 0
