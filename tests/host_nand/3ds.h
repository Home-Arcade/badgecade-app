// The console's file system for test_luma_nand.c: ARCHIVE_NAND_RW is the folder "nand/rw", like on a 3DS
#pragma once
#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64; typedef int64_t s64;
typedef int32_t Result; typedef FILE *Handle; typedef int FS_Archive; typedef const char *FS_Path;
enum { ARCHIVE_NAND_RW = 0x1234567D, PATH_EMPTY = 1, PATH_ASCII = 3, FS_OPEN_READ = 1, FS_OPEN_WRITE = 2, FS_WRITE_FLUSH = 1 };
#define R_FAILED(r) ((r) < 0)
#define R_SUCCEEDED(r) ((r) >= 0)
#define ROOT(p) char full[600]; snprintf(full, sizeof full, "nand/rw%s", p)
extern int no_space;
static inline Result svcGetSystemInfo(s64 *o, u32 t, int p) { (void)t; *o = 0; return p == 0x400 ? -1 : 0; }
static inline FS_Path fsMakePath(int t, const char *p) { (void)t; return p; }
static inline Result FSUSER_OpenArchive(FS_Archive *a, int id, FS_Path p) { (void)p; *a = 1; return id == ARCHIVE_NAND_RW ? 0 : -1; }
static inline Result FSUSER_CloseArchive(FS_Archive a) { (void)a; return 0; }
static inline Result FSUSER_OpenFile(Handle *h, FS_Archive a, FS_Path p, int m, int x) {
    (void)a; (void)x; ROOT(p); struct stat s;
    if (stat(full, &s) || !S_ISREG(s.st_mode)) return -1;
    *h = fopen(full, m == FS_OPEN_READ ? "rb" : "r+b"); return *h ? 0 : -1; }
static inline Result FSUSER_CreateFile(FS_Archive a, FS_Path p, int x, u64 n) {
    (void)a; (void)x; (void)n; ROOT(p); if (no_space) return -1; FILE *f = fopen(full, "wbx"); if (!f) return -1; fclose(f); return 0; }
static inline Result FSUSER_CreateDirectory(FS_Archive a, FS_Path p, int x) { (void)a; (void)x; ROOT(p); return mkdir(full, 0777); }
static inline Result FSUSER_DeleteFile(FS_Archive a, FS_Path p) { (void)a; ROOT(p); return unlink(full); }
static inline Result FSUSER_DeleteDirectory(FS_Archive a, FS_Path p) { (void)a; ROOT(p); return rmdir(full); }
static inline Result FSFILE_GetSize(Handle h, u64 *n) { fseek(h, 0, SEEK_END); *n = (u64)ftell(h); rewind(h); return 0; }
static inline Result FSFILE_Read(Handle h, u32 *g, u64 at, void *b, u32 n) { fseek(h, (long)at, SEEK_SET); *g = (u32)fread(b, 1, n, h); return 0; }
static inline Result FSFILE_Write(Handle h, u32 *g, u64 at, const void *b, u32 n, int f) { (void)f; fseek(h, (long)at, SEEK_SET); *g = (u32)fwrite(b, 1, n, h); return 0; }
static inline Result FSFILE_Close(Handle h) { return fclose(h); }
