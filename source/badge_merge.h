#pragma once
#include <stddef.h>
#include <stdint.h>

// Badge Arcade badges and homebrew badges (Anemone3DS, GYTB) in one HOME Menu badge box.
//
// Anemone3DS writes a brand-new BadgeMngFile.dat (everything Badge Arcade put there is gone) and puts
// its pictures in picture slots 0, 1, 2...; Badge Arcade later puts its own pictures in whatever slots
// its save says, over the homebrew ones. These functions work on the 0xD4A8-byte index alone, so they
// run on the test host; nnid.c moves the pictures.
//
// BadgeMngFile.dat:
//   0x04 sets, 0x08 badges, 0x10 selected set, 0x18 sum of quantities, 0x1C owner (principal ID)
//   0x358 one bit per badge record in use, 0x3D8 one bit per set record in use
//   0x3E8 + i*0x28 badge records: +0 uid, +4 badge id, +8 set id, +0xC picture slot (u16), +0xE sub id,
//          +0x12 quantity (u16; homebrew tools write 0xFFFF, Badge Arcade real counts)
//   0xA028 + i*0x30 set records: +0x10 id, +0x14 place, +0x1C badges, +0x20 quantities, +0x24 first record
//   0xB2E8 placed badges (layout), left as it is
// BadgeData.dat (0xF4DF80 bytes), everything per picture slot / set place:
//   set name place*0x8A0 (16 languages x 0x8A), set icon 0x250F80 + place*0x2000,
//   badge names 0x35E80 + slot*0x8A0, 64x64 picture 0x318F80 + slot*0x2800 (0x2000 colour + 0x800 alpha),
//   32x32 picture 0xCDCF80 + slot*0xA00 (0x800 + 0x200)
#define BM_MNG_SIZE 0xD4A8
#define BM_DATA_SIZE 0xF4DF80u
#define BM_MAX_BADGES 1000
#define BM_MAX_SETS 100
#define BM_NAME_AT(slot) (0x35E80u + (uint32_t)(slot) * 0x8A0u)
#define BM_NAME_SIZE 0x8A0u
#define BM_BIG_AT(slot) (0x318F80u + (uint32_t)(slot) * 0x2800u)
#define BM_BIG_SIZE 0x2800u
#define BM_SMALL_AT(slot) (0xCDCF80u + (uint32_t)(slot) * 0xA00u)
#define BM_SMALL_SIZE 0xA00u
#define BM_SET_NAME_AT(place) ((uint32_t)(place) * 0x8A0u)
#define BM_SET_ICON_AT(place) (0x250F80u + (uint32_t)(place) * 0x2000u)
#define BM_SET_ICON_SIZE 0x2000u
#define BM_BADGE_DATA_SIZE (BM_NAME_SIZE + BM_BIG_SIZE + BM_SMALL_SIZE)
#define BM_SET_DATA_SIZE (BM_NAME_SIZE + BM_SET_ICON_SIZE)

typedef struct {
    int official, homebrew;   // badge records of each kind
    int official_sets, homebrew_sets;
    int clobbered;            // a homebrew picture slot is out of range, shared, or also an official badge's
    int orphans;              // homebrew records not in a set of their own
    int empty;                // 0 sets, 0 badges, 0 at 0x18: nothing at all (a tool wrote it empty)
} bm_scan_t;

typedef struct {
    int badges, sets;                       // homebrew placed
    int dropped;                            // homebrew badges left out: the badge box is full
    uint16_t badge_src[BM_MAX_BADGES];      // homebrew source record index
    uint16_t badge_slot[BM_MAX_BADGES];     // its new picture slot
    uint8_t set_src[BM_MAX_SETS];           // homebrew source set record index
    uint8_t set_place[BM_MAX_SETS];         // its new place
} bm_plan_t;

int bm_is_homebrew(const uint8_t *mng, int record);
void bm_scan(const uint8_t *mng, bm_scan_t *out);
// The homebrew sets of a file, in set-record order, and their records, in record order: the order the
// SD card copy keeps their pictures in. -1 when not homebrew.
int bm_homebrew_set_position(const uint8_t *mng, int set);
int bm_homebrew_badge_position(const uint8_t *mng, int record);
// how many, the first one's slot in *slot, and *record moved past them. 0 = no more; -1 = a slot out of range.
int bm_homebrew_run(const uint8_t *mng, int *record, int max, uint16_t *slot);
// What the homebrew badges are (ids, names and small pictures are hashed by the caller into `extra`):
// changes when a tool installs other badges, not when this merge moves them.
uint32_t bm_homebrew_signature(const uint8_t *mng, uint32_t extra);
// Shortcut badges (+0x18 of a badge record: the u64 title id of the app it opens, all 0xFF = none) that
// carry another region's id for one of the 3DS's own apps (JPN 0004001000020X00, USA ...21X00, EUR/AUS
// ...22X00, CHN ...26X00, KOR ...27X00, TWN ...28X00) get this console's: otherwise the HOME Menu treats
// them as plain badges. cfg_region is CFGU's region
// (0 JPN ... 6 TWN). Returns the records changed.
int bm_fix_shortcut_regions(uint8_t *mng, int cfg_region);
// Which Badge Arcade badges there are and where their pictures are (not how many of each).
uint32_t bm_official_signature(const uint8_t *mng);
// out = header and layout of `current`, Badge Arcade's sets and badges from `official` (slots and
// places kept), then the homebrew sets of `homebrew` in free places from 99 down and their badges in
// free picture slots from 999 down. Whole sets only; what doesn't fit is counted in plan->dropped.
// Returns the number of homebrew badges placed.
int bm_merge(uint8_t *out, const uint8_t *current, const uint8_t *official, const uint8_t *homebrew, bm_plan_t *plan);
