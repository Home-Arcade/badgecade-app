#pragma once
#include <stdbool.h>
#include "sys.h"

// Puts the SSL and account patches into the modules that are running now, so they work without a restart.
// want_ssl / want_act: that patch is installed on the SD card. True when anything was switched on.
bool livepatch_apply(const SysInfo *info, bool want_ssl, bool want_act, bool want_shop);
bool livepatch_shop_ready(void);  // ...and that one is in the running module
// both patches are in the running modules (livepatch_apply read them back)
bool livepatch_ready(void);
