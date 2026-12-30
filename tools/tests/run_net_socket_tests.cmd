@echo off
setlocal
for %%R in ("%~dp0..\..") do set ROOT=%%~fR
pushd "%ROOT%"
if not defined NET_SOCKET_BUILD set NET_SOCKET_BUILD=build\windows-native
set OUT=build\tests\net-socket-msvc
if not exist "%OUT%" mkdir "%OUT%"
set FLAGS=/nologo /TC /MD /O2 /W3 /WX /D_CRT_SECURE_NO_WARNINGS /DHAVE_THREADS /DHAVE_THREAD_STORAGE /DRETRO_ATOMIC_FORCE_MSVC /I. /Ithird_party\libretro-common\include
set LIBS="%NET_SOCKET_BUILD%\obj\Windows\retro-common.lib" winmm.lib ws2_32.lib bcrypt.lib
cl %FLAGS% tools\tests\core_net_socket_test.c libretro\core_net_socket.c libretro\core_net_host.c /Fo"%OUT%\\" /Fe"%OUT%\net-socket.exe" /link %LIBS%
if errorlevel 1 goto fail
"%OUT%\net-socket.exe"
if errorlevel 1 goto fail
popd
exit /b 0
:fail
popd
exit /b 1
