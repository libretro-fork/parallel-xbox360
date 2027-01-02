# Core runtime and raw shader checks

## Draw-path compilation contract

`check_draw_event_sites.py` checks wrapping of the current direct Vulkan/D3D12
creation calls, with negative controls for missing/wrong/partial wrappers. This
is lexical coverage of these names, not driver interposition or alias coverage.
`run_draw_contract_tests.cmd` / `.sh` exercise C89 per-role counters, disabled
argument evaluation, snapshot bounds, four-thread atomic accounting, scope
unwind and real typed queue ownership under no-worker/full/wrap conditions.
The shell runner defaults to ASan/UBSan. Intentionally blocking admission and
critical events must fail the zero-event gate; the negative executable exits1.

`run_draw_translate_tests.cmd` links the real instrumented shader translator,
requires identical emitted words across roles and rejects actual emission on
critical roles. Set `DRAW_CONTRACT_BUILD` to the normal Release build directory
(default `build/windows-native`). `run_draw_profile_tests.cmd DLL release|stats`
loads a core without a game and checks absent release exports or bounded stats
snapshots and injected violations. CI builds a separate stats-enabled core with
`XENIA_ENABLE_DRAW_STATS=ON`; that DLL is never the packaged release artifact.
These are infrastructure/component checks, not complete runtime zero-event or
first-correct-draw tests. Current renderer violations remain open. See
`draw_contract_results.txt` for evidence and limitations.


## Frontend temporal upscaler

`run_upscaler_tests.sh` / `.cmd` build `libretro/core_upscaler.c` as strict C89
with its test: the draw resolution factor chosen for a request, the jitter
sequence, probes through a viewport, the camera map found from matched probes
(a moving camera, four draws in ten moving by themselves, a cut, a reset, two
passes a frame, flat geometry) and the capture pass's constants for whole,
tiled and stretched resolves. Where `glslangValidator` and `spirv-dis` are
installed the runner also checks that the two checked-in capture modules are
what `upscaler_capture.cs.glsl` compiles to. With `GPU_TESTS=1` it runs both
modules on the installed Vulkan driver against the same arithmetic in C
(lavapipe in CI).

The Direct3D 12 capture shader is written as DXIL by
`src/xenia/gpu/dxil/upscaler_capture.c`. The runner compiles that as strict
C89 and `dxil_upscaler_capture_test.c` builds both modules, checks they are
the same bytes every time and writes them out;
`DXIL_VALIDATOR=/path/to/dxv` has Microsoft's validator confirm them byte
for byte. On Windows, `D3D12_TESTS=1` adds two tests on WARP:
`core_upscaler_d3d12_test.c` runs those modules against the same arithmetic
in C, bound as the renderer binds them, and `core_d3d12_share_test.c` sends
frames through `libretro/core_d3d12_share.c` from one queue to another (and
between two devices where the machine has two adapters). Both take
`/DXE_D3D12_TEST_DEFAULT_ADAPTER` to run on the default adapter instead. CI
runs them as a step that reports without blocking until it has passed there.

None of these tests runs a game or a frontend upscaler; see `upscaler_results.txt`
for what was measured and what was not.

## Direct3D 9 bytecode to Xenos microcode

`run_xenos_shader_tests.sh` builds `tools/xenos_shader` as strict C89 and
compares its output, run by Xenia's interpreter, with the Direct3D 9 program
it came from: straight-line programs, branches on comparisons and on bool
constants, loops and breaks out of them, the pixel position and facing, and
constants read by the loop counter or by the address register, each taken
back out of its Xbox 360 container first. Four shaders the console's own
compiler built are fixtures the container writer has to reproduce byte for
byte; `test --containers <files>` checks more of them, and `test --pair
<pc.cso> <console shader>` runs one against the Direct3D 9 meaning of the
same source. `tools/xenos_shader/README.md` has what is covered and what is
not. The interpreter has no textures: each fetch is made into arithmetic on
what it is asked, on both sides, and its encoding is checked against the
words the console compiler has for it. A pixel kill discards nothing in
either, so its encoding alone is checked. There is no Windows runner yet.

## Segment page lists

`run_segment_pages_tests.sh` / `.cmd` build `libretro/core_segment_pages.h`
as strict C89 with its test: the pages of a guest's big-endian list read in
place, unaligned, and whether they are one run - with a page out of place in
the middle and at the end, a repeated page, a wrap at the top of the address
space and an empty list. What is kept of a copy of scattered pages is taken out of its list
and only the bytes that changed are put back.

## JIT smoke test

`make -f Makefile -f tools/tests/jit_smoke.mk check-jit`, with the variables
the core was built with, links `jit_smoke_test.cc` against the core's objects
and runs the JIT itself: 600 guest functions, each at its own address, are
compiled and run and then run again from the code cache - a loop with a
backward branch, and a caller that makes a frame on the guest stack and
calls it. Two threads then go through 200 more of each that neither has
run, in the same order, so that one compiles a function while the other
waits for that compile (some 30 to 50 such waits a run here). A symbol one
thread holds in the middle of declaring, and then of defining, is asked for
by another, which has to come back with the status the first leaves. It checks
results and the stack pointer, not speed. First of all four threads post
20,000 host calls to the guest scheduler's serial and pooled I/O workers
from records in their own frames, taking each frame back and overwriting the
record the moment its call says it is done, and as many closures the
scheduler owns: every call has to run once and none from an overwritten
record. Before that it runs two compiler passes on functions built in
the test: the simplification pass has to tag a load of an FPR as never a
denormal when every way into its block stored a clean value, a loop back
into the block included, and not when one way stored a sum or passed a
debug break; the dead CR store pass has to leave one, two or three of four
stores to `cr0` depending on which blocks read it. It also gives a
kernel `ObjectTable` five bare objects and checks the handles they get, a
duplicate, lookups, and that a retain, a close and a removal of a handle
one slot past either table, or far past, are refused; with the old bound
put back the close corrupts the heap and the run ends there. Before that
it installs a fatal-error handler as the core does and checks that
`xe::FatalError` reaches it and returns, and that a thread calling
`xe::FatalErrorNoReturn` reaches it and goes no further, with the process
alive through the rest of the test. The core's own handler in `libretro.cpp`
and the call sites that now fail instead of exiting are not run by it. CI runs it on
Linux x86_64 and arm64 after the build. The A64 backend's run of it has so
far been a cross build under `qemu-aarch64`, not hardware.
It also runs critical sections in guest code, free ones and every kind that goes
to the export, and two threads that count under one.

Short functions are run and timed: calls, tail branches and calls through a
pointer, `stvlx` and `stvrx` at every offset and one past the last page, `sraw`
by 0 to 129 with its carry, constants worked out by the compiler, and the FPSCR
after recording and other forms. The times are printed and not checked.

Loops that wait for another thread are run with the test in the host's place:
one on a flag and one that takes a lock to look have to offer the processor
exactly as often as said, and `strlen`, a count, a walk along a list and a loop
that writes not at all. Two more call a function each turn: one waits as the
Direct3D library does for the GPU and has to offer, one walks a list with its
place only on the stack and must not. A loop that never offers is ended after
ten seconds, so the test fails and does not hang.

It also reads guest wide strings with `read_u16string_and_swap` (to the
terminator and to a count before, at and past it, and an empty one), and
goes through `XConfig` with no kernel running: reads, and writes of a value
already set, of a language and a volume the setting does not take, of too
few bytes and of no buffer, none of which may reach for the title's config
file. A string profile setting has to keep the guest's bytes and give them
back in the host's order, and strings are measured through both overloads
of `size_in_bytes`. A raw module is asked to load a file that is not there
and has to refuse. A content manager on a temporary directory is given twenty
names that are not one entry of it - none, `..`, paths of both kinds - and
may delete, make and write nothing for them beside the save that is there;
a thumbnail is then written, sized, read back into a buffer of exactly its
size and refused at one byte over 16 KiB. Enumerators of played titles and of achievements are
started at, one past and far past their last item, which must give no
items, and from the middle, which must give the rest. The music player's argument structures are held
against the sizes the table of message blocks has for them. The guest's printf is run into a small buffer with
fields of two billion, twenty digits of width, the most negative `*` and a
`%n` with nowhere to store, for the right text, the right count and all of
it inside a second. A handle is given five references by count and has to
be there after five releases, and takes no count that passes what it holds. A null
object pointer has to come back as no object. A GPD
with more gaps than its free table had rows is written and read back; one
with entries outside the file or shorter than their record, and an SPA
whose every count asks for more than is there, load to what fits; both are
then loaded cut short at each length, and the SPA with each byte set to FF. An
Account file made with the real primitives has to be, byte for byte, the
file it was before the codec was a C module, for both keys, and a file as
long as the record alone is refused. A setting of each
of the 256 types a file can give is read as a number only when it is one.

## Breakpoints

`run_breakpoint_tests.sh` / `.cmd` build `breakpoint_test.cc` with the core's
handling of faults: with no debugger attached `Break()` raises
nothing, and a compiled breakpoint comes to the handlers as a fault
of an instruction. `CXX=x86_64-w64-mingw32-g++ RUN=wine` runs the Windows side
elsewhere.

## Thread objects

`run_thread_object_tests.sh` builds `thread_object_test.cc` as a library and as
the program that loads it. What was made with `ThreadObject` is destroyed once,
with its thread or when that unloads the library, and not at the end of the
process. `CXX=x86_64-w64-mingw32-g++ RUN=wine` runs it with MinGW, whose own
`thread_local` fails it (`DEFS=-DPLAIN_THREAD_LOCAL`): it destroys the main
thread's objects a second time. The script also looks for `thread_local`
objects of library types in what is built for Windows.

## Base containers

`run_base_tests.sh` / `.cmd` build `core_base_test.c` with
`libretro/core_arena.c` as C89:

- the ring buffer against a plain queue of the same bytes, through copies,
  lent ranges and offsets advanced by hand, with the command ring's
  big-endian words across its end;
- the bit reader's fields against the same bits taken one at a time, and its
  copies bit for bit with the neighbouring bits left alone;
- the arena's alignment, rewind, contents, reuse of the same memory after a
  reset, and an allocation larger than a chunk, which gets its own and is
  found again after a reset past the small ones;
- the wildcard matcher's patterns, including the cases where it has always
  differed from a glob, and a pattern too long to keep.

The C++ classes over them are not built by these runners.

The same runners build `core_text_test.c` as C89, for `core_utf8.h` and
`core_string_buffer.h`:

- every character libretro-common's `utf8_put` writes read back by the
  core's reader, and each kind of malformed sequence read as one U+FFFD a
  byte without reading past the end;
- the hash against a reference, ASCII folding, searching for characters and
  for whole text, and the path functions against tables of cases, with
  canonicalization also done in place;
- UTF-16 both ways (to UTF-8 through libretro-common, whose
  `encoding_utf.c` the test links), with lone surrogates, too little room,
  and text at an odd address;
- the string buffer against a plain array across several growths, exactly
  full, and with memory refused for the first block and for growth.

And `core_gdfx_test.c`, for `core_gdfx.h`, on directory tables it builds:

- finding the partition, with a root too small or too large and a
  descriptor cut off, and sector ranges inside and outside the image;
- walks in tree order, the fields of an entry, padding at a sector's end and
  an empty directory, and 300 random trees laid out the way discs are
  against the order their names sort in;
- damage: links past the end, entries and names cut off, links that loop to
  the left, to the right and through two entries, and a stack too small;
- the root lookup by name without regard to case, which skips directories.

And `core_vfs_names_test.c`, for `core_vfs_names.h`: the absolute path, path
and name of an entry as one text, for the root, mount paths with and without
a trailing separator, paths that end with separators, and a child's path
from its parent's.

Last, `blocking_io_call_test.cc` (C++20, on its own header): a closure with
more captures than a `std::function` holds in place is run through
`BlockingIoCall::Borrow` without being copied and without an allocation,
mutable and const closures included. `core_text_test.c` covers `xe_utf8_trim`
and `xe_utf8_next_line`.

`core_name_rules_test.c` covers `core_name_rules.h`: hexadecimal directory
names by length and case, gamertags and patch file names.

`core_input_slots_test.c` covers `core_input_slots.h`: a slot's connection is
news only when it changes.

`core_page_watch_test.c` covers `core_page_watch.h`: watched pages against a
flag for each, and what of memory is in them, with pages of 4 and 16 KiB and
a heap that starts within one.

`core_table_lookup_test.c` (`run_table_lookup_tests`) has threads look up handles,
functions and pages while another one changes those tables and has them grow. No
object is freed while it is looked up, and a function that is ready is the one of
its address.

`core_access_turn_test.c` (`run_access_turn_tests`) covers `core_access_calls.h`
and `core_xma_turn.h` under threads: nobody is called who has left, and no XMA
context is decoded after the title took its kick back and waited.

`core_node_pool_test.c` covers `core_node_pool.h`: which sizes are kept, blocks
handed back out last in first out within their class and never across
classes, and draining. `jit_storage_test.cc` (C++20) counts allocations:
`xe::InlineFunction` holding, moving and ending closures makes none, nor
does copying an `xe::InlinePlainFunction`, and a growing generator given 50
functions of 1 to 400 labels after a first of 400 makes none either: Xbyak's
on an x64 host, xbyak_aarch64's on an ARM64 one. Built against the
assembler's own header instead of `xenia/base/xbyak.h` or
`xenia/base/xbyak_aarch64.h` it fails at the first of them.

`core_handle_table_test.c` covers `core_handle_table.h`. With the first
table size set to 64 it takes and gives back slots 60,000 times for a guest
table and as often for a host one, and every slot has to be the one a walk
over the slots one at a time from the mark finds, which is how the table
looked for a free slot before; the tables grow seven times on the way. It
then checks that a slot at or past the end is no slot, that growing keeps
what is there and never shrinks, and the handle list: four handles held in
place, a fifth moving them out in order, removal and resizing. Last come
references added to a slot by a count: up to the most a slot holds, one
past it, the largest number, and a slot already below zero.

`core_rtl_test.c` covers `core_rtl.h`. System times are taken apart and
compared with a calendar walked a year and a month at a time: fourteen
midnights with known dates (1601-01-01, the ends of a leap year, a century
and a 400-year cycle, three outside 1678 to 2262), the largest signed and
unsigned times, and 6,000 others, a third of them within two days of a
year's start; each has to come back as the time it was, and dates that do
not exist are refused. PE headers are read from a built image with the
readable range cut at each structure's last byte, and with header offsets
that are negative, 256 MiB, or just past the end. Copies into counted
strings are checked byte for byte around their capacity, down to none.

`core_rsa_test.c` covers `core_rsa.h`: five powers of 512 to 4096 bits
whose answers come from Python's `pow()`, one with an even modulus and one
with a base above its modulus, each also computed into the buffer its base
is in; sizes below, above and far above the range, which must be refused
with nothing written; and 700 powers of every shape (a modulus of zero, of
one, of one digit, with leading zeros, digits of all ones) against a power
taken a bit at a time by doubling, adding and subtracting, which shares no
code with the division under test.

`core_waitable_test.c`, run by `run_scheduler_queue_tests.sh` and `.cmd`,
covers `core_waitable.h`: events and semaphores waited for alone, any of
several and all of several, two threads that take turns, 30,000 releases for
four waiters of both kinds, a table where each guest needs two forks at once,
events that are freed as soon as the wait is over, and waiters that have to
sleep and not look again meanwhile, and 3,000 waits ended by an alert.
`core_host_thread_test.c` covers `core_host_thread.h`: 600 threads held back or
not that return or end themselves, 200 that nobody waits for, and one that is
alerted 2,000 times.

`core_dpc_queue_test.c`, run by the same scripts, covers `core_dpc_queue.h`:
procedure calls queued once, in order and with their first arguments, taken
back and queued again, three threads that queue and take back while a fourth
runs them, where every one queued ends once, and things due later.
`run_guest_wait_tests.sh` has twenty deferred requests at once with a
procedure call behind them.

`host_thread_test.cc`, run by `run_host_thread_tests.sh` under both
sanitizers, covers `xe::threading` on top of those: wait handles, pulses,
alertable waits, and threads that return, end themselves or throw. With `MEASURE=1` it
prints what a signal takes. `CXX` may be MinGW's, with `RUN` to run it.

`core_net_socket_test.c`, run by `run_net_socket_tests.sh` and `.cmd` under
both sanitizers, covers `core_net_host.c` and `core_net_socket.c` on the
loopback. Of the first: a call with nothing to do yet, datagrams in pieces and
too long for their reader, a full stream, one whose reader is gone, which must
not end the process, and a connection nobody answers. Of the second: one
signal for each arrival and none before the last was read, room to write once
there was none, accepting, connecting and being refused, the end of a
connection behind data that is still unread, a hundred sockets at once, 300
sockets closed while three threads use them, and a stop with sockets open.
Every event's reference has to come back.

`core_net_select_test.c` covers `core_net_select.h`. Guest sets are read
with counts of 65 and of all ones, which must give 64 handles and write
nothing past them, with a handle of all ones ending a list, and are written
back. Outside Windows the wait then runs on a real socket pair: nothing to
read and room to write, a byte arriving, a wait that runs out, a socket
that is gone beside one that is not, the other end closed, and, where the
limit on open files allows it, descriptors 1200 and 1201, which the host's
`select()` cannot take. On Windows only the sets are tested; the Winsock
wait is compiled and not run.

`core_net_options_test.c` covers `core_net_options.h` on a UDP and a TCP
socket, outside Windows: each option is set from the guest's bytes and then
read from the host with `getsockopt()` (a 64 KiB buffer that must not come
out as 256 bytes, flags as four bytes and as one, keep-alive leaving the
buffer size alone, linger in both spellings, a 1500 ms timeout as a
`timeval`), and read back through the header; then an option the core does
not know, buffers too short, and a closed socket, whose host error has to
come back. On Windows the header is compiled and nothing is run.

`core_xex_imports_test.c` covers `core_xex_imports.h` on a table of two
names and two libraries, then on the same table with each field saying more
than there is: the table or its names larger than the bytes available, 33
names or four billion counted where two exist, one counted where two exist,
a name with no zero before the names end, a record larger than what is
left or smaller than its own header, more import slots than a record
holds, and offsets at and past the end.

`core_net_buffers_test.c` covers `core_net_buffers.h` on an array of twenty
guest buffers: their sum against limits at, above and below it, two lengths
whose sum wraps 32 bits, a count of four billion that must stop at the
third buffer, and a total of exactly 65507 bytes and of one more.

`core_xma_index_test.c` covers `xe_xma_context_index`: the first and last
of the 320 contexts by their first and last bytes, and the addresses that
are no context's (one past the last, before the first, null, far away,
anything before the contexts exist), which must give -1.

`core_xconfig_test.c` covers `core_xconfig.h`: every setting the core has by
its bytes, with guards either side of the buffer, and every other category
and number, which must read as nothing; then writes of a value already
there, of a language, a region and a volume the setting does not take
(infinities and NaNs among them), of fewer bytes than the setting has, of
no buffer, and of every setting that takes no write.

`core_title_settings_test.c` covers `core_title_settings.h`, the file that
keeps what a game changed of them: lines cut short, of another section and with
values that are none, which read as nothing and can still be written over, and
that writing one line leaves the rest of the file, also of older versions of
the core, as it was.

`core_user_data_test.c` covers `core_user_data.h`: keys taken apart, the
size taken of a number, a string and a binary for each size a title can
give, the buffer a read of profile settings needs (by XUID for no users,
for several, and for the first count of users that takes it past 32 bits;
no settings, 33, no keys), and an array of records at a guest address
with ten records' room left before the end of the address space.

`core_graphics_api_test.c` covers `xe_graphics_api_pick`: Auto against
every context type a frontend can name, a frontend that names none, the
two named backends whatever the frontend runs, values the option does not
have, and all of it again on a host with no Direct3D 12.

`core_content_name_test.c` covers `xe_content_name_ok`: names titles use,
no name, names of only dots and spaces, names with a separator or a colon,
every byte value between two letters, and a full 42-byte name with no
terminator.

`core_code_scan_test.c` covers `core_code_scan.h`: functions found by each of the
ways there are and near misses of them, the tables of initialisers, the register
helpers against a hash of the list they replace and up to the image's last word, and
3000 images of noise with headers that point anywhere.
`run_code_queue_tests.sh` and `.cmd` have six threads work through queues that their
work adds to, under the address and the thread sanitizer: each address is taken once
and every thread is let go.

`core_enumerate_test.c` covers `core_enumerate.h`: the next batch of an
enumerator from every start around a short list, at the end, one past it
and at the largest number there is, and bytes at an offset against a
buffer's room, with sums that wrap. The store for its items is filled past
its first block and taken in batches, into room for fewer than there are.

`core_app_messages_test.c` covers `xe_app_message_block`: each message of
the five apps by the bytes its handler reads, the ones that read none,
an app there is none of, and the dispatcher's question for a null block,
one that is there and one too near the end of the address space.

`core_format_field_test.c` covers `core_format_field.h`: a width from
digits up to, at and past the largest int and from thirty-two nines, a
width from an argument that is negative or the most negative there is,
and the count of characters added to at its limit. The runner's UBSan
makes an overflow in any of them a failure.

`core_tls_test.c` covers `core_tls.h`: a thread's storage laid out with
no header, a usual one, initial values longer than the data, and sizes
that wrap 32 bits either way, then indices at, past and far past the
slots, among them ones whose four-byte offset wraps back inside.

`core_xdbf_test.c` covers `core_xdbf.h`: a file's tables against its size
at every length, counts that wrap when multiplied, entries inside and
outside the data, a written file's size from its parts, and the cursor at
the end of an entry, with record counts it cannot hold and a section end
that would move it back.

`core_file_request_test.c` covers `core_file_request.h`, offsets that mean the end or
the position, lengths past what a file or guest memory holds and scattered reads, and
`xe_guest_path_is_name`. `run_guest_file_tests.sh` and `.cmd` link the built core and
call the kernel's file exports themselves, with a guest thread's context, on a folder
in the build directory: positions, renames, completion waits, bad handles, and files
deleted, overwritten, resized and dated while others have them open, or taken away by
another program. Four threads open, replace and delete one file at once.
`core_clock_test.c` covers `core_clock.h`: the title's clock read all the time
for 50 ms and still as fast as the host's, its pauses, and the lengths of waits
until a time from now or a date.
`core_file_time_test.c` covers `core_file_time.h`.

`core_compared_pages_test.c` covers `core_compared_pages.h` with a title that
writes at random and a GPU whose copy has to be the title's whenever a draw reads
it, and counts the protections and faults of a ring filled every frame with and
without it. `compared_memory_test.cc` (`run_guest_heap_tests`) does the same with
`SharedMemory`, guest memory and real faults: watches, writes of the GPU, uploads
that fail, memory that is freed, and `Protect` where nothing changes.

`core_texture_memo_test.c` covers `core_texture_memo.h`: a texture is found under
its own key only, not after it is forgotten, and textures one after the other in
memory spread over the places.

`core_native_objects_test.c` covers `core_native_objects.h` against a plain array,
through growths. Group 6 of `guest_wait_test` sets objects up again at one address,
through the exports and as the XDK does it inline, and counts what the kernel has.

`core_resolve_staged_test.c` (`run_resolve_staged_tests`) covers `core_resolve_staged.h`:
400,000 random resolves, reads and steps of the GPU against a page by page record of
which submission wrote what.

`core_resolve_provide_test.c` (`run_resolve_provide_tests`) covers
`core_resolve_provide.h` and `core_page_claims.h`. One thread resolves pages that
overlap and submits, two read and two write them as after a fault and give pages
away, with copies that fail and without. No read is older than what the GPU was
through with, and no copy lands over what was written since. `SANITIZER=-fsanitize=thread`
runs it with the thread sanitizer.

`core_content_request_test.c` covers `core_content_request.h`: every way to ask for a
save, with and without the save and its root, and the names a root can have.
`run_guest_content_tests.sh` and `.cmd` make, open, empty, replace and delete saves
through XAM's exports, open and closed, and look at what is left on the host. They
list packages with the same name for a player and for all, and what a publisher's
titles share, and install title updates by turns: several versions, one for another
build of the title, and one with files and no code.

`core_xex_exports_test.c` covers `core_xex_exports.h`: every field and entry of an
export directory with numbers outside the image, the image cut at every length and
20,000 of noise, tables by ordinal and header texts without an end.
`core_tile_image_test.c` covers `core_tile_image.h`, a picture in textures of every
size around its own, in buffers of just the bytes it says it writes.

`core_video_aspect_test.c` covers `core_video_aspect.h`: the scaler's picture against
the plain fraction, sizes of nothing and the largest a title can say.
`run_guest_system_tests.sh` and `.cmd` call the module, object, video, info and debug
exports on the built core as `run_guest_file_tests` does the file ones, with links that
loop, ranges that are none and null pointers, and load XEX images made in the test
beside other allocations.
Once the title has ended they look for the cache drives again, and tell a disc image
from what is none.

`run_guest_wait_tests.sh` and `.cmd` run guest threads that wait: two sets and a
pulse with nobody run in between, a set and a reset at once, headers the title
writes itself, a semaphore where an event was, a thread that ends with a read
still pending, requests issued as soon as the last one's status is there, and critical
sections that are entered before they are initialized. The eighth group has a name whose
first handle is closed, one object given twice to a wait, listeners that are closed, and
procedure calls taken back before they run. The last two have timers that come due
and are set again, and host calls with three of the I/O workers held up. A number after the test's name runs one group.
Group 13 has a wait, a delay and a timer last until a date, and group 14 an APC for a
thread of the system's that is in a delay and in a wait. Group 15 has a completion port
with several threads that put entries in it and take them, and a file whose requests
have to be done in the order they were made. In group 16 a timer that queues a DPC is
taken back as it comes due, by who has the kernel's lock, and by several threads at once.
Group 17 has 18 threads on all processors signal each other while three of the host's
stop them and give them other priorities and processors, and ends threads that wait, run,
are stopped and were not started.

`run_guest_music_tests.sh` and `.cmd` send the music player's messages as a title
does, with silent songs and a sound device that takes blocks when it is let: lists,
texts, songs that are none, stops while the device is full, pauses in the last block
of a song and between two, and the end of a list. `run_xmp_player_tests.sh` and
`.cmd` cover `core_xmp_player.h`: orders, playlists removed while they are looked at,
every state by hand, and six threads against one worker, on Linux also under the
thread sanitizer.

`run_guest_pm4_tests.sh` and `.cmd` compile the GPU packet interpreter for a
processor that draws nothing and feed it a ring and buffers as a title would:
packets cut short, registers and memory there are none of, a shader over the end of
the ring, a buffer that calls itself, a wait that never ends, and shaders that point
outside themselves. `core_pm4_test.c` covers the bounds in `core_pm4.h`.
It also runs visibility and occlusion queries as packets against a host GPU
that answers when it is told to: what is drawn, left out or left to the GPU,
the option switched in the middle of a query, and what the Direct3D library
makes of two reports. `core_viz_test.c` and `core_zpd_test.c` cover
`core_viz.h` and `core_zpd.h` by themselves, answers in any order, late, lost
or for an earlier use of a query among them. `core_query_slots_test.c`
holds `core_query_slots.h` against a plain list of the host's queries.
`core_submitted_test.c`, `core_sampler_table_test.c` and `core_index_cache_test.c` do
the same for what waits for the GPU, for the host's samplers with the oldest dropped
from a full table, and for converted index buffers with writes to them before, during
and after the conversion.
`core_memory_watch_test.c` holds the ranges of `core_memory_watch.h` against a list,
its links and free places too, up to a full table. `core_memexport_staged_test.c`
stages exports that overlap, with other writes between, and compares every byte that
is copied out with what was written there last.
`core_key_table_test.c` holds `core_key_table.h`, `core_view_list.h` and
`core_page_extents.h` against plain lists, `core_handle_pool_test.c` the handles of
`core_handle_pool.h` against a list of who has which, `core_shader_flow_test.c` the exports
of random control flow against following each on its own, and `core_edram_owners_test.c` the runs of
`core_edram_owners.h` against an owner for every tile. `run_render_target_collection_tests.sh`
does so for the render target cache itself: what 40000 draws take from each other, the
transfers they ask for, and depth that is kept.
`core_host_file_test.c` makes, writes, cuts, renames and removes files and
directories: offsets past 4 GB, a file that can only be added to, times one at
a time, names that are not ASCII, a file renamed over another while it is open,
and what is there no more or not empty. It also removes trees with links in them,
and asks for the space there is. `core_path_test.c` takes paths apart, with those
only Windows has. `core_mapped_file_test.c` maps parts of a file from offsets on
and off every boundary, writes through one, and makes the file longer and shorter.
`core_host_memory_test.c` does the same with pages: where there is no room, what
protection does to which of them, code written in one view and run in another, and
views of a page each. `core_byte_copy_test.c` holds the copies of `core_byte_copy.h`
against one byte at a time, from and to every place in a line and up to pages that
are not there, and `core_register_writes_test.c` runs of GPU registers against each
by itself. `core_host_fault_test.c` takes loads and stores of both processors apart,
and has faults of its own: repaired, done in place of the instruction, led away, and
left to a handler that was there before. `guest_code_test.cc` has compiled code load
from and store to a device.
`core_dir_list_test.c` lists a directory it makes: order, sizes, times, links and 400
long names. `core_ready_list_test.c` holds `core_ready_list.h` against plain arrays through 100000
changes.
`core_kernel_lists_test.c` holds `core_fifo.h`, `core_timer_heap.h`, `core_object_names.h`
and `core_code_entries.h` against plain lists through 100000 random steps or more each.
`core_code_lists_test.c` does the same for `core_address_map.h`, `core_code_ranges.h` and
`core_user_pages.h`, and `core_file_names_test.c` for `core_name_index.h`,
`core_path_links.h` and `core_source_map.h`. `core_title_files_test.c` puts 30000 entries
into a `core_gpd.h`, writes it and reads it back, and reads a `core_spa.h` cut at every
length and with every bit of it turned. `core_patch_file_test.c` does so with a patch file,
and has every kind of value, files with errors, and all patch files of the core. `run_guest_code_tests.sh` runs 600 functions that are written over
under either of two names of their memory, by blocks and by single instructions, and reads
and writes through a user mode page table of 4 KB and 64 KB pages.
`run_shared_memory_watch_tests.sh` has watches taken back while another thread writes to
the memory, with the core's `SharedMemory`.

`run_guest_xam_tests.sh` and `.cmd` do the same for XAM and for the thread and wait
exports: sockets on the loopback, on a host thread and on a fiber, waits, tasks, threads that cannot be
made and what they leave behind, texts, devices, title data, achievements and when the
files of a profile are written, and null pointers. The three share
`guest_export_harness.h`, which sets the kernel up, runs a test on a guest thread and
calls an export by its name.

`core_xma_scan_test.c` covers `core_xma_scan.h`: packet headers, frames found by
offset (one bit early, cut by the packet's end, miscounted by an XMA2 header), the
next frame of a sub-stream, 3,000 packets of noise read in a block of their own size,
buffers at the end of physical memory and a ring of no blocks. The buffers a title
may describe go through the decoders themselves in `run_xma_decoder_state_tests`:
each of its seven once crashed, hung or wrote where it should not in at least one.

`core_account_test.c` covers `core_account.h` with stand-ins for the two
primitives, so that the framing alone is under test: a file made and read
back, every shorter file in a block of exactly its size, any byte changed,
another key, a primitive that refuses, and text fields with no terminator.

## Formatting, paths and pixel rows

`run_sweep_tests.sh` / `.cmd` build four C89 headers with their tests:

- `libretro/core_format_double.h`, the float conversions of the guest's
  `sprintf` family: `f`, `e` and `g` in their default and `#` forms, and that
  `DBL_MAX` or any precision stays inside the buffer given.
- `libretro/core_guest_path.h`, what the file system's lookups read paths
  with: every pair of bytes compared without case, the walk over components
  and which paths canonicalizing would leave alone.
- `libretro/core_unorm10.h`, 10-bit rows to RGBA8: all 1024 values against
  the float conversion it replaces, padded pitches, alpha and row padding.
- `libretro/core_readback_ring.h`, which readback buffer the host-memory
  frame paths copy into and which they show without waiting: against GPUs
  that finish at once, a call late, in bursts, ever further behind and not
  at all, no slot is written while its copy is in flight, no picture is
  shown twice or out of order, and a GPU that keeps up shows every one.

The exports, lookups and presenters that use them are C++ and are not built
by these runners.

## Raw SPIR-V operand storage

`run_spv_operands_tests.sh` exercises the production C89 storage with allocation
failure, poisoned buffers, inline/growing words and flags, overflow and reuse.
Its C++ bridge checks the actual Instruction API against independent word and
string oracles. Linux defaults to ASan/UBSan; use `SANITIZER=` for MinGW.

`run_spv_module_compare.sh` builds the baseline and current raw binary builder,
including post-processing, and compares five complete compute modules byte for
byte. `BASELINE_COMMIT` selects the control; `SANITIZER` enables instrumentation
and `SPIRV_VALIDATOR` optionally validates each output. The tested outputs also
pass `spirv-val --target-env vulkan1.1`.

`run_spv_operands_bench.sh` separates tracked allocation counts from plain CRT
construction/serialization timing. Finish other builds before measuring;
`BUILD_ONLY=1` prepares executables without timing. Results, machine/compiler
settings and limits are in `spv_operands_bench_results.txt`. These are synthetic
storage timings, not whole-shader compilation or gameplay measurements.

`run_file_span_tests.sh` checks C89 mapped ranges against an independent wide-integer oracle, destination guards, overflow, overlap and logical-tail clamping. Its C++ bridge exercises the production `MappedMemory::Slice` method and verifies that valid views borrow the exact backing bytes. Linux defaults to ASan/UBSan; MinGW uses `SANITIZER=`.

`run_file_blocks_tests.sh` exercises the production C89 extent owner and reader: byte-oracle reads across gaps/overlap/fragment changes, whole-request preflight before writes, direct destination pointers, short/error/oversized callback responses, overflow, missing coverage, allocation failure and ownership cleanup. The 64-adjacent-extent control retains one metadata record and makes one backing read; transfer-time allocator counts stay unchanged. This is a component call/storage check, not a retail disk-throughput or RSS benchmark.

## Owned libretro-common primitives and codecs

`core_audio_registry_test.c` checks a reader deliberately paused with a lease,
nonblocking retirement, a slot bound that includes undrained retirement, exact
multi-stream mixing, 4,000 concurrent stream lifetimes and root-owner release
with eight full-queue writers. It also replaces a subsystem group during a
deliberately held frontend lease and cancels one full group while another keeps
playing. Compile the queue with `XE_AUDIO_REGISTRY_TEST`
to enable its test-only lease checkpoint, and test both mirrored and forced
plain rings. The checkpoint is absent from production builds. A host-monotonic
deadline bounds fixture synchronization; it never drives emulated timing.
MSVC/MinGW C89 and Linux ASan/UBSan cover both backends. Linux ThreadSanitizer
also covers the plain backend (`-no-pie` is needed by the local TSan runtime).

`core_input_analog_test.c` exhausts all 65,536 input values for raw sticks,
saturating Y inversion, trigger monotonicity and nearest-quantization error.
It also recovers all 256 physical trigger levels after truncated or rounded
frontend expansion. `core_input_driver_test.c` uses the minimal C++ bridge in
`core_input_driver_bridge.cc` to exercise the actual `LibretroInputDriver`:
frontend polling, guest-state marshalling, small movements, endpoints, trigger
levels and digital fallback. Compile its driver and bridge as C++20 and the
test/`core_input_analog.c`, `core_input_mailbox.c` and `core_audio_cadence.c` as C89. It needs no emulator, GPU or game.

`core_run_cadence_test.c` and `core_audio_format_test.c` use the native loader
in `core_test_module.h` on Windows or POSIX (`-ldl`). Both run against the
compiled core; the format fixture accepts hardware setup without resetting it.

`core_audio_queue_test.c` checks 200,000 frames each of stereo and 5.1 concurrent
production/consumption, exact additive sample order, whole-frame publication,
physical wraps, destination bounds, the 64 ms limit, readiness wakeup and stop
while full. Build it with `core_audio_queue.c`, `core_audio_convert.c` and the common SPSC, eventcount,
thread, feature and time sources. Test both normal and `XE_AUDIO_QUEUE_PLAIN`
builds to force the non-mirrored wrap path. These are C89 component tests;
failed-content core lifecycle tests do not substitute for a loaded-game audio
or media-player teardown test.

`core_audio_samples_test.c` checks final float normalization and legacy integer
conversion, including nonfinite inputs and destination bounds. The test exhausts
all 65,536 int16 round trips and checks low-amplitude nearest-even ties,
adjacent float values and saturation boundaries. Compile it with
`core_audio_samples.c` as C89. `core_audio_format_test.c` exercises the real
native core ABI with eight frontend-format modes, 20 runs each: stereo float,
float-only and integer-only 5.1, float preference, unsupported/empty callbacks,
legacy fallback and callback retirement at unload. It accepts hardware setup
without resetting the context, so it checks silent cadence and negotiation
without a GPU or guest title, not game-produced audio correctness. Arguments:
core library, private system directory and a synthetic invalid XEX file.
Append 50 to repeat all eight modes at the maximum supported batch of 960
audio frames per run, including six-channel float and integer output.

`core_ui_queue_test.c` checks headless button policy, frontend-driven close
timing, active-request lifetime, the 64-request undrained bound, 8,000 completions
from four producer threads, and teardown with an unfinished request. Compile
with `core_ui_queue.c`, `core_audio_cadence.c` and the selected common sources
below. Strict MSVC C89, MinGW C89 and Linux ASan/UBSan runs pass. These tests
exercise queue ownership and policy, not game-specific UI compatibility.

`core_image_test.c`, linked with `libretro/core_image.c`, checks shared codec
linkage, PNG metadata, exact RGBA encode/decode and truncated input rejection.
The guest image codecs remain usable after removal of the standalone UI.

`core_hash_test.c` checks legacy XXH3/XXH64 golden folds over three seeds,
unaligned input and lengths spanning short-input, stripe and block boundaries
through roughly 1 MiB. Segmented streaming and intermediate digest calls must
match complete-input hashes. The folds were generated with the former xxHash
implementation, rather than comparing only two paths in the replacement.

`core_decompress_test.c` checks independent raw/zlib/gzip fixtures, empty output,
exact output sizes, capped growing output, history across reallocations,
truncation and corrupt trailers. Generated streams cover compression levels
0, 3, 6 and 9. Both tests compile as MSVC C89.

`libretro_common_test.c` covers native atomic publication, 100,000 SPSC/eventcount
handoffs, MPSC nodes, hash vectors and a DEFLATE round trip. Define
`RETRO_ATOMIC_FORCE_MSVC` or `RETRO_ATOMIC_FORCE_GCC_NEW` consistently with the
compiler, plus `HAVE_THREADS` and `HAVE_THREAD_STORAGE`, and link the selected
library sources listed in `third_party/CMakeLists.txt` (Windows also needs winmm).
`core_rzstd_test.c` checks a reference-generated level-9 multiblock/checksum
fixture, 180 encoded cases across sizes and patterns, output bounds, truncation
workspace reuse after errors, and exact-boundary terminal matches with offsets 1 through 32. `core_zarchive_test.c` uses a minimal C++
bridge to exercise the real archive classes: compressed/raw blocks, cross-block
random reads, four-MiB cache eviction and empty files. Its test driver is C89.
Hash timings and limits are
recorded in `optimization_measurements.md`.
These tests do not establish that the core's remaining C++ threading has been
migrated, or measure gameplay performance.

## Native media streams

`run_media_audio_tests.sh` compiles a C89 harness without FFmpeg; the `.cmd`
version links the default native production libraries. Pass generated MP3/WMA
fixture paths. The Linux workflow generates stereo 44.1 kHz MP3, mono 48 kHz
MP3 and stereo 48 kHz WMA2 using FFmpeg only as a test fixture generator.
The native helper is compared bit-for-bit with resident native float decoding,
including borrowed input, strict callback-backed windows, a synthetic 4 MiB ID3
tag skipped by extent, short-read rejection and partial decoder tails. Fixture
slurps belong to the test oracle; production keeps borrowed views or windows.

`SubmitInterleavedFrames` tests preserve tiny float values, overshoot and exact
partial block lengths. The XMA decoder fixture also exercises mono/stereo PCM
writes through both native legacy transport styles; fake style remains fake.
Native checkpoint tests no longer need FFmpeg libraries. Raw-decoder reference
benchmarks still require the optional FFmpeg build and its sources.
These are offline component checks, not sustained loaded-game/XMP teardown or
cadence measurements, and do not claim every codec is faster than FFmpeg.

## Frame and audio cadence

`core_audio_cadence_test.c` checks 800,000 consecutive fractional-clock steps at
50, 60, 60000/1001, 59.94, 120, 144, 165 and 240 Hz, plus reset and invalid-rate
handling. It links `libretro/core_audio_cadence.c` and compiles as MSVC C89.
`core_run_cadence_test.c` loads the core without a game or GPU and verifies one
video callback and 800 silent stereo frames on every run, then switches to the
per-sample callback and verifies the same sample duration. The older core fails
because a missing mixer suppresses the audio callback entirely.

```bat
cl /TC /W4 /WX /O2 /Ilibretro libretro\core_audio_cadence.c tools\tests\core_audio_cadence_test.c
core_audio_cadence_test.exe
cl /TC /W4 /WX /O2 /Ilibretro tools\tests\core_run_cadence_test.c
core_run_cadence_test.exe C:\absolute\parallel_xbox360_libretro.dll
```

## Windows content-close regression

`core_content_close_test.c` is a C89 libretro frontend that starts the real
emulator with synthetic invalid content, checks that a logging writer was
created, closes content, and requires that writer to be joined. It repeats
startup/teardown three times in one DLL, checks for any surviving threads whose
entry points lie in the core image, then verifies that the DLL really unloads. It needs a working
Vulkan driver, but no game or ROM. Use a private system directory because core
setup creates logs, embedded data and a test profile there.

From a Visual Studio developer prompt at the repository root:

```bat
cl /TC /W4 /WX /O2 /Ilibretro tools\tests\core_content_close_test.c
mkdir build\content-close-system
echo synthetic invalid content>build\invalid.xex
core_content_close_test.exe C:\absolute\parallel_xbox360_libretro.dll C:\absolute\build\content-close-system C:\absolute\build\invalid.xex
```

This exercises failed-load cleanup and DLL thread lifetime, not gameplay or
frontend-shared-device rendering.

`core_vulkan_lifetime_test.c` accepts Vulkan negotiation, rejects a retained
core device-destroy callback, and creates actual negotiated devices. One device
survives context destruction and a second survives content close and verified
core DLL unload; the frontend waits for and destroys each device afterwards.
This directly covers a video thread destroying its cached device after unload.

`core_d3d12_lifetime_test.c` opens synthetic invalid content using the D3D12
backend, exercises repeated context reset/destruction, and checks that no device
negotiation callbacks were registered. After verified core DLL unload it creates
a fence on the frontend's device and signals it from the frontend's queue,
requiring completion within five seconds before releasing frontend COM objects.
An optional fourth argument selects negotiation coverage: Vulkan modes 0 through
4 cover no support query, explicit v1, v2 wrapper creation, rejected v2 and
wrapper failure. D3D12 modes 0 through 3 cover legacy, v2, rejected negotiation
and an older returned render interface. Run each mode separately.
These are lifecycle checks without guest frames; they do not test frame-copy
synchronization or gameplay.

Build in a Visual Studio developer prompt, then run either executable with the
same three absolute-path arguments as `core_content_close_test.exe`:

```bat
cl /TC /W4 /WX /O2 /Ilibretro /Ithird_party\Vulkan-Headers\include tools\tests\core_vulkan_lifetime_test.c
cl /TC /W4 /WX /external:anglebrackets /external:W0 /O2 /Ilibretro tools\tests\core_d3d12_lifetime_test.c /link d3d12.lib dxguid.lib
```

`core_d3d12_video_test.c` links the production C89 frame driver and checks 29
frames byte-for-byte on the GPU. Coverage includes legacy structs against a
guard page, sparse v2 sync indices, delayed frontend consumers, required resource
states, padded and contiguous rows, frames copied in and frames written in
place (lend and commit), a black frame over what the slot held, resize, stale fence events, bounded teardown with a
blocked queue and a lend that is refused at once, not waited for, while the
GPU has the frame. `run_upscaler_tests.cmd` builds and runs it with
`D3D12_TESTS=1`, in the Direct3D 12 lane that reports without blocking. It does not measure gameplay performance.

```bat
cl /TC /W4 /WX /external:anglebrackets /external:W0 /O2 /Ilibretro libretro\core_d3d12_fence.c libretro\core_d3d12_video.c tools\tests\core_d3d12_video_test.c /link d3d12.lib dxguid.lib
core_d3d12_video_test.exe
```

`dxil_writer_test.c` emits a compute shader directly from typed operations using
the owned DXIL/LLVM bitcode writer. It exercises integer and floating-point
arithmetic, dynamic control flow, phi nodes, casts, thread IDs and raw UAV
stores. It does not invoke a shader compiler or consume SPIR-V.
Vertex and pixel fixtures also check output-signature metadata and PSV tables.

On Linux, run:

```sh
make check-dxil-writer DXIL_VALIDATOR=/path/to/dxv
```

The check runs Microsoft's DXIL validator and requires its output to match the
native container byte for byte, including the checksum. The validator is a
development check, not a normal build dependency.

On Windows, compile `dxil_runtime_test.c` in a Visual Studio developer prompt:

```bat
cl /TC /W4 /WX /external:anglebrackets /external:W0 /D_CRT_SECURE_NO_WARNINGS tools\tests\dxil_runtime_test.c /link d3d12.lib dxgi.lib
dxil_runtime_test.exe build\make\host\dxil-writer-test.dxil
```

This creates a D3D12 WARP pipeline, dispatches the shader, copies its UAV to a
readback buffer and compares all 32 lane results against the expected values.
The authored test and support code use MSVC-compatible C89. The reused writer
implementation retains its original C code and license notices.

These foundation checks complement the integrated guest and helper stage suites below. The live D3D12 renderer uses the owned native DXIL path exclusively.

## Guest ALU instruction frontend

```sh
make check-dxil-alu DXIL_VALIDATOR=/path/to/dxv
```

This emits a shader directly from all 30 vector and 50 scalar ALU opcodes,
plus raw 96-bit Xbox ALU instruction snippets. Golden cases cover signed
zero, NaN, precision reduction, non-contracted multiply-add, dot-product
ordering, cube faces, predicate/address state, co-issue hazards, relative
addressing, source modifiers, scalar swizzles and mixed export masks.
The target also checks the authored frontend and fixtures as strict C89;
the reused bitcode headers retain their existing language requirements.

After compiling the Windows runtime fixture above, execute:

```bat
dxil_runtime_test.exe build\make\host\dxil-alu-test.dxil build\make\host\dxil-alu-test.dxil.expected
```

The fixture compares every result and state word, accepting any NaN payload
where the expected value is NaN. Integer state and signed zero are checked
exactly. The stage kill hook is instrumented in the compute fixture to verify
that inactive predicates suppress it; pixel-stage adapters must flush pending
exports and emit discard through this hook before destination writes.

The ALU frontend is independent of SPIR-V and shader-language compilers.
The live stage adapters connect it to texture policy, resource bindings, exports and pipeline creation; their integration suites are described below.

## Guest control-flow frontend

```sh
make check-dxil-flow DXIL_VALIDATOR=/path/to/dxv
```

Five raw guest programs cover nested calls and multiple returns, return without
an active call, dynamic loop counts, repeated loops, signed loop increments,
zero-count loops, predicate breaks, boolean and predicate branches, conditional
endings and loop-relative ALU operands. Each shader reports 88 output/state
words; use the Windows runtime fixture with `dxil-flow-N.dxil` and its
`.expected` file for N from 0 through 4. Clang and MSVC-generated containers
pass Microsoft's validator unchanged and execute with matching results on WARP.
The existing 1,256-word ALU execution check also passes after the shared test
storage refactor. Invalid target/source spans and missing required callbacks
are rejected by six negative fixtures.

Nonlocal guest edges use a program-counter dispatcher to keep the generated
DXIL control flow reducible. ALU and loop/call state survive backedges in
entry-block storage. Input words are decoded from the caller's span directly.
Fetch and memory-allocation callbacks are instrumented in these fixtures;
they do not implement real vertex/texture access. The live vertex, pixel and domain adapters provide those callbacks; their suites test the stage bindings.
## Guest vertex-fetch frontend

```sh
make check-dxil-vertex DXIL_VALIDATOR=/path/to/dxv
```

This checks raw instruction decoding, all 15 vertex formats declared in
`xenos.h`, four byte orders, signed and unsigned integer/normalized conversion,
both signed repeating-fraction modes, exponent adjustment, constant swizzles
and preserved lanes. Reserved swizzle 6 and unsupported formats are rejected.
Half-float conversion retains the existing Vulkan path's IEEE binary16
behavior; extended-range Xenos half floats are not implemented.

Full and mini fetches keep address, exclusive bound and byte order in runtime
storage. The memory adapter receives dword addresses and an in-bounds condition;
it must prevent unsafe reads. Only dwords referenced by the swizzle are loaded.
Predication suppresses reads and address-state updates. A full fetch with only
preserved lanes still updates the address for following mini fetches.

The execution fixture checks floor/nearest index conversion, signed offsets,
mirror-window masking, upper bounds, relative registers, fetch suppression and
load counts. It includes a raw guest program routed through the control-flow
frontend and vertex decoder. Run the Windows fixture with
`dxil-vertex-test.dxil` and `dxil-vertex-test.dxil.expected` to compare all 472
output/state words. Clang and MSVC generators pass validation and WARP execution;
the authored code also passes strict C89 and MSVC `/TC /W4 /WX` checks.

Fixture memory is a shader-local array. The live vertex/domain adapters use this frontend with shared-memory resources and native stage exports.
## Bound GPU resources

```sh
make check-dxil-resources DXIL_VALIDATOR=/path/to/dxv
```

The native resource helpers create DXIL handles, read raw buffers, and select
scalar words from dynamically indexed constant-buffer vectors. Guarded reads
branch around the buffer instruction and merge zero for inactive accesses.
The vertex adapter also rejects physical addresses outside the 512 MiB Xbox
window before converting dword addresses to bytes. The stage assembler remains
responsible for declaring resources and assigning registers/ranges.

The fixture declares an output UAV (`u0, space0`), a shared-memory SRV
(`t0, space0`) and fetch-constant CBV (`b4, space1`). A raw guest program
executes full and mini vertex fetches through the control-flow frontend,
using those actual bindings. Additional cases cross constant-buffer vectors,
exercise every vector component, and reject out-of-buffer, outside-window
and wrapping addresses. Malformed input types and resource indices are also
rejected before emitting invalid DXIL. The shader produces 128 output/state
words. Run it with the generated input files:

```bat
dxil_runtime_test.exe build\make\host\dxil-resources-test.dxil build\make\host\dxil-resources-test.dxil.expected build\make\host\dxil-resources-test.dxil.memory build\make\host\dxil-resources-test.dxil.constants
```

The Windows fixture reads input files directly into mapped upload buffers.
Its original two/three-argument invocations still use the single output UAV.
Clang and MSVC-generated resource shaders validate unchanged and execute on
WARP. The live stage adapters use these resource helpers; the integration suites below exercise complete guest shaders.
## Native texture sampling primitives

```sh
make check-dxil-texture DXIL_VALIDATOR=/path/to/dxv
```

The guest decoder extracts all eight texture opcode encodings, addressing,
swizzles, filters, LOD flags, signed bias in sixteenths and signed offsets in
halves. Decoding the packet does not yet implement all its guest semantics.
The native sampler primitive emits DXIL sampleLevel, sampleGrad, sample and
sampleBias operations with float results, validating stage, operand types,
dimensions and native integer offsets before emission. Implicit and bias
sampling are restricted to pixel shaders in the current Shader Model 6.0 path.

The compute execution fixture binds an RGBA32F 2D texture containing 4x4 and
2x2 mip levels, plus point and linear static samplers. Eleven cases compare
88 output/state words: point/linear filtering, explicit mip selection,
gradient-selected mips, linear mip blending, signed integer offsets and clamp
addressing. Run the Windows fixture with the generated texture file:

```bat
dxil_runtime_test.exe build\make\host\dxil-texture-test.dxil build\make\host\dxil-texture-test.dxil.expected build\make\host\dxil-texture-test.dxil.texture
```

Rows are read directly into mapped D3D12 upload footprints, then copied to the
GPU texture. The four-argument invocation selects this texture fixture; existing
buffer fixtures keep their original arguments. The separate
`dxil-texture-ps-test.dxil` checks implicit and bias sampling through the
validator only. Clang and MSVC generators pass both shader validations; the
2D compute fixture also passes WARP execution.

The primitive accepts 1D, 2D, 3D, cube and 2D-array views; execution coverage in
this fixture is 2D. The live texture stage adds guest coordinate/face conversion, half-texel offsets, signed/gamma treatment, sampler policies and register writes.
## Windows GNU compiler and ABI checks

The following fixtures are authored in MSVC-compatible C89. They can also be
compiled with MinGW-w64 GCC using `-std=c89 -Wall -Wextra -Werror`.

- `core_events_test.c` checks coalesced title-stop requests and stale-state
  clearing. Run `make check-core-events` on Windows or Linux.
- `core_vblank_test.c` checks 20,000 frontend requests and 128 stop/join races
  without sleep or timer-driven wakeups. Compile it as C89 with
  `libretro/core_vblank.c`, `HAVE_THREADS`, the root/common include paths and
  the common thread/eventcount implementations.
- `context_switch_test.c` checks two fiber resumes using owned libco. Compile
  with `-Ithird_party/libretro-common/include -DLIBCO_MP` and link
  `third_party/libretro-common/libco/amd64.c`; use `aarch64.c` on ARM64 with
  `-D_GNU_SOURCE -DHAVE_POSIX_MEMALIGN=1`. The AMD64 source also builds with
  MSVC `/TC`, without a separate assembler.
- `core_fiber_test.c` exercises the production guarded-stack wrapper through
  `core_fiber_bridge.cc`, linked with the core's base/common libraries. It
  checks callback return, stack reuse, suspended restart/deletion, caller
  tracking, host-thread exit and migration, deep-stack growth with canaries,
  and eight concurrent workers.
  Compile the driver as C89 and bridge as C++20. On Linux, instrument the
  driver, bridge, `threading_fiber.cc`, `core_fiber_stack.c` and `core_fiber_context.c` with
  `-fsanitize=address,undefined -fno-omit-frame-pointer`; run with
  `ASAN_OPTIONS=detect_leaks=1:detect_stack_use_after_return=1` and
  `UBSAN_OPTIONS=halt_on_error=1`, then repeat with stack-use-after-return
  detection disabled. Linux sanitizer checks also verify retired fake-stack
  mappings are released. Dependency archives must use the same compiler ABI.
  `build_core_fiber_benchmark.cmd` and `run_core_fiber_benchmark.ps1` compare
  the production wrappers, extracting the old implementation from Git history.
  Results and limitations are in `results/fiber-9950x3d/README.md`.
- `d3d12_struct_return_test.c` checks five D3D12 C ABI adapters against real WARP
  objects. Compile it with `src/xenia/ui/d3d12/d3d12_struct_return.c`, add
  `-Isrc -isystem . -isystem third_party/DirectX-Headers/include`, and link
  `-ld3d12 -ldxgi -ldxguid -lole32 -luuid`. The C adapter object can also be
  linked to the fixture compiled as C++ to check calls from the renderer.
- `core_load_test.c` loads a native core, checks the 25 required libretro exports,
  API version and core name, then unloads it. Compile with `-isystem libretro`.
  Run `core_load_test.exe ./parallel_xbox360_libretro.dll`, then repeat with
  `lifecycle` as the second argument for two init/deinit cycles before unload.
  On Linux, compile with `cc -std=c89 -isystem libretro tools/tests/core_load_test.c -ldl -o core_load_test`
  and run `./core_load_test ./parallel_xbox360_libretro.so lifecycle`.

The Windows GCC build passed all these checks, including the context-switch
and D3D12 adapter tests compiled with MSVC. These are ABI and lifecycle smoke
checks; they do not exercise game execution or an actual title exit.

## ARM64 system-register checks

`arm64_sysreg_test.c` checks the owned C89 register-read helpers: counter
frequency is nonzero, consecutive counter values do not decrease, and reading
DCZID does not fault. The helpers use MSVC intrinsics, Clang ACLE intrinsics,
or GCC assembly for the same architectural registers.

For a Linux cross-build, compile with
`aarch64-linux-gnu-gcc -O2 -std=c89 -pedantic-errors -Wall -Wextra -Werror -Isrc tools/tests/arm64_sysreg_test.c -o arm64_sysreg_test`
and run `qemu-aarch64 -L /usr/aarch64-linux-gnu ./arm64_sysreg_test`.
The test also compiles as strict C89 with the Android NDK compiler. QEMU is
only a development test dependency, not part of the core build.

## Native geometry stages

`make check-dxil-geometry DXIL_VALIDATOR=/path/to/dxv` emits twelve native
geometry variants: points, rectangles, quads and scaled lines, each with a
minimal signature, six clip planes, or six cull planes. Large signatures
also carry sixteen interpolators, point size, point coordinates and vertex kill.
No SPIR-V is generated or consumed. The fixture also emits a matching native
vertex shader alongside each geometry container as `<path>.vs`.

Compile `dxil_geometry_runtime_test.c` with MSVC `/TC /W4 /WX` or MinGW GCC
`-std=c89 -Wall -Wextra -Werror`, linking D3D12 and DXGI. Run it with a generated
geometry filename and primitive type (1 through 4). It draws on WARP, reads
stream output, and compares the six triangle vertices and their attributes.
All twelve variants pass. The optional generator argument 1 injects a NaN,
2 sets one cull plane negative, and 3 supplies zero point size or a degenerate
line. Pass `discard` as the runtime test's final argument for these fixtures;
ten such cases pass with no stream output.

The authored stage/container, geometry, texture frontend and fixtures pass
strict C89 checks with GCC and MSVC. The native geometry generator is connected
to the D3D12 pipeline cache; game rendering has not been tested.
## Native EDRAM packing and dumps

`make check-dxil-edram DXIL_VALIDATOR=/path/to/dxv` emits the native format
fixture. Run `dxil_runtime_test.exe <shader> <shader>.expected raw` for exact
bit comparisons, including NaN payloads. Its 8,576 words cover all 1,024 7e3
encodings, saturation, ties, 20e4 depth remapping and integer-view formats.

Build `build/make/host/dxil-edram-dump-test` (append `.exe` on Windows).
Arguments are output path, resource format, depth flag, MSAA enum (0/1/2),
and layout configuration (0/1/2/3: native, scaled, native source in scaled
layout, native destination). All 168 combinations of the twelve color and
two depth formats, three MSAA modes and four configurations pass validation.
The 0/0/0/0 fixture also writes texture, expected and constant-buffer files.
Run `dxil_runtime_test.exe <shader> <shader>.expected <shader>.texture
<shader>.constants dump` to compare the 128 written EDRAM samples on WARP.
The unmodified columns outside that dispatch region are not compared.

For the MinGW runtime harness, add
`-isystem third_party/DirectX-Headers/include` and link D3D12, DXGI and dxguid.
Both GCC and MSVC harnesses pass the format and dump execution checks.
Standard dump generation is connected to the D3D12 render-target cache;
direct resolves and ownership-transfer shaders also use native emitters.
The dump generator accepts an additional `1` argument for a direct resolve.
All 168 direct variants also validate. The optional final case number 0..7
selects unchanged output, 8in16, 8in32, 16in32, red/blue swap, array slice,
array plus byte swap, or half-pixel fill. Format 0 emits executable 32bpp
data; format 15 with case numbers 8..15 emits executable 64bpp float data.
These fixtures initialize the output buffer to zero and compare all words,
including untouched bytes, using the runtime harness's `resolve` mode.
All four scaling configurations pass all eight cases for both pixel widths:
64 WARP executions. Cases with 64bpp data also cover low-half red/blue swapping
and the 8in64 dword exchange. The runtime fixture compiles with GCC and MSVC.
D3D12 dump and direct-resolve generation now call the native emitter directly;
ownership transfers now do the same.
`make check-dxil-pixel-interface DXIL_VALIDATOR=/path/to/dxv` checks float and
integer color outputs, unpacked depth/stencil outputs, and per-sample input
metadata needed by ownership transfers. All five validate and pass WARP pipeline
creation. For that pipeline check, place a compatible native VS from the geometry
fixture at `<pixel-path>.vs` and run `dxil_geometry_runtime_test.exe <pixel-path>
<mode> pixel`. This checks pipeline creation, not pixel execution.
`make check-dxil-edram-transfer DXIL_VALIDATOR=/path/to/dxv` validates all
10 ownership-transfer modes across 36 MSAA/scaling configurations, plus all
144 color-format pairings, 136 depth/stencil pairings and six policy variants. Depth and stencil SRVs are declared only when read.
Policy flag bits select no-discard stencil (1), 7e3 value conversion (2) and pixel-converted depth (4). The fixture arguments are `<output> <mode> <variant> [source-format dest-format [flags]]`.
`dxil_edram_transfer_runtime_test.c` executes color-to-color transfers on WARP.
Compile as C89 with the Windows SDK, linking d3d12.lib and dxgi.lib. Run it with
`<pixel-shader> <native-geometry-fixture.vs> <config>`; configs 0..3 correspond
to generator variants 0, 9, 18 and 27. Each compares every rendered float bit
for unchanged, scaled-to-native and native-to-scaled layouts. These four runtime
checks cover color preservation and coordinate remapping; the other modes
currently have container validation coverage rather than runtime comparisons.
`make check-dxil-depth-only DXIL_VALIDATOR=/path/to/dxv` validates six native
host-depth shaders: unchanged depth, float24 truncation and float24 rounding,
each with or without coverage counting. The generator arguments are
`<output> <depth-mode 0..2> <count-coverage 0..1>`.
Compile `dxil_depth_only_runtime_test.c` as MSVC C with d3d12.lib and dxgi.lib.
Run `<pixel-shader> <native-geometry-fixture.vs> <depth-mode> <count> <samples>`.
Samples may be 1, 2 or 4. An optional `disabled` or `slot3` checks counter
suppression or the 16-byte query stride. A final case number 0..10 selects
independent depth-bit expectations for underflow, halfway ties and clamping;
use `open` before the case number for the default counter slot. Single-sample
runs compare the rendered D32 depth bits; all runs compare the full counter
buffer, including untouched lanes. MSAA depth values are not read back.
The native host-depth and ROV depth-only shaders are connected to pipeline initialization.

`make check-dxil-rov DXIL_VALIDATOR=/path/to/dxv` checks the native ordered-buffer
pixel shader and the depth/stencil compute fixture. The latter emits 49,152
runtime input records covering compare functions, all stencil operations,
read/write masks, clamp/wrap boundaries and disabled tests. Execute it with
`dxil_runtime_test.exe <shader> <shader>.expected <shader>.memory <shader>.constants`.
All 393,216 output words match the independent CPU reference. Packed EDRAM words
are compared exactly, including patterns that resemble floating-point NaNs.

`make check-dxil-rov-depth DXIL_VALIDATOR=/path/to/dxv` checks 24 native ROV
containers across guest MSAA, scaling, survey mode and failure-counter policy.
The generator arguments are `<output> <msaa 0..2> <scale-config 0..1> <survey 0..1>
[full-counters 0..1]`. It builds and releases the same owned shader set used by
the renderer. Unorm and float24 conversion use separate control-flow paths.

The C89 Windows harnesses compile with either MSVC and the Windows SDK, or GCC
with `-isystem third_party/DirectX-Headers/include`; link D3D12 and DXGI (plus
dxguid with GCC). `dxil_rov_runtime_test.exe <shader> <native-geometry-fixture.vs>
[layers]` checks ordered updates at 64 pixels, including 1,024 overlapping layers.
`dxil_rov_depth_runtime_test.exe <shader> <native-geometry-fixture.vs> <msaa>
<scale-config> <scenario> <survey> [flags]` compares every EDRAM word and counter
lane. Scenarios 0..9 cover pass/fail, stencil masks, disabled tests/counters,
float24, per-face state, constant and slope polygon offset. Optional flags may
contain `reverse`, `partial`, `slot3` and `nofail`; partial coverage uses
scenarios 0..6. `nofail` requires a shader generated with full-counters=0.
The final 324-run matrix covers both full-screen and partially covered triangles,
1x/2x/4x guest samples, native and 2x3 scaling, both faces, counter suppression,
survey flags and nonzero query slots. Guest shaders, including their ROV color
and export paths, and linked tessellation stages still need native integration.
`make check-dxil-program DXIL_VALIDATOR=/path/to/dxv` validates nine complete
raw-microcode programs through the production program layer. These cover sparse
float constants (including indices 65 and 255), runtime relative clamping, bool
and loop CBVs, calls, full/mini vertex fetch, invalid fetch bounds, texture LOD/
gradient state and serialization callbacks, and true/false predicated partial
exports. Initialization does not report guest writes. Only referenced export
slots are initialized; never-written slots read as zero. The sparse/loop sample
containers shrink from 11,732/12,660 to 5,556/6,264 bytes with this preparation.

Run `dxil_runtime_test.exe <shader> <shader>.expected <shader>.memory
<shader>.constants program` to compare all 32 words per fixture exactly.
The program runtime mode binds three CBV views of the fixture upload: float
constants at byte 0 (b1 space1), bool/loop constants at 4096 (b3 space1), and
fetch constants at 4352 (b4 space1). Both GCC and MSVC harnesses execute the
programs. The texture fixture instruments the stage-policy callback; it does
not test native texture policy or replace the existing texture sampling tests.
The native plain vertex adapter connects this layer to renderer compilation.
Memory-export allocation, pixel kill handling and texture policy use native
stage callbacks in the renderer.

`make check-dxil-guest-vertex DXIL_VALIDATOR=/path/to/dxv` validates six complete
native vertex containers. The C89 adapter uses SV_VertexID, raw shared memory
and the same system/float/bool-loop/fetch CBV bindings as the renderer. Default
point-size initialization does not report a guest export write.

Build `dxil_guest_vertex_runtime_test.c` with the same MSVC/GCC Windows harness
settings above. Run `<exe> <shader> <config 0..5> <flags 0..7> <endian 0..3>
<signed-base> <kill 0..3>`. Flags select W-not-reciprocal, XY-divided-by-W and
Z-divided-by-W. Kill values select zero, one, negative zero and a raw denormal.
The 210-case WARP matrix covers all flags in all six configurations, each
endian mode with bases -1/0/1/16777216, and nonzero kill values across the three
kill-enabled configurations. Stream output is compared against independent CPU
position, clip/cull and attribute calculations, including sparse raw exports
0/3/15 densely packed into TEXCOORD0/1/2. Six runs also pass through the MSVC
harness. These are GPU execution fixtures, not game-title compatibility tests.

`make check-dxil-guest-pixel DXIL_VALIDATOR=/path/to/dxv` builds 476 complete
pixel fixtures and their vertex companions. All seven host depth modes are
combined with explicit depth exports, generated parameters, centroid/precise
interpolation, sparse interpolators, native 2x sample mapping, conditional RT0
exports and all supported source blend-premultiplication factors.

Build the C89 `dxil_guest_pixel_runtime_test.c` harness with the Windows settings
above, linking D3D12 and DXGI (plus dxguid with GCC). Run `<exe> <pixel.dxil>
<vertex.dxil> <mode 0..475> <scenario 0..39> [guest-msaa 0..2]`. A fixture's `.vs`
companion is a simple varying producer; `.guest.vs` executes real guest vertex
microcode, including vertex fetch and ALU work. Point-parameter modes 84..111
use the simple producer; actual primitive-expansion coordinates have their own
geometry tests. The harness aliases POSITION/TEXCOORD input declarations onto
the same vertex bytes to accept the native vertex fixtures.

Modes use groups of 28: seven depth modes, with/without pixel parameters and
with/without explicit depth exports. Groups 0..6 select the base, centroid,
barycentric, point-coordinate, sparse-interpolator, native-2x and conditional-RT0
interfaces. Groups 7..16 pair the ten supported RGB/alpha premultiplication
factors. Scenarios 0..7 select normal, failed-alpha, ALU-kill, gamma, exponent
bias, alpha-to-mask, disabled-counter and nonzero-counter-slot execution.
Scenarios 8..39 check every alpha comparison function with equal, NaN, greater
and less inputs. NaN not-equal and always pass; skipped RT0 exports bypass its
alpha tests. Resolved MSAA colors use a small floating tolerance; the NaN alpha
resolve lane is unspecified and excluded, while other colors and exact query
counts still verify the comparison result. Single-sample depth words and query
counters are checked exactly.

The 6,608-case matrix covers all base interfaces, native/emulated 2x and 4x MSAA,
conditional exports, representative blend/depth combinations and alpha cases.
The fixed guest-stage ABI uses TEXCOORD rows 0..16, position row 17, packed
clip/cull rows 18..19 and generated front-face row 20. Signature tables sort by
hardware register while preserving metadata name/declaration order. Native VS/PS and VS/GS checks cover independent compilation,
including six clip planes plus a cull distance. Native shader model 6.1 adds
barycentrics and attributeAtVertex without an LLVM compiler dependency.

`make check-dxil-render-color DXIL_VALIDATOR=/path/to/dxv` validates all twelve
numeric render-color codecs. The fixtures compare 2,359,296 exact GPU output
words with `dxil_render_color_reference.h`, an independent C89 CPU reference.
They exhaust the signed fixed-point and extended-half input encodings, plus
half conversion midpoints, both signs, saturation, infinities and NaNs. The
extended half exponent 31 represents finite values, not IEEE infinity.
Run the Windows `dxil_runtime_test.c` harness as `<exe> <shader> <shader.expected>
<shader.memory> <shader.constants> resource-raw` for exact resource comparisons.

`make check-dxil-guest-rop DXIL_VALIDATOR=/path/to/dxv` validates 504 complete
ROV pixel containers across twelve color formats, 1x/2x/4x samples, native and
2x3 resolution, blending specialization, full/partial query counters, explicit
depth, centroid/barycentric/sparse inputs and conditional outputs. Shader
creation, async compilation and cache warm-up all use the native adapter.

Build the C89 `dxil_guest_rop_runtime_test.c` Windows harness with D3D12/DXGI
(and dxguid with GCC). Build `dxil_guest_rop_reference_test.c` with a host C
compiler (and libm on Unix). Generate a pixel fixture using
`dxil-guest-pixel-test <shader> <mode> <config>`, then its CPU data using
`dxil-guest-rop-reference-test <shader> <mode> <config> <scenario>`.
Run `<runtime> <shader> <shader.vs or shader.guest.vs> <config>`.
The reference accepts modes 0/14/168/182 (plain/explicit-depth, each with or
without conditional RT0). Config bits 0..1 select MSAA, bit 2 selects 2x3
scaling, bits 3..6 rotate the format list, bit 7 disables blending, bit 8
omits failure counters, and bit 10 adds partial write masks.

Scenarios 0..12 cover overwrite, partial/all masks, full EDRAM wrap, passing
and failing depth/stencil, kills, alpha rejection, exponent bias, alpha-to-mask
and disabled queries. Scenarios 13..15 combine rejection with failed tests to
check early query accounting. Scenarios 16..1140 enumerate all 15x15 factor
pairs and five equations, using reversed RGB/alpha factor pairs. Scenarios
1141..1144 check float24, constant offset and front/back slope offset. Every
EDRAM word and all 64 query-counter words are compared exactly, including
untouched memory. These fixtures exercise guest ALU/control flow and the
native render backend; they do not establish game-title compatibility.

The verification batch also passed 3,375 blend-factor/equation executions,
1,152 real guest-vertex/ROV executions, 900 masked MSAA blend executions,
288 no-blending/partial-counter executions, 48 float24/polygon-offset cases,
18 MSVC ROV executions and 368 host-render-target regression executions.
GCC and MSVC C89 checks pass; the Windows GCC core builds and passes ABI
load/unload and two initialization/deinitialization cycles.

`make check-dxil-bindless check-dxil-bindless-array DXIL_VALIDATOR=/path/to/dxv`
validates native SM 6.6 descriptor-heap sampling. The C89 fixture uses a bound
raw SRV at t3 (matching the renderer's pixel descriptor-index buffer), a CBV,
a raw UAV, and direct resource/sampler heaps. It uses the renderer's two-dword entries
with samplers following textures. It covers four nonzero/zero
texture indices, mip-restricted views, point/linear samplers and uniform/nonuniform
index annotations. The module keeps CBV/sampler/SRV/UAV PSV records in validator
order, and bound handles use createHandleFromBinding plus annotateHandle.
Barycentric setup preserves a previously selected newer shader model.
Run the Windows `dxil_runtime_test.c` harness with `<shader> <shader.expected>
<shader.texture> <shader.constants> heap` (or `heap-array`). Each fixture checks
64 exact output words. The harness also reports D3D12 debug-layer failures.

`make check-dxil-texture-weights DXIL_VALIDATOR=/path/to/dxv` checks four shaders totaling 256 numeric
query cases and 2,048 exact GPU output words via the `resource-raw` harness mode.
Sizes include wide 1D textures through 2^24, all dimensional packing layouts,
normalized/unnormalized coordinates, negative/outside coordinates and signed
half-texel offsets. This follows the existing core's base-level query policy:
unused coordinates and the mip-filter weight are zero.

`make check-dxil-guest-texture-query DXIL_VALIDATOR=/path/to/dxv` validates 84
complete pixel query containers (modes 476..559), two vertex query containers
(configs 6/7), and checks rejection of malformed query encodings and unsupported vertex derivatives. There is no intermediary compiler fallback.
Pixel groups 17/18/19 select normalized weights, derivatives and unnormalized
weights; they export results through RT3. The 1,344-case HRT matrix uses real
guest and synthetic vertex producers, alpha/kill/gamma/bias/coverage cases and
all host-depth modes. Vertex stream-output checks cover 256 combinations of
position flags, endian modes and signed/large index bases.

The ROV reference/runtime harnesses also accept query modes 476/504/532.
Their 234-case matrix covers all twelve render formats, native/2x3 resolution,
masking, exponent bias and depth/stencil/query outcomes. Packed results and
query counters are exact. Changed floating RT3 query outputs allow a small
interpolation/derivative tolerance; untouched memory still compares exactly.
Derivative bias cases avoid packed-format quantization ties, since hardware
interpolation can differ slightly from the analytic CPU gradient.
The query fixtures above are separate from the native sampling integration below.

The native numeric fixtures split their cases across four small shaders to
avoid excessive driver JIT latency. The harness allows a bounded 50-second
GPU wait for loaded build machines. SM 6.6 pixel validation also combines
direct heaps with barycentrics to check that version selection is preserved.

## Integrated native guest 2D sampling

`make check-dxil-guest-sampling DXIL_VALIDATOR=/path/to/dxv` validates 62
C89 sampling-policy containers, 504 complete guest pixel shaders (560..1063),
and nine guest vertex shaders (9..17). All containers must validate
without changes. Shader logic is separately checked as strict C89.

Run each policy container with `dxil_runtime_test.c` using arguments
`shader.dxil shader.dxil.expected shader.dxil.texture shader.dxil.constants heap-policy`.
These fixtures check point/linear sampling, mip and register LOD, instruction
and fetch biases, explicit gradients with independent H/V biases, normalized
and unnormalized coordinates, locked mip sizes, offsets, sign-view selection,
integer and gamma conversion, exponent and filter overrides. The policy harness
allows a 1e-6 relative float tolerance for hardware filter operation ordering;
other heap tests retain exact comparisons.

The guest pixel runtime accepts modes 560..643 with scenarios 0..7 and the
`.guest.vs` companion. It checks four targets, depth and coverage after actual
raw guest texture instructions, including normalized, unnormalized and computed
LOD with barycentric interpolation. Vertex runtime configurations 9/10 check
normalized/unnormalized sampling through stream output, preserving positions
and the export observer. Both use shader-model 6.6 dynamic resource/sampler
heaps and the renderer's two-dword descriptor-index entry ABI.

Renderer sampling covers 1D, 2D, 3D/stacked and cube, including scaled draws. Memory-export and tessellation integration have separate suites below. `core_zstd_test.c` checks checksum-bearing frames through the Zstandard adapter,
the XXH64 trailer and corrupt-checksum rejection. Hash timings and limits are
recorded in `optimization_measurements.md`.
These tests do not establish game compatibility.

`make check-dxil-guest-sampling-rov` validates 144 complete sampled/query ROV shaders.
ROV reference/runtime harnesses accept sampling modes 560/588/616 at unit
resolution. Generate with `dxil-guest-pixel-test shader.dxil MODE CONFIG`,
then `dxil-guest-rop-reference-test shader.dxil MODE CONFIG SCENARIO` and
`dxil-guest-rop-runtime-test shader.dxil shader.dxil.guest.vs CONFIG`.
Checks include all twelve formats, 1x/2x/4x coverage, masks, depth tests,
kills and exponent adjustment. Every EDRAM word and query counter is checked.

## Native 1D and cube guest sampling

The guest-sampling target also validates policy modes 30..44, guest pixel modes
644..783, and vertex configurations 11..13. Vertex configurations 11/12 check
cube explicit/gradient containers; configuration 13 executes 1D sampling through
stream output. Pixel groups 23/24/25 check 1D, wide 1D, and promoted wide 1D
with computed gradients. Groups 26/27 check cube sampling with explicit and
automatic LOD through the full guest pixel adapter.

`make check-dxil-cube-sampling DXIL_VALIDATOR=/path/to/dxv` validates 20 cube
policy containers. Run them with the generic GPU harness using
`shader.dxil shader.dxil.expected shader.dxil.texture shader.dxil.constants heap-cube`.
The file contains six distinguishable faces, each with two distinguishable mips.
Checks cover every face orientation, clamped face indices, offsets, unnormalized
coordinates, signed-view selection and explicit/register-gradient LOD.

The 1D policy fixtures use the existing four-by-four host fixture to isolate
coordinate remapping independently of physical allocation size. They check both
sides of a wide row boundary, the row cap, negative coordinates and explicit
gradients; full-size texture-cache allocation is not covered by these fixtures.
The complete pixel tests use 1D/wide metadata with the same small image to verify
raw microcode dispatch, policy output and native pixel epilogues together.

Cube policy case 19 samples both an array view and a cube view of the same
resource in one shader, with shared fetch metadata and deduplicated samplers.
Run it with `heap-mixed`; the other cube cases use `heap-cube`. This checks
mixed resource annotations and descriptor offsets, not just isolated view types.
Metadata reads reuse their 16-byte CBV vector in the entry block and extract
constant lanes; the policy and full guest execution suites cover the result.

## Native volume sampling and computed LOD

`make check-dxil-volume-sampling DXIL_VALIDATOR=/path/to/dxv` validates 32
policy containers. The generic runtime accepts `heap-volume` for cases 0..15
and `heap-stack` for 16..31. Actual four-slice 3D resources and four-layer arrays
have distinguishable data in every slice and mip. Fixtures cover normalization,
Z offsets, explicit and register-gradient LOD, hardware 3D filtering, manual
layer filtering, fetch-constant filter overrides, absolute positive/negative
layer gradients, clamped edges, zero interpolation weight, signed views and
exponent adjustment. Uploads go directly into mapped GPU footprints.

Full guest pixel modes 784..895 cover explicit/automatic 3D and stacked sampling;
stacked outputs interpolate between distinguishable layers. Modes 896..1035
cover computed LOD for 2D, 3D, cube and stacked views, including a signed view
with a different most-detailed mip. These use the native unclamped LOD operation;
query X allows 0.008 LOD error for hardware LOD precision. Other query lanes
remain exact zero. Floating stacked outputs allow a 2e-6 relative tolerance for
interpolator/filter ordering; untouched targets, depth and counters stay exact.

Modes 1036..1063 verify the current zero-result border-fraction policy. This
instruction preserves the existing Vulkan zero-result behavior. Explicit-gradient or non-pixel computed
LOD queries also preserve the existing zero-result policy and skip source reads.
Vertex configurations 14/15 execute 3D explicit/gradient fetches through stream
output; 16/17 execute descriptor-free zero LOD/border results.

The ROV reference/runtime also accept mode 896 for computed LOD. All twelve
packed/floating color formats, 1x/2x/4x coverage, masks, depth failures, kills and
exponent adjustment can be compared over the complete EDRAM and counter buffers.
Native volume filtering chooses minification using the absolute layer-gradient
magnitude greater than one and clamps linear layer edges without blending the
last two layers spuriously; these are covered by the independent numeric oracle.

`make check-dxil-scaled-lod` also validates query-only ROV shaders at 2x3 draw
resolution and 1x/2x/4x coverage. The resource layout records actual sampling
separately from querying; scaled queries and sampling both compile natively.
Signed fixed-point and floating targets make
the negative queried LOD observable rather than clamping every result to zero.
For floating LOD outputs with discontiguous write masks, the runtime checks
preserved bits exactly and verifies that written bits can originate from the
allowed LOD interval. A one-ULP intrinsic difference can otherwise create a
large post-mask float difference. Other packed outputs and counters stay exact.

The sampling targets also compile the texture emitter with optimization and strict
C89 warnings via "check-dxil-texture-stage-c89", catching definite/possible
initialization diagnostics that a syntax-only check may not report.

`make check-dxil-scaled-sampling` validates 144 ROV shaders covering 2x3 draw
resolution, resolved and ordinary resources, three color formats and 1x/2x/4x
coverage. Configurations add 2048 for affine coordinate bias, 4096 for an 8x12
resolved resource, and 8192 for a coordinate MOV. Further flags select a skipped
predicate (16384), executed predicate (32768), Z-only write (65536), relative
write (131072), or mixed per-pixel predicates across two clauses (524288).
The latter predicate changes provenance during the same draw. Flag 262144
disables tracking as a negative control and must fail the biased point oracle.
Run each generated shader through the ROV runtime/reference with scenarios
0, 1, 4, 5, 8 and 10 to compare all EDRAM words and query counters (864 draws).
Policy cases 45..61 cover scaled sizes, resolved masks, disabled scaling,
normalized/unnormalized coordinates, locked mips, gradients, half/whole offsets,
point-footprint clamping, invalid provenance and linear-filter bypass.

### Native guest memory exports

`make check-dxil-memexport DXIL_VALIDATOR=/path/to/dxv` checks direct C89
packing/storage, complete guest programs and vertex/pixel adapters. The target
also performs optimized strict-C89 compilation. Export format numbers follow
`xenos::ColorFormat`, distinct from EDRAM render-target formats. All 26 existing
formats and aliases are covered, with signed/unsigned normalized or integer
conversion, extended finite half exponents, NaN flushing, raw float32 payloads,
red/blue swapping and all six guest endian modes. Integer test values stay within
the defined conversion range. Equivalent formats share generated shader bodies.

The fixture accepts `dxil-memexport-test output config [reference|program|vertex|pixel] [variant]`.
A config packs format in bits 0..5, signed in bit 6, integer in bit 7,
endianness in bits 8..10 and red/blue swap in bit 11. Policy bits 12+ select:
0 full writes, 1 sparse dirty mask, 2 shortened stream, 3 exhausted stream,
4..7 invalid address components, 8 disabled invocation, 9 invalid format,
10 mirrored physical address, 11 zero stream length, 12 tail element,
13 no dirty elements, and 14 only eM0/eM1 dirty.
`reference` writes independent CPU output/constants without regenerating DXIL,
allowing all 1,248 format/numeric/endian combinations to execute one dynamic
shader. Policies 0..14 add 390 bounds/dirty/address cases over the 26 formats.

Program/stage variants cover ordinary exports (0), skipped predicated eM writes
(1), a true kill after eM0/eM1 (2), a false kill (3), ALLOC reset with no new eA
(4), and ALLOC reset followed by a new eA (5). Program variant 8 verifies an
empty memory ALLOC with no export state. Pixel variants 6/7 use 2x3 draw scaling
and place the invocation at an allowed/disallowed host pixel respectively.
Pixel variants 9/10 combine exports with ROV EDRAM or HRT counter resource
declarations, checking class-local UAV IDs without modifying those auxiliary
buffers. The program commits pending elements before true kills, then suppresses later
writes; false kills retain them. Runtime dirty masks reflect actual predicates.
Untouched eM elements skip initialization and loads, with no staging copies.

On Windows, build `dxil_memexport_runtime_test.c` as C89 with D3D12, DXGI and
DXGUID libraries. Run `dxil-memexport-runtime output` to execute the generated
`.vs`/`.ps`, `.constants` and `.system` companions and compare all 128 shared-memory
bytes to `.expected`, including untouched sentinel bytes. An optional second
argument selects another shader/system prefix, so many independent references
can share one pipeline variant. D3D12 debug errors fail the run. This fixture
covers vertex and pixel UAV writes directly; it is not gameplay verification.
Direct compute/program containers use the existing `dxil-runtime` helper with
`shader expected input constants resource-raw`. The graphics stage deliberately
uses UAV loads for shared-memory reads during export draws, avoiding SRV access
while the backing resource is in its write state.

### Native guest domain shaders

`make check-dxil-guest-domain DXIL_VALIDATOR=/path/to/dxv` checks 90 domain
containers and optimized C89 compilation. Modes 0..3 select triangle CP/patch
and quad CP/patch layouts. Add 4 for continuous tessellation or 8 for adaptive
(patch modes 9 and 11 only). Flags 16/32 add an actual texture fetch or memory
export, 64 adds six clip planes, and 128 adds cull planes, point size and vertex
kill output. Flag 240 combines all those interfaces. Texture variants execute
a raw fetch followed by a raw guest ALU export of the sampled register.

The `dxil-guest-domain-test prefix config` fixture writes `.ds`, `.system`,
`.constants`, `.expected` and `.hosts`. The latter contains two 32-bit asset
indices from the same C89 selector the pipeline uses. In order, the assets are
indexed/adaptive tessellation VS, discrete triangle1/triangle3/quad1/quad4 HS,
continuous equivalents, and adaptive triangle/quad HS, all under
`src/xenia/gpu/shaders/bytecode/d3d12_dxil/`. Copy the selected raw assets to
`prefix.host.vs` and `prefix.hs`.

Run `dxil-memexport-runtime prefix prefix mode` on Windows (add 16 to `mode`
for texture-bearing variants) to capture domain
output through stream output. The fixture writes guest r0/r1 and a separate
hardware domain-location probe. Every captured vertex must match the exact
triangle ZYX or quad/patch register layout and the processed control-point or
patch indices. All corners must appear, and vertex counts must match the chosen
tessellator partition. Factor-2 fractional-even triangle patches form six
triangles around a center; factor-2 quads form an eight-triangle grid. The GPU
matrix covers ten supported mode/layout combinations, each with ordinary,
clip-plane and cull/kill/point-size interfaces, with texture and memory-export
combinations (90 executions). Textures use the native resource/sampler heaps
and raw index-buffer binding, with all four sampled values checked per vertex.
Uploads go directly into a mapped GPU texture footprint. Memory exports write
a known float4 into a separate UAV; all 32 words
are checked, including untouched sentinels. Stream output has its own buffer
and resource state. These synthetic checks do not establish game compatibility.
The raw host helpers use b0/space0 with pinned system offsets; guest stages use
b0/space1, so both root bindings alias the same existing constant upload.
There is no intermediate SPIR-V conversion or owned copy of the static helpers.
Line-domain tessellation remains unimplemented as in the existing Vulkan path.

`core_file_test.c` exercises the production C89 stream owner through a simulated
frontend VFS: seven-byte short reads, adjacent-request seek elision, failed seeks,
read errors, zero progress, interrupted-read retry, invalid/overflow ranges,
empty/null spans and recovery after failure. Native tests verify mapped views
where available and random reads through the compiled no-mapping fallback.
`core_zarchive_test.c` additionally runs the real writer/reader/cache against
both native input and a frontend VFS that forces short reads and disables
borrowed mappings. Compare exact source bytes through compressed/raw blocks,
cross-block random reads, cache eviction and empty files. New I/O algorithms
are C89; the existing archive classes retain minimal C++ ownership adapters.

`core_zarchive_format_test.c` independently constructs the byte format instead
of relying on the existing writer as its oracle. It checks native borrowed
metadata, allocation-free mapped raw reads, short-read VFS fallback, four
concurrent raw/compressed readers, collision-heavy cache churn, invalid ranges/names/graphs, and private publication after failed
reads/decodes/checksums. `XE_ZAR_TEST` enables storage queries only in test
builds. `run_zarchive_tests` runs it, also with two places in the cache and one
decoder, so that threads have to wait for them. Strict MSVC and MinGW C89, Android syntax, Linux ASan/UBSan and TSan
cover the reader. On this WSL host TSan needs per-process ASLR disabled with
`setarch x86_64 -R`; this changes neither production flags nor system policy.
The independent real-writer fixture still checks compatibility, long names,
compressed/raw blocks, mixed cache backings, random reads, eviction and empty files.

`run_zarchive_benchmark.sh` builds the exact historical reader at `3ca00408`
and the current production reader as separate shared objects, with matching
Make-shaped flags and symbol binding. Its C89 process driver keeps a common
rthreads worker parked to exercise libc's multithreaded mutex path, checks
returned bytes, compares name-based and already-resolved-handle reads, and
records peak resident memory. It runs serial alternating process pairs,
identical-baseline controls and an opaque-ABI copy-only reference on one guest
CPU. The latter is a measured sustainable data-movement reference, not a claim
of the hardware's theoretical peak. Assembly and machine/compiler/source
identification are saved alongside raw CSV samples. Run from Linux after other
builds/tests finish:

```sh
bash tools/tests/run_zarchive_benchmark.sh
```

`BENCH_CPU`, `BENCH_PAIRS`, `BENCH_CONTROL_PAIRS`, `BENCH_FLOOR_PAIRS`,
`BENCH_CACHE_ITERS`, `BENCH_MISS_ITERS` and `BENCH_OPEN_ITERS` allow controlled
experiments. Defaults use 10 comparison pairs, 5 identical-baseline pairs,
10 reference processes, 30 million cached/reference reads, 1.2 million misses
and 300 opens. This is a cache-hot CPU/DrvFS component experiment; it does not
measure cold storage, frontend throughput or game frame rates. The C89 driver
also compiles for Windows, using native loader, profiling and resident-memory
APIs. The shell runner is Linux-specific.

The [3 November measurement report](results/zarchive-2026-11-03/README.md) includes raw samples, source/compiler identification, assembly and the remaining gap to the copy reference.


`core_xex_metadata_test.c` exercises the production allocation-free C89 parser with
memory views and exact-read callbacks: both XEX versions, execution and ratings
fields, first-duplicate precedence, embedded NULs and trailing padding, malformed
counts/offsets/lengths, short sources and failed reads. Failure must leave output
unchanged. A sparse source declares a 4 GiB header while asserting that fewer than
256 bytes are read; its callback rejects any access outside the actual fixture.
This establishes bounded traffic for that fixture, not gameplay throughput.

Example from the repository root (use an available temporary directory):

```sh
cc -std=c89 -pedantic -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  -I. libretro/core_xex_metadata.c tools/tests/core_xex_metadata_test.c \
  -o core-xex-test
./core-xex-test
```

MSVC accepts the same two sources with `/TC /W4 /WX /I.`.

`core_sha256_test.c` checks owned common SHA-256/SHA-224 known answers,
million-a, every split of the standard messages, unaligned inputs, padding
boundaries, raw compression-block semantics and SHA-1 single/two-message paths.
Compile `hash/lrc_hash.c` and the test as C89 with the owned common headers;
link `retro-common` for its CPU/file helpers. MSVC `/TC /MD /O2 /W4 /WX` and
MinGW are covered. For a forced scalar check, compile the implementation with
`cpu_features_get=xe_test_cpu_features_get` and the test with
`XE_SHA_TEST_SCALAR`. The native CPU probe remains unchanged in production.
Linux ASan/UBSan exercises the real source, CPU probe and test. The real-writer
archive test independently checks the footer's byte coverage and zeroed digest
field through both native streams and frontend VFS with short reads.

`core_sha256_benchmark.c` compares exact historical private SHA and current
common streaming SHA. Define `XE_SHA_BASELINE` for the former, and provide its
historical header and source extracted with `git show`. The scalar benchmark
uses the same test-probe flags above. See [recorded SHA-256 observations](results/sha256-2026-11-03/README.md)
for raw samples, compiler/host conditions, reproduction and limitations.

`core_xex_metadata_bridge.cc` is minimal C++ interoperability for the existing
metadata result. Compile the C89 metadata test with `XE_XEX_CPP_BRIDGE`, link
the bridge and production `src/xenia/vfs/xex_metadata.cc`, and define
`FMT_HEADER_ONLY` or link fmt. The bridge verifies mapped-memory and exact-read
projection into the title id. Linux
function sections plus linker garbage collection allow testing these overloads
without the unused native-path adapter and filesystem dependency graph.

`core_crypto_test.c` verifies the C89 account-crypto boundary using independent
HMAC-SHA1 known answers (including a key longer than one block), all three-span
split positions, every output length through 25 bytes, output canaries, input/key
aliasing and invalid-span failure. A 128-bit RC4 known answer, exact in-place
round trip, short keys/output and both partial-overlap directions cover the
account-file cipher. Full HMAC digests go directly to caller storage; truncated
digests require only 20 bytes of scratch. The account decryptor retains its
private verification buffer so failed authentication cannot publish partial data.

`core_sha1_test.c` with the minimal `core_sha1_bridge.cc` compares the previous
TinySHA1 implementation with the production common one-shot and streamed hashes.
It tests all lengths below 1024, unaligned input and additional lengths through
1 MiB. The historical header is extracted by `run_guest_sha1_test.sh` from
Git into the test output directory and is absent from production. These are byte-compatibility
checks, not gameplay or throughput measurements.


`core_thread_mail_test.c`, run there too, has threads go from processor to processor
while others ask things of them, a signal and a wait begin at the same time, and somebody
look behind a pointer that is taken back.

`core_kernel_queues_test.c` and `core_fiber_stack_test.c`, run there too, have calls in
a lane, waiters and the drive's time, each from several threads at once, and stacks that
fibers use up to their middle page by page and in one frame.

`run_scheduler_queue_tests.cmd/.sh` covers `core_timer_queue.h` and
`core_call_ring.h`, under the address and the thread sanitizer: timers in the order
they are due, repeated, ended by others and by themselves, 3000 added while the queue
is paused, and some that outlive it; and calls of four threads to four workers, each
run once, with three of the workers held up.
`run_queue_services_tests.cmd/.sh` tests the actual timer service and frontend
logging bridge: 1,024 queued cancellations, shutdown/reinitialization, concurrent
borrowed warnings, bounded formatting and recursive callback rejection. Routine
release macros must not evaluate their arguments even with log_level=debug.
`core_content_close_test.c` exercises three failed-content open/close cycles and
DLL unloading, requiring zero logging workers throughout and zero core workers
after teardown. The old logger-APC and fragmented-line fixtures were removed with
the logging thread, queue and line assembler they exercised.

`run_guest_sha256_test.sh` compares the C89 adapter with the historical private
SHA-256 class extracted from commit `183a97d1`. Git extraction is developer-only;
the core build needs neither Git extraction nor that reference implementation.
The oracle's unaligned word loads are changed to memcpy only in the test build.
The C89 driver compares complete guest states and surrounding guards after each
operation, including unaligned input/state, split blocks, truncated and aliased
outputs, repeated finalization, update after finalization and 32-bit count wrap.
It also checks the independent SHA-256 `abc` known answer. Linux enables
ASan/UBSan with failure recovery disabled; MinGW links the real common VFS/time
and threading dependencies needed by the hash translation unit. MSVC C89 and
MinGW runs pass. These are compatibility and memory-safety tests, not throughput
or gameplay measurements. MD5 tests include known vectors, split/truncated spans,
unaligned full blocks and exact input/output aliasing.

`run_guest_hash_stream_test.sh` checks the C89 MD5/SHA-512 guest adapters
against FFmpeg's actual source with stack contexts. SHA-512's oracle uses the
correct 200-byte state, so this does not preserve the old Final export's wrong
SHA-256 layout. Independent `abc` vectors check the digests. The driver compares
entire guest states and guards across split/unaligned updates, truncated and
aliased outputs, repeated finalization, update after finalization, input/state
aliases and 64-bit count wrap. The reference allocator aborts if called; both
reference and production adapters use stack state. The adapter and driver build
as strict C89; existing FFmpeg source is compiled separately in its native C
dialect. `LARGE_GUEST_HASH=1` adds a greater-than-256 MiB MD5 update with a partial
initial block, checking both digest and retained buffer across length chunks.
Linux ASan/UBSan and MSVC runs pass including this large case; MinGW runs pass
the ordinary suite. These are compatibility/safety checks, not speed benchmarks.

`run_guest_sha1_test.sh` checks the C89 guest SHA-1, HMAC and three-span SHA-1
adapters. The old TinySHA1 class is used only through a minimal historical C++
bridge; FFmpeg's independent SHA-1 source checks all guest-state bytes, guards,
partial blocks, aliases, repeated finalization, count wrapping and padding.
The adapter and driver compile as C89; existing reference code uses its original
C/C++ dialect. RFC 2202 HMAC vectors include a short key, and all key lengths
0 through 160 exercise the streamed API's preserved 64-byte key limit. Short-key
pads now cover the full block, matching the upstream Canary correction.

The common implementation intentionally fixes TinySHA1's truncated bit length
at 512 MiB and above. After building, run the generated `test --large` to stream
513 MiB using only a 1 MiB input allocation: independent SHA-1 agrees, while the
historical finalization yields a different digest. Normal runs also check a
synthetic boundary counter. Host benchmarks and raw measurements are in
`results/sha1-9950x3d/README.md`; `run_sha1_benchmark.sh` reproduces them. Timers
are confined to developer benchmarks.

### Guest output without standalone presentation

`bash tools/tests/run_presenter_tests.sh` builds a strict C89 driver and a minimal
C++ bridge to the production guest-output mailbox. It checks capture before the
first frame, failed refresh retention, blanking/re-enable, and coherent monotonic
frames across 200,000 concurrent publications using libretro-common threads.
Linux defaults to ASan/UBSan; use `SANITIZER=` under MSYS2 MinGW. The MSVC driver
also compiles with `/TC /W4 /WX`; link the bridge and `src/xenia/ui/presenter.cc`
with the built `retro-common.lib`.

UI-removal validation also covers the complete MSVC core, static MinGW Make
build, audio format/cadence, repeated invalid-content close, APC interruption,
and Vulkan/D3D12 interface/lifetime fixtures. Those lifecycle fixtures do not
boot a retail game or prove visual output across all titles. macOS and Android
SDK builds are not available in this validation environment.

### Bounded pipeline-description records

Run bash tools/tests/run_file_records_tests.sh (SANITIZER= under MSYS2).
The C89 fixture checks a 1 MiB synthetic short-read VFS, a 64 KiB request bound,
read-call counts excluding per-record I/O, exactly one sequential seek,
window reuse, random access, I/O failures without stale-row publication,
output bounds, incomplete tails, empty snapshots and native borrowed mappings.
run_cache_file_tests.sh also checks the production C89 record validator:
unaligned stored hashes, valid/corrupt prefixes, stride/field bounds, sink and
I/O failures, writer/reader sharing, append while mapped, fixed snapshot count,
and successful repair after closing the view. Linux uses ASan/UBSan; MSVC
helper/driver builds use /TC /MD /O2 /W4 /WX.

Both GPU backends now replay from this reader. Their existing nontrivial C++
descriptor types are decoded into one reusable object; raw mapped bytes are
never treated as live C++ objects. This remaining control-record copy is not
claimed to be zero-copy. Queued jobs reference owned pipeline entries, not the
reused descriptor or file window. Retail cache replay/performance still needs
validation; the core lifecycle fixtures use synthetic failed content.

### Mapped file blobs

Run bash tools/tests/run_file_tests.sh (SANITIZER= under MSYS2).
The C89 fixture exercises native mapping, exact-allocation VFS fallback,
short reads, EOF/error cleanup, refusing to reopen an owned blob, repeated
close, empty files and borrowed-data bounds. Linux runs ASan/UBSan; native
MSVC builds the helper and driver with /TC /MD /O2 /W4 /WX. The Vulkan load
owner is retained until vkCreatePipelineCache returns; these component tests
do not validate a retail driver's cache compatibility or title performance.

### Persistent shader-cache VFS

Run bash tools/tests/run_cache_file_tests.sh (SANITIZER= under MSYS2).
The C89 driver checks short reads/writes, EINTR retry, zero writes and disk-full
errors, failed flush/truncate/seek, bounds and overflow, refusing a truncating
retry for a known existing file, native reopen and 4 KiB encoder boundaries.
A minimal C++ bridge calls the production templated shader reader: a valid
1057-word record retains its hash/layout and an impossible 31-bit length in a
tiny file is rejected. Linux runs ASan/UBSan; MSVC uses /TC /MD /O2 /W4 /WX for
the driver/helpers and C++20 for the bridge. This is not a retail shader-cache
replay, write-failure reproduction or multi-process writer test.

### Direct audio production

Run bash tools/tests/run_direct_audio_tests.sh (SANITIZER= under MSYS2).
The C89 converter test checks exact output bits for every span size from 1 to
257 frames, all supported channel layouts, planar big-endian stride, volume
and output bounds. Queue tests exercise original and direct-conversion writes
through 200,000-frame streams, mirrored/plain wraps, known channel-matrix
impulses, the 64 ms bound, readiness and stop while full. Linux uses ASan/UBSan.
MSVC uses /TC /MD /O2 /W4 /WX; compile the converter and queue tests separately
with the selected common sources or built retro-common library. MinGW's runner
relaxes only the existing common rtime.c function-pointer-cast warning.
Android NDK r27d also compiles the NEON converter as strict C89 for ARM64.
These tests do not prove loaded-game audio or native ARM64 execution.

### Bespoke Vulkan texture allocator

run_gpu_spans_tests.sh checks 300,000 operations against an independent byte
occupancy model: alignment, full coverage, coalescing, fixed metadata exhaustion,
64-bit overflow, and stale/duplicate/cross-arena/modified handles.
run_vk_heap_tests.sh uses a stub Vulkan driver to check cold warming, 10,000
warm image/buffer cycles without backing growth, optimal/linear separation,
required dedicated-allocation chains, oversized-block reuse, restricted memory
types, budget refusal and image/buffer bind-failure rollback. Both default to
Linux ASan/UBSan; SANITIZER= is used under MinGW. New helper/driver code builds
as strict C89; Khronos headers are treated as system headers under GCC.

core_vk_heap_device_test.c uses an actual Vulkan loader/device to create and
destroy 3,200 image/buffer pairs with the production allocator. It submits no
GPU commands, creates no window and adds no GPU wait. MSVC uses /TC /MD /O2
/W4 /WX; link the span/heap C files and device test (dl on Linux). These checks
cover host allocation/binding and teardown, not retail drawing, resources in
flight or title-specific RSS/VRAM/performance. Existing core lifecycle fixtures
still exercise Vulkan/D3D12 negotiation and unload separately.

### GPU resource retirement

Both Vulkan and D3D12 use this shared C89 retirement queue. D3D12 retains resource descriptors until their last submitted GPU use completes and clears its CPU binding snapshot before retiring orphan targets. The queue tests cover lifecycle policy; retail rendering and peak VRAM require gameplay validation.

bash tools/tests/run_gpu_retire_tests.sh checks dependency-order destruction,
completed versus in-flight submissions, callbacks freeing their own nodes,
200,000 deferred retirements, final quiescent drain and frame/generation-based
collection cadence including 64-bit overflow. Linux defaults to ASan/UBSan; use
SANITIZER= under MSYS2 MinGW. Native MSVC uses /TC /W4 /WX with
libretro/core_gpu_retire.c and tools/tests/core_gpu_retire_test.c.

The intrusive queue allocates nothing and belongs to the command-processor
thread. Framebuffers precede orphan images in the queue. Existing EDRAM
ownership selection retains all ownership representations, while render
passes remain cached because CPU pipeline jobs have a separate lifetime from
GPU submissions. The threshold triggers collection rather than promising a
hard VRAM bound. The captured retail slowdown used 4x rendering, about
30.2 GiB dedicated plus 2.0 GiB shared GPU memory and failed image allocations;
reproducing visual output and peak memory for that title remains necessary.

### Scheduler pause gate

Run bash tools/tests/run_pause_gate_tests.sh (SANITIZER= under MSYS2).
The C89 driver races six workers against resume, stop and resume-followed-by-stop
for 192 rounds, covering notifications before and during parking and terminal
shutdown. Windows MSVC builds the same driver with /TC /W4 /WX and the built
retro-common.lib. Linux uses ASan/UBSan by default. All workers are joined before
their eventcount gate is freed; tests introduce no polling sleeps.

`run_io_mailbox_tests.sh` exercises the production C89 serial I/O mailbox with six producers and 196,608 messages in eight reusable nodes per producer. It checks FIFO across pending/incoming batches, per-producer order and immediate node reuse, followed by 24,576 messages freed by the consumer while producers continue publishing. Default Linux builds enable ASan/UBSan; native MSVC and MinGW runs are also supported. This verifies handoff ownership, not retail I/O throughput or bounded request admission.

Native audio queue tests also cover complete-batch readiness at the exact 3,072-frame/64 ms limit, one-frame overflow, SIZE_MAX/null/stopped inputs, consumer-driven wakeup and stop cancellation without a periodic writer timeout. These tests exercise queue production and readiness, not loaded-game audio callbacks or Tekken frame pacing.

`run_input_mailbox_tests.sh` exercises the C89 input handoffs: six readers and 200,000 coherent publications, monotonic packets, a paused pinned reader, all 16 snapshot slots pinned, multi-reader keystrokes, 64-event oldest overflow, disconnect clearing, 400/100 ms frontend repeats and atomic rumble pairs. Linux enables ASan/UBSan by default. `run_input_driver_bench.sh` builds the actual old/current C++ adapters behind a minimal C ABI, validates mapping/hotplug/keystrokes/rumble (plus frontend callback reentry in the new adapter), then runs serial forward/reverse read/poll comparisons against `446c545f`. Set `INPUT_DRIVER_VERIFY_ONLY=1 SANITIZER=-fsanitize=address,undefined` for sanitizer interop checks without performance measurements. Synthetic uncontended results and their limits are recorded in `input_mailbox_bench_results.txt`; they do not establish retail FPS or full-system input latency.

Run `run_render_target_collection_tests.cmd` from an MSVC x64 developer prompt after the core build, or run the matching `.sh` against the Make objects. The actual common cache test preserves all four EDRAM ownership forms and warm CPU bindings across 10,000 empty collections, then verifies completion-delayed orphan retirement. It does not measure retail-game frame pacing.

`run_gpu_transfer_tests.cmd` (MSVC C89) and `.sh` (strict C89, Linux ASan/UBSan by default) compare 1,048,576 borrowed ownership-transfer invocations with the previous copied-record model. They check two-pass capacity, sorted order, merge grouping, host-depth suppression without source mutation, stable scratch storage and overflow/reset, plus 245,760 reusable descriptor pairs at the full 30,720-slot limit. The actual common-cache fixture also checks 774,400 transfers across 512 fragmented/wrapped extents using fixed source lists, attaining the 2,048-disjoint-tile bound. Additional cases check coalescing and wrapped ordering, and reject insufficient output capacity before any ownership mutation. These are metadata/lifetime checks; shaders, guest output bytes and retail frame times are not measured by this fixture.

`run_bitmap_tests.sh` exercises the production C89 bitmap with eight common threads and 400,000 exclusive leases. It checks exact forward/backward word order, exhaustion, duplicate/out-of-range release, reset, shrink/regrow, failed allocation rollback, the 32,768-slot trampoline size and zero hot reallocations. Atomic transition cases cover old-value versus new-value branch conditions, signed counter wrap, 32/64-bit CAS and packed-byte preservation. Linux defaults to ASan/UBSan; MinGW uses `SANITIZER=`. `run_bitmap_tests.cmd path-to-retro-common.lib` provides strict MSVC C89 coverage. The implementation is included by the test solely to intercept realloc for failure injection and allocation accounting. These tests do not establish guest hardware-reservation accuracy, complete SList reclamation safety or gameplay performance.

`run_spv_output_tests.sh` compares 2,624 EDRAM helper modules with the archived parent output, covering color/depth, MSAA, scaling, direct resolves, transfer modes and format conversions. The four-byte words must match exactly. It extracts seven unchanged static shader emitters from that archive to avoid unrelated configuration/device dependencies. A second pass checks stable high-water storage. Strict C89 tests exercise instruction wire limits, zero-copy borrowed operand input, reuse, overflow, failed allocation rollback and idempotent cleanup. The full builder bridge compares vector/C89 output including 300 KB source chunks, repeated serialization and failure recovery; optional `SPIRV_VALIDATOR` validates those debug modules. Set `SANITIZER=-fsanitize=address,undefined` for Linux. `BASELINE_ARCHIVE` accepts a pre-exported parent archive for cross-host worktrees. This does not establish retail FPS gains or eliminate remaining IR allocations.

`run_spv_output_tests.cmd` runs the C89 encoder and native MSVC builder bridge from a developer prompt. The metadata regression deliberately supplies a temporary string, then serializes after its destruction; ASan caught the former dangling pointer. Metadata is now encoded into owned C89 storage at submission.

The borrowed-view regression adds eight archived-vector/current-view modules covering nested structures/arrays, dynamic access-chain indices, unrelated mutable frontend state, regular/specialization constants, replicated composites, swizzles and inputs overwritten immediately after consumption. The normal validator checks variants 0–3; variants 4–7 use the replicated-composites extension, which older validators may not recognize, and are checked byte-for-byte. C89 scratch tests run 100,000 reuse/overflow/canary cases. `CAPTURE_ALLOCATIONS=1` optionally counts C++ `new` and instruction-arena page allocations through the existing C89 profiling helper; other C operand allocations and driver work remain outside the metric. It does not establish timing/FPS gains. The default baseline is `27b870d25`; older vector-output baselines remain supported.
`CAPTURE_ALLOCATIONS=1` statically links the test C++ runtime so allocation and deallocation use the same override, including out-of-line string operations. This affects only the profiling fixture.
The EDRAM matrix also repeats with 32x16 generation scales, exercising a fill band wider than the eight retained bias slots. Both standard and wide variants compare 2,624 modules, for 5,248 byte comparisons total; this is an offline generator stress case, not a new exposed resolution option.

Compact-record checks enforce the 64-byte instruction size on 64-bit hosts, final/non-polymorphic record types and disabled copy assignment. The builder fixture exercises construction and teardown of instructions, blocks, functions and owned operand words under ASan/UBSan. Allocation capture also reports cumulative requested C++ and arena-page bytes plus peak live tracked payload; allocator-internal headers, C operand buffers, process RSS and GPU memory are outside that metric. Arena page headers/padding and the startup reserve are included. The baseline and current binaries use the same profiling adapter.

Instruction-arena tests cover 131,072 aligned/reused slots, overlapping-lease rejection, refusal to close active storage, initial/growth allocation failures, orphan cleanup and a 60,200-record typed lifetime loop. A fault-injected C operand allocator verifies normal, orphan and exception cleanup with zero live blocks, failed operand growth preserving old data, parameter-record teardown and pending-owner-before-builder reset. ASan runs deliberately invalid C and typed access after retirement and must report use-after-poison. The 5,248-module corpus preallocates 2,048 instruction slots and checks no page growth during generation; all modules and function/view variants match the archived source. Arena occupancy/page counts are queried from allocator state on demand, with no duplicate release profiling counters.

Native-fragment resolve load sharing
-----------------------------------
`run_resolve_native_loads_tests.sh` (or `.cmd` in a VS developer prompt) runs
C89 independent coordinate/bit-pattern equivalence checks. The shell runner
uses ASan/UBSan by default; set SANITIZER= on MinGW without those runtimes.

`run_resolve_loads_emit_tests.sh` checks actual SPIR-V and DXIL production
emitters at the current push-constant ABI. It builds serially,
counts SPIR-V image-fetch instructions / test-hooked DXIL texture-load emission,
and requires every dynamic pitch division to be replaced by one extended
multiply with the backend's correct high-word extraction. The matrix includes
4x4 and asymmetric scales. The historical 0144 byte-identical comparisons are
recorded in resolve_native_loads_results.txt; the new pitch constant intentionally
changes every shader. SPIRV_VALIDATOR and DXIL_VALIDATOR optionally specify
standalone validator executables. Normal core builds require neither tool.
`run_resolve_loads_emit_tests.cmd` builds the current actual emitters with MSVC;
set RESOLVE_EMIT_FLAGS=/fsanitize=address /Zi and a separate RESOLVE_EMIT_OUT
for native sanitizer coverage. All trace/inspection algorithms are C89; the
SPIR-V bridge only adapts existing C++ interfaces.

Optional Windows Microsoft validation: from an x64 VS prompt with the Windows
SDK, `run_dxil_validation_tests.cmd <path-to-dxil.dll> <shader-list.txt>` validates
each listed file through the SDK COM API, without creating a graphics device.
The DLL path and one-path-per-line list are explicit development inputs; no
compiler/validator DLL is required by the core. C89 owns test file I/O and the
COM bridge borrows each buffer only during its synchronous Validate call.
See resolve_native_loads_results.txt for exact coverage and limits.

Immutable Vulkan source views
-----------------------------
`run_source_views_tests.sh` (or `.cmd` in a VS developer prompt) checks the
production C89 descriptor bank and source-view planner. Shell sanitizers are
on by default; use SANITIZER= on MinGW without those runtimes. Native sanitizer
flags: SOURCE_VIEW_TEST_FLAGS=/fsanitize=address /Zi, with a separate
SOURCE_VIEW_TEST_OUT. Fake Vulkan function-table calls verify actual native
structures and cold failures without creating a Vulkan device. See
source_views_results.txt for coverage, resource lifetime and remaining copies.

Exact GPU pitch division
------------------------
`run_gpu_divide_tests.sh` (or `.cmd` from an x64 VS prompt) evaluates the same
C89 emission sequence used by both backends against native division/remainder.
It covers all EDRAM pitches, full-u32 boundary cases, one million arbitrary
u32 pairs and every callback failure boundary. Shell sanitizers default on;
use SANITIZER= on MinGW without those runtimes. Native ASan uses
GPU_DIVIDE_TEST_FLAGS=/fsanitize=address /Zi and a separate GPU_DIVIDE_TEST_OUT.
The actual-emitter matrix above additionally checks no variable-divisor GPU
division remains, and the native DXIL hook verifies the UMul opcode and high
result index. These hooks exist only in test builds. See gpu_divide_results.txt.

Direct texture image sinks
--------------------------
`run_spv_image_sink_tests.sh` or `.cmd` checks the production C89 raw-SPIR-V
rewrite against all 33 compatible shipped templates. The test verifies every
original source/decode/control instruction survives byte-for-byte, interprets
the inserted sink operations with arbitrary decoded words and aligned offsets,
and checks atlas/packed-copy bounds, malformed input and clean teardown.
SPIRV_VALIDATOR optionally validates each output for Vulkan 1.2. Shell
sanitizers default on; set SANITIZER= for MinGW without those runtimes.
Native ASan: IMAGE_SINK_TEST_FLAGS=/fsanitize=address /Zi and a separate
IMAGE_SINK_TEST_OUT. Output modules remain available for independent validation.
See spv_image_sink_results.txt for production eligibility and remaining copies.

The same runner also checks the production stored-mip split planner against an
independent logical-storage-group reference: 76,800 requests and 1,491,504
image/compact-buffer addresses, packed level zero, base/mips-only loads and
array layers. Invalid or overflowing layouts preserve the published plan.
See texture_image_mips_results.txt for mixed-chain routing and scratch limits.

Static direct-resolve destination addressing
------------------------------------------
`run_resolve_address_tests.sh` or `.cmd` checks the shared C89 emitter against
production native CPU Xenos Tiled2D/Tiled3D addressing. It also checks all fixed
pipeline-cache slots, cached failures, duplicate ownership, teardown and reuse.
Shell sanitizers default on; use SANITIZER= on MinGW without those runtimes.
Native ASan uses RESOLVE_ADDRESS_FLAGS=/fsanitize=address /Zi and a separate
RESOLVE_ADDRESS_OUT.

The actual-emitter matrix above now includes separate 2D/3D direct variants:
2,646 SPIR-V and 2,268 DXIL modules per configuration. Optional shell
BASELINE_COMMIT=9693c7c9b requires normal dumps to remain byte-identical and
every direct module to shrink compared with the old dynamic destination path.
It does not require this local-history commit for ordinary CI. Source-fetch
counts and exact pitch-division checks still apply. See resolve_address_results.txt
for measurements and limits; smaller IR is not a GPU timing measurement.

Native direct-resolve destination views
--------------------------------------
The source-view runners also check the C89 resolve destination planner:
one million bounded intervals, aligned rebasing, persistent/range selection,
32-bit shader addition, descriptor limits and invalid-plan publication.
The address runners additionally apply range views to actual native Xenos
Tiled2D/Tiled3D offsets and compare every component byte. Existing shell and
MSVC/ASan flags apply. See resolve_view_results.txt. No GPU/device is created.

Scaled direct-resolve descriptor reuse
-------------------------------------
The actual-emitter runners now follow both output store indices back to the
real destination-base load. Their C89 interpreter evaluates that instruction
slice with zero and nonzero origins and verifies origin addition occurs after
scaled tiling. Use shell BASELINE_COMMIT=ea6a76ef7 BASELINE_MODE=origin to require
all DXIL plus ordinary/native-layout SPIR-V to stay byte-identical, while scaled
direct SPIR-V gains the base load/add. BASELINE_MODE defaults to the historical
shrink check; no history is needed for ordinary current-module checks.
Source-view runners also check unscaled extent prefixes before multiplication.
See scaled_resolve_views_results.txt for exact coverage and remaining costs.

Prepared resolve ownership
--------------------------
`run_render_target_collection_tests.sh` uses actual current core Make objects
to compare prepared resolve classification and rectangle rows with the existing
collected reference. It covers empty/partial/mixed ownership, source-layout
mismatches, converting-copy rejection, maximal fragmentation and EDRAM wrap.
The native `.cmd` counterpart requires a matching current native core build;
old native libraries must not be mixed with a changed class ABI. The C89
`run_gpu_retire_tests.sh` also checks exhaustive classification continues after
both layout/native flags fail. See resolve_capture_results.txt for coverage
and the distinction between C89 sanitizer checks and full native fixtures.

GPU control task ownership
--------------------------
`run_gpu_tasks_tests.sh` or `.cmd` builds the C89 fixed task pool with owned
libretro-common MPSC, atomics and rthreads. Four producers publish 200,000
ordered tasks. Tests cover saturation, source reuse, stale leases, close versus
publication, cancellation, reopening and native exception unwinding. Native
ASan uses GPU_TASK_TEST_FLAGS=/fsanitize=address /Zi with a separate
GPU_TASK_TEST_OUT. Shell sanitizers default on; SANITIZER= supports MinGW without
those runtimes. The C++ bridge covers exception ABI only; test algorithms are
C89. No graphics device or core gameplay is launched. See gpu_tasks_results.txt.

Pipeline completion ownership
-----------------------------
`run_job_pool_tests.sh` / `.cmd` also take jobs by demand: what is missed the most
for its cost first, each once with four workers while the demand changes, and none
lost at the end. `run_base_tests` has the raster state that Vulkan draws set.

`run_edram_pipelines_tests.sh` / `.cmd`: the pipelines of render target transfers
and dumps are made on workers only, those for each pair of shapes that a title has
without being used first. What Dead or Alive 4 uses is there. One that is waited
for goes past a long one; failed ones, and closing with most not begun.

`run_job_pool_tests.sh` now includes the C89 generation-latch fixture and the
production native queue adapter. `run_job_pool_tests.cmd` runs the same three
fixtures with MSVC. They also check the order that requests are taken in by who
they are for, and that a long job does not hold up one that is waited for.
JOB_POOL_TEST_FLAGS=/fsanitize=address /Zi and a separate
JOB_POOL_TEST_OUT enable native ASan. Four workers attempt 200,000 stale
completions; the actual adapter exercises 20,000 rearm cycles as well as its
existing lease, ordering, copy-budget, cancellation and teardown checks.
The C89 fixture additionally repeats target-specific publication waits 128 times,
including failed creation, while three unrelated job leases remain held. Its
bounded negative control (`XE_JOB_TEST_GLOBAL_WAIT`) fails with the old global
queue drain. The typed queue adapter also observes a ready ordered target while
an independent warmup remains blocked. No game or frontend is needed.
See pipeline_completion_results.txt for the remaining callbacks and waits.

Borrowed memory restore plans
-----------------------------
`run_heap_state_tests.sh` or `.cmd` tests C89 metadata preflight, sparse run
coverage, alias-only records and uint32 host-commit splitting. Native ASan uses
HEAP_STATE_TEST_FLAGS=/fsanitize=address /Zi with a separate HEAP_STATE_TEST_OUT.
The actual `memory_state_test.cc` fixture additionally rejects truncated or
malformed final-heap input before touching earlier live RAM and restores freed
virtual/physical allocations. It uses Memory only, with no GPU or guest JIT.
Its optional argument is only for reproducing the archived partial-mutation
behavior with the archived memory object. See heap_state_results.txt.

The same scripts run `core_page_heap_test.c`: the heaps' page table and free runs
against a plain table, every page compared after each of 120,000 steps.
`run_guest_heap_tests.sh` and `.cmd` link the built core and run
`memory_state_test.cc` and `guest_heap_test.cc`, which asks the real heaps what a
title can: freeing nothing, ranges past a heap's end, a region inside another and
physical allocations aligned to more than their size. Another thread has to get
the global lock while a range that the GPU still writes to is waited for.

Vblank state-operation boundary
-------------------------------
`run_vblank_tests.sh` or `.cmd` builds the production C89 vblank queue, pause
gate and owned common eventcount/rthreads/time support. It checks active-callback
timeout, retained credits, repeated pause ownership and stop/join while paused.
The pure C89 budget fixture covers sharing one deadline and signed overflow
boundaries. Native ASan uses VBLANK_TEST_FLAGS=/fsanitize=address /Zi and a
separate VBLANK_TEST_OUT. See state_quiescence_results.txt for coverage limits.

Reusable state-operation controller
-----------------------------------
`run_state_control_tests.sh` or `.cmd` builds the production C89 controller with
owned common thread/time support. Native ASan uses
STATE_CONTROL_TEST_FLAGS=/fsanitize=address /Zi with a separate
STATE_CONTROL_TEST_OUT. Fixtures cover partial failures, prior pauses, reverse
rollback, reuse, 32-stage ownership and concurrent stop.

`core_cold_graphics_test.c` is a Windows C89 OS-mapping oracle; its tiny native
bridge instantiates actual GraphicsSystem owners with no Setup, GPU or JIT.
Link it with matching current core objects, as described in state_control_results.txt.

Raw XMA history checkpoint
--------------------------
`run_xma_checkpoint_tests.sh` links the actual matching Make objects after building
the core. The strict C89 driver uses a minimal native FFmpeg-header bridge;
there is no emulator, frontend, GPU device or guest JIT invocation.
`run_xma_checkpoint_tests.cmd` links only the native libavcodec/libavutil targets
from XMA_CODEC_BUILD (default build/windows-native). Set XMA_CHECKPOINT_OUT for a
separate output directory. See xma_checkpoint_results.txt for sanitizer details
and the synthetic-stream limitations. These tests do not enable savestates.

Borrowed XMA frame payloads
--------------------------
`run_xma_payload_tests.sh` and `.cmd` run the production C89 span reader/gatherer
against an independent bit oracle, all valid 15-bit header positions and invalid
input nonmutation. Set XMA_PAYLOAD_FLAGS=/fsanitize=address /Zi with a separate
XMA_PAYLOAD_OUT for native ASan. Real-stream before/after evidence and ownership
limits are documented in xma_payload_results.txt. The existing offline stream
fixture is external and is not downloaded by these tests.

XMA owner state replay
----------------------
`run_xma_owner_state_tests.sh` links matching current Make objects after a core
build. Set XMA_INPUT_RAW to the local Title_Call.xma data chunk described in
xma_stream_test.md. The C89 driver owns snapshot records and replay algorithms;
the native bridge only exposes object, guest bitfield and resource lifetimes.
`run_xma_owner_state_tests.cmd` links freshly built native libraries selected by
XMA_OWNER_BUILD (default build/windows-native). Both runners require the external
fixture and do not download it. See xma_owner_state_results.txt for exact native
ASan scope and preparation/commit contracts. These APIs do not enable savestates.

Launch signature VFS probes
---------------------------
`run_file_probe_tests.sh` links the actual static Make inputs after the core
build. `run_file_probe_tests.cmd` links current native libraries selected by
FILE_PROBE_BUILD (default build/windows-native). The strict C89 driver installs
a hostile virtual VFS; the native bridge invokes static GetFileSignature without
constructing or setting up an Emulator. FILE_PROBE_FLAGS, FILE_PROBE_OBJECT and
FILE_PROBE_OUT select the scoped native sanitizer configuration described in
file_probe_results.txt. These regressions run after core builds in CI.

All-slot raw XMA decoder capture
--------------------------------
`run_xma_decoder_state_tests.sh` links the actual current Make inputs.
`run_xma_decoder_state_tests.cmd` uses native libraries selected by
DECODER_STATE_BUILD (default build/windows-native). It also compiles the actual
pause-gate source with a test-only clock adapter and asserts that capture does
not read the clock. The C89 driver owns a reusable static view; the native bridge
constructs Memory and an uninitialized Processor facade, but never initializes
a CPU backend, kernel worker, renderer or frontend. A generated XMA packet runs
only through the offline decoder. See xma_decoder_state_results.txt for capture,
unsupported-mode, sanitizer and unfinished restoration scope.

The decoder fixture also checks PCM source selection across pending mono/stereo
changes. Conversion fully initializes its frame span; consumers cannot select
unused tails. See xma_decoder_state_results.txt for the legacy-index negative
control and byte-identical real-stream regression. Bitmap sanitizer runs can use
BITMAP_TEST_FLAGS and a separate BITMAP_TEST_OUT; generated PDBs stay in that output.

Raw XMA decoder state transactions use the existing decoder-state runners.
They exercise all-owner prepare/preflight/commit/discard, late-slot failure and
stale identity with unchanged prefix backing, allocation-map agreement, known
storage-alias rejection and repeated use of caller-owned staging. Native borrowed
input must remain immutable under exclusive quiescence. These do not enable the
libretro serialization ABI or restore guest RAM/other subsystems.

Use DECODER_STATE_OPEN_FAILURE_TEST=1 with a separate DECODER_STATE_OUT to test
native codec allocation failure while the contexts are created. No production test
hook is compiled.
For scoped ASan, pass DECODER_STATE_FLAGS and root/bitmap override objects as usual;
do not also supply an ordinary raw-context override, since this mode builds it.

Audio component checkpoints use run_direct_audio_tests.sh/.cmd for the C89 queue
and registry suite, mirrored/plain backends and active-read-lease rejection.
run_audio_driver_state_tests.sh/.cmd links actual driver/core objects and checks
exact PCM/carry continuation across 18 format/rate combinations. Native selection
uses AUDIO_STATE_BUILD, AUDIO_STATE_OUT and AUDIO_STATE_FLAGS; optional
AUDIO_STATE_DRIVER_OBJECT/AUDIO_STATE_OBJECT select matching sanitizer overrides.
These APIs require exclusive quiescence and do not enable global serialization.

AUDIO_STATE_ALLOC_TEST=1 adds GNU test-only linked malloc/calloc/realloc/free
wrappers. All operations after driver initialization through checkpoint/replay
and stop must leave the counters unchanged; construction/destruction are outside
the measured interval. This is not whole-process/OS allocation tracing.

`run_shader_analysis_text_tests.cmd` / `.sh` compare explicit full-text analysis
with the normal quiet path on42 VS/PS call/control-flow and ALU-size fixtures.
They check public analysis metadata, untouched caller scratch, empty quiet text,
exact emitted SPIR-V and shader-dump opt-in. `ANALYSIS_TEXT_BUILD` selects the
MSVC core build; shell tests reuse the normal Make link inputs. These checks
do not certify runtime fallback accuracy or gameplay frame-time tails.

The MSVC runner also substitutes a constructor allocator in the actual
StringBuffer object. Its C89 observer excludes process initialization, requires
only the two explicit test buffers per case (84 requests/1,376,256 bytes), and
checks dump opt-in plus repeated-analysis reuse. Quiet no-sink analysis must
construct no buffer. This counts diagnostic constructor requests, not all
malloc/realloc, renderer or driver allocations. Normal builds compile the
allocator macro directly to the existing malloc call. The paired shader harness
runs this correctness check before timing when the revision provides the new
API; older revisions are explicitly recorded as predating the contract. Linux
runs metadata/text/binary identity without constructor interception.

`run_shader_reentry_tests.cmd` / `.sh` compare the C89 interval pass with the
previous fixed-point walk on30,005 packed CF graphs. The shared first-parent
comparator records26 actual-analyzer operator-new allocation observations and
rejects allocation growth, missing cases or changed reentry identities.

`run_shader_labels_tests.cmd` / `.sh` check the owned C89 label bitmap against
a byte-set oracle, including50,000 insertions, ascending iteration, inline/high
boundaries, large return labels, allocation failure and close/reopen. Low bits
never move into the single optional high allocation. Set `SHADER_LABELS_FLAGS`
for sanitizer flags. The analyzer profile counts C++ operator-new only; its
observations exclude this separately tested C89 calloc and driver allocations.
Neither suite establishes allocation-free gameplay or shader-stutter acceptance.

`run_layout_ready_tests.cmd` / `.sh` check the production C89 immutable cache and
borrowed Vulkan layout records. Eight publishers race32768 owners across128
forced-collision keys; losing owners are freed immediately. A deterministic CAS
race verifies newly inserted prefixes, and held creation leaves unrelated ready
lookups usable. Joined reset, high-bit/zero keys, count bounds, poisoned records,
growth failure and100000 high-water scratch reuses are checked. Linux defaults
to ASan/UBSan; `SANITIZER=-fsanitize=thread` selects TSan where supported.
`GPU_TESTS=1` additionally requires an actual Vulkan device and checks32 native
descriptor layouts and16 pipeline layouts from borrowed C89 records. This is
API/ownership coverage, not a loaded-game image or cold-play smoothness test.


`run_ready_owned_tests.cmd` / `.sh` test the production C89 resource-owner cache:
borrowed identity, cached failure, allocation failure before emission, held
success/failure publication races, 32768 concurrent queries and exact joined
reset/disposal. Linux defaults to ASan/UBSan; `SANITIZER=-fsanitize=thread` selects
TSan. Use per-process ASLR control only when required by that runtime.
`run_geometry_owned_tests.cmd` links the real native DXIL geometry emitter and
checks 32 variants across three creators, byte-identical direct emission, 96000
borrowed hits, cached failure and exact binary destruction. `READY_OWNED_BUILD`
selects the MSVC library build. Cache-file tests additionally cover unaligned and
3662-byte diagnostic payloads with short writes and EINTR, preserving byte length.
These are component/ownership checks, not gameplay cold-stutter acceptance.


`run_binding_snapshot_tests.cmd` / `.sh` check immutable C89 binding publication,
held producers, exact borrowed identity, 32768 racing publications, mismatched
counts/mask/records, allocation failure, overflow and joined release. The shell
suite defaults to ASan/UBSan and also supports TSan through `SANITIZER`.
`run_binding_translate_tests.cmd` / `.sh` exercise 96 real VS/PS variants across
eight producers against independent cold/preloaded reference translations,
including two texture fetches. Those forms assign different SPIR-V IDs; each
result must match one reference byte-for-byte and publish identical binding records.
The native-binding fixture also races four
publishers against four readers without an external lock, including maximum
packed records, empty/sampler-only sets and mismatched republish rejection.

## Compiler worker notification and lifetime

`run_job_wake_tests.cmd` and `run_job_wake_tests.sh` build actual production
C89 code with test-only held idle-registration windows. They require notification
to finish while the worker is held, test a notification consumed before eventcount
preparation with a stolen job, bound selected wakes to one per submission, and
exercise resize/restart and joined release. The Windows lifetime fixture forces
the event backend through CRT environment state, checks the backend identity and
checks process handle counts across 32 four-worker lifetimes. Linux tests joined
ownership; it does not pretend to measure Windows handles.

The ordinary shell runner uses ASan/UBSan. A separate TSan build uses
`SANITIZER="-fsanitize=thread -Wno-error=tsan"`: GCC's unsupported fence-model
warning is retained. Test-only hooks and wait deadlines do not enter the core.
See `job_wake_results.txt` for negative controls, measurements and missing coverage.


## CPU shader operand accuracy and borrowed views

`run_alu_operand_tests.cmd` / `.sh` test the production C89 source reader:
512 constant pointer identities, relative/window/bank/overflow rejection, and
40960 bit-exact swizzle/absolute/negate/denormal cases including signed zero,
infinities and NaN payloads. The shell runner defaults to ASan/UBSan.
`run_alu_operand_native_tests.cmd` / `.sh` link the actual CPU interpreter and
execute 24 packed VS/PS programs with independent literal output goldens.
They exercise vector ADD, single-source scalar ADD and scalar constant/register
ADD across both modifier bits. The unchanged parent fails the absolute-value
case. `ALU_OPERAND_BUILD` selects the Windows core library directory; the shell
runner uses the normal static-Make test link. Both are in core CI.
Only typed interpreter setup/export ownership is C++; packed programs, goldens
and runtime source reading are C89. See `alu_operand_results.txt` for measured
limits. These fixtures do not certify generic GPU fallback coverage or smooth
cold gameplay.


## Raw SPIR-V packed-program foundation

`run_alu_program_tests.cmd` / `.sh` build the C89 emitters with allocator failure
injection, overflow/recovery checks and 1000 exact same-owner rebuilds with no
new allocations. The shell runner requires `spirv-val` and defaults to ASan/UBSan.
`GPU_TESTS=1` also requires a Vulkan device and an already built native core. It
runs the independent arithmetic corpus and 743 packed-program invocations,
including 363 comparisons with the actual CPU interpreter plus literal coissue,
mask and export goldens. Both little/big-endian and mixed-order shared programs
are executed through one module/PSO across three data replays; source words and
output guards are checked after GPU completion. Unsupported/bounds failures
commit status only. This does not establish full shader or rendering coverage.

Windows uses `ALU_PROGRAM_BUILD` (default common native-test build directory);
`ALU_PROGRAM_OUT` selects private fixture output. `ALU_PROGRAM_FLAGS` enables
optional test-only compiler flags. `-DXE_SHADER_COMPILE_BENCH` (MSVC `/D...`)
records emission, module creation, first PSO creation, primed-cache PSO creation
and submission-to-fence completion separately. Profiling retains the first PSO
and its private in-memory application cache while creating the second. Normal
correctness runs create one PSO. All data replays retain one active PSO; no
pipeline is created inside the data loop. Completion includes host/queue service,
not pure GPU time.

The shader comparison workflow runs these checks before timing. Linux software
Vulkan and opt-in hardware jobs run GPU coverage; Windows WARP runs emitter
checks only. The timed C89 corpus/typed bridge are pinned to the harness checkout
for both revisions through `ALU_PROGRAM_FIXTURE` / `ALU_PROGRAM_BRIDGE`; descriptor
ABI mismatch is a failure. Comparable parent/anchor kernels use alternating
process pairs and the existing timing/IR growth limits for emission/module,
primed-cache PSO creation and warmed completion. Initial creation/completion are
retained as observations with UNVERIFIED driver disk/internal cache conditions;
they do not establish cold-init acceptance. Actual emitted bytes are captured
and checked in every timed process. Missing metrics, sample
counts, devices or a removed candidate fail. The introducing revision has no
historical kernel: its initial cost is explicitly uncompared, not a fabricated
parent pass. Retail cold-play, renderer integration and full semantics remain
unverified. See `alu_program_results.txt`.

Repeat-loop reference correctness
-------------------------------

`core_shader_loop_test.c` checks bounded C89 stack ownership and every address
in all 256 starts * 256 signed steps * 255 iterations, retaining the existing
CPU address clamp. `run_shader_loop_native_tests.cmd` / `.sh` also execute
actual packed microcode through the CPU interpreter. No GPU-addressing claim
is made for out-of-window temporary references.

Shader comparison CI additionally runs seven literal packed-program goldens
from `core_shader_loop_gpu_fixture.c` through the actual CPU interpreter and
Vulkan vertex translator, then transform-feedback execution on Vulkan jobs.
Windows WARP jobs run the CPU/emitter part; these new cases are not D3D12
execution coverage. The same harness fixture and typed bridge are pinned for
each supported revision. Earlier revisions explicitly report missing corrected
repeat-loop coverage, rather than fabricate a pass. Unit/CPU/GPU failures stop
the comparison before timing. Fixtures cover signed steps within initialized
register bounds, repeat inheritance, all four nesting levels, root repeat and
slot reuse. They preserve the shader's CF and add only Xfb annotations.
See `shader_repeat_loop_results.txt` for evidence and remaining limits.

Raw packed control flow
----------------------

Set `ALU_CONTROL_TEST=1` for `run_alu_program_tests.cmd` / `.sh`. Unit checks then
also emit `control.spv`, validate three structured loops and rebuild the same
owner1000 times without further allocation. With `GPU_TESTS=1`, the same C89
Vulkan driver selects the control-flow entry and the procedural data in
`shader_control_program_fixture.h`. Three data replays retain one active PSO;
profiling creates two initialization PSOs for the existing primed-cache test.
No pipeline/module is created during the data replays.

The suite checks743 invocations and315 native CPU-reference results, plus literal
goldens for clause dependencies, four nested calls, returns, jumps, partial
exports, constant windows and zero inputs. Negative data covers cycle budgeting,
call-depth exhaustion, invalid PCs/ALU ranges, unsupported/late failures and
preserved output guards. Unsupported/cyclic data is not sent to the CPU oracle.
Native/big/mixed endian views share the same program payload across invocations.
See `alu_control_results.txt`; this is not a ready accurate renderer fallback.

CI runs the new entry separately from the existing kernel, with pinned fixtures
and explicit historical/backend coverage. Comparable kernels use independent
`raw_control.*` timing/module-growth gates and identical device/module checks.
Initial creation/completion keep UNVERIFIED driver-cache observations. A new
component has no fabricated parent timing; removal/missing samples fail.

Shared bool/loop context
-----------------------

The control kernel additionally borrows one160-byte uniform view at binding4:
eight bool words followed by32 packed loop constants. This matches the existing
GPU constant layout, preserving the eight-word program descriptors. Context data
is immutable through completion and shared by all invocations; the VM does not
copy it per invocation. Four return addresses, four loop counts/addresses and
their counters occupy64 private bytes. Empty loops and out-of-window relative
temporary reads explicitly fail until their full hardware behavior is verified.

The full control fixture adds 224 bool and 36 loop context replays, totaling 1263
GPU invocations and 719 native references. Literal values/counts cover bool-word
boundaries, untaken invalid work, a full call stack, signed steps, repeat/nesting,
slot reuse, loop constant31, count255, calls/loops in both directions and scalar
history. Direct reads of R0/R63 also ignore loop addresses 255 and -1, in both
byte orders. It checks immutable context bytes, payload/redzone ownership and both
byte orders. Fault-injected bool-index and repeat-address kernels fail at runtime.

CI preparation always runs the full applicable correctness suite, clearing an
inherited XE_ALU_PROGRAM_TIMING_ONLY value. Timed children set that test-only flag
to1 and run only the same three primary replays on both revisions. Context
correctness work therefore cannot change the measured workload or inter-process
load. The pinned timed corpus's unsupported CF cases use predicate/clean modes
that remain unsupported on both revisions; their version is reported explicitly.
Coverage guards fail if supported features/case coverage disappear, or required
unit/GPU execution is absent. WARP reports source/unit support without pretending
to have run these Vulkan cases. See `alu_context_results.txt`.
The direct-read fast-path comparison and its semantic negative are recorded in
`alu_direct_results.txt`; this remains an unlinked validation kernel.

Predicate control and scalar comparisons
---------------------------------------

The control entry supports scalar SETP_EQ/NE/GT/GE, predicate EXEC/END, predicate
CALL/JMP and predicated ALUs. P0 has one private word; the existing partial-export
mask retains output ownership independently through predicate updates.
An untaken ALU skips opcode/address validation and operand access, retaining
scalar history and registers. Bool clean variants preserve the same numerical
execution; group-wide predicated loop breaks remain unsupported.

An additional 1254 untimed replays check four comparisons over twelve binary32
classes, scalar swizzles, conditional termination/transfers, coissued writes,
skipped unsupported work, prior scalar state, clean-hint predicate preservation,
initial state, opposite outcomes in adjacent invocations and predicate changes
between partial exports. Both byte orders run literal value/export-count goldens
and native CPU comparisons. Full coverage is 3771 GPU invocations and 2947 native
references. Source feature/case loss is gated separately from the timed corpus.

Timed corpus version 3 replaces three newly supported negative CF opcodes with
still-unsupported ALLOC/MARK_VFETCH cases on both pinned revisions. The primary
743/315 workload and three data replays remain equal across the comparison;
new predicate correctness never runs inside the timed child. See
`alu_predicate_results.txt` for measured costs, semantic mutants and limitations.

Companion valid-work timing
--------------------------

After building/running the full suite, run its existing executable with
`XE_ALU_PROGRAM_VALID_WORK=1` for the companion profile. It keeps the same three
primary replays, program/constant buffers and successful-record inputs. Only
negative descriptors get a zero program length, causing status 2 before VM work;
their payload/redzones must remain unchanged. Nothing is compacted or copied
into an intermediate program/sample array. Control mode checks 315 active and
428 inactive invocations; original program mode checks 363 active and 380 inactive.

CI preparation clears inherited timing/valid-work flags and runs full applicable
correctness. Every timed component then runs mixed and companion profiles in
separate fresh processes. Independent CSVs, CPU observations, captures and device
labels are retained; missing/substituted counts, samples, identities or modules
fail. Both reports use existing unchanged timing gates, and neither replaces the
mixed fault/cycle gates. The active set covers primary arithmetic and clause/
call/jump cases; loop/predicate context suites remain separate correctness tests.
See `alu_valid_work_results.txt`; neither profile establishes gameplay acceptance.

Production shader snapshot ownership
------------------------------------

`core_shader_ucode_test.c` exercises the C89 owner with poisoned allocations,
failure injection, overflow checks, alignment boundaries and redzones.
`core_shader_ucode_native_test.c` uses a narrow typed bridge to construct the
actual production Shader. Its 96 cases cover both byte orders, four source
alignments, empty/tail/large inputs and source mutation after construction.
These tests apply to the shared owner used by Vulkan and D3D12.

CI also times 24 construction/destruction batches of 2000 snapshots using the
same fixtures against each revision's own compiled Shader. Historical vector
revisions run the same native fixture without claiming the new owner unit ran.
Coverage loss, missing batches and missing samples fail comparison. Separate
elapsed and process-CPU CSVs use existing unchanged timing thresholds. These
are CPU ownership costs, not translation, GPU execution or gameplay acceptance.
See `shader_ucode_results.txt`, including the rejected alignment experiment and
the initial tail alert retained alongside repeat and pooled samples.

Ordinary ALU comparison results
-------------------------------

The raw control entry supports vector SETE/SETGT/SETGTE/SETNE and scalar
SETEs/SETGTs/SETGTEs/SETNEs. Ordered comparisons reject NaN; NE accepts it.
Operands compare after denormal flushing, with equal positive/negative zeros.
Results are exact binary32 one/zero, with no P0 update. Scalar results still
update previous-scalar state even when their destination mask is empty.

`shader_control_program_fixture.h` adds 1536 untimed replays, two invocations
each, across all pairs of twelve binary32 classes, both byte orders, source
modifiers/swizzles, partial exports, dependent temporaries and scalar-history/
predicate preservation. A scalar integer oracle checks literal result bits
beside the actual native interpreter. Source lanes with different expected
answers prevent swizzle checks from passing by accident. Output guards,
immutable program/context checks and failure transactional checks remain.

The test counts completed comparison invocations and emits a test-only marker.
CI rejects missing, reduced, substituted or duplicate execution markers and
loss of feature coverage. Timed children still execute only the same primary
three replays; these new tests do not make historical unsupported operations
look comparable or establish new-operation GPU throughput. See
`alu_compare_results.txt`; the kernel remains outside rendering.

Used and unused operand slots
----------------------------

The control entry skips vector operations with no effective result. For
exports, vector/scalar mask overlap writes literal one and does not consume a
vector result. Supported vector operations have no other side effects. Source
slots0/1 are read only for a vector result; slot2 is read for an active MAD or
the supported scalar operations that consume it. RETAIN_PREV consumes no source;
ADD_CONST_0 still reads its separate constant/register pair. Scalar history and
P0 effects execute even when their destination mask is zero. MAD still selects
the scalar ADD Z input rather than X when its vector destination is empty.

64 new untimed replays use loop address255 and invalid relative slots. Literal
goldens plus native references distinguish consumed and unused operands, export
overlap, masked scalar/P0 effects, previous-scalar dependencies, predication and
transactional failures after a private export. CI requires the actual completed
128-invocation marker exactly once and rejects lost/missing/substituted coverage.
Historical kernels do not claim these cases; the exact parent rejects the first
new valid program when run against the extended fixture. See
`alu_lazy_source_results.txt`; no full renderer or cold-play claim is implied.

Separate GPU timestamp profiles
------------------------------

With XE_SHADER_COMPILE_BENCH, set `XE_ALU_GPU_TIMING_CSV` when running the raw
program/control test executable to request GPU timing. It writes a three-case
seconds CSV and a `.ticks.csv` sidecar containing start/end, availability, valid
bits, nanosecond period and an enclosing host interval. No unavailable query,
ambiguous wrap or missing capability becomes a host-time substitute. The
timestamp pool, two semaphores and extra command buffers are initialized once
and reused; the existing final fence remains the only CPU wait.

A start-query batch signals the workload batch, which signals the end-query
batch. All three use one vkQueueSubmit call. The interval includes GPU handoff
and dispatch overhead, not just shader ALUs. Ordinary wall-time children do not
record queries or make these submissions. CI runs timestamp profiles separately
for mixed/fault and companion valid work, retaining identical module/device
checks and numerical validation. First dispatch is observed without a certified
cold-cache claim; primed dispatches use the existing unchanged timing gates.

Preparation checks measurement integrity with `XE_ALU_GPU_REPEAT=8` and a
separate `XE_ALU_GPU_RECORD_DELAY=1` probe (25 ms of CPU recording work before
submission). Eight repeated dispatches use compute write dependencies. Counts,
numeric output, raw ticks and submission metadata must match. Coarse scaling
and delay-ratio bounds validate the instrument; they are not performance-gate
tolerance changes. D3D12/WARP runs the C89 decoder unit but does not claim these
Vulkan measurements. See `gpu_timestamp_results.txt` for source links and limits.

Borrowed initial registers
--------------------------

The control entry uses immutable descriptor input until first write, with fixed
private dirty words and defined private slots afterward. It does not copy or
zero all 64 input registers at entry. Partial writes merge with the original
borrowed or private value, and ALU coissue inputs are captured before either
write. Input bindings stay immutable/disjoint from output through completion.

The frozen C89 fixture adds896 untimed replays (1792 invocations) covering eight
register indices at 0/1/30/31/32/33/62/63, seven input lengths, eight read/write
scenarios and both byte orders. Literal goldens and native references cover zero
tails, dirty-word collisions, same-register coissue and zero-mask nonwrites.
The full suite requires `REGISTER_CONTEXT replays=896 invocations=1792`; timed
children retain the original three replays and no context execution. See
`register_borrow_results.txt` for measurements, lifetime limits and remaining
renderer work. No full audio/video or cold-play claim follows from this suite.

Ordered MAX/MIN and cold storage
-------------------------------

The new5136 untimed replays cover vector/scalar MAX/MIN over every pair of16
binary32 classes, vector masks/temp stores/modifiers, scalar history/P0/coissue
source selection, both byte orders and consumed/unused relative operands. Literal
bit goldens are independent of the SPIR-V implementation and native references
run for valid records. Both zero signs compare equal; MAX takes A on ties, MIN B;
unordered inputs take B. Source denormals flush with their sign before selection.
Selected NaN payload bits are retained internally without claiming Xenos payload
semantics. Other operations and stage/fetch/ROP behavior remain incomplete.

CI requires `MINMAX_CONTEXT replays=5136 invocations=10272`. Cold construction
requires `CONTROL_COLD_STORAGE allocations=1 capacity_words=16384`, including
non-Vulkan unit runs. The allocation hook counts requests, not physical copied
bytes: realloc can grow in place. Timed primary payloads stay unchanged and all
existing gates remain. See `minmax_results.txt`; no retail fluidity is certified.

`core_texture_conversion_test.c`, in `run_base_tests.sh`, holds the scale that the
CPU gives shaders for a texture against the guest's conversion step by step, with
exact bits, and checks the names that fetches share. `run_texture_scale_tests.sh`
does the same to what shaders make of it.
