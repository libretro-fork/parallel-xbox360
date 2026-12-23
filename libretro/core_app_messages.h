#ifndef XENIA_LIBRETRO_CORE_APP_MESSAGES_H_
#define XENIA_LIBRETRO_CORE_APP_MESSAGES_H_

#include <stdint.h>

#include <retro_inline.h>

/* A title talks to the system's apps (the music player, the game
 * interface, Live, the messenger, XAM itself) with messages: an app, a
 * message number, and the address and length of a block of arguments in
 * its memory. The address is the title's, and the handlers of most
 * messages read their arguments through it. */

#define XE_APP_MESSENGER 0xF7u
#define XE_APP_XMP 0xFAu
#define XE_APP_XGI 0xFBu
#define XE_APP_XLIVEBASE 0xFCu
#define XE_APP_XAM 0xFEu

/* The most songs a title playlist holds. The title is told to bring
 * 0x3E8 bytes of storage for each and 0x88 more: with more songs than
 * this, that is more than the console's 512 MiB of memory. */
#define XE_XMP_PLAYLIST_SONGS_MAX ((0x20000000u - 0x88u) / 0x3E8u)

/* How many bytes of its argument block the handler of @message of @app
 * reads or writes: the block has to be there for it. 0 for a message
 * whose handler looks at no block - one that takes none, one the core
 * only answers with a fixed result - and for a message the core does not
 * know. */
static INLINE uint32_t xe_app_message_block(uint32_t app, uint32_t message) {
  switch (app) {
    case XE_APP_XMP:
      switch (message) {
        case 0x00070002: return 0x0C; /* play title playlist */
        case 0x00070004: return 0x08; /* stop */
        case 0x00070008: return 0x10; /* set playback behavior */
        case 0x00070009: return 0x08; /* get status */
        case 0x0007000B: return 0x08; /* get volume */
        case 0x0007000C: return 0x08; /* set volume */
        case 0x0007000D: return 0x24; /* create title playlist */
        case 0x0007000E: return 0x0C; /* get current song */
        case 0x00070013: return 0x08; /* delete title playlist */
        case 0x0007001A: return 0x0C; /* set playback controller */
        case 0x0007001B: return 0x0C; /* get playback controller */
        case 0x00070025: return 0x0C; /* create user playlist enumerator */
        case 0x00070029: return 0x10; /* get playback behavior */
        case 0x0007002B: return 0x14; /* get media sources */
        case 0x0007002E: return 0x0C; /* get title playlist buffer size */
        case 0x0007002F: return 0x18; /* dash init */
        case 0x00070031: return 0x0C; /* get number of songs */
        case 0x0007003D: return 0x10; /* capture output */
        case 0x00070044: return 0x10; /* set media source workspace */
        case 0x00070046: return 0x0C; /* get media source */
        case 0x00070053: return 0x08; /* get dash init state */
        default: return 0;
      }
    case XE_APP_XGI:
      switch (message) {
        case 0x000B0006: return 0x18; /* set context */
        case 0x000B0007: return 0x20; /* set property */
        case 0x000B0008: return 0x08; /* write achievements */
        case 0x000B0010: return 0x1C; /* session create */
        case 0x000B0012: return 0x14; /* session join local */
        case 0x000B0041: return 0x20; /* get property */
        case 0x000B0071: return 0x08; /* award avatar assets */
        default: return 0;
      }
    case XE_APP_XLIVEBASE:
      return message == 0x00058004 ? 0x04 : 0; /* get logon id */
    case XE_APP_MESSENGER:
      return message == 0x00200002 || message == 0x00200018 ? 0x0C : 0;
    case XE_APP_XAM:
      switch (message) {
        case 0x0002000E: return 0x1C; /* enumerate cross title */
        case 0x00020021: return 0x4C; /* query volume device type */
        case 0x00021012: return 0x04; /* enable guest sign-in */
        case 0x00022005: return 0x08; /* get deployment type */
        case 0x0002B003: return 0x18;
        default: return 0;
      }
    default:
      return 0;
  }
}

#endif /* XENIA_LIBRETRO_CORE_APP_MESSAGES_H_ */
