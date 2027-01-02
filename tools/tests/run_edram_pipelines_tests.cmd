@echo off
setlocal
for %%R in ("%~dp0..\..") do set ROOT=%%~fR
pushd "%ROOT%"
if not defined EDRAM_PIPELINES_TEST_OUT set EDRAM_PIPELINES_TEST_OUT=build\tests\edram-pipelines-msvc
set OUT=%EDRAM_PIPELINES_TEST_OUT%
if not exist %OUT% mkdir %OUT%
set DEFS=/nologo /MD /O2 /D_CRT_SECURE_NO_WARNINGS /DHAVE_THREADS /DHAVE_THREAD_STORAGE /DRETRO_ATOMIC_FORCE_MSVC /D_WIN32_WINNT=0x0A00 /DNOMINMAX
set INC=/I. /Isrc /Ilibretro /Ithird_party/libretro-common/include /Ithird_party/fmt/include
cl %DEFS% /TC %INC% /c libretro/core_job_pool.c third_party/libretro-common/rthreads/rthreads.c third_party/libretro-common/rthreads/retro_eventcount.c /Fo%OUT%\ /Fd%OUT%\pool.pdb
if not "%errorlevel%"=="0" goto fail
cl %DEFS% /EHsc /std:c++20 /utf-8 /Zc:preprocessor %INC% tools/tests/edram_pipelines_test.cc %OUT%\core_job_pool.obj %OUT%\rthreads.obj %OUT%\retro_eventcount.obj winmm.lib /Fe%OUT%\edram-check.exe /Fo%OUT%\ /Fd%OUT%\edram.pdb
if not "%errorlevel%"=="0" goto fail
%OUT%\edram-check.exe
if not "%errorlevel%"=="0" goto fail
popd
exit /b 0
:fail
popd
exit /b 1
