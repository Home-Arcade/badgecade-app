// Runs the real account repair (nnid.c) in Tangelo: account.dat with FpLocalAccountId=2 and PrincipalId=0 first (back it up).
// Expect "load account 2 now: ... ok", "restart_needed 0" and "again 0", and the same without the load after a restart.
#include <3ds.h>
#include <stdio.h>
#include <stdarg.h>
#include "nnid.h"
#include "log.h"
static FILE *out;
void log_line(const char *f, ...) { va_list a; va_start(a, f); vfprintf(out, f, a); va_end(a); fputc('\n', out); fflush(out); }
void log_result(const char *s, u32 r) { log_line("RESULT %s %08lX", s, r); }
int main(void) {
    gfxInitDefault(); consoleInit(GFX_TOP, NULL);
    out = fopen("sdmc:/acttest.txt", "a"); cfguInit(); log_line("== start");
    char id[32] = "";
    log_line("linked %d", nnid_linked(id, sizeof id));
    bool fixed = nnid_fix_accounts();
    log_line("fix_accounts %d restart_needed %d", fixed, nnid_restart_needed());
    log_line("linked %d", nnid_linked(id, sizeof id));
    log_line("again %d", nnid_fix_accounts());
    log_line("== end"); fclose(out); printf("done\n");
    while (aptMainLoop()) gspWaitForVBlank();
}
