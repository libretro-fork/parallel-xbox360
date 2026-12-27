@echo off
setlocal
if not defined QUEUE_SERVICES_OUT set QUEUE_SERVICES_OUT=build\tests\queue-services-msvc
set FORWARD_FLOW_OUT=%QUEUE_SERVICES_OUT%
set FORWARD_FLOW_SOURCE=tools\tests\core_queue_services_test.c
set FORWARD_FLOW_BRIDGE=tools\tests\queue_services_bridge.cc
call "%~dp0run_forward_flow_tests.cmd"
if not "%errorlevel%"=="0" exit /b 1
for %%R in ("%~dp0..\..") do set ROOT=%%~fR
set TEST_SOURCE=%ROOT%\tools\tests\timer_state_test.cc
set TEST_BUILD_DIR=%ROOT%\build\tests\timer-state-msvc
call "%~dp0run_shader_publication_tests.cmd" "%ROOT%\build\windows-native"
exit /b %errorlevel%
