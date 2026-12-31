/* Where everything the core keeps is: a folder of its own in the frontend's
 * system folder. It had another name before, and one of that name, which has
 * saves in it, is given the new one. MSVC C89. */
#ifndef XE_CORE_DATA_FOLDER_H
#define XE_CORE_DATA_FOLDER_H
#include <stdio.h>
#include <string.h>
#include <retro_inline.h>
#include "core_host_file.h"

#define XE_DATA_FOLDER        "parallel-xbox360"
#define XE_DATA_FOLDER_BEFORE "Xenia-Edge"

/* Its path into |path|, or zero for one that does not fit. Before anything of
 * it is open. If the host will not rename the one from before, that stays in
 * use, so that nothing seems lost. */
static INLINE int xe_data_folder(const char *system, char *path, size_t size)
{
   static const char longest[] = "/" XE_DATA_FOLDER;
   char         before[4096];
   const size_t length = strlen(system);
   const char  *slash  = length && (system[length - 1] == '/' ||
         system[length - 1] == '\\') ? "" : "/";
   if (length + sizeof(longest) > size ||
         length + sizeof(longest) > sizeof(before)) return 0;
   sprintf(path, "%s%s%s", system, slash, XE_DATA_FOLDER);
   if (xe_host_exists(path)) return 1;
   sprintf(before, "%s%s%s", system, slash, XE_DATA_FOLDER_BEFORE);
   if (xe_host_exists(before) == 1 && !xe_host_rename(before, path))
      strcpy(path, before);
   return 1;
}

#endif
