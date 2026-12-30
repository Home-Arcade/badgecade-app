#include "badge_home.h"
#include <stdint.h>
#include <string.h>

static uint32_t u32_at(const unsigned char *p, size_t at) {
    uint32_t v;
    memcpy(&v, p + at, 4);  // little-endian on the 3DS and the test host
    return v;
}

int badge_home_was_reset(const unsigned char *mng, size_t size) {
    if (!mng || size != BADGE_HOME_MNG_SIZE) return 0;
    uint32_t sets = u32_at(mng, 0x04), badges = u32_at(mng, 0x08), pictures = u32_at(mng, 0x18);
    return sets == 0 && badges == 0 && pictures != 0;
}
