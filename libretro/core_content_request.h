/* What a title's request for a package of its content (a save) does, from the
 * way it asks and what is there. MSVC C89. */
#ifndef XE_CORE_CONTENT_REQUEST_H
#define XE_CORE_CONTENT_REQUEST_H
#include <stddef.h>
#include <string.h>
#include <retro_inline.h>

/* How it asks: the low four bits of the flags. */
#define XE_CONTENT_CREATE_NEW        1u
#define XE_CONTENT_CREATE_ALWAYS     2u
#define XE_CONTENT_OPEN_EXISTING     3u
#define XE_CONTENT_OPEN_ALWAYS       4u
#define XE_CONTENT_TRUNCATE_EXISTING 5u

/* Win32 errors, as the title gets them. */
#define XE_CONTENT_OK                0u
#define XE_CONTENT_PATH_NOT_FOUND    3u
#define XE_CONTENT_DUP_NAME          52u
#define XE_CONTENT_INVALID_PARAMETER 87u
#define XE_CONTENT_ALREADY_EXISTS    183u

/* What is done, in this order; a step that fails ends the request with its
 * error. */
#define XE_CONTENT_DELETE (1u << 0) /* the package that is there */
#define XE_CONTENT_EMPTY  (1u << 1) /* it stays, with its thumbnail and name */
#define XE_CONTENT_MAKE   (1u << 2) /* a new one, with its header */
#define XE_CONTENT_MOUNT  (1u << 3) /* under the root the title names */

/* What the title is told it got: 0 when the request fails. */
#define XE_CONTENT_CREATED 1u
#define XE_CONTENT_OPENED  2u

typedef struct xe_content_plan {
  unsigned steps, disposition, error;
} xe_content_plan;

/* @exists: the package. @root_taken: the root names something already, and
 * nothing is mounted: a request to create still makes a package that is not
 * there, and one that would replace or empty one leaves it. */
static INLINE xe_content_plan xe_content_request(unsigned flags, int exists,
    int root_taken)
{
  xe_content_plan plan;
  int create = 0;
  plan.steps = plan.disposition = 0;
  plan.error = XE_CONTENT_OK;
  switch (flags & 0xFu)
  {
    case XE_CONTENT_CREATE_NEW:
      if (exists) plan.error = XE_CONTENT_ALREADY_EXISTS;
      create = 1;
      break;
    case XE_CONTENT_CREATE_ALWAYS:
      if (exists && !root_taken) plan.steps = XE_CONTENT_DELETE;
      create = 1;
      break;
    case XE_CONTENT_OPEN_EXISTING:
      if (!exists) plan.error = XE_CONTENT_PATH_NOT_FOUND;
      break;
    case XE_CONTENT_OPEN_ALWAYS:
      create = !exists;
      break;
    case XE_CONTENT_TRUNCATE_EXISTING:
      if (!exists) plan.error = XE_CONTENT_PATH_NOT_FOUND;
      else if (!root_taken) plan.steps = XE_CONTENT_EMPTY;
      break;
    default:
      plan.error = XE_CONTENT_INVALID_PARAMETER;
      break;
  }
  if (plan.error) return plan;
  if (create && (!exists || plan.steps)) plan.steps |= XE_CONTENT_MAKE;
  if (root_taken)
  {
    plan.error = create ? XE_CONTENT_DUP_NAME : XE_CONTENT_ALREADY_EXISTS;
    return plan;
  }
  plan.steps |= XE_CONTENT_MOUNT;
  plan.disposition = create ? XE_CONTENT_CREATED : XE_CONTENT_OPENED;
  return plan;
}

/* Whether @name can be a root: not empty, and none of what a path or a
 * pattern is made of. */
static INLINE int xe_content_root_ok(const char *name, size_t length)
{
  static const char refused[] = ":;<=>?@!\"#$%&'()*+,-./[\\]";
  static const char system[] = "\\system??\\";
  size_t i;
  if (length >= 4 && !memcmp(name, "\\??\\", 4))
  {
    name += 4;
    length -= 4;
  }
  else if (length >= sizeof(system) - 1)
  {
    for (i = 0; system[i]; ++i)
      if (name[i] != system[i] && (name[i] < 'A' || name[i] > 'Z' ||
          name[i] + ('a' - 'A') != system[i])) break;
    if (!system[i])
    {
      name += i;
      length -= i;
    }
  }
  if (!length) return 0;
  for (i = 0; i < length; ++i)
    if (!name[i] || strchr(refused, name[i])) return 0;
  return 1;
}

#endif
