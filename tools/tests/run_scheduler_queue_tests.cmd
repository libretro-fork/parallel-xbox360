@echo off
setlocal
for %%R in ("%~dp0..\..") do set ROOT=%%~fR
pushd "%ROOT%"
if not defined SCHEDULER_QUEUE_BUILD set SCHEDULER_QUEUE_BUILD=build\windows-native
set OUT=build\tests\scheduler-queues-msvc
if not exist "%OUT%" mkdir "%OUT%"
set FLAGS=/nologo /TC /MD /O2 /W4 /WX /DHAVE_THREADS /DHAVE_THREAD_STORAGE /DRETRO_ATOMIC_FORCE_MSVC /I. /Ithird_party\libretro-common\include
set LIBS="%SCHEDULER_QUEUE_BUILD%\obj\Windows\retro-common.lib" winmm.lib ws2_32.lib bcrypt.lib
cl %FLAGS% tools\tests\core_waitable_test.c /Fo"%OUT%\\" /Fe"%OUT%\waitable.exe" /link %LIBS%
if errorlevel 1 goto fail
"%OUT%\waitable.exe"
if errorlevel 1 goto fail
cl %FLAGS% tools\tests\core_host_thread_test.c libretro\core_host_thread.c libretro\core_waitable.c /Fo"%OUT%\\" /Fe"%OUT%\host_thread.exe" /link %LIBS%
if errorlevel 1 goto fail
"%OUT%\host_thread.exe"
if errorlevel 1 goto fail
cl %FLAGS% tools\tests\core_dpc_queue_test.c libretro\core_dpc_queue.c /Fo"%OUT%\\" /Fe"%OUT%\dpc.exe" /link %LIBS%
if errorlevel 1 goto fail
"%OUT%\dpc.exe"
if errorlevel 1 goto fail
cl %FLAGS% tools\tests\core_timer_queue_test.c libretro\core_timer_queue.c libretro\core_pause_gate.c /Fo"%OUT%\\" /Fe"%OUT%\timer.exe" /link %LIBS%
if errorlevel 1 goto fail
"%OUT%\timer.exe"
if errorlevel 1 goto fail
cl %FLAGS% tools\tests\core_call_ring_test.c /Fo"%OUT%\\" /Fe"%OUT%\ring.exe" /link %LIBS%
if errorlevel 1 goto fail
"%OUT%\ring.exe"
if errorlevel 1 goto fail
cl %FLAGS% tools\tests\core_kernel_queues_test.c /Fo"%OUT%\\" /Fe"%OUT%\queues.exe" /link %LIBS%
if errorlevel 1 goto fail
"%OUT%\queues.exe"
if errorlevel 1 goto fail
cl %FLAGS% tools\tests\core_thread_mail_test.c /Fo"%OUT%\\" /Fe"%OUT%\mail.exe" /link %LIBS%
if errorlevel 1 goto fail
"%OUT%\mail.exe"
if errorlevel 1 goto fail
cl %FLAGS% tools\tests\core_fiber_stack_test.c libretro\core_fiber_stack.c libretro\core_fiber_context.c /Fo"%OUT%\\" /Fe"%OUT%\fiber_stack.exe" /link %LIBS%
if errorlevel 1 goto fail
"%OUT%\fiber_stack.exe"
if errorlevel 1 goto fail
popd
exit /b 0
:fail
popd
exit /b 1
