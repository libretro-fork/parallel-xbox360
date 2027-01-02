#!/bin/sh
# C89 modules under the base containers, text helpers and the disc file system.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
out=${BASE_TEST_OUT:-build/tests/base}
mkdir -p "$out"
san=${BASE_TEST_SANITIZE-"-fsanitize=address,undefined -fno-sanitize-recover=all"}
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_base_test.c libretro/core_arena.c -o "$out/base"
"$out/base"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_text_test.c third_party/libretro-common/encodings/encoding_utf.c \
  third_party/libretro-common/compat/compat_strl.c -o "$out/text"
"$out/text"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_gdfx_test.c -o "$out/gdfx"
"$out/gdfx"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_vfs_names_test.c -o "$out/vfs-names"
"$out/vfs-names"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_name_rules_test.c -o "$out/name-rules"
"$out/name-rules"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  -DRETRO_ATOMIC_FORCE_GCC_NEW tools/tests/core_input_slots_test.c -o "$out/input-slots"
"$out/input-slots"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_page_watch_test.c -o "$out/page-watch"
"$out/page-watch"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_node_pool_test.c -o "$out/node-pool"
"$out/node-pool"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  -DRETRO_ATOMIC_FORCE_GCC_NEW tools/tests/core_handle_table_test.c -o "$out/handle-table"
"$out/handle-table"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_rtl_test.c -o "$out/rtl"
"$out/rtl"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_rsa_test.c -o "$out/rsa"
"$out/rsa"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_net_select_test.c -o "$out/net-select"
"$out/net-select"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_net_options_test.c -o "$out/net-options"
"$out/net-options"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_xex_imports_test.c -o "$out/xex-imports"
"$out/xex-imports"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_net_buffers_test.c -o "$out/net-buffers"
"$out/net-buffers"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_xma_index_test.c -o "$out/xma-index"
"$out/xma-index"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_xconfig_test.c -o "$out/xconfig"
"$out/xconfig"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_title_settings_test.c -o "$out/title-settings"
"$out/title-settings"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_user_data_test.c -o "$out/user-data"
"$out/user-data"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_graphics_api_test.c -o "$out/graphics-api"
"$out/graphics-api"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_content_name_test.c -o "$out/content-name"
"$out/content-name"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_enumerate_test.c -o "$out/enumerate"
"$out/enumerate"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_app_messages_test.c -o "$out/app-messages"
"$out/app-messages"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_format_field_test.c -o "$out/format-field"
"$out/format-field"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_tls_test.c -o "$out/tls"
"$out/tls"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_xdbf_test.c -o "$out/xdbf"
"$out/xdbf"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_account_test.c -o "$out/account"
"$out/account"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_xma_scan_test.c -o "$out/xma-scan"
"$out/xma-scan"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_file_request_test.c -o "$out/file-request"
"$out/file-request"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_content_request_test.c -o "$out/content-request"
"$out/content-request"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_file_time_test.c -o "$out/file-time"
"$out/file-time"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_clock_test.c libretro/core_clock.c -o "$out/clock"
"$out/clock"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_native_objects_test.c -o "$out/native-objects"
"$out/native-objects"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_texture_memo_test.c -o "$out/texture-memo"
"$out/texture-memo"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_compared_pages_test.c -o "$out/compared-pages"
"$out/compared-pages"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_video_aspect_test.c -o "$out/video-aspect"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_pm4_test.c -o "$out/pm4"
"$out/video-aspect"
"$out/pm4"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_viz_test.c -o "$out/viz"
"$out/viz"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_zpd_test.c -o "$out/zpd"
"$out/zpd"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_raster_state_test.c -o "$out/raster-state"
"$out/raster-state"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_texture_conversion_test.c -o "$out/texture-conversion" -lm
"$out/texture-conversion"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_query_slots_test.c -o "$out/query-slots"
"$out/query-slots"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_submitted_test.c -o "$out/submitted"
"$out/submitted"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_sampler_table_test.c -o "$out/sampler-table"
"$out/sampler-table"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_index_cache_test.c -o "$out/index-cache"
"$out/index-cache"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_memory_watch_test.c -o "$out/memory-watch"
"$out/memory-watch"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_key_table_test.c -o "$out/key-table"
"$out/key-table"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_handle_pool_test.c -o "$out/handle-pool"
"$out/handle-pool"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_shader_flow_test.c -o "$out/shader-flow"
"$out/shader-flow"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  -DRETRO_ATOMIC_FORCE_GCC_NEW tools/tests/core_kernel_lists_test.c -o "$out/kernel-lists"
"$out/kernel-lists"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_code_lists_test.c -o "$out/code-lists"
"$out/code-lists"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_file_names_test.c -o "$out/file-names"
"$out/file-names"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_title_files_test.c -o "$out/title-files"
"$out/title-files"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_patch_file_test.c third_party/libretro-common/encodings/encoding_utf.c \
  third_party/libretro-common/compat/compat_strl.c -o "$out/patch-file"
"$out/patch-file" libretro/data/patches/*.toml
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_edram_owners_test.c -o "$out/edram-owners"
"$out/edram-owners"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_memexport_staged_test.c -o "$out/memexport-staged"
"$out/memexport-staged"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_xex_exports_test.c -o "$out/xex-exports"
"$out/xex-exports"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_dir_list_test.c libretro/core_dir_list.c -o "$out/dir-list"
"$out/dir-list" "$out"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_host_file_test.c libretro/core_host_file.c libretro/core_dir_list.c -o "$out/host-file"
"$out/host-file" "$out"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_path_test.c -o "$out/paths"
"$out/paths"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_mapped_file_test.c libretro/core_mapped_file.c libretro/core_host_file.c \
  libretro/core_dir_list.c -o "$out/mapped-file"
"$out/mapped-file" "$out"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_host_memory_test.c libretro/core_host_memory.c -o "$out/host-memory"
"$out/host-memory"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_byte_copy_test.c libretro/core_byte_copy.c libretro/core_host_memory.c \
  -o "$out/byte-copy"
"$out/byte-copy"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_register_writes_test.c -o "$out/register-writes"
"$out/register-writes"
# The faults are the test's own, not the sanitizer's.
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_host_fault_test.c libretro/core_host_fault.c libretro/core_host_memory.c \
  -o "$out/host-fault"
ASAN_OPTIONS="${ASAN_OPTIONS:+$ASAN_OPTIONS:}allow_user_segv_handler=1:handle_segv=0:handle_sigbus=0:handle_sigill=0" "$out/host-fault"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_ready_list_test.c -o "$out/ready-list"
"$out/ready-list"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_code_scan_test.c -o "$out/code-scan"
"$out/code-scan"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_tile_image_test.c -o "$out/tile-image"
"$out/tile-image"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -O2 -g $san -I. -Isrc \
  tools/tests/blocking_io_call_test.cc -o "$out/blocking-io-call"
"$out/blocking-io-call"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -O2 -g $san -I. -Isrc \
  -Ithird_party/libretro-common/include -Ithird_party/xbyak_aarch64/xbyak_aarch64 \
  tools/tests/jit_storage_test.cc -o "$out/jit-storage"
"$out/jit-storage"
