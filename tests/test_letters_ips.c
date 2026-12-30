// The letters records share the SpotPass patch file with BadgeCade's own policy list, and come out again cleanly.
// cc -I source tests/test_letters_ips.c source/ips.c -o /tmp/t && /tmp/t
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ips.h"

static const unsigned char HTTP[2] = {0x01, 0xE0}, HOST[23] = "sl.badgecade.com:18100", LETTERS[36] = "http://sl.badgecade.com:18100",
                           OURS[36] = "https://npdl.badgecade.com", OTHER[4] = {1, 2, 3, 4};
static const IpsRecord letters[] = {{0xF088, HTTP, 2}, {0x47E59, HOST, 23}, {0x74F0, LETTERS, 36}};
static const IpsRecord policy = {0x74F0, OURS, 36}, other = {0x2000, OTHER, 4};

int main(void) {
    unsigned char *a, *b, *c, *d;
    size_t an, bn, cn, dn;
    // BadgeCade's policy list there: it stays, letters join it, and removing letters leaves the file as it was
    IpsRecord both[] = {policy, other};
    assert(ips_add(NULL, 0, both, 2, &a, &an));
    assert(ips_add(a, an, letters, 2, &b, &bn));
    assert(ips_contains(b, bn, &policy, 1) && ips_contains(b, bn, letters, 2) && ips_contains(b, bn, &other, 1));
    assert(ips_remove(b, bn, letters, 3, &c, &cn));
    assert(ips_contains(c, cn, &policy, 1) && ips_contains(c, cn, &other, 1) && !ips_contains(c, cn, letters, 1));
    // no patch file yet: all three, and nothing left afterwards
    assert(ips_add(NULL, 0, letters, 3, &d, &dn) && ips_contains(d, dn, letters, 3));
    // the proxyless fix then puts its own policy list in place of ours; letters still go to the relay
    assert(ips_add(d, dn, &policy, 1, &a, &an) && ips_contains(a, an, &policy, 1) && ips_contains(a, an, letters, 2));
    assert(ips_remove(d, dn, letters, 3, &b, &bn) && bn == 0);
    puts("letters ips: ok");
}
