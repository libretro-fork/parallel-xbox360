/* Pages of the host's: reserved, committed, protected and shown at more than
 * one address. Takes no lock and no memory of its own, so all of it can be
 * done where a fault is handled. MSVC C89. */
#ifndef XE_CORE_HOST_MEMORY_H
#define XE_CORE_HOST_MEMORY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What can be done there. All but none can be read. */
#define XE_HOST_PAGE_NONE 0
#define XE_HOST_PAGE_READ 1
#define XE_HOST_PAGE_WRITE 3
#define XE_HOST_PAGE_RUN 5
#define XE_HOST_PAGE_WRITE_RUN 7

/* What is protected at once, and what a view starts on a multiple of. */
size_t xe_host_page_size(void);
size_t xe_host_view_boundary(void);
/* Whether there are pages for XE_HOST_PAGE_WRITE_RUN. */
int xe_host_can_write_code(void);

/* At that address or not at all, or anywhere if it is null. Null if there is
 * none. It is zero. */
void *xe_host_memory_allocate(void *at, size_t length, int access);
/* As that, for an address alone. Nothing can be done there until it is
 * committed. */
void *xe_host_memory_reserve(void *at, size_t length);
/* What is reserved, or in a view. What it holds stays. All pages with a part
 * of it. */
int xe_host_memory_commit(void *at, size_t length, int access);
/* All of what one of the first two gave. */
int xe_host_memory_release(void *base, size_t length);
int xe_host_memory_protect(void *at, size_t length, int access);
#ifdef _WIN32
/* Whether the host would let a read or a write through now. */
int xe_host_memory_allows(const void *at, int writes);
#endif

/* Memory to be shown in views. It ends with the last of them when it is
 * closed. */
typedef intptr_t xe_host_shared;
#define XE_HOST_SHARED_NONE ((xe_host_shared)-1)
/* |runs| if there is to be code in it. */
xe_host_shared xe_host_shared_create(size_t length, int runs);
void xe_host_shared_close(xe_host_shared shared);

/* At that address or not at all, or anywhere if it is null. On Windows it has
 * to be committed before it is used. */
void *xe_host_view_map(xe_host_shared shared, void *at, size_t length,
    int access, uint64_t offset);
int xe_host_view_unmap(void *at, size_t length);

/* A range that is made of views of a page each, wherever views start
 * otherwise. A page without one faults. */
int xe_host_view_pages_reserve(void *at, size_t length);
void *xe_host_view_page_map(xe_host_shared shared, void *at, int access,
    uint64_t offset);
/* With the views in it. */
int xe_host_view_pages_release(void *at, size_t length);

#ifdef __cplusplus
}
#endif
#endif
