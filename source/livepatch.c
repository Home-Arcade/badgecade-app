// System patches without a restart.
// Luma puts /luma/sysmodules/*.ips into a system module only when it loads, at start-up. A player who went into Badge
// Arcade right after the patches went on had none of them running: 21 of 64 022-5540 and 8 of 18 022-2882 on 3.x.
// So the same bytes also go into the running modules, the way Luma's own Rosalina patches running modules
// (process_patches.c): open the process, map its code here (Luma's svcMapProcessMemoryEx), write, unmap.
// Hands off unless every byte is the original one. Luma 13 only (98% of players).
#include <3ds.h>
#include <stdio.h>
#include <sys/stat.h>
#include <3ds/allocator/mappable.h>
#include "log.h"
#include "livepatch.h"
#include "livepatch_data.h"

// Left behind only when the 3DS crashed or was switched off in the middle: then this console never tries again
#define TRYING_FILE "sdmc:/3ds/BadgeCade/live-patch-trying"
#define CODE_START 0x00100000u
#define PAGES(x) (((u32)(x) + 0xFFF) & ~0xFFFu)

// Luma's own system calls (libctru doesn't have them); the same numbers and arguments in every Luma 13. Arguments go in
// r0 to r4 and the result comes back in r0; like any call, one may change r1 to r3 and r12.
static Result __attribute__((noipa)) luma_map(Handle to, u32 to_address, Handle from, u32 from_address, u32 size) {
    register u32 r0 __asm__("r0") = to;
    register u32 r1 __asm__("r1") = to_address;
    register u32 r2 __asm__("r2") = from;
    register u32 r3 __asm__("r3") = from_address;
    register u32 r4 __asm__("r4") = size;
    __asm__ volatile("svc 0xA0" : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3) : "r"(r4) : "r12", "cc", "memory");
    return (Result)r0;
}
static Result __attribute__((noipa)) luma_unmap(Handle process, u32 address, u32 size) {
    register u32 r0 __asm__("r0") = process;
    register u32 r1 __asm__("r1") = address;
    register u32 r2 __asm__("r2") = size;
    __asm__ volatile("svc 0xA1" : "+r"(r0), "+r"(r1), "+r"(r2) : : "r3", "r12", "cc", "memory");
    return (Result)r0;
}
static Result __attribute__((noipa)) luma_control(Handle process, u32 op, u32 a, u32 b) {
    register u32 r0 __asm__("r0") = process;
    register u32 r1 __asm__("r1") = op;
    register u32 r2 __asm__("r2") = a;
    register u32 r3 __asm__("r3") = b;
    __asm__ volatile("svc 0xB3" : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3) : : "r12", "cc", "memory");
    return (Result)r0;
}
static void __attribute__((noipa)) luma_flush_data(void) {
    __asm__ volatile("svc 0x92" : : : "r0", "r1", "r2", "r3", "r12", "cc", "memory");
}
static void __attribute__((noipa)) luma_drop_instructions(void) {
    __asm__ volatile("svc 0x94" : : : "r0", "r1", "r2", "r3", "r12", "cc", "memory");
}
#define PROCESS_THREADS 5  // PROCESSOP_SCHEDULE_THREADS: 1 = pause the process's threads, 0 = go on

static bool ssl_on, act_on, shop_on;

static Handle open_module(u64 title) {
    u32 ids[0x40];
    s32 count = 0;
    if (R_FAILED(svcGetProcessList(&count, ids, 0x40))) return 0;
    for (s32 i = 0; i < count && i < 0x40; i++) {
        Handle process = 0;
        s64 its_title = 0;
        if (R_FAILED(svcOpenProcess(&process, ids[i]))) continue;
        if (R_SUCCEEDED(svcGetProcessInfo(&its_title, process, 0x10001)) && (u64)its_title == title) return process;
        svcCloseHandle(process);
    }
    return 0;
}

static enum live_state patch_module(const char *name, u64 title, const struct live_record *records, size_t count, bool *wrote) {
    Handle process = open_module(title);
    if (!process) { log_line("live: %s isn't running", name); return LIVE_UNKNOWN; }
    s64 start = 0, text = 0;
    size_t stop = 0;
    enum live_state state = LIVE_UNKNOWN;
    if (R_FAILED(svcGetProcessInfo(&text, process, 0x10002)) || R_FAILED(svcGetProcessInfo(&start, process, 0x10005)) ||
        (u32)start != CODE_START || text <= 0 || text > 0x400000) {
        log_line("live: %s: no code to read", name);
        goto out;
    }
    u32 size = PAGES(text);
    // NIM's web addresses are in its read-only data, right behind the code
    u32 needed = 0;
    for (size_t i = 0; i < count; i++)
        if (records[i].at + records[i].size > needed) needed = records[i].at + records[i].size;
    s64 rodata = 0;
    if (needed > size && R_SUCCEEDED(svcGetProcessInfo(&rodata, process, 0x10003)) && rodata > 0 && rodata <= 0x400000)
        size += PAGES(rodata);
    u8 *code = mappableAlloc(size);
    if (!code) { log_line("live: %s: no room", name); goto out; }
    Result res = luma_map(CUR_PROCESS_HANDLE, (u32)code, process, CODE_START, size);
    if (R_FAILED(res)) { log_result("live: map", (u32)res); goto out; }
    state = live_check(code, size, records, count, &stop);
    if (state == LIVE_OFF) {
        res = luma_control(process, PROCESS_THREADS, 1, 0);
        if (R_SUCCEEDED(res)) {
            state = live_check(code, size, records, count, &stop);  // again, now that nothing in it moves
            if (state == LIVE_OFF) {
                live_write(code, records, count);
                luma_flush_data();
                luma_drop_instructions();
                state = live_check(code, size, records, count, &stop);
                *wrote = true;
            }
            luma_control(process, PROCESS_THREADS, 0, 0);
        } else {
            log_result("live: pause", (u32)res);
        }
        log_line("live: %s patch %s", name, state == LIVE_ON ? "switched on without a restart" : "not switched on");
    } else {
        log_line("live: %s patch %s", name, state == LIVE_ON ? "already runs" : "left alone (not the module I know)");
        // what is there instead, so a report says whose patch it is
        if (state == LIVE_UNKNOWN && records[stop].size <= size && records[stop].at <= size - records[stop].size) {
            char hex[2 * 16 + 1] = "";
            for (u32 i = 0; i < 16 && i < records[stop].size; i++)
                snprintf(hex + 2 * i, 3, "%02X", code[records[stop].at + i]);
            log_line("live: %s at 0x%05lX: %s", name, (unsigned long)records[stop].at, hex);
        }
    }
    luma_unmap(CUR_PROCESS_HANDLE, (u32)code, size);
out:
    svcCloseHandle(process);
    return state;
}

bool livepatch_apply(const SysInfo *info, bool want_ssl, bool want_act, bool want_shop) {
    if (info->luma_major < 13 || (!want_ssl && !want_act && !want_shop)) return false;
    struct stat st;
    if (stat(TRYING_FILE, &st) == 0) {
        log_line("live: an earlier try didn't finish on this 3DS, so not again");
        return false;
    }
    FILE *f = fopen(TRYING_FILE, "wb");
    if (!f) return false;
    fputs("1", f);
    if (fclose(f) != 0) return false;
    bool wrote = false;
    if (want_ssl)
        ssl_on = patch_module("SSL", 0x0004013000002F02ULL, ssl_records, sizeof ssl_records / sizeof *ssl_records,
                              &wrote) == LIVE_ON;
    if (want_act)
        act_on = patch_module("account", 0x0004013000003802ULL, act_records, sizeof act_records / sizeof *act_records,
                              &wrote) == LIVE_ON;
    if (want_shop)
        shop_on = patch_module("shop", 0x0004013000002C02ULL, nim_records, sizeof nim_records / sizeof *nim_records,
                               &wrote) == LIVE_ON;
    remove(TRYING_FILE);
    return wrote;
}

bool livepatch_ready(void) { return ssl_on && act_on; }
bool livepatch_shop_ready(void) { return shop_on; }
