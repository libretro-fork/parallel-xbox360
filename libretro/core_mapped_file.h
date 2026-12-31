/* A file of the host's, or a part of one, as memory. MSVC C89. */
#ifndef XE_CORE_MAPPED_FILE_H
#define XE_CORE_MAPPED_FILE_H

#include "core_host_file.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xe_mapped_file {
  unsigned char *data; /* at the offset, on whatever boundary that is */
  size_t size;
  void *base; /* what the host mapped */
  size_t span;
  xe_host_file file;
  int open;
} xe_mapped_file;

/* From |offset| on, |length| or else all that is left. One that is written to
 * gets longer if that is past its end. 0, with nothing open, if there is no
 * such file or nothing there. */
int xe_mapped_file_open(xe_mapped_file *mapped, const char *path, int writes,
    uint64_t offset, size_t length);
/* The host writes what was changed, some time from now on. */
void xe_mapped_file_flush(const xe_mapped_file *mapped);
/* Cut to |length| unless that is 0. 0 if it could not be. Also of one that is
 * not open. */
int xe_mapped_file_close(xe_mapped_file *mapped, uint64_t length);

#ifdef __cplusplus
}
#endif
#endif
