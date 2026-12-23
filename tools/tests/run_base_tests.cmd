@echo off
setlocal
for %%R in ("%~dp0..\..") do set ROOT=%%~fR
pushd "%ROOT%"
if not defined BASE_TEST_OUT set BASE_TEST_OUT=build\tests\base-msvc
set OUT=%BASE_TEST_OUT%
if not exist %OUT% mkdir %OUT%
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_base_test.c libretro/core_arena.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\base-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /c /I. /Ithird_party/libretro-common/include third_party/libretro-common/encodings/encoding_utf.c third_party/libretro-common/compat/compat_strl.c /Fo%OUT%\ /Fd%OUT%\tests.pdb
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_text_test.c %OUT%\encoding_utf.obj %OUT%\compat_strl.obj /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\text-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_gdfx_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\gdfx-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_vfs_names_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\gdfx-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_vfs_names_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\text-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_gdfx_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\gdfx-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_vfs_names_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\gdfx-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_vfs_names_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\base-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /c /I. /Ithird_party/libretro-common/include third_party/libretro-common/encodings/encoding_utf.c third_party/libretro-common/compat/compat_strl.c /Fo%OUT%\ /Fd%OUT%\tests.pdb
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_text_test.c %OUT%\encoding_utf.obj %OUT%\compat_strl.obj /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\text-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_gdfx_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\gdfx-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_vfs_names_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\gdfx-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_vfs_names_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\text-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_gdfx_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\gdfx-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_vfs_names_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\gdfx-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_vfs_names_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\blocking-io-call-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS /I. /Isrc /Ithird_party/libretro-common/include tools/tests/jit_storage_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\jit-storage-check.exe
if not "%errorlevel%"=="0" goto fail
popd
exit /b 0
:fail
popd
exit /b 1
