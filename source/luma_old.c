#include "luma_old.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ips.h"
#include "log.h"

#define ACCOUNT "0004013000003802"
#define MAX_PATCH (1L << 20)
// the system modules BadgeCade's fixes patch: SSL, account, NIM (shop), BOSS (SpotPass)
static const char *const MODULES[] = {"0004013000002F02", ACCOUNT, "0004013000002C02", "0004013000003402"};
#define MODULE_COUNT (sizeof MODULES / sizeof *MODULES)

static unsigned char *read_whole(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long length = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *data = length > 0 && length <= MAX_PATCH ? malloc((size_t)length) : NULL;
    if (data && fread(data, 1, (size_t)length, f) != (size_t)length) {
        free(data);
        data = NULL;
    }
    fclose(f);
    *size = data ? (size_t)length : 0;
    return data;
}

static bool there(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static json_int_t checksum(const unsigned char *data, size_t size) {
    unsigned hash = 2166136261u;
    for (size_t i = 0; i < size; i++) hash = (hash ^ data[i]) * 16777619u;
    return (json_int_t)hash;
}

// Whole and read back before it gets its real name: Luma stops the 3DS from starting on a cut-short patch file
static bool write_whole(const char *path, const unsigned char *data, size_t size) {
    char part[96];
    snprintf(part, sizeof part, "%s.part", path);
    FILE *f = fopen(part, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, size, f) == size;
    if (fclose(f) != 0) ok = false;
    size_t back_size = 0;
    unsigned char *back = ok ? read_whole(part, &back_size) : NULL;
    ok = back && back_size == size && !memcmp(back, data, size);
    free(back);
    if (ok) {
        remove(path);
        ok = rename(part, path) == 0;
    }
    if (!ok) remove(part);
    return ok;
}

struct place { char key[64], dir[64], copy[72], kept[96]; };

static void place_of(const char *module, struct place *p) {
    snprintf(p->key, sizeof p->key, "/luma/titles/%s/code.ips", module);
    snprintf(p->dir, sizeof p->dir, "sdmc:/luma/titles/%s", module);
    snprintf(p->copy, sizeof p->copy, "sdmc:%s", p->key);
    snprintf(p->kept, sizeof p->kept, "%s.badgecade-original", p->copy);
}

static json_t *copies(json_t *state) {
    json_t *mine = json_object_get(state, LUMA_OLD_STATE);
    if (!json_is_object(mine)) {
        mine = json_object();
        json_object_set_new(state, LUMA_OLD_STATE, mine);
    }
    return mine;
}

static void take_off(json_t *mine, const struct place *p, LumaOldResult *res) {
    json_t *noted = json_object_get(mine, p->key);
    if (!noted) return;
    size_t size = 0;
    unsigned char *now = read_whole(p->copy, &size);
    if (now && checksum(now, size) == json_integer_value(noted)) {  // (changed since: someone else's now, it stays)
        if (remove(p->copy) != 0) {
            free(now);
            res->failed++;
            return;
        }
        res->removed++;
    }
    free(now);
    if (!there(p->copy) && there(p->kept)) rename(p->kept, p->copy);
    json_object_del(mine, p->key);
}

static void put_on(json_t *mine, const char *module, const struct place *p, const unsigned char *patch, size_t size,
                   LumaOldResult *res) {
    size_t old_size = 0;
    unsigned char *old = read_whole(p->copy, &old_size);
    json_t *noted = json_object_get(mine, p->key);
    json_int_t sum = checksum(patch, size);
    if (old && old_size == size && !memcmp(old, patch, size)) {  // (without a note it was there before: not ours to take off)
        free(old);
        return;
    }
    bool theirs = old && !(noted && checksum(old, old_size) == json_integer_value(noted));
    free(old);
    mkdir("sdmc:/luma/titles", 0777);
    mkdir(p->dir, 0777);
    if (theirs && !there(p->kept) && rename(p->copy, p->kept) != 0) {
        res->failed++;
        return;
    }
    if (!write_whole(p->copy, patch, size)) {
        if (!there(p->copy) && there(p->kept)) rename(p->kept, p->copy);
        res->failed++;
        return;
    }
    json_object_set_new(mine, p->key, json_integer(sum));
    res->copied++;
    if (!strcmp(module, ACCOUNT) && (!noted || theirs)) res->account_new = true;
}

LumaOldResult luma_old_sync(json_t *state, int luma_major) {
    LumaOldResult res = {0};
    if (luma_major < 10) return res;
    if (luma_major >= 13) return json_object_size(json_object_get(state, LUMA_OLD_STATE)) ? luma_old_remove(state) : res;
    json_t *mine = copies(state);
    for (size_t i = 0; i < MODULE_COUNT; i++) {
        struct place p;
        place_of(MODULES[i], &p);
        char from[64];
        snprintf(from, sizeof from, "sdmc:/luma/sysmodules/%s.ips", MODULES[i]);
        size_t size = 0;
        unsigned char *patch = read_whole(from, &size);
        if (patch && ips_usable(patch, size)) put_on(mine, MODULES[i], &p, patch, size, &res);
        else if (!there(from)) take_off(mine, &p, &res);
        free(patch);
    }
    if (res.copied || res.removed || res.failed)
        log_line("luma old: Luma %d reads system patches from /luma/titles; %d put there, %d taken off, %d failed",
                 luma_major, res.copied, res.removed, res.failed);
    return res;
}

LumaOldResult luma_old_remove(json_t *state) {
    LumaOldResult res = {0};
    json_t *mine = copies(state);
    for (size_t i = 0; i < MODULE_COUNT; i++) {
        struct place p;
        place_of(MODULES[i], &p);
        take_off(mine, &p, &res);
    }
    if (res.removed || res.failed)
        log_line("luma old: copies in /luma/titles not needed any more; %d taken off, %d failed", res.removed, res.failed);
    if (!json_object_size(mine)) json_object_del(state, LUMA_OLD_STATE);
    return res;
}
