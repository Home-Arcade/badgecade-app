#include "spotpass_tidy.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define USA 0x0004000000153500ULL

static void header(uint8_t *h, uint64_t program, uint32_t datatype, uint32_t size, uint32_t id) {
    memset(h, 0, SPOTPASS_HEADER);
    h[0] = 0x18;
    for (int i = 0; i < 8; i++) h[0x18 + i] = (uint8_t)(program >> (56 - 8 * i));
    uint32_t v[4] = {datatype, size, id, 1};
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < 4; i++) h[0x24 + 4 * k + i] = (uint8_t)(v[k] >> (24 - 8 * i));
}

int main(void) {
    uint8_t h[SPOTPASS_HEADER];
    spotpass_file f;

    // the emulator's real allbadge copy: 0x028C0D39 bytes of data, ns_data_id 0x33C
    header(h, USA, 0x00010008, 0x028C0D39, 0x33C);
    assert(spotpass_parse(h, sizeof h, 0x028C0D39 + 0x34, USA, &f));
    assert(f.datatype == 0x00010008 && f.ns_data_id == 0x33C && !f.remove);
    // not one of ours: wrong game, wrong size, short read, empty
    assert(!spotpass_parse(h, sizeof h, 0x028C0D39 + 0x34, 0x0004000000153600ULL, &f));
    assert(!spotpass_parse(h, sizeof h, 0x028C0D39, USA, &f));
    assert(!spotpass_parse(h, SPOTPASS_HEADER - 1, 0x028C0D39 + 0x34, USA, &f));
    header(h, USA, 0x00010004, 0, 7);
    assert(!spotpass_parse(h, sizeof h, 0x34, USA, &f));
    // a play report (preport00.up) is text
    memcpy(h, "Sys_Country,0\nSys_Region,0\nSys_NNID_Age,26\nSys_NNID_AgeZone,6\nSy", SPOTPASS_HEADER);
    assert(!spotpass_parse(h, sizeof h, 14590, USA, &f));

    // a full boss/: 6 weeks, 4 playinfos, 1 allbadge (order as the directory lists them)
    spotpass_file files[] = {
        {0x10004, 102003, 1, false}, {0x10004, 102001, 1, false}, {0x10002, 50010, 1, false},
        {0x10008, 828, 1, false},    {0x10004, 102006, 1, false}, {0x10002, 50012, 1, false},
        {0x10004, 102002, 1, false}, {0x10002, 50011, 1, false},  {0x10004, 102005, 1, false},
        {0x10002, 50013, 1, false},  {0x10004, 102004, 1, false},
    };
    int n = (int)(sizeof files / sizeof files[0]);
    assert(spotpass_mark_old(files, n, SPOTPASS_KEEP) == 6);
    for (int i = 0; i < n; i++) {
        bool keep = files[i].ns_data_id == 102006 || files[i].ns_data_id == 102005 || files[i].ns_data_id == 50013 ||
                    files[i].ns_data_id == 50012 || files[i].ns_data_id == 828;
        assert(files[i].remove == !keep);
    }
    // the same id twice: one goes once there are `keep` copies
    spotpass_file twins[] = {{1, 9, 1, false}, {1, 9, 1, false}, {1, 9, 1, false}};
    assert(spotpass_mark_old(twins, 3, 2) == 1 && twins[2].remove && !twins[0].remove && !twins[1].remove);
    // nothing old: nothing marked
    spotpass_file few[] = {{1, 5, 1, false}, {2, 3, 1, false}, {1, 6, 1, false}};
    assert(spotpass_mark_old(few, 3, 2) == 0);
    assert(spotpass_mark_old(NULL, 0, 2) == 0);
    puts("spotpass_tidy: ok");
    return 0;
}
