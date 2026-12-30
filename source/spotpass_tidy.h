#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Badge Arcade's extdata (USA 1535, EUR 1536, JPN 1346) is made by the game with room for only 16 files
// (game code 0x3239b4: 16 directories, 16 files), but the game gives SpotPass 242 MB of it (0x3d831c =
// 0xF200000). BOSS keeps every downloaded copy (weekly data, playinfo, allbadge: each a new ns_data_id) in
// boss/ until those 242 MB are used, so the files run out first: then nothing new can be stored there
// (004-6006, and the app's own BadgeCadeErr.dat fails with D8604664 "Not enough resources").
// The game copies what it uses into user/ (boss.sarc, allbadge.sarc), so older copies are only clutter.
//
// spotpass_tidy (3DS only): at each app start, keep the SPOTPASS_KEEP newest copies of each data type in
// boss/ and delete the older ones. Only files whose header names this game and whose size matches are
// touched; user/, preport*.up and anything else stay.

#define SPOTPASS_HEADER 0x34  // 0x18 extdata header + payload header (program ID, datatype, size, ns_data_id, version)
#define SPOTPASS_KEEP 2       // the newest two: a week published ahead of time doesn't drop the current one
#define SPOTPASS_MAX_FILES 64

typedef struct {
    uint32_t datatype, ns_data_id;
    uint64_t size;
    bool remove;
} spotpass_file;

// head: the first SPOTPASS_HEADER bytes of a boss/ file of file_size bytes. True if it's a SpotPass copy for
// program_id (and out filled in).
bool spotpass_parse(const uint8_t *head, size_t n, uint64_t file_size, uint64_t program_id, spotpass_file *out);
// marks every file with at least `keep` newer files (higher ns_data_id) of its datatype; returns how many
int spotpass_mark_old(spotpass_file *files, int count, int keep);

#ifdef __3DS__
void spotpass_tidy(const char *game);  // game: Badge Arcade's region ("USA", "EUR", "JPN"), or NULL
#endif
