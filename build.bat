@echo off
rem build.bat — 桌宠模块构建入口(MSVC 14.52 + Windows SDK 10.0.26100)
rem   build.bat            编译 build\pet.dll + build\pet.lib + build\sample.exe
rem   build.bat test       额外编译并运行 tests\*.cpp
rem   build.bat clean      清 build\
rem 所有 .cpp 收在 runtime\src 与 host\src 下;tests 各文件独立成 exe。
setlocal enabledelayedexpansion
cd /d "%~dp0"

if not defined VCENV set "VCENV=D:\itJinYu_toolkit\mc-vs\18\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCENV%" (
  echo [build] vcvars64.bat not found: %VCENV%
  exit /b 1
)
call "%VCENV%" >nul 2>&1
if errorlevel 1 (
  echo [build] vcvars64 failed
  exit /b 1
)

set "OUT=build"
if /i "%~1"=="clean" (
  if exist "%OUT%" rd /s /q "%OUT%"
  echo [build] cleaned
  exit /b 0
)
if not exist "%OUT%" mkdir "%OUT%"
if not exist "%OUT%\obj" mkdir "%OUT%\obj"

set "CFLAGS=/nologo /std:c++17 /EHsc /O2 /W4 /WX- /MD /utf-8 /D_CRT_SECURE_NO_WARNINGS /DPET_DLL /DPET_DLL_EXPORT"
set "INCS=/I runtime\include /I runtime\src /I host\src"
set "LIBS=d3d11.lib dxgi.lib dcomp.lib d3dcompiler.lib user32.lib gdi32.lib shell32.lib ole32.lib"

set "SRC="
for /r "runtime\src" %%f in (*.cpp) do set "SRC=!SRC! "%%f""
for /r "host\src" %%f in (*.cpp) do set "SRC=!SRC! "%%f""
if not defined SRC (
  echo [build] no sources under runtime\src / host\src
  exit /b 0
)

set "OBJ="
for %%f in (%SRC%) do (
  cl %CFLAGS% %INCS% /Fo"%OUT%\obj\\" /c "%%~f" >nul || (
    echo [build] compile failed: %%~f
    exit /b 1
  )
  set "OBJ=!OBJ! "%OUT%\obj\%%~nf.obj""
)

rem 静态库:嵌入方可以直接编进自己的工程,不需要 dll
lib /nologo /OUT:"%OUT%\pet_core.lib" %OBJ% >nul || (echo [build] lib failed & exit /b 1)
echo [build] %OUT%\pet_core.lib

rem 动态库 + 导入库:嵌入方只要 include + bin\pet.dll + lib\pet.lib
link /nologo /DLL /OUT:"%OUT%\pet.dll" /IMPLIB:"%OUT%\pet.lib" %OBJ% %LIBS% >nul || (
  echo [build] link pet.dll failed
  exit /b 1
)
echo [build] %OUT%\pet.dll

if exist "samples\host_exe\main.c" (
  cl /nologo /O2 /W4 /utf-8 /I runtime\include /Fe:"%OUT%\sample.exe" /Fo:"%OUT%\obj\sample.obj" ^
     "samples\host_exe\main.c" /link /LIBPATH:"%OUT%" pet.lib user32.lib >nul || (
    echo [build] sample failed
    exit /b 1
  )
  echo [build] %OUT%\sample.exe
)

if /i not "%~1"=="test" exit /b 0

rem 测试:每个 tests\*.cpp 独立 exe,链静态库
set "FAILED=0"
for %%t in (tests\*.cpp) do (
  cl %CFLAGS% %INCS% /Fe:"%OUT%\%%~nt.exe" /Fo:"%OUT%\obj\%%~nt.obj" "%%~ft" ^
     /link "%OUT%\pet_core.lib" %LIBS% >nul || (
    echo [build] test build failed: %%~nt
    set "FAILED=1"
  )
)
if "%FAILED%"=="1" exit /b 1
for %%e in (%OUT%\*_test.exe) do (
  echo ----- %%~ne
  "%%~fe"
  if errorlevel 1 (
    echo [test] FAILED: %%~ne
    set "FAILED=1"
  )
)
if "%FAILED%"=="1" exit /b 1
echo [test] all passed
exit /b 0
