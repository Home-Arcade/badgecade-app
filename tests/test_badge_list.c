// The badge box list: big badges once, homebrew and unused records left out, copies merged.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../source/badge_list.h"

static unsigned char m[BADGE_LIST_MNG_SIZE];

static void put(int i, uint32_t badge, uint32_t set, uint16_t count, int used) {
    unsigned char *r = m + 0x3E8 + i * 0x28;
    memcpy(r + 4, &badge, 4);
    memcpy(r + 8, &set, 4);
    memcpy(r + 0x12, &count, 2);
    if (used) m[0x358 + i / 8] |= (unsigned char)(1 << (i % 8));
}

int main(int argc, char **argv) {
    static badge_list list;
    put(0, 40600, 5100, 2, 1);
    put(1, 10100, 25, 1, 1);
    put(2, 10100, 25, 1, 1);       // another piece of the same big badge
    put(3, 7, 1, 0xFFFF, 1);       // homebrew
    put(4, 8, 25, 3, 0);           // not in use
    put(999, 9, 25, 3, 1);
    assert(badge_list_add(&list, m, sizeof m) == 4);
    assert(badge_list_add(&list, m, sizeof m - 1) == -1);
    assert(badge_list_add(&list, NULL, sizeof m) == -1);
    put(0, 40600, 5100, 5, 1);     // a copy with more of one badge
    assert(badge_list_add(&list, m, sizeof m) == 4);
    char *text = badge_list_json(&list);
    assert(!strcmp(text, "[[25,9,3],[25,10100,1],[5100,40600,5]]"));
    assert(badge_list_hash(text) != badge_list_hash("[]"));
    free(text);
    for (int a = 1; a < argc; a++) {  // real files: print what they give
        FILE *f = fopen(argv[a], "rb");
        assert(f);
        size_t n = fread(m, 1, sizeof m, f);
        fclose(f);
        memset(&list, 0, sizeof list);
        int had = badge_list_add(&list, m, n);
        text = badge_list_json(&list);
        printf("%d records, %d kinds, %zu bytes\n", had, list.count, strlen(text));
        free(text);
    }
    puts("badge_list: PASS");
    return 0;
}
