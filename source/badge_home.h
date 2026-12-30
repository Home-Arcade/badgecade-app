#pragma once
#include <stddef.h>

// HOME Menu's badge index (extdata 000014D1 /BadgeMngFile.dat) is 0xD4A8 bytes.
#define BADGE_HOME_MNG_SIZE 0xD4A8

// 1 when HOME Menu threw the player's badges away: when it can't load the badge
// files (for example a BadgeData.dat cut short), "Decorate with Badges" closes at
// once and HOME Menu rewrites the index with 0 sets and 0 badges but keeps the
// picture counter at 0x18. From then on it says "This feature cannot be used,
// because you don't have any badges yet", and Badge Arcade never rewrites the
// files by itself. A file Badge Arcade writes with no badges has 0 at 0x18.

int badge_home_was_reset(const unsigned char *mng, size_t size);
