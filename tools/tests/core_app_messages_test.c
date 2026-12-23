/* libretro/core_app_messages.h: which app messages have a handler that
 * reads an argument block, and how much of it. */
#include <stdio.h>

#include "libretro/core_app_messages.h"
#include "libretro/core_user_data.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

/* The dispatcher's question: is a block of what the handler reads there,
 * at the address the title gave? */
static int there(uint32_t app, uint32_t message, uint32_t address) {
  uint32_t bytes = xe_app_message_block(app, message);
  return !bytes || xe_guest_array_count(address, 1, bytes) == 1;
}

int main(void) {
  uint32_t message, known;

  /* The music player: sizes as its argument structures have them. */
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070002) == 0x0C);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070004) == 0x08);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070008) == 0x10);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070009) == 0x08);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x0007000B) == 0x08);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x0007000C) == 0x08);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x0007000D) == 0x24);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x0007000E) == 0x0C);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070013) == 0x08);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x0007001A) == 0x0C);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x0007001B) == 0x0C);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070025) == 0x0C);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070029) == 0x10);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x0007002B) == 0x14);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x0007002E) == 0x0C);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x0007002F) == 0x18);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070031) == 0x0C);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x0007003D) == 0x10);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070044) == 0x10);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070046) == 0x0C);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070053) == 0x08);
  /* Continue, pause, next and previous depend on nothing in theirs. */
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070003) == 0);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070005) == 0);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070006) == 0);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x00070007) == 0);

  CHECK(xe_app_message_block(XE_APP_XGI, 0x000B0006) == 0x18);
  CHECK(xe_app_message_block(XE_APP_XGI, 0x000B0007) == 0x20);
  CHECK(xe_app_message_block(XE_APP_XGI, 0x000B0008) == 0x08);
  CHECK(xe_app_message_block(XE_APP_XGI, 0x000B0010) == 0x1C);
  CHECK(xe_app_message_block(XE_APP_XGI, 0x000B0012) == 0x14);
  CHECK(xe_app_message_block(XE_APP_XGI, 0x000B0041) == 0x20);
  CHECK(xe_app_message_block(XE_APP_XGI, 0x000B0071) == 0x08);
  /* Answered without a look at the block, or sent with none. */
  CHECK(xe_app_message_block(XE_APP_XGI, 0x000B0011) == 0);
  CHECK(xe_app_message_block(XE_APP_XGI, 0x000B0014) == 0);
  CHECK(xe_app_message_block(XE_APP_XGI, 0x000B0015) == 0);
  CHECK(xe_app_message_block(XE_APP_XGI, 0x000B0021) == 0);
  CHECK(xe_app_message_block(XE_APP_XGI, 0x000B0036) == 0);
  CHECK(xe_app_message_block(XE_APP_XGI, 0x000B003D) == 0);

  CHECK(xe_app_message_block(XE_APP_XLIVEBASE, 0x00058004) == 0x04);
  CHECK(xe_app_message_block(XE_APP_XLIVEBASE, 0x00058003) == 0);
  CHECK(xe_app_message_block(XE_APP_XLIVEBASE, 0x00058006) == 0);
  CHECK(xe_app_message_block(XE_APP_XLIVEBASE, 0x00058046) == 0);

  CHECK(xe_app_message_block(XE_APP_MESSENGER, 0x00200002) == 0x0C);
  CHECK(xe_app_message_block(XE_APP_MESSENGER, 0x00200018) == 0x0C);
  CHECK(xe_app_message_block(XE_APP_MESSENGER, 0x00200003) == 0);

  CHECK(xe_app_message_block(XE_APP_XAM, 0x0002000E) == 0x1C);
  CHECK(xe_app_message_block(XE_APP_XAM, 0x00020021) == 0x4C);
  CHECK(xe_app_message_block(XE_APP_XAM, 0x00021012) == 0x04);
  CHECK(xe_app_message_block(XE_APP_XAM, 0x00022005) == 0x08);
  CHECK(xe_app_message_block(XE_APP_XAM, 0x0002B003) == 0x18);
  CHECK(xe_app_message_block(XE_APP_XAM, 0x0002B004) == 0);
  CHECK(xe_app_message_block(XE_APP_XAM, 0x8000000Du) == 0);

  /* An app there is none of, and one app's message asked of another. */
  CHECK(xe_app_message_block(0, 0x00070002) == 0);
  CHECK(xe_app_message_block(0xFFu, 0x00070002) == 0);
  CHECK(xe_app_message_block(XE_APP_XGI, 0x00070002) == 0);
  CHECK(xe_app_message_block(XE_APP_XMP, 0x000B0006) == 0);
  CHECK(xe_app_message_block(XE_APP_XAM, 0x00058004) == 0);

  /* How many messages of the music player's range have a block: the 21
   * above and no other. */
  known = 0;
  for (message = 0x00070000; message < 0x00070100; ++message)
    if (xe_app_message_block(XE_APP_XMP, message)) ++known;
  CHECK(known == 21);

  /* A null block, one that is there, and one that starts too near the
   * end of the address space for what is read. */
  CHECK(!there(XE_APP_XMP, 0x0007000D, 0));
  CHECK(there(XE_APP_XMP, 0x0007000D, 0x40001000u));
  CHECK(there(XE_APP_XMP, 0x0007000D, 0xFFFFFFDCu));
  CHECK(!there(XE_APP_XMP, 0x0007000D, 0xFFFFFFDDu));
  CHECK(!there(XE_APP_XAM, 0x00020021, 0));
  CHECK(!there(XE_APP_XLIVEBASE, 0x00058004, 0));
  CHECK(!there(XE_APP_XLIVEBASE, 0x00058004, 0xFFFFFFFDu));
  CHECK(there(XE_APP_XLIVEBASE, 0x00058004, 0xFFFFFFFCu));
  /* A message that reads none is taken with any address, null too. */
  CHECK(there(XE_APP_XMP, 0x00070005, 0));
  CHECK(there(XE_APP_XAM, 0x8000000Du, 0));
  CHECK(there(XE_APP_XGI, 0x000B0036, 0));
  CHECK(there(0x12u, 0x00000001, 0));

  /* 512 MiB of storage at 0x3E8 bytes a song and 0x88 more. */
  CHECK(XE_XMP_PLAYLIST_SONGS_MAX == 536870u);
  CHECK(XE_XMP_PLAYLIST_SONGS_MAX * 0x3E8u + 0x88u <= 0x20000000u);
  CHECK((XE_XMP_PLAYLIST_SONGS_MAX + 1) * 0x3E8u + 0x88u > 0x20000000u);

  if (failures) {
    printf("core_app_messages_test: %d failure(s)\n", failures);
    return 1;
  }
  printf("core_app_messages_test: ok\n");
  return 0;
}
