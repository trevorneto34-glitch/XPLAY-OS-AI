// tiramisu/src/trt/pe_exports.cpp
// PE32/PE64 export directory parsing.
//
// Two callers need this:
//   1. GetProcAddress on a DLL the guest loaded itself
//   2. binding an import from another guest DLL (engine.dll -> utils.dll)
// M7 Phase 1: the export directory offset differs by width (PE32 dirs at
// optional + 96, PE32+ at + 112), so the directory is located through
// trt_pe_directories() after reading the magic. The export directory
// itself is width-agnostic (all RVAs are u32).
//
// Structure (IMAGE_EXPORT_DIRECTORY, 40 bytes):
//   +0  Characteristics          +12 Name              (RVA of the DLL name)
//   +4  TimeDateStamp            +16 Base              (ordinal base)
//   +8  Major/MinorVersion       +20 NumberOfFunctions
//   +10 (pad)                    +24 NumberOfNames
//   +28 AddressOfFunctions       +32 AddressOfNames
//   +36 AddressOfNameOrdinals
// A function RVA that points back into the export directory is a
// FORWARDER ("KERNEL32.Sleep"): we resolve it through the normal resolver.
#include "pe_exports.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

u32 rd32(const u8* p) { u32 v; memcpy(&v, p, 4); return v; }
u16 rd16(const u8* p) { u16 v; memcpy(&v, p, 2); return v; }

struct export_dir {
  u32 rva;
  u32 size;
  u32 base;
  u32 num_functions;
  u32 num_names;
  u32 addr_functions;
  u32 addr_names;
  u32 addr_name_ordinals;
};

// Export name strings are guest-controlled: a name RVA inside the image
// whose string has no NUL before the image end would make strcmp read
// past the mapping. Compare bounded by the image end; an unterminated
// name never matches (cmp reports it as greater so binary search moves on).
int export_name_cmp(const trt_image* img, u32 name_rva, const char* name) {
  if (name_rva >= img->size_of_image) return 1;
  const char* s = (const char*)(img->base + name_rva);
  const size_t room = img->size_of_image - name_rva;
  const size_t slen = strnlen(s, room);
  if (slen == room) return 1;  // unterminated within the image
  return strcmp(s, name);
}

bool read_export_dir(const trt_image* img, export_dir* out) {
  if (!img || !img->base) return false;
  const u8* base = img->base;
  const u32 lfanew = rd32(base + 0x3C);
  if (lfanew + 24 + 2 > img->size_of_image) return false;
  const u8* opt = base + lfanew + 24;
  const u16 magic = rd16(opt);
  if (magic != TRT_PE_OPT64_MAGIC && magic != TRT_PE_OPT32_MAGIC) return false;
  const trt_data_directory* dir =
      trt_pe_directories(opt, magic) + TRT_PE_DIR_EXPORT;
  if (!dir->virtual_address || !dir->size) return false;
  if ((u64)dir->virtual_address + dir->size > img->size_of_image) return false;
  const u8* ed = base + dir->virtual_address;
  out->rva = dir->virtual_address;
  out->size = dir->size;
  out->base = rd32(ed + 16);
  out->num_functions = rd32(ed + 20);
  out->num_names = rd32(ed + 24);
  out->addr_functions = rd32(ed + 28);
  out->addr_names = rd32(ed + 32);
  out->addr_name_ordinals = rd32(ed + 36);
  if (out->num_functions > (1u << 20) || out->num_names > (1u << 20))
    return false;
  // The three arrays must lie inside the image: a malformed export
  // directory otherwise turns a guest GetProcAddress into a host AV
  // (name_rva was checked per-entry, the arrays themselves were not).
  const u64 img_sz = img->size_of_image;
  auto range_ok = [img_sz](u32 rva, u64 bytes) {
    return bytes == 0 || ((u64)rva + bytes <= img_sz);
  };
  return range_ok(out->addr_functions, (u64)out->num_functions * 4) &&
         range_ok(out->addr_names, (u64)out->num_names * 4) &&
         range_ok(out->addr_name_ordinals, (u64)out->num_names * 2);
}

} // namespace

extern "C" {

int trt_pe_has_export(const trt_image* img, const char* name) {
  export_dir ed;
  if (!name || !read_export_dir(img, &ed)) return 0;
  const u8* base = img->base;
  for (u32 i = 0; i < ed.num_names; ++i) {
    const u32 name_rva = rd32(base + ed.addr_names + i * 4);
    if (export_name_cmp(img, name_rva, name) == 0) return 1;
  }
  return 0;
}

void* trt_pe_find_export(const trt_backend* be, const trt_resolver* rs,
                         const trt_image* img, const char* name, u16 ordinal) {
  (void)be;
  export_dir ed;
  if (!read_export_dir(img, &ed)) return nullptr;
  const u8* base = img->base;

  u32 index = 0;
  bool have_index = false;

  if (name && *name) {
    // the name table is sorted: binary search
    u32 lo = 0, hi = ed.num_names;
    while (lo < hi) {
      const u32 mid = lo + (hi - lo) / 2;
      const u32 name_rva = rd32(base + ed.addr_names + mid * 4);
      if (name_rva >= img->size_of_image) { hi = mid; continue; }
      const int cmp = export_name_cmp(img, name_rva, name);
      if (cmp == 0) {
        const u16 ord = rd16(base + ed.addr_name_ordinals + mid * 2);
        index = ord;
        have_index = true;
        break;
      }
      if (cmp < 0) lo = mid + 1; else hi = mid;
    }
    if (!have_index) {
      // Gravity Circuit (8 records): every luaJIT_BC_* probe against the
      // fused LOVE exe missed, slash names and plain ones alike. The PE
      // spec says AddressOfNames is sorted, but fused/toolchain-generated
      // tables are not always strcmp-sorted (case-insensitive or insertion
      // order), and a binary search then misses names that are present.
      // Fall back to a linear scan on miss only; hits stay binary.
      for (u32 i = 0; i < ed.num_names; ++i) {
        const u32 name_rva = rd32(base + ed.addr_names + i * 4);
        if (export_name_cmp(img, name_rva, name) == 0) {
          index = rd16(base + ed.addr_name_ordinals + i * 2);
          have_index = true;
          break;
        }
      }
    }
    if (!have_index) return nullptr;
  } else {
    if (ordinal < ed.base) return nullptr;
    index = (u32)ordinal - ed.base;
    have_index = true;
  }
  if (!have_index || index >= ed.num_functions) return nullptr;

  const u32 func_rva = rd32(base + ed.addr_functions + index * 4);
  if (func_rva == 0) return nullptr;
  if (func_rva >= img->size_of_image) return nullptr;

  // forwarder? (the RVA points into the export directory itself)
  if (func_rva >= ed.rva && func_rva < ed.rva + ed.size) {
    const char* fwd = (const char*)(base + func_rva);
    if (strnlen(fwd, img->size_of_image - func_rva) ==
        img->size_of_image - func_rva)
      return nullptr;  // unterminated forwarder string
    const char* dot = strchr(fwd, '.');
    if (!dot || !rs || !rs->resolve) return nullptr;
    char mod[128];
    size_t mod_len = (size_t)(dot - fwd);
    if (mod_len >= sizeof(mod)) return nullptr;
    memcpy(mod, fwd, mod_len);
    mod[mod_len] = 0;
    const char* sym = dot + 1;
    if (sym[0] == '#' && sym[1] >= '0' && sym[1] <= '9') {
      char* endp = nullptr;
      const unsigned long fwd_ord = strtoul(sym + 1, &endp, 10);
      if (endp && *endp == 0 && fwd_ord > 0 && fwd_ord <= 0xFFFFul) {
        return rs->resolve(rs->user, mod, nullptr, (u16)fwd_ord);
      }
    }
    return rs->resolve(rs->user, mod, sym, 0);
  }

  return (void*)(base + func_rva);
}

} // extern "C"
