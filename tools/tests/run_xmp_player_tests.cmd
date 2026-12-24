@echo off
setlocal
for %%R in ("%~dp0..\..") do set ROOT=%%~fR
pushd "%ROOT%"
set OUT=build\tests\xmp-player-msvc
if not exist %OUT% mkdir %OUT%
set FLAGS=/nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /DHAVE_THREADS /DHAVE_THREAD_STORAGE /DRETRO_ATOMIC_FORCE_MSVC /D_WIN32_WINNT=0x0A00 /I. /Ilibretro /Ithird_party/libretro-common/include
cl %FLAGS% /c third_party/libretro-common/rthreads/rthreads.c /Fo%OUT%\rthreads.obj
if errorlevel 1 goto fail
cl %FLAGS% /W4 /WX /c tools/tests/core_xmp_player_test.c /Fo%OUT%\test.obj
if errorlevel 1 goto fail
cl /nologo /MD %OUT%\*.obj /Fe%OUT%\test.exe /link winmm.lib
if errorlevel 1 goto fail
%OUT%\test.exe
if errorlevel 1 goto fail
popd
exit /b 0
:fail
popd
exit /b 1
