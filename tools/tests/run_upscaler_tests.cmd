@echo off
setlocal
for %%R in ("%~dp0..\..") do set ROOT=%%~fR
pushd "%ROOT%"
if not defined UPSCALER_TEST_OUT set UPSCALER_TEST_OUT=build\tests\upscaler-msvc
set OUT=%UPSCALER_TEST_OUT%
if not exist %OUT% mkdir %OUT%
set FLAGS=/nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /DRETRO_ATOMIC_FORCE_MSVC /D_WIN32_WINNT=0x0A00
set INC=/I. /Ithird_party/libretro-common/include
cl %FLAGS% /W4 /WX %INC% libretro/core_upscaler.c tools/tests/core_upscaler_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\upscaler-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\upscaler-check.exe
if not "%errorlevel%"=="0" goto fail
if not "%GPU_TESTS%"=="1" goto done
cl %FLAGS% /W3 /WX %INC% /Ithird_party/Vulkan-Headers/include tools/tests/core_upscaler_vulkan_test.c libretro/core_upscaler.c /Fo%OUT%\ /Fd%OUT%\gpu.pdb /Fe%OUT%\upscaler-vulkan-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\upscaler-vulkan-check.exe src\xenia\gpu\shaders\bytecode\vulkan_spirv\upscaler_capture_cs.spv src\xenia\gpu\shaders\bytecode\vulkan_spirv\upscaler_capture_ms_cs.spv
if not "%errorlevel%"=="0" goto fail
:done
popd
exit /b 0
:fail
popd
exit /b 1
