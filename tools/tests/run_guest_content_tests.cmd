@echo off
setlocal
rem Run from a Visual Studio x64 developer prompt, after the CMake core build.
for %%R in ("%~dp0..\..") do set ROOT=%%~fR
if not defined GUEST_CONTENT_BUILD set GUEST_CONTENT_BUILD=%ROOT%\build\windows-native
set TEST_SOURCE=%ROOT%\tools\tests\guest_content_test.cc
set TEST_BUILD_DIR=%ROOT%\build\tests\guest-content-msvc
call "%~dp0run_shader_publication_tests.cmd" "%GUEST_CONTENT_BUILD%"
if not "%errorlevel%"=="0" exit /b 1
exit /b 0
