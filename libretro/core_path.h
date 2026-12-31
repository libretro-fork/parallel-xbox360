/* The parts of a path of the host's, in UTF-8 and by their lengths. A slash is
 * between them, and on Windows a backslash too. MSVC C89. */
#ifndef XE_CORE_PATH_H
#define XE_CORE_PATH_H
#include <stddef.h>
#include <retro_inline.h>

static INLINE int xe_path_separates(char c)
{
#ifdef _WIN32
   return c == '/' || c == '\\';
#else
   return c == '/';
#endif
}

/* How much of it is no name: the slash it starts from, a drive with its own,
 * or the two of a share. */
static INLINE size_t xe_path_root(const char *path, size_t length)
{
   size_t root = 0;
#ifdef _WIN32
   if (length > 1 && path[1] == ':') root = 2;
   else if (length > 1 && xe_path_separates(path[0]) &&
         xe_path_separates(path[1])) return 2;
#endif
   if (length > root && xe_path_separates(path[root])) ++root;
   return root;
}

/* Where the last name starts, which is the end after a slash. */
static INLINE size_t xe_path_name(const char *path, size_t length)
{
   const size_t root = xe_path_root(path, length);
   size_t at = length;
   while (at > root && !xe_path_separates(path[at - 1])) --at;
   return at;
}

/* How long it is without the last name and the slashes before that. */
static INLINE size_t xe_path_parent(const char *path, size_t length)
{
   const size_t root = xe_path_root(path, length);
   size_t end = xe_path_name(path, length);
   while (end > root && xe_path_separates(path[end - 1])) --end;
   return end;
}

/* Where the last dot of the last name is, or the end if it has none, or starts
 * with it. */
static INLINE size_t xe_path_extension(const char *path, size_t length)
{
   const size_t name = xe_path_name(path, length);
   size_t at = length;
   while (at > name + 1)
      if (path[--at] == '.')
         return at == name + 1 && path[name] == '.' ? length : at;
   return length;
}

/* Whether one that is added needs a slash before it. */
static INLINE int xe_path_joins(const char *path, size_t length)
{
   if (!length || xe_path_separates(path[length - 1])) return 0;
#ifdef _WIN32
   if (length == 2 && path[1] == ':') return 0;
#endif
   return 1;
}

#endif
