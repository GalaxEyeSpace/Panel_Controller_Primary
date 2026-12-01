@echo off
REM ------------------------------------------------------------------
REM Build.bat - set up workspace (first run) and build
REM             Panel_Controller_Primary for ATSAMV71-XULT
REM
REM Workspace layout (folder above this repo becomes the west workspace):
REM   <workspace>\
REM   +-- .venv\                     python venv with west   (created here)
REM   +-- .west\                     west workspace config   (created here)
REM   +-- zephyr\                    Zephyr, version pinned in west.yml
REM   +-- modules\...
REM   +-- Panel_Controller_Primary\  <- this repo, Build.bat lives here
REM       +-- CMakeLists.txt, prj.conf, west.yml
REM       +-- app\src\, app\inc\
REM
REM Usage (from any folder):
REM   Build.bat            set up if needed, then incremental build
REM   Build.bat clean      set up if needed, then pristine (full clean) build
REM   Build.bat update     re-run west update (after editing west.yml), then build
REM
REM First run needs internet access (pip, west update, SDK download).
REM ------------------------------------------------------------------
setlocal

REM Repo folder = folder this .bat file is in (strip trailing backslash)
set "REPO_DIR=%~dp0"
if "%REPO_DIR:~-1%"=="\" set "REPO_DIR=%REPO_DIR:~0,-1%"
for %%I in ("%REPO_DIR%\..") do set "WS_DIR=%%~fI"
for %%I in ("%REPO_DIR%") do set "REPO_NAME=%%~nxI"

set "VENV_DIR=%WS_DIR%\.venv"
set "VENV_PY=%VENV_DIR%\Scripts\python.exe"
set "WEST=%VENV_DIR%\Scripts\west.exe"
set "ZEPHYR_BASE=%WS_DIR%\zephyr"
set "SETUP_MARKER=%WS_DIR%\.west\pcp_setup_done"
set "BOARD=sam_v71_xult/samv71q21b"
set "APP_DIR=%REPO_DIR%"
set "BUILD_DIR=%REPO_DIR%\build"

REM Uncomment if CMake cannot find the Zephyr SDK on its own
REM set "ZEPHYR_SDK_INSTALL_DIR=C:\Users\Amrith M S\zephyr-sdk-1.0.1"

set "PRISTINE=auto"
set "DO_UPDATE=0"
if /i "%~1"=="clean"  set "PRISTINE=always"
if /i "%~1"=="update" set "DO_UPDATE=1"
if not "%~1"=="" if /i not "%~1"=="clean" if /i not "%~1"=="update" goto usage

if not exist "%APP_DIR%\CMakeLists.txt" (
    echo ERROR: CMakeLists.txt not found in "%APP_DIR%"
    exit /b 1
)

REM ---------------- 1. Python venv ----------------
if exist "%VENV_PY%" goto have_venv
echo [setup] Creating Python venv in "%VENV_DIR%"
REM Python search order: PYTHON_EXE below, py launcher, python on PATH,
REM then the Python that MCUXpresso for VS Code installed.
set "SYS_PY="
set "PYTHON_EXE="
REM set "PYTHON_EXE=C:\Path\To\python.exe"
if defined PYTHON_EXE if exist "%PYTHON_EXE%" set "SYS_PY="%PYTHON_EXE%""
if not defined SYS_PY where py >nul 2>&1 && set "SYS_PY=py -3"
if not defined SYS_PY where python >nul 2>&1 && set "SYS_PY=python"
if not defined SYS_PY for /d %%D in ("%USERPROFILE%\.mcuxpressotools\.mcux-venv-*") do (
    if exist "%%~fD\Scripts\python.exe" set "SYS_PY="%%~fD\Scripts\python.exe""
)
if not defined SYS_PY (
    echo ERROR: Python not found.
    echo        Install Python 3.10+ from python.org with "Add python.exe to PATH" ticked,
    echo        or set PYTHON_EXE near the top of the Python section in Build.bat.
    exit /b 1
)
echo [setup] Using Python: %SYS_PY%
%SYS_PY% -m venv "%VENV_DIR%"
if errorlevel 1 goto fail_setup
:have_venv

REM venv first on PATH so west, cmake helpers and python come from it
set "PATH=%VENV_DIR%\Scripts;%PATH%"

REM ---------------- 2. west ----------------
if exist "%WEST%" goto have_west
echo [setup] Installing west
"%VENV_PY%" -m pip install --upgrade pip
"%VENV_PY%" -m pip install west
if errorlevel 1 goto fail_setup
:have_west

REM ---------------- 3. west workspace ----------------
if exist "%WS_DIR%\.west\config" goto have_ws
echo [setup] west init -l %REPO_NAME% in "%WS_DIR%"
pushd "%WS_DIR%"
"%WEST%" init -l "%REPO_NAME%"
set "RC=%ERRORLEVEL%"
popd
if not "%RC%"=="0" goto fail_setup
set "DO_UPDATE=1"
:have_ws

REM ---------------- 4. Zephyr + modules ----------------
if not exist "%ZEPHYR_BASE%\VERSION" set "DO_UPDATE=1"
if "%DO_UPDATE%"=="0" goto have_zephyr
echo [setup] west update (fetching Zephyr and modules, this takes a while)
pushd "%WS_DIR%"
"%WEST%" update
set "RC=%ERRORLEVEL%"
popd
if not "%RC%"=="0" goto fail_setup
:have_zephyr

REM ---------------- 5. One-time: CMake export, requirements, SDK ----------------
if exist "%SETUP_MARKER%" goto setup_done
pushd "%WS_DIR%"
echo [setup] west zephyr-export
"%WEST%" zephyr-export
if errorlevel 1 goto fail_setup_popd
echo [setup] Installing Zephyr Python requirements
"%VENV_PY%" -m pip install -r "%ZEPHYR_BASE%\scripts\requirements.txt"
if errorlevel 1 goto fail_setup_popd
echo [setup] Installing Zephyr SDK (arm-zephyr-eabi)
"%WEST%" sdk install -t arm-zephyr-eabi
if errorlevel 1 goto fail_setup_popd
popd
echo done> "%SETUP_MARKER%"
echo [setup] Workspace ready.
:setup_done

REM ---------------- 6. Build ----------------
echo.
echo Building %APP_DIR% for %BOARD% (pristine=%PRISTINE%)
pushd "%REPO_DIR%"
"%WEST%" build -b %BOARD% "%APP_DIR%" -d "%BUILD_DIR%" -p %PRISTINE%
set "RC=%ERRORLEVEL%"
popd
if not "%RC%"=="0" (
    echo.
    echo BUILD FAILED
    exit /b 1
)

echo.
echo BUILD OK: %BUILD_DIR%\zephyr\zephyr.elf
endlocal
exit /b 0

:fail_setup_popd
popd
:fail_setup
echo.
echo SETUP FAILED - see the error above. Fix it and run Build.bat again;
echo steps that already finished are skipped.
exit /b 1

:usage
echo Usage: Build.bat [clean ^| update]
exit /b 1
