/* Typed access to the actual bundled patch registry; checks are C89. */
#include "libretro/libretro_gamedb.h"
#include "libretro/core_patch_file.h"
#include <cstring>
extern "C" int xe_ng2_shadow_query(uint32_t title,uint64_t hash,
    char* key,size_t capacity,uint32_t* words,unsigned* enabled) {
  const auto& options=gamedb::find_patches(title,hash);
  const gamedb::PatchOption* selected=nullptr;
  for (const auto& option:options) {
    if (option.label.find("Hi-res Shadows")==std::string::npos)continue;
    if (selected)return -1;
    selected=&option;
  }
  if (!selected)return 0;
  if (!key || !words || !enabled || selected->key.size()>=capacity)return -1;
  unsigned matches=0;
  for (const auto& file:xe::patcher::BundledPatchFiles(title)) {
    xe_patch_file head;
    xe_patch patch;
    uint32_t count=0;
    if (!xe_patch_file_open(&head,file.text.data(),file.text.size()))return -1;
    if (!xe_patch_file_has_hash(&head,hash))continue;
    while (xe_patch_next(&head.toml,&count,&patch)) {
      xe_patch_write write;
      if (std::string_view(patch.name.text,patch.name.size)!="Hi-res Shadows")continue;
      if (++matches!=1)return -1;
      unsigned i=0;
      while (xe_patch_next_write(&patch.writes,&write)) {
        uint8_t p[64];
        if (i==2 || xe_patch_write_bytes(&write,p,sizeof(p))!=4)return -1;
        words[i*2]=write.address;
        words[i*2+1]=(uint32_t(p[0])<<24)|(uint32_t(p[1])<<16)|(uint32_t(p[2])<<8)|p[3];
        ++i;
      }
      if (i!=2)return -1;
    }
  }
  if (matches!=1)return -1;
  std::memcpy(key,selected->key.c_str(),selected->key.size()+1);
  *enabled=selected->default_on?1u:0u;
  return 1;
}
extern "C" int xe_ng2_shadow_forget(void) {
  gamedb::forget_patches();return gamedb::patches().empty();
}
