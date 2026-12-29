/* What can be told of a title's functions from its image before it runs: where
 * they start, which of them the C runtime runs before main, and the helpers that
 * save and restore registers. The image is borrowed, its words are big endian,
 * and nothing outside it is read whatever its headers and code say. */
#ifndef XE_CORE_CODE_SCAN_H
#define XE_CORE_CODE_SCAN_H

#include <stdlib.h>
#include <string.h>

#include <retro_inline.h>
#include <stdint.h>

#include "core_pe_section.h"

/* Addresses of instructions in [low, high), each once and in order. */
typedef struct xe_code_set {
  uint32_t *bits;
  uint32_t low, words; /* words of code */
  uint32_t count;
} xe_code_set;

/* 0 without any code or without memory; it takes no addresses then. */
static INLINE int xe_code_set_init(xe_code_set *set, uint32_t low,
    uint32_t high) {
  memset(set, 0, sizeof(*set));
  if ((low & 3) || high <= low || high - low < 4) return 0;
  set->bits = (uint32_t *)calloc(((high - low) / 4 + 31) / 32, 4);
  if (!set->bits) return 0;
  set->low = low;
  set->words = (high - low) / 4;
  return 1;
}

static INLINE void xe_code_set_free(xe_code_set *set) {
  free(set->bits);
  memset(set, 0, sizeof(*set));
}

/* One that is outside, or between two instructions, is left out. */
static INLINE void xe_code_set_add(xe_code_set *set, uint32_t address) {
  const uint32_t word = (address - set->low) / 4;
  uint32_t *bits, bit;
  if ((address & 3) || address < set->low || word >= set->words) return;
  bits = set->bits + word / 32;
  bit = (uint32_t)1 << (word % 32);
  if (!(*bits & bit)) {
    *bits |= bit;
    ++set->count;
  }
}

/* The next address from |cursor|, which starts at 0. 0 after the last. */
static INLINE int xe_code_set_next(const xe_code_set *set, uint32_t *cursor,
    uint32_t *address) {
  uint32_t word = *cursor;
  while (word < set->words) {
    uint32_t left = set->bits[word / 32] >> (word % 32);
    if (!left) {
      word = (word / 32 + 1) * 32;
      continue;
    }
    while (!(left & 1)) {
      left >>= 1;
      ++word;
    }
    *address = set->low + word * 4;
    *cursor = word + 1;
    return 1;
  }
  *cursor = set->words;
  return 0;
}

typedef struct xe_code_image {
  const uint8_t *data;
  uint32_t base, size; /* no more than there are addresses for */
  uint32_t low, high;  /* of the code the title may run */
  const xe_pe_section *sections;
  size_t section_count;
} xe_code_image;

#define XE_CODE_SECTION_FLAG 0x20u
#define XE_CODE_BLR 0x4E800020u
#define XE_CODE_MFLR_R12 0x7D8802A6u

static INLINE uint32_t xe_code_load_(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
      ((uint32_t)p[2] << 8) | p[3];
}

/* Of an address that is a multiple of 4. 0 outside the image. */
static INLINE uint32_t xe_code_read(const xe_code_image *image,
    uint32_t address) {
  const uint32_t offset = address - image->base;
  if (image->size < 4 || address < image->base || offset > image->size - 4)
    return 0;
  return xe_code_load_(image->data + offset);
}

static INLINE int xe_code_is_code(const xe_code_image *image,
    uint32_t address) {
  return !(address & 3) && address >= image->low && address < image->high;
}

static INLINE int xe_code_in_section(const xe_code_image *image,
    uint32_t address) {
  size_t i;
  for (i = 0; i < image->section_count; ++i) {
    const xe_pe_section *section = image->sections + i;
    if ((section->flags & XE_CODE_SECTION_FLAG) &&
        address >= section->address &&
        address - section->address < section->size)
      return 1;
  }
  return 0;
}

static INLINE uint32_t xe_code_extend16(uint32_t value) {
  return ((value & 0xFFFFu) ^ 0x8000u) - 0x8000u;
}

/* Where a b or bl goes. */
static INLINE uint32_t xe_code_branch_target(uint32_t address, uint32_t code) {
  const uint32_t offset = ((code & 0x03FFFFFCu) ^ 0x02000000u) - 0x02000000u;
  return (code & 2) ? offset : address + offset;
}

static INLINE int xe_code_is_bl(uint32_t code) {
  return (code >> 26) == 18 && (code & 1);
}

/* Whether an address a constant was made for looks like a function's. A leaf
 * that nothing calls by its name follows the one before it without padding. */
static INLINE int xe_code_is_taken_(const xe_code_image *image,
    uint32_t address) {
  uint32_t first, previous;
  if ((address & 3) || !xe_code_in_section(image, address) ||
      !xe_code_in_section(image, address - 4))
    return 0;
  first = xe_code_read(image, address);
  /* A table of addresses, for a switch, and not code. */
  if (!first || xe_code_in_section(image, first)) return 0;
  previous = xe_code_read(image, address - 4);
  return !previous || previous == XE_CODE_BLR ||
      ((previous >> 26) == 18 && !(previous & 1));
}

/* How far an addi or ori may follow the lis its value started from. */
#define XE_CODE_CONSTANT_WINDOW 64u

/* Functions whose address is formed with lis and addi or ori, as callbacks that
 * go into a table. */
static INLINE void xe_code_find_taken_(const xe_code_image *image,
    const xe_pe_section *section, xe_code_set *starts) {
  uint32_t registers[32], lis_address[32];
  const uint32_t image_end = image->base + (image->size & ~3u);
  uint32_t address = section->address, end;
  int i;
  if ((address & 3) || address < image->base || address >= image_end) return;
  end = image_end - address < section->size
      ? image_end : address + (section->size & ~3u);
  memset(registers, 0, sizeof(registers));
  memset(lis_address, 0, sizeof(lis_address));
  for (; address < end; address += 4) {
    const uint32_t code = xe_code_load_(image->data + (address - image->base));
    const uint32_t opcode = code >> 26;
    const uint32_t rt = (code >> 21) & 31, ra = (code >> 16) & 31;
    uint32_t from = 32, to = 32, value = 0;
    int branch;
    if (opcode == 15 && !ra) {
      registers[rt] = code << 16;
      lis_address[rt] = address;
      continue;
    }
    if (opcode == 14 && ra) {
      from = ra;
      to = rt;
      value = registers[ra] + xe_code_extend16(code);
    } else if (opcode == 24) {
      from = rt;
      to = ra;
      value = registers[rt] | (code & 0xFFFFu);
    }
    if (from != 32 && lis_address[from] &&
        address - lis_address[from] <= XE_CODE_CONSTANT_WINDOW) {
      registers[to] = value;
      lis_address[to] = lis_address[from];
      if (xe_code_is_taken_(image, value)) xe_code_set_add(starts, value);
      continue;
    }
    /* Anything else that may write a register ends its constant. Ending too
     * many only loses a candidate; a stale high half invents one. */
    branch = opcode == 16 || opcode == 18 || opcode == 19;
    if (branch && (code & 1)) {
      /* A call. */
      lis_address[0] = 0;
      for (i = 3; i <= 12; ++i) lis_address[i] = 0;
    } else if (!branch && opcode != 10 && opcode != 11) {
      lis_address[rt] = 0;
      lis_address[ra] = 0;
    }
  }
}

/* Adds the functions to |starts|, a set for the image's code. */
static INLINE void xe_code_find_functions(const xe_code_image *image,
    xe_code_set *starts) {
  const uint32_t image_end = image->base + (image->size & ~3u);
  uint32_t address, code_end = 0, end, last = 0, previous = 1;
  size_t i;
  for (i = 0; i < image->section_count; ++i) {
    const xe_pe_section *section = image->sections + i;
    if ((section->flags & XE_CODE_SECTION_FLAG) &&
        section->address + section->size > code_end)
      code_end = section->address + section->size;
  }
  address = image->low;
  if (address < image->base) address = image->base;
  address = (address + 7) & ~7u;
  end = (code_end < image_end ? code_end : image_end) & ~7u;
  if (!image->data || end <= address) return;

  /* Every function starts at a multiple of 8, but for such as the helpers that
   * save registers: where the link register is saved, after padding that
   * follows a return, and where a call goes. |last| is the last instruction
   * that is no padding. */
  if (address > image->base) {
    uint32_t before = address - 4;
    previous = xe_code_read(image, before);
    while (!(last = xe_code_read(image, before)) && before > image->base)
      before -= 4;
  }
  for (; address < end; address += 4) {
    const uint32_t code = xe_code_load_(image->data + (address - image->base));
    if (!(address & 7) && (code == XE_CODE_MFLR_R12 ||
        (code && !previous && last == XE_CODE_BLR)))
      xe_code_set_add(starts, address);
    if (xe_code_is_bl(code)) {
      const uint32_t target = xe_code_branch_target(address, code);
      if (!(target & 7)) xe_code_set_add(starts, target);
    }
    previous = code;
    if (code) last = code;
  }

  for (i = 0; i < image->section_count; ++i) {
    const xe_pe_section *section = image->sections + i;
    if (section->flags & XE_CODE_SECTION_FLAG)
      xe_code_find_taken_(image, section, starts);
  }

  /* What the compiler wrote down of the functions that have a frame. */
  for (i = 0; i < image->section_count; ++i) {
    const xe_pe_section *section = image->sections + i;
    uint32_t entry;
    if (strcmp(section->name, ".pdata")) continue;
    for (entry = 0; entry < section->raw_size / 8; ++entry) {
      address = xe_code_read(image, section->address + entry * 8);
      if (address < image->low || address > code_end) break;
      xe_code_set_add(starts, address);
    }
    break;
  }
}

#define XE_CODE_INIT_DEPTH 3
#define XE_CODE_INIT_FUNCTIONS 128
#define XE_CODE_INIT_INSTRUCTIONS 2048
#define XE_CODE_INIT_TABLE_BYTES 0x40000u

typedef struct xe_code_init_scan_ {
  uint32_t constants[XE_CODE_INIT_INSTRUCTIONS];
  uint32_t functions[1 + (XE_CODE_INIT_DEPTH - 1) * XE_CODE_INIT_FUNCTIONS];
} xe_code_init_scan_;

static INLINE int xe_code_compare_(const void *a, const void *b) {
  const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
  return (x > y) - (x < y);
}

/* The functions in the tables that lie between two of the constants. One holds
 * addresses of code, with 0 or -1 as padding, between two words of 0. */
static INLINE void xe_code_find_tables_(const xe_code_image *image,
    uint32_t *constants, uint32_t count, xe_code_set *found) {
  uint32_t i, j;
  qsort(constants, count, sizeof(*constants), xe_code_compare_);
  for (i = 0; i < count; ++i) {
    const xe_pe_section *section = NULL;
    const uint32_t begin = constants[i];
    uint32_t left, limit, valid_end, table_end = begin, address;
    size_t s;
    if ((begin & 3) || (i && constants[i - 1] == begin)) continue;
    for (s = 0; s < image->section_count && !section; ++s) {
      const xe_pe_section *at = image->sections + s;
      if (!(at->flags & XE_CODE_SECTION_FLAG) && begin >= at->address &&
          begin - at->address < at->raw_size)
        section = at;
    }
    if (!section || xe_code_read(image, begin)) continue;
    left = section->size < section->raw_size
        ? section->size : section->raw_size;
    if (left < 4 || begin - section->address >= left - 4) continue;
    limit = section->address + left - 4;
    if (limit - begin > XE_CODE_INIT_TABLE_BYTES)
      limit = begin + XE_CODE_INIT_TABLE_BYTES;
    for (valid_end = begin; valid_end < limit; valid_end += 4) {
      const uint32_t value = xe_code_read(image, valid_end);
      if (value && value != 0xFFFFFFFFu && !xe_code_is_code(image, value))
        break;
    }
    for (j = i + 1; j < count && constants[j] <= valid_end; ++j) {
      if (!(constants[j] & 3) && !xe_code_read(image, constants[j]))
        table_end = constants[j];
    }
    for (address = begin; address < table_end; address += 4)
      xe_code_set_add(found, xe_code_read(image, address));
  }
}

/* Adds what the C runtime calls before main: it hands _initterm the bounds of
 * its tables as constants, in the entry point or not far below it. 0 without
 * memory. */
static INLINE int xe_code_find_initializers(const xe_code_image *image,
    uint32_t entry_point, xe_code_set *found) {
  xe_code_init_scan_ *scan;
  uint32_t count = 1, level_end = 1, depth, next = 0;
  if (!xe_code_is_code(image, entry_point)) return 1;
  scan = (xe_code_init_scan_ *)malloc(sizeof(*scan));
  if (!scan) return 0;
  scan->functions[0] = entry_point;
  for (depth = 0; depth < XE_CODE_INIT_DEPTH; ++depth) {
    for (; next < level_end; ++next) {
      uint32_t registers[32];
      uint32_t constants = 0, i, address = scan->functions[next];
      memset(registers, 0, sizeof(registers));
      for (i = 0; i < XE_CODE_INIT_INSTRUCTIONS && address < image->high;
           ++i, address += 4) {
        const uint32_t code = xe_code_read(image, address);
        const uint32_t opcode = code >> 26;
        const uint32_t rt = (code >> 21) & 31, ra = (code >> 16) & 31;
        if (code == XE_CODE_BLR) break;
        if (xe_code_is_bl(code)) {
          const uint32_t callee = xe_code_branch_target(address, code);
          uint32_t j;
          if (depth + 1 == XE_CODE_INIT_DEPTH ||
              count - level_end == XE_CODE_INIT_FUNCTIONS ||
              !xe_code_is_code(image, callee))
            continue;
          for (j = 0; j < count && scan->functions[j] != callee; ++j) {
          }
          if (j == count) scan->functions[count++] = callee;
        } else if (opcode == 15 && !ra) {
          registers[rt] = code << 16;
        } else if (opcode == 14 && ra) {
          registers[rt] = registers[ra] + xe_code_extend16(code);
          scan->constants[constants++] = registers[rt];
        } else if (opcode == 24) {
          registers[ra] = registers[rt] | (code & 0xFFFFu);
          scan->constants[constants++] = registers[ra];
        }
      }
      xe_code_find_tables_(image, scan->constants, constants, found);
    }
    level_end = count;
  }
  free(scan);
  return 1;
}

/* The compiler's helpers that save and restore registers in a prolog and an
 * epilog. A call goes in at the first register it wants, and they run on to the
 * last. */
enum xe_code_helpers {
  XE_CODE_HELPERS_GPR = 0, /* __savegprlr_14 to 31, then __restgprlr */
  XE_CODE_HELPERS_FPR,     /* __savefpr_14 to 31, then __restfpr */
  XE_CODE_HELPERS_VMX,     /* __savevmx_14 to 31 and 64 to 127, then __restvmx */
  XE_CODE_HELPERS_KINDS
};

#define XE_CODE_HELPERS_GPR_WORDS 41
#define XE_CODE_HELPERS_FPR_WORDS 38
#define XE_CODE_HELPERS_VMX_WORDS 332

static INLINE uint32_t xe_code_helpers_words(int kind) {
  return kind == XE_CODE_HELPERS_GPR ? XE_CODE_HELPERS_GPR_WORDS
      : kind == XE_CODE_HELPERS_FPR ? XE_CODE_HELPERS_FPR_WORDS
      : XE_CODE_HELPERS_VMX_WORDS;
}

/* The instruction at an index into them. */
static INLINE uint32_t xe_code_helpers_word(int kind, uint32_t index) {
  uint32_t n, restore, code;
  if (kind == XE_CODE_HELPERS_GPR) {
    restore = index >= 20;
    if (restore) index -= 20;
    if (index < 18) /* std or ld rN, -0x98 + 8 * (N - 14)(r1) */
      return (restore ? 0xE8010000u : 0xF8010000u) | ((index + 14) << 21) |
          (0xFF68u + index * 8);
    if (index == 18) /* stw or lwz r12, -8(r1) */
      return restore ? 0x8181FFF8u : 0x9181FFF8u;
    return restore && index == 19 ? 0x7D8803A6u /* mtlr r12 */ : XE_CODE_BLR;
  }
  if (kind == XE_CODE_HELPERS_FPR) {
    restore = index >= 19;
    if (restore) index -= 19;
    if (index == 18) return XE_CODE_BLR;
    /* stfd or lfd fN, -0x90 + 8 * (N - 14)(r12) */
    return (restore ? 0xC80C0000u : 0xD80C0000u) | ((index + 14) << 21) |
        (0xFF70u + index * 8);
  }
  restore = index >= 166;
  if (restore) index -= 166;
  if (index == 36 || index == 165) return XE_CODE_BLR;
  if (index < 36) {
    n = index / 2;
    if (!(index & 1)) return 0x39600000u | (0xFEE0u + n * 16);
    code = ((n + 14) << 21) | (restore ? 0x7C0B60CEu : 0x7C0B61CEu);
  } else {
    index -= 37;
    n = index / 2;
    if (!(index & 1)) return 0x39600000u | (0xFC00u + n * 16);
    n += 64;
    code = ((n & 31) << 21) | ((n >> 5) << 2) |
        (restore ? 0x100B60C3u : 0x100B61C3u);
  }
  return code; /* stvx, lvx, stvx128 or lvx128 vN, r11, r12 */
}

typedef struct xe_code_helper {
  uint32_t offset;     /* from the first */
  uint32_t end_offset; /* of its last instruction, or 0 where not told */
  uint32_t index;      /* of the register */
  int restore;
} xe_code_helper;

/* One of them after the other. 0 after the last. */
static INLINE int xe_code_helpers_at(int kind, uint32_t which,
    xe_code_helper *helper) {
  const uint32_t each = kind == XE_CODE_HELPERS_VMX ? 82 : 18;
  uint32_t n = which % each;
  if (which >= each * 2) return 0;
  helper->restore = which >= each;
  helper->end_offset = 0;
  helper->index = n < 18 ? n + 14 : n + 46;
  if (kind == XE_CODE_HELPERS_VMX) {
    helper->offset = n * 8 + (n < 18 ? 0 : 4) + (helper->restore ? 664 : 0);
  } else if (kind == XE_CODE_HELPERS_GPR) {
    helper->offset = n * 4 + (helper->restore ? 80 : 0);
    helper->end_offset =
        helper->offset + (17 - n) * 4 + (helper->restore ? 12 : 8);
  } else {
    helper->offset = n * 4 + (helper->restore ? 76 : 0);
    helper->end_offset = helper->offset + (17 - n) * 4 + 4;
  }
  return 1;
}

/* Looks for those there is no address of yet in [start, end). */
static INLINE void xe_code_find_helpers(const xe_code_image *image,
    uint32_t start, uint32_t end, uint32_t addresses[XE_CODE_HELPERS_KINDS]) {
  const uint32_t image_end = image->base + (image->size & ~3u);
  uint32_t address;
  if (start < image->base) start = image->base;
  if (end > image_end) end = image_end;
  if (!image->data) return;
  for (address = (start + 3) & ~3u; address < end; address += 4) {
    const uint32_t code = xe_code_load_(image->data + (address - image->base));
    uint32_t i, words;
    int kind;
    if (code == 0xF9C1FF68u) kind = XE_CODE_HELPERS_GPR;
    else if (code == 0xD9CCFF70u) kind = XE_CODE_HELPERS_FPR;
    else if (code == 0x3960FEE0u) kind = XE_CODE_HELPERS_VMX;
    else continue;
    words = xe_code_helpers_words(kind);
    if (addresses[kind] || (image_end - address) / 4 < words) continue;
    for (i = 1; i < words; ++i) {
      if (xe_code_read(image, address + i * 4) != xe_code_helpers_word(kind, i))
        break;
    }
    if (i < words) continue;
    addresses[kind] = address;
    if (addresses[0] && addresses[1] && addresses[2]) return;
  }
}

#endif
