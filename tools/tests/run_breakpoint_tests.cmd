@echo off
setlocal
for %%R in ("%~dp0..\..") do set ROOT=%%~fR
pushd "%ROOT%"
if not defined BREAKPOINT_TEST_OUT set BREAKPOINT_TEST_OUT=build\tests\breakpoint-msvc
set OUT=%BREAKPOINT_TEST_OUT%
if not exist %OUT% mkdir %OUT%
cl /nologo /TC /MD /O2 /W4 /WX /Ilibretro /Ithird_party\libretro-common\include /c libretro\core_host_fault.c /Fo%OUT%\ /Fd%OUT%\tests.pdb
if not "%errorlevel%"=="0" goto fail
cl /nologo /std:c++20 /EHsc /MD /O2 /utf-8 /Zc:__cplusplus /DNDEBUG /DXENIA_LIBRETRO=1 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ilibretro /Ithird_party /Ithird_party\libretro-common\include /Ithird_party\fmt\include tools\tests\breakpoint_test.cc src\xenia\base\debugging_win.cc %OUT%\core_host_fault.obj third_party\fmt\src\format.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\breakpoint.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\breakpoint.exe
if not "%errorlevel%"=="0" goto fail
popd
exit /b 0
:fail
popd
exit /b 1
