/* Copies that turn the bytes of each number round, as the guest's have to be,
 * and one for the GPU's memory. From and to any address. MSVC C89. */
#ifndef XE_CORE_BYTE_COPY_H
#define XE_CORE_BYTE_COPY_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* |count| numbers of so many bits. |to| can be |from|, but may not overlap it
 * otherwise. */
void xe_copy_swap16(void *to, const void *from, size_t count);
void xe_copy_swap32(void *to, const void *from, size_t count);
void xe_copy_swap64(void *to, const void *from, size_t count);

/* Past the caches where the host can, for much that it does not read again.
 * All of it is written for whoever is told of it after this. */
void xe_copy_streamed(void *to, const void *from, size_t size);

#ifdef __cplusplus
}
#endif
#endif
