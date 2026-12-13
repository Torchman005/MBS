@echo off
rem tests\run_all.bat - Run build\*_test.exe and aggregate exit codes
rem   run_all.bat              run all build\*_test.exe
rem   run_all.bat <name> ...   run selected tests (with or without _test suffix)
setlocal enabledelayedexpansion
cd /d "%~dp0.."

set "OUT=build"
set "VCENV=D:\itJinYu_toolkit\mc-vs\18\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
if defined PET_VCENV set "VCENV=%PET_VCENV%"

if not exist "%OUT%" (
  echo [run_all] %OUT% missing, run build.bat first
  exit /b 1
)

if exist "%OUT%\abi_test.exe" goto :have_abi
if not exist "tests\smoke\abi_test.cpp" goto :have_abi
if not exist "%OUT%\obj" mkdir "%OUT%\obj"

set "PETLIB="
set "PETDEF="
if exist "%OUT%\pet_core.lib" set "PETLIB=%OUT%\pet_core.lib"
if not defined PETLIB if exist "%OUT%\pet.lib" (
  set "PETLIB=%OUT%\pet.lib"
  set "PETDEF=/DPET_DLL"
)
if not defined PETLIB (
  echo [run_all] SKIP abi_test: pet_core.lib and pet.lib not found
  goto :have_abi
)
if not exist "%VCENV%" (
  echo [run_all] SKIP abi_test: vcvars64.bat not found
  goto :have_abi
)

echo [run_all] building tests\smoke\abi_test.cpp
call "%VCENV%" >nul 2>&1
cl /nologo /std:c++17 /EHsc /O2 /W4 /WX- /MD /utf-8 /D_CRT_SECURE_NO_WARNINGS %PETDEF% ^
   /I runtime\include /Fe:"%OUT%\abi_test.exe" /Fo:"%OUT%\obj\abi_test.obj" ^
   "tests\smoke\abi_test.cpp" /link %PETLIB% ^
   d3d11.lib dxgi.lib dcomp.lib d3dcompiler.lib user32.lib gdi32.lib shell32.lib ole32.lib
if errorlevel 1 (
  echo [run_all] abi_test build failed
  exit /b 1
)

:have_abi
rem Collect test executables
set "TOTAL=0"
set "PASSED=0"
set "FAILED=0"
set "NAMES="
set "ONLY=%*"

for %%e in ("%OUT%\*_test.exe") do (
  set "EXE=%%~fe"
  set "N=%%~ne"
  if exist "!EXE!" (
    set "RUN=1"
    if defined ONLY (
      set "RUN=0"
      for %%a in (%ONLY%) do (
        if /i "%%~a"=="!N!" set "RUN=1"
        if /i "%%~a_test"=="!N!" set "RUN=1"
      )
    )
    if "!RUN!"=="1" (
      set /a TOTAL+=1
      echo ----- !N!
      pushd "%~dp0.."
      "!EXE!"
      set "RC=!errorlevel!"
      popd
      if not "!RC!"=="0" (
        echo [run_all] FAILED: !N! ^(exit !RC!^)
        set /a FAILED+=1
        set "NAMES=!NAMES! !N!"
      ) else (
        echo [run_all] PASSED: !N!
        set /a PASSED+=1
      )
    )
  )
)

if "%TOTAL%"=="0" (
  echo [run_all] no test executables found
  exit /b 1
)

echo [run_all] total=%TOTAL% passed=%PASSED% failed=%FAILED%
if not "%FAILED%"=="0" (
  echo [run_all] failed:%NAMES%
  exit /b 1
)
echo [run_all] all passed
exit /b 0
