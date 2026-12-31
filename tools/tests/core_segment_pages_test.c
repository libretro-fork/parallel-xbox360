/* core_segment_pages.h against lists as a guest writes them. */
#include "libretro/core_segment_pages.h"
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(condition) do { if (!(condition)) { \
   printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); failures++; } } while (0)

static void put(unsigned char *array, unsigned index, unsigned long value)
{
   array[index * 4] = (unsigned char)(value >> 24);
   array[index * 4 + 1] = (unsigned char)(value >> 16);
   array[index * 4 + 2] = (unsigned char)(value >> 8);
   array[index * 4 + 3] = (unsigned char)value;
}

int main(void)
{
   unsigned char list[1 + 4 * 8]; /* (one byte in: the words are not aligned) */
   unsigned char *array = list + 1;
   unsigned i;
   for (i = 0; i < 8; i++) put(array, i, 0xA0010000ul + i * 0x1000ul + 0x123ul);
   CHECK(xe_segment_page(array, 0) == 0xA0010000u);
   CHECK(xe_segment_page(array, 7) == 0xA0017000u);
   CHECK(xe_segment_pages_contiguous(array, 8));
   CHECK(xe_segment_pages_contiguous(array, 1));
   CHECK(!xe_segment_pages_contiguous(array, 0));
   CHECK(!xe_segment_pages_contiguous(NULL, 4));
   /* a page out of place, in the middle and at the end */
   put(array, 3, 0xA0020000ul);
   CHECK(!xe_segment_pages_contiguous(array, 8) && xe_segment_pages_contiguous(array, 3));
   put(array, 3, 0xA0013FFFul);
   put(array, 7, 0xA0016000ul);
   CHECK(!xe_segment_pages_contiguous(array, 8) && xe_segment_pages_contiguous(array, 7));
   /* the same page twice is not a run, and a run wraps at the top */
   put(array, 0, 0x00005000ul); put(array, 1, 0x00005000ul);
   CHECK(!xe_segment_pages_contiguous(array, 2));
   put(array, 0, 0xFFFFF000ul); put(array, 1, 0x00000000ul);
   CHECK(xe_segment_pages_contiguous(array, 2));
   /* what a copy keeps, taken out of a list from the middle, the end and none */
   {
      xe_segment_copy *copies = NULL, *copy;
      unsigned char now[16], page[16];
      for (i = 0; i < 3; i++) {
         copy = xe_segment_copy_new(array, 3, i == 1 ? 0 : 16);
         CHECK(copy && copy->page_count == 3 && copy->length == (i == 1 ? 0u : 16u));
         if (!copy) return 1;
         CHECK(copy->pages[2] == xe_segment_page(array, 2));
         memset(xe_segment_copy_original(copy), 7, copy->length);
         copy->address = 0x1000 * (i + 1);
         copy->next = copies;
         copies = copy;
      }
      CHECK(!xe_segment_copy_take(&copies, 0x5000));
      copy = xe_segment_copy_take(&copies, 0x2000);
      CHECK(copy && copy->address == 0x2000 && copies->address == 0x3000);
      free(copy);
      CHECK(!xe_segment_copy_take(&copies, 0x2000));
      copy = xe_segment_copy_take(&copies, 0x1000);
      CHECK(copy && copy->address == 0x1000 && !copies->next);
      if (!copy) return 1;
      /* only what changed goes back: the page has a write of its own */
      memset(now, 7, sizeof(now)); memset(page, 7, sizeof(page));
      now[3] = 1; page[5] = 9;
      xe_segment_copy_changes(page, now, xe_segment_copy_original(copy), 16);
      CHECK(page[3] == 1 && page[5] == 9 && page[4] == 7 && page[15] == 7);
      free(copy);
      copy = xe_segment_copy_take(&copies, 0x3000);
      CHECK(copy && !copies);
      free(copy);
   }
   if (failures) { printf("%d failure(s)\n", failures); return 1; }
   printf("segment pages: all passed\n");
   return 0;
}
