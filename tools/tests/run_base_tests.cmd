@echo off
setlocal
for %%R in ("%~dp0..\..") do set ROOT=%%~fR
pushd "%ROOT%"
if not defined BASE_TEST_OUT set BASE_TEST_OUT=build\tests\base-msvc
set OUT=%BASE_TEST_OUT%
if not exist %OUT% mkdir %OUT%
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_base_test.c libretro/core_arena.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\base-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\base-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /c /I. /Ithird_party/libretro-common/include third_party/libretro-common/encodings/encoding_utf.c third_party/libretro-common/compat/compat_strl.c /Fo%OUT%\ /Fd%OUT%\tests.pdb
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_text_test.c %OUT%\encoding_utf.obj %OUT%\compat_strl.obj /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\text-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\text-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_gdfx_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\gdfx-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\gdfx-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_vfs_names_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\vfs-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_name_rules_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\name-rules-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /DRETRO_ATOMIC_FORCE_MSVC /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_input_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_page_watch_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\page-watch-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\page-watch-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\input-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_page_watch_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\page-watch-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\page-watch-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_node_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\node-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /DRETRO_ATOMIC_FORCE_MSVC /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_handle_table_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\handle-table-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\handle-table-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_rtl_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\rtl-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\rtl-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_rsa_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\rsa-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\rsa-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W3 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_net_select_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\net-select-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\net-select-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W3 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_net_options_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\net-options-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\net-options-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_xex_imports_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\xex-imports-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\xex-imports-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_net_buffers_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\net-buffers-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\net-buffers-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_xma_index_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\xma-index-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\xma-index-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_xconfig_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\xconfig-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\xconfig-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_title_settings_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\title-settings-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\title-settings-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_user_data_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\user-data-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\user-data-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_graphics_api_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\graphics-api-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\graphics-api-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_content_name_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\content-name-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\content-name-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_enumerate_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\enumerate-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\enumerate-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_app_messages_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\app-messages-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\app-messages-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_format_field_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\format-field-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\format-field-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_tls_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\tls-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\tls-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_xdbf_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\xdbf-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\xdbf-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_account_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\account-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\account-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_xma_scan_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\xma-scan-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\xma-scan-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_file_request_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\file-request-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\file-request-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_content_request_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\content-request-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\content-request-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_file_time_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\file-time-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\file-time-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_clock_test.c libretro/core_clock.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\clock-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\clock-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_native_objects_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\native-objects-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_texture_memo_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\texture-memo-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_compared_pages_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\compared-pages-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\native-objects-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_video_aspect_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\video-aspect-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\video-aspect-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_pm4_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\pm4-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\pm4-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_viz_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\viz-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\viz-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_zpd_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\zpd-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\zpd-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_raster_state_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\raster-state-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\raster-state-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_texture_conversion_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\texture-conversion-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\texture-conversion-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_query_slots_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\query-slots-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\query-slots-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_submitted_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\submitted-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\submitted-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_sampler_table_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\sampler-table-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\sampler-table-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_index_cache_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\index-cache-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\index-cache-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_memory_watch_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\memory-watch-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\memory-watch-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_key_table_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\key-table-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\key-table-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_handle_pool_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\handle-pool-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\handle-pool-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_shader_flow_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\shader-flow-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\shader-flow-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /DRETRO_ATOMIC_FORCE_MSVC /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_kernel_lists_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\kernel-lists-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\kernel-lists-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_code_lists_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\code-lists-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\code-lists-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_file_names_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\file-names-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\file-names-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_title_files_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\title-files-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\title-files-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_patch_file_test.c third_party/libretro-common/encodings/encoding_utf.c third_party/libretro-common/compat/compat_strl.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\patch-file-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\patch-file-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_edram_owners_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\edram-owners-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\edram-owners-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_memexport_staged_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\memexport-staged-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\memexport-staged-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_xex_exports_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\xex-exports-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\xex-exports-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_dir_list_test.c libretro/core_dir_list.c %OUT%\encoding_utf.obj %OUT%\compat_strl.obj /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\dir-list-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\dir-list-check.exe %OUT%
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_host_file_test.c libretro/core_host_file.c libretro/core_dir_list.c %OUT%\encoding_utf.obj %OUT%\compat_strl.obj /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\host-file-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\host-file-check.exe %OUT%
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_path_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\paths-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\paths-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_mapped_file_test.c libretro/core_mapped_file.c libretro/core_host_file.c libretro/core_dir_list.c %OUT%\encoding_utf.obj %OUT%\compat_strl.obj /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\mapped-file-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\mapped-file-check.exe %OUT%
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_host_memory_test.c libretro/core_host_memory.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\host-memory-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\host-memory-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_byte_copy_test.c libretro/core_byte_copy.c libretro/core_host_memory.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\byte-copy-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\byte-copy-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_register_writes_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\register-writes-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\register-writes-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /wd4611 /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_host_fault_test.c libretro/core_host_fault.c libretro/core_host_memory.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\host-fault-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\host-fault-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_ready_list_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\ready-list-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\ready-list-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_code_scan_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\code-scan-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\code-scan-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /TC /MD /O2 /D_CRT_SECURE_NO_WARNINGS /W4 /WX /I. /Ilibretro /Ithird_party/libretro-common/include tools/tests/core_tile_image_test.c /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\tile-image-check.exe
if not "%errorlevel%"=="0" goto fail
%OUT%\tile-image-check.exe
if not "%errorlevel%"=="0" goto fail
cl /nologo /MD /O2 /EHsc /std:c++20 /W4 /WX /I. /Isrc tools/tests/blocking_io_call_test.cc /Fo%OUT%\ /Fd%OUT%\tests.pdb /Fe%OUT%\blocking-io-call-check.exe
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
