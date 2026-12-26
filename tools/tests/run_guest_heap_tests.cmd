@echo off
setlocal
rem Run from a Visual Studio x64 developer prompt, after the CMake core build.
for %%R in ("%~dp0..\..") do set ROOT=%%~fR
if not defined GUEST_HEAP_BUILD set GUEST_HEAP_BUILD=%ROOT%\build\windows-native
set TEST_SOURCE=%ROOT%\tools\tests\guest_heap_test.cc
set TEST_BUILD_DIR=%ROOT%\build\tests\guest-heap-msvc
call "%~dp0run_shader_publication_tests.cmd" "%GUEST_HEAP_BUILD%"
if not "%errorlevel%"=="0" exit /b 1
set TEST_SOURCE=%ROOT%\tools\tests\memory_state_test.cc
set TEST_BUILD_DIR=%ROOT%\build\tests\memory-state-msvc
call "%~dp0run_shader_publication_tests.cmd" "%GUEST_HEAP_BUILD%"
if not "%errorlevel%"=="0" exit /b 1
set TEST_SOURCE=%ROOT%\tools\tests\compared_memory_test.cc
set TEST_BUILD_DIR=%ROOT%\build\tests\compared-memory-msvc
call "%~dp0run_shader_publication_tests.cmd" "%GUEST_HEAP_BUILD%"
if not "%errorlevel%"=="0" exit /b 1
set TEST_SOURCE=%ROOT%\tools\tests\shared_memory_watch_test.cc
set TEST_BUILD_DIR=%ROOT%\build\tests\shared-memory-watch-msvc
call "%~dp0run_shader_publication_tests.cmd" "%GUEST_HEAP_BUILD%"
if not "%errorlevel%"=="0" exit /b 1
exit /b 0
