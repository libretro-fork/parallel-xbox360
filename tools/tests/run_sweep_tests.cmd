@echo off
setlocal
for %%R in ("%~dp0..\..") do set ROOT=%%~fR
pushd "%ROOT%"
if not defined SWEEP_TEST_OUT set SWEEP_TEST_OUT=build\tests\sweep-msvc
set OUT=%SWEEP_TEST_OUT%
if not exist %OUT% mkdir %OUT%
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ithird_party/libretro-common/include tools/tests/core_unorm10_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\unorm10-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\unorm10-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ithird_party/libretro-common/include tools/tests/core_format_double_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\format-double-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\format-double-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ithird_party/libretro-common/include tools/tests/core_guest_path_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\guest-path-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\guest-path-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ithird_party/libretro-common/include tools/tests/core_readback_ring_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\readback-ring-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\readback-ring-check.exe
if not "%errorlevel%"=="0" goto fail
popd
exit /b 0
:fail
popd
exit /b 1
