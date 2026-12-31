@echo off
setlocal
for %%R in ("%~dp0..\..") do set ROOT=%%~fR
pushd "%ROOT%"
if not defined SEGMENT_PAGES_TEST_OUT set SEGMENT_PAGES_TEST_OUT=build\tests\segment-pages-msvc
set OUT=%SEGMENT_PAGES_TEST_OUT%
if not exist %OUT% mkdir %OUT%
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ithird_party/libretro-common/include tools/tests/core_segment_pages_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\segment-pages-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\segment-pages-check.exe
if not "%errorlevel%"=="0" goto fail
popd
exit /b 0
:fail
popd
exit /b 1
