/* Read-only access to the game's RomFS straight from the user's decrypted ROM (.3ds / .cxi).
 * Asset-side tool code: the directory tree is parsed once into a flat, sorted path table.
 * The parsing logic mirrors native/sdk/fs.c (NCSD -> NCCH -> IVFC -> level 3). */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *path;   /* "Archive/ActorProfile.szs" (UTF-8, no leading '/') */
    uint64_t offset;    /* absolute offset of the data in the ROM file */
    uint64_t size;
} RomfsFile;

/* rom_path NULL = env ALBW_ROM, else the default EU ROM path.  0 = ok. */
int romfs_open(const char *rom_path);
void romfs_close(void);
size_t romfs_count(void);
const RomfsFile *romfs_file(size_t index);          /* sorted by path */
const RomfsFile *romfs_find(const char *path);       /* exact path, leading '/' allowed */
/* Reads a whole file into a malloc'd buffer (+1 NUL byte, not counted).  NULL on failure. */
uint8_t *romfs_read(const char *path, size_t *size_out);
int romfs_read_at(const RomfsFile *f, uint64_t off, void *dst, size_t n);

/* One demand-only, host-owned decompressed ActorCommon archive. The
 * caller may adopt its malloc buffer only after successful SARC parsing
 * and extraction; every returned model remains an independent copy.
 * The view is read-only and valid until course retirement or romfs_close. */
enum { ROMFS_ACTORCOMMON_CACHE_MAX = 4u << 20 };
const uint8_t *romfs_actorcommon_cached(size_t *size);
int romfs_actorcommon_adopt_validated(uint8_t *data,size_t size);
void romfs_actorcommon_cache_clear(void);

/* Exact FieldLight18 Scarecrow BCH from an already demanded terrain SARC.
 * Unlike course resources, immutable terrain source bytes may outlive scene
 * retirement. They are host-only, tied to the open ROM, and never serialized. */
enum { ROMFS_SCARECROW_BYTES = 23236 };
/* 1=new exact copy, 2=already identical, 0=rejected. */
int romfs_scarecrow_store(const uint8_t *data,size_t size);
uint8_t *romfs_scarecrow_copy(size_t *size);
