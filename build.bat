@echo off
setlocal

set "SCRIPT_DIR=%~dp0"
set "VCVARS="

if exist "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" (
    set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
) else if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" (
    set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
) else if exist "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" (
    set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
)

if "%VCVARS%"=="" (
    echo [ERROR] vcvars64.bat tidak ditemukan.
    exit /b 1
)

call "%VCVARS%" >nul || exit /b 1

if not exist "%SCRIPT_DIR%build" mkdir "%SCRIPT_DIR%build"

cl.exe /nologo /O2 /LD /MT /W4 /EHsc /std:c++17 ^
    /D_CRT_SECURE_NO_WARNINGS ^
    /I"%SCRIPT_DIR%sdk\inc" ^
    "%SCRIPT_DIR%src\M306FullAuto.cpp" ^
    "%SCRIPT_DIR%sdk\lib\ViceHook.lib" ^
    /Fo"%SCRIPT_DIR%build\M306FullAuto.obj" ^
    /link /DLL /OUT:"%SCRIPT_DIR%build\M306FullAuto.asi" ^
    /IMPLIB:"%SCRIPT_DIR%build\M306FullAuto.lib" || exit /b 1

copy /Y "%SCRIPT_DIR%src\M306FullAuto.ini" "%SCRIPT_DIR%build\M306FullAuto.ini" >nul
copy /Y "%SCRIPT_DIR%src\M306FullAuto.manifest.ini" "%SCRIPT_DIR%build\M306FullAuto.manifest.ini" >nul
echo [OK] Build selesai: %SCRIPT_DIR%build\M306FullAuto.asi
