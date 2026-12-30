#pragma once
#include <stddef.h>
#include <stdint.h>

// The badges in this 3DS's HOME Menu badge box, for getting back what the BadgeCade save doesn't have:
// badges from before Nintendo closed Badge Arcade are only here, and Badge Arcade writes the whole box
// again from the save when badges are placed. The list goes to the server with this 3DS's app login; it
// also has what the copies on the SD card (made before other fixes) still know.
//
// BadgeMngFile.dat: see badge_merge.h. A big badge has a record per piece with the same ids, so the
// quantity is the highest one, not the sum. Homebrew badges (quantity 0xFFFF) are left out.
#define BADGE_LIST_MNG_SIZE 0xD4A8
#define BADGE_LIST_MAX 4000

typedef struct { uint32_t set, badge; uint16_t count; } badge_list_item;
typedef struct { int count; badge_list_item item[BADGE_LIST_MAX]; } badge_list;

// Adds a BadgeMngFile's badges to the list (each once, with the highest quantity); how many it had, -1: not one.
int badge_list_add(badge_list *list, const unsigned char *mng, size_t size);
// The list as JSON [[set,badge,count],...], sorted, so the same badges always read the same (malloc'd).
char *badge_list_json(badge_list *list);
uint32_t badge_list_hash(const char *text);

#ifdef __3DS__
#include <jansson.h>
// who: {username, app_token, device_id, device_cert, app_version}, made on the main thread; freed here.
// Any thread, after the start-up badge fixes. Sends only when the list changed since the last time.
void badge_list_send(json_t *who);
#endif
