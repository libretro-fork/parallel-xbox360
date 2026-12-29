/* What is in a directory of the host, and what the host says of a file. Names
 * and paths are UTF-8. Times are FILETIMEs. */
#ifndef XE_CORE_DIR_LIST_H
#define XE_CORE_DIR_LIST_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xe_file_facts {
  uint64_t size; /* 0 of a directory */
  uint64_t created, accessed, written;
  int directory;
} xe_file_facts;

/* 0 if it is not there, or cannot be asked for. */
int xe_file_facts_read(const char *path, xe_file_facts *facts);

typedef struct xe_dir_item {
  const char *name; /* ends with 0 */
  uint32_t length;
  xe_file_facts facts; /* zeroes if the host would not say */
} xe_dir_item;

typedef struct xe_dir_list {
  xe_dir_item *items;
  uint32_t count;
  char *names;
} xe_dir_list;

/* All but . and .., in the order NTFS has them, which is by the name in upper
 * case; other hosts give them in any. 0, and an empty list, if there is no such
 * directory or no memory for it. */
int xe_dir_list_read(xe_dir_list *list, const char *path);
void xe_dir_list_free(xe_dir_list *list);

#ifdef __cplusplus
}
#endif
#endif
