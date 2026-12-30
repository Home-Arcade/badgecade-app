#include "badge_list.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int badge_list_add(badge_list *list, const unsigned char *mng, size_t size) {
    if (!list || !mng || size != BADGE_LIST_MNG_SIZE) return -1;
    int had = 0;
    for (int i = 0; i < 1000; i++) {
        const unsigned char *r = mng + 0x3E8 + i * 0x28;
        uint32_t badge, set;
        uint16_t count;
        memcpy(&badge, r + 4, 4);  // little-endian on the 3DS and the test host
        memcpy(&set, r + 8, 4);
        memcpy(&count, r + 0x12, 2);
        if (!(mng[0x358 + i / 8] >> (i % 8) & 1)) continue;  // record not in use
        if (badge == 0xFFFFFFFF || set == 0xFFFFFFFF || !count || count == 0xFFFF) continue;
        had++;
        int at = 0;
        while (at < list->count && (list->item[at].set != set || list->item[at].badge != badge)) at++;
        if (at == list->count) {
            if (at == BADGE_LIST_MAX) continue;
            list->item[list->count++] = (badge_list_item){set, badge, count};
        } else if (list->item[at].count < count) {
            list->item[at].count = count;
        }
    }
    return had;
}

static int by_ids(const void *a, const void *b) {
    const badge_list_item *x = a, *y = b;
    if (x->set != y->set) return x->set < y->set ? -1 : 1;
    return x->badge < y->badge ? -1 : x->badge > y->badge;
}

char *badge_list_json(badge_list *list) {
    qsort(list->item, (size_t)list->count, sizeof list->item[0], by_ids);
    char *text = malloc((size_t)list->count * 32 + 3);
    if (!text) return NULL;
    char *p = text;
    *p++ = '[';
    for (int i = 0; i < list->count; i++)
        p += sprintf(p, "%s[%lu,%lu,%u]", i ? "," : "", (unsigned long)list->item[i].set,
                     (unsigned long)list->item[i].badge, (unsigned)list->item[i].count);
    strcpy(p, "]");
    return text;
}

uint32_t badge_list_hash(const char *text) {  // FNV-1a
    uint32_t h = 2166136261u;
    for (; *text; text++) h = (h ^ (unsigned char)*text) * 16777619u;
    return h;
}

#ifdef __3DS__
#include <3ds.h>
#include "log.h"
#include "net.h"
#include "setup.h"

#define SENT "sdmc:/3ds/BadgeCade/badge-list.sent"

static size_t read_home(unsigned char *mng) {
    FS_Archive archive;
    u32 path[3] = {MEDIATYPE_SD, 0x000014D1, 0};
    if (R_FAILED(FSUSER_OpenArchive(&archive, ARCHIVE_EXTDATA, (FS_Path){PATH_BINARY, sizeof path, path}))) return 0;
    Handle file = 0;
    u64 size = 0;
    u32 got = 0;
    if (R_SUCCEEDED(FSUSER_OpenFile(&file, archive, fsMakePath(PATH_ASCII, "/BadgeMngFile.dat"), FS_OPEN_READ, 0))) {
        if (R_FAILED(FSFILE_GetSize(file, &size)) || size != BADGE_LIST_MNG_SIZE
            || R_FAILED(FSFILE_Read(file, &got, 0, mng, BADGE_LIST_MNG_SIZE))) got = 0;
        FSFILE_Close(file);
    }
    FSUSER_CloseArchive(archive);
    return got;
}

void badge_list_send(json_t *who) {
    // the copies the app and Anemone3DS made before they changed the badge box: they can have badges
    // that are gone from it now
    static const char *copies[] = {
        "sdmc:/3ds/BadgeCade/BadgeMngFile.before-owner-fix.dat", "sdmc:/3ds/BadgeCade/BadgeMngFile.before-homebrew-merge.dat",
        "sdmc:/3ds/BadgeCade/BadgeMngFile.before-home-reset-fix.dat", "sdmc:/3ds/BadgeCade/BadgeMngFile.before-sets-fix.dat",
        "sdmc:/3ds/BadgeCade/BadgeMngFile.before-shortcut-fix.dat", "sdmc:/3ds/BadgeCade/badges/official.mng",
        "sdmc:/3ds/Anemone3DS/BadgeMngFile.dat"};
    badge_list *list = calloc(1, sizeof *list);
    unsigned char *mng = malloc(BADGE_LIST_MNG_SIZE);
    char *text = NULL;
    if (who && list && mng) {
        int home = badge_list_add(list, mng, read_home(mng)), copied = 0;
        for (size_t i = 0; i < sizeof copies / sizeof *copies; i++) {
            FILE *f = fopen(copies[i], "rb");
            if (!f) continue;
            size_t n = fread(mng, 1, BADGE_LIST_MNG_SIZE, f);
            fclose(f);
            if (badge_list_add(list, mng, n) > 0) copied++;
        }
        const char *user = json_string_value(json_object_get(who, "username"));
        if (list->count && user && (text = badge_list_json(list))) {
            char now[96], before[96] = "";
            snprintf(now, sizeof now, "%.64s %08lX", user, (unsigned long)badge_list_hash(text));
            FILE *f = fopen(SENT, "rb");
            if (f) {
                size_t n = fread(before, 1, sizeof before - 1, f);
                before[n] = 0;
                fclose(f);
            }
            json_t *badges = strcmp(now, before) ? json_loads(text, 0, NULL) : NULL;
            if (badges) {
                json_object_set_new(who, "badges", badges);
                char *body = json_dumps(who, JSON_COMPACT);
                long status = 0;
                char *answer = body ? net_post_json(ACCOUNTS "/api/app/badges", body, &status) : NULL;
                free(answer);
                free(body);
                log_line("badges: %d kinds in the badge box (%d records, %d copies on the SD card) sent (%ld)",
                         list->count, home, copied, status);
                if (status == 200 && (f = fopen(SENT, "wb"))) {
                    fputs(now, f);
                    fclose(f);
                }
            }
        }
    }
    free(text);
    free(mng);
    free(list);
    json_decref(who);
}
#endif
