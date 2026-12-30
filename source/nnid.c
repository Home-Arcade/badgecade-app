#include "nnid.h"
#include "log.h"
#include "sys.h"
#include "badge_home.h"
#include "badge_merge.h"
#include "ui.h"
#include <sys/stat.h>
#include <stdlib.h>
#include <strings.h>
#include <3ds.h>
#include <ctype.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <jansson.h>

static char error_text[200];

const char *nnid_error(void) { return error_text; }

bool nnid_region_without(const char *region) {
    return region && (!strcmp(region, "KOR") || !strcmp(region, "CHN") || !strcmp(region, "TWN"));
}

// libctru's actInit only opens the service; the account module also wants Initialize (who's
// calling, a shared memory block), or the password calls answer "invalid state" (E0A14CCE)
static Handle act_memory;
static void *act_buffer;
static bool act_ready;

// One account-service session for the whole run. It used to be opened and closed for every call,
// but the account module keeps the memory block it was given: the next svcCreateMemoryBlock on the
// same buffer failed, so act_open failed and nnid_linked said "no Network ID" on a 3DS that has one
//
static Result act_open(void) {
    if (act_ready) return 0;
    Result r = actInit(false);
    if (R_FAILED(r)) { log_line("nnid: act open %08lX", r); return r; }
    if (!act_buffer) act_buffer = memalign(0x1000, 0x1000);
    if (!act_buffer) { actExit(); return MAKERESULT(RL_PERMANENT, RS_OUTOFRESOURCE, RM_APPLICATION, RD_OUT_OF_MEMORY); }
    if (!act_memory && R_FAILED(r = svcCreateMemoryBlock(&act_memory, (u32)act_buffer, 0x1000, 0,
                                                         MEMPERM_READ | MEMPERM_WRITE))) {  // as libctru's soc/http do
        log_line("nnid: act memory %08lX", r);
        act_memory = 0;  // the calls that worked before don't need it: carry on without
    }
    if (act_memory) {
        r = ACT_Initialize(0xB0502C8, 0x1000, act_memory);
        log_line("nnid: act initialize %08lX", r);
    }
    act_ready = true;
    return 0;
}

// the session stays open until the app quits (see act_open)
static void act_close(void) {}

static void fail(const char *what, Result r) {
    u32 code = r ? (u32)ACT_ResultToErrorCode(r) : 0;
    log_result("ACT", (u32)r);
    if (code) log_line("ACT_DISPLAY_CODE mapped=%07lu", (unsigned long)code);
    if (!r) snprintf(error_text, sizeof error_text, "%s", what);
    else if (code) snprintf(error_text, sizeof error_text, "%s (error %03lu-%04lu)", what, code / 10000, code % 10000);
    else snprintf(error_text, sizeof error_text, "%s (%08lX)", what, r);
    log_line("nnid: %s %08lX", what, r);
}

static bool current_slot(u8 *slot) {
    Result r = ACT_GetCommonInfo(slot, sizeof *slot, INFO_TYPE_COMMON_CURRENT_ACCOUNT_SLOT);
    if (R_FAILED(r)) { fail("can't read the console's account", r); return false; }
    return true;
}

bool nnid_unlink(void) {
    error_text[0] = 0;
    Result r = act_open();
    if (R_FAILED(r)) { fail("can't open the account service", r); return false; }
    u8 slot;
    bool ok = false;
    if (current_slot(&slot)) {
        r = ACTA_UnbindServerAccount(slot, true);
        log_line("nnid: unlink account %u: %08lX", slot, r);
        if (R_FAILED(r)) fail("can't take the Network ID off", r);
        else ok = true;
    }
    act_close();
    return ok;
}

bool nnid_linked(char *account_id, size_t size) {
    if (size) account_id[0] = 0;
    if (R_FAILED(act_open())) { log_line("nnid: linked? can't open the account service"); return false; }
    u8 slot = 0;
    u32 pid = 0;
    AccountId id = "";
    // a principal ID means a Network ID is linked, as nnid_create checks. Requiring the ID's name too made
    // 1.5.11 try to make one on consoles that already had one ("this 3DS already has a Network ID")
    bool linked = current_slot(&slot)
        && R_SUCCEEDED(ACT_GetAccountInfo(&pid, sizeof pid, slot, INFO_TYPE_PRINCIPAL_ID)) && pid;
    if (linked && size && R_SUCCEEDED(ACT_GetAccountInfo(id, sizeof id, slot, INFO_TYPE_ACCOUNT_ID)))
        snprintf(account_id, size, "%s", id);
    act_close();
    log_line("nnid: linked %d (account %u)", (int)linked, (unsigned)slot);
    return linked;
}

static bool no_connection;
bool nnid_no_connection(void) { return no_connection; }

// wait for an account request that answers through an event, then its own result
static bool wait_for(Handle event, Result sent, const char *what) {
    if (R_FAILED(sent)) { fail(what, sent); return false; }
    if (R_FAILED(svcWaitSynchronization(event, 60 * 1000000000LL))) {
        ACT_Cancel();
        snprintf(error_text, sizeof error_text, "%s: no answer in a minute (is the proxy on?)", what);
        return false;
    }
    Result r = ACT_GetLastResponseResult();
    if (R_FAILED(r)) {
        // 540: the account module refused the server's certificate (022-5540), so the SSL patch isn't running on this
        // start. The request never leaves the 3DS (14 consoles, 2026-12: five names tried, then "I couldn't make it").
        no_connection = R_MODULE(r) == 83 && R_DESCRIPTION(r) == 540;
        fail(what, r);
        return false;
    }
    return true;
}

// Network ID names: 6-16 of letters, numbers, - _ .
static void make_id(const char *login, int attempt, char *out, size_t size) {
    char base[17] = "";
    size_t n = 0;
    for (const char *c = login; *c && n < 12; c++)
        if (isalnum((unsigned char)*c) || *c == '-' || *c == '_' || *c == '.') base[n++] = *c;
    base[n] = 0;
    if (n < 3) snprintf(base, sizeof base, "player");
    // not the login itself: BadgeCade's account server keeps that name for the login
    if (attempt) snprintf(out, size, "%s-3ds%d", base, attempt);
    else snprintf(out, size, "%s-3ds", base);
}

static void make_password(char *out, size_t size) {
    // 10 characters, letters and numbers both (Network ID rules), easy to type
    static const char letters[] = "abcdefghjkmnpqrstuvwxyz", digits[] = "23456789";
    u64 seed = svcGetSystemTick() ^ osGetTime();
    size_t len = size - 1 < 10 ? size - 1 : 10;
    for (size_t i = 0; i < len; i++) {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        u32 v = (u32)(seed >> 33);
        out[i] = (i % 3 == 2) ? digits[v % (sizeof digits - 1)] : letters[v % (sizeof letters - 1)];
    }
    out[len] = 0;
}

// milliseconds to y-m-d (the account module's dates)
static s64 ms_since_2000(int y, int m, int d) {
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    s64 days = (s64)era * 146097 + doe - 719468;  // days since 1970-01-01
    return (days - 10957) * 86400000LL;
}

// Save the password so Badge Arcade signs in without asking (a Korean 3DS's Mint applet can't
// ask for it: 003-4199). Found in the emulator: the password cache only takes the
// "current account" number (ACT_DEFAULT_ACCOUNT; the slot number gives E0A14CCE), and keeps the
// password of the last sign-in, so sign in with it first. Checked by signing in with no
// password (= the saved one).
static bool remember_password(u8 slot, AccountPassword *password, Handle event) {
    if (!wait_for(event, ACTA_AcquireAccountTokenEx(slot, password, false, event), "signing in with the password"))
        return false;
    Result r = ACTA_EnableAccountPasswordCache(ACT_DEFAULT_ACCOUNT, true);
    log_line("nnid: password cache %08lX", r);
    if (R_FAILED(r)) { fail("can't save the password", r); return false; }
    ACT_Save();
    AccountPassword none;
    memset(none, 0, sizeof none);
    bool ok = wait_for(event, ACTA_AcquireAccountTokenEx(slot, &none, true, event), "signing in with the saved password");
    log_line("nnid: sign-in with the saved password: %s", ok ? "ok" : error_text);
    return ok;
}

bool nnid_password_saved(void) {
    if (R_FAILED(act_open())) return false;
    u8 slot;
    bool saved = false;
    if (current_slot(&slot)) ACT_GetAccountInfo(&saved, sizeof saved, slot, INFO_TYPE_IS_PASSWORD_CACHE_ENABLED);
    act_close();
    return saved;
}

bool nnid_save_password(const char *password) {
    error_text[0] = 0;
    Result r = act_open();
    if (R_FAILED(r)) { fail("can't open the account service", r); return false; }
    bool ok = false;
    Handle event = 0;
    u8 slot;
    AccountPassword secret;
    memset(secret, 0, sizeof secret);
    snprintf(secret, sizeof secret, "%s", password);
    if (current_slot(&slot) && R_SUCCEEDED(r = svcCreateEvent(&event, RESET_ONESHOT))) ok = remember_password(slot, &secret, event);
    memset(secret, 0, sizeof secret);
    if (event) svcCloseHandle(event);
    act_close();
    return ok;
}

// a time zone for the new ID (the 3DS keeps none; System Settings asks): the country's main one
static void zone_for(const char *country, const char *region, const char **name, s32 *offset) {
    static const struct { const char *country, *zone; s32 hours; } zones[] = {
        {"KR", "Asia/Seoul", 9}, {"CN", "Asia/Shanghai", 8}, {"TW", "Asia/Taipei", 8}, {"HK", "Asia/Hong_Kong", 8},
        {"JP", "Asia/Tokyo", 9}, {"US", "America/New_York", -5}, {"CA", "America/Toronto", -5},
        {"MX", "America/Mexico_City", -6}, {"BR", "America/Sao_Paulo", -3}, {"AR", "America/Argentina/Buenos_Aires", -3},
        {"CL", "America/Santiago", -4}, {"CO", "America/Bogota", -5}, {"PE", "America/Lima", -5},
        {"GB", "Europe/London", 0}, {"IE", "Europe/Dublin", 0}, {"PT", "Europe/Lisbon", 0}, {"FR", "Europe/Paris", 1},
        {"DE", "Europe/Berlin", 1}, {"IT", "Europe/Rome", 1}, {"ES", "Europe/Madrid", 1}, {"NL", "Europe/Amsterdam", 1},
        {"BE", "Europe/Brussels", 1}, {"CH", "Europe/Zurich", 1}, {"AT", "Europe/Vienna", 1}, {"SE", "Europe/Stockholm", 1},
        {"NO", "Europe/Oslo", 1}, {"DK", "Europe/Copenhagen", 1}, {"PL", "Europe/Warsaw", 1}, {"FI", "Europe/Helsinki", 2},
        {"GR", "Europe/Athens", 2}, {"RU", "Europe/Moscow", 3}, {"ZA", "Africa/Johannesburg", 2},
        {"AU", "Australia/Sydney", 10}, {"NZ", "Pacific/Auckland", 12},
    };
    for (size_t i = 0; i < sizeof zones / sizeof zones[0]; i++)
        if (!strcmp(country, zones[i].country)) { *name = zones[i].zone; *offset = zones[i].hours * 3600; return; }
    // not on the list: the console's region
    *name = !strcmp(region, "JPN") ? "Asia/Tokyo" : !strcmp(region, "EUR") ? "Europe/Brussels" : !strcmp(region, "AUS") ? "Australia/Sydney"
          : !strcmp(region, "KOR") ? "Asia/Seoul" : !strcmp(region, "CHN") ? "Asia/Shanghai" : !strcmp(region, "TWN") ? "Asia/Taipei"
          : "America/New_York";
    *offset = (!strcmp(region, "JPN") || !strcmp(region, "KOR") ? 9 : !strcmp(region, "EUR") ? 1 : !strcmp(region, "AUS") ? 10
             : !strcmp(region, "CHN") || !strcmp(region, "TWN") ? 8 : -5) * 3600;
}

// The account module only makes a Network ID on an account that belongs to the Friends account
// in use (FpLocalAccountId, as Nimbus switches them together); otherwise it answers C8A14DB0
// before asking the server. Picks the right account, or a new one, as Nimbus does; it
// takes over at the next restart. True if the accounts were mixed up.
static bool restart_needed;
static u8 friends_wanted;  // Friends account to move to at the end of start-up (0 = none)

bool nnid_pretendo_mode(void) {
    u8 friends = 1;
    if (R_FAILED(frdInit(true))) return false;
    Result r = FRD_GetMyLocalAccountId(&friends);
    frdExit();
    log_line("nnid: Friends account %u%s", friends, R_SUCCEEDED(r) ? "" : " (unread)");
    return R_SUCCEEDED(r) && friends == 2;  // Nimbus: account 1 = Nintendo, 2 = Pretendo
}

// The right account takes over at once, not only as the default from the next start: until then every sign-in was still
// 022-5432 (31 players in 4 days, 2026-12; 28 of them had this mix-up, and 23 consoles were "repaired" again and again).
static bool load_account_now(u8 slot, u8 friends) {
    AccountPassword none;  // (libctru reads it even when it isn't used)
    memset(&none, 0, sizeof none);
    Result out = ACTA_UnloadConsoleAccount(), in = ACTA_LoadConsoleAccount(slot, false, &none, false, false);
    u8 now = 0, owner = 0;
    bool ok = R_SUCCEEDED(in) && current_slot(&now) && now == slot
              && R_SUCCEEDED(ACT_GetAccountInfo(&owner, sizeof owner, slot, INFO_TYPE_FP_LOCAL_ACCOUNT_ID)) && owner == friends;
    log_line("nnid: load account %u now: %08lX %08lX, on account %u: %s", slot, out, in, now, ok ? "ok" : "from the next start");
    return ok;
}

// true: still mixed up on this start. When the right account could be loaded, *slot is that one and it's false.
static bool accounts_mixed_up(u8 *current) {
    u8 slot = *current;
    u8 friends = 0, mine = 0, count = 0;
    if (R_FAILED(frdInit(true))) return false;
    Result r = FRD_GetMyLocalAccountId(&friends);
    frdExit();
    if (R_FAILED(r) || !friends || R_FAILED(ACT_GetAccountInfo(&mine, sizeof mine, slot, INFO_TYPE_FP_LOCAL_ACCOUNT_ID)) || mine == friends)
        return false;
    log_line("nnid: account %u is on Friends account %u, the console on %u", slot, mine, friends);
    u8 own = mine;  // the Friends account this account belongs to
    if (R_FAILED(ACT_GetCommonInfo(&count, sizeof count, INFO_TYPE_COMMON_NUM_ACCOUNTS))) count = 0;
    u8 target = 0;
    for (u8 i = 1; i <= count && !target; i++)
        if (R_SUCCEEDED(ACT_GetAccountInfo(&mine, sizeof mine, i, INFO_TYPE_FP_LOCAL_ACCOUNT_ID)) && mine == friends) target = i;
    // 022-5432 came back every start: the Network ID is on this account, the Friends
    // account's own one has none, so making that one the default gave 022-5540 or the same mix-up again. Keep the
    // account with the Network ID and move Friends to it instead (the switcher's way, at the end of start-up).
    u32 here = 0, there = 0;
    ACT_GetAccountInfo(&here, sizeof here, slot, INFO_TYPE_PRINCIPAL_ID);
    if (target) ACT_GetAccountInfo(&there, sizeof there, target, INFO_TYPE_PRINCIPAL_ID);
    if (here && !there && (own == 1 || own == 2)) {
        log_line("nnid: Network ID on account %u, none on %u: Friends goes to %u", slot, target, own);
        friends_wanted = own;
        return true;
    }
    if (!target) {
        if (R_FAILED(r = ACTA_CreateConsoleAccount()) || R_FAILED(r = ACTA_CommitConsoleAccount(count + 1))) {
            fail("can't match your 3DS's accounts", r);
            return true;
        }
        target = count + 1;
    }
    if (R_FAILED(r = ACTA_SetDefaultAccount(target))) {
        fail("can't match your 3DS's accounts", r);
        return true;
    }
    log_line("nnid: default account is now %u", target);
    if (load_account_now(target, friends)) {
        *current = target;
        return false;
    }
    restart_needed = true;
    return true;
}

bool nnid_restart_needed(void) { return restart_needed; }

// Switching to Pretendo with no Pretendo Network ID on its account gave 022-5540 in every online game
// Nimbus had made the Pretendo account, no PNID was linked yet. The switcher refuses it up front, before
// anything changes; Nimbus and System Settings still set a PNID up.
bool nnid_mode_linked(bool pretendo) {
    error_text[0] = 0;
    u8 want = pretendo ? 2 : 1, count = 0, owner = 0;
    u32 pid = 0;
    Result r = act_open();
    if (R_FAILED(r)) { fail("can't open the account service", r); return false; }
    if (R_FAILED(ACT_GetCommonInfo(&count, sizeof count, INFO_TYPE_COMMON_NUM_ACCOUNTS))) count = 0;
    u8 slot = 0;
    for (u8 i = 1; i <= count && !slot; i++)
        if (R_SUCCEEDED(ACT_GetAccountInfo(&owner, sizeof owner, i, INFO_TYPE_FP_LOCAL_ACCOUNT_ID)) && owner == want) slot = i;
    if (slot) ACT_GetAccountInfo(&pid, sizeof pid, slot, INFO_TYPE_PRINCIPAL_ID);
    act_close();
    log_line("nnid: %s account %u, Network ID %s", pretendo ? "Pretendo" : "Nintendo", slot, pid ? "linked" : "none");
    if (!slot) {
        fail(pretendo ? "this 3DS has no Pretendo account yet (set it up once with Nimbus)" : "this 3DS has no Nintendo account", 0);
        return false;
    }
    if (!pid) {
        fail(pretendo ? "your Pretendo account has no Pretendo Network ID linked yet (link one with Nimbus first), "
                        "and without one games show 022-5540"
                      : "your Nintendo account has no Network ID linked, and without one games show 022-5540", 0);
        return false;
    }
    return true;
}

// The mode switcher (proxyless testers): Nintendo = Friends account 1, Pretendo = 2, each with the account-module
// slot that belongs to it (FpLocalAccountId), loaded and made the default as Nimbus does; the 3DS restarts after.
// Nimbus's own patches stay on in both modes (they pick the server by the account). A 3DS whose Pretendo account
// was never set up has no Friends account 2: nothing changes.
bool nnid_switch_mode(bool pretendo) {
    error_text[0] = 0;
    u8 want = pretendo ? 2 : 1, count = 0, slot = 0, owner = 0;
    Result r = act_open();
    if (R_FAILED(r)) { fail("can't open the account service", r); return false; }
    if (R_FAILED(ACT_GetCommonInfo(&count, sizeof count, INFO_TYPE_COMMON_NUM_ACCOUNTS))) count = 0;
    for (u8 i = 1; i <= count && !slot; i++)
        if (R_SUCCEEDED(ACT_GetAccountInfo(&owner, sizeof owner, i, INFO_TYPE_FP_LOCAL_ACCOUNT_ID)) && owner == want) slot = i;
    if (!slot) {
        act_close();
        fail(pretendo ? "this 3DS has no Pretendo account yet (set it up once with Nimbus)" : "this 3DS has no Nintendo account", 0);
        return false;
    }
    // Like Nimbus: the friends account can only be unloaded while the 3DS is offline (C960C4F6, FRD "invalid
    // state", on a real 3DS that was online; the emulator was offline). Local-communications mode takes it
    // offline; the 3DS stays so until the restart that follows a switch.
    if (R_FAILED(r = frdInit(false))) { act_close(); fail("can't open the friends service", r); return false; }
    u8 before = 1;
    FRD_GetMyLocalAccountId(&before);
    u8 was = 0;
    current_slot(&was);
    // Nimbus's order exactly: the account first, then offline, then the friends account (1.8.6 went offline first
    // and hung there on a test 3DS)
    Result step = ACTA_UnloadConsoleAccount();
    log_line("nnid: switch: friends %u -> %u, account %u -> %u; unload account %08lX", before, want, was, slot, step);
    bool ndm = R_SUCCEEDED(step = ndmuInit()), exclusive = false;
    if (ndm) exclusive = R_SUCCEEDED(step = NDMU_EnterExclusiveState(NDM_EXCLUSIVE_STATE_LOCAL_COMMUNICATIONS));
    log_line("nnid: switch: offline mode %d (%08lX)", exclusive, step);
    bool online = true;
    u64 waited = osGetTime();
    for (int i = 0; i < 600; i++) {  // up to 30 seconds
        if (R_FAILED(step = FRD_IsOnline(&online)) || !online) break;
        svcSleepThread(50000000LL);
    }
    log_line("nnid: switch: online %d after %llu ms (%08lX)", online, osGetTime() - waited, step);
    // The friends account stays in use while NDM's friends daemon runs: unload kept answering C960C4F6 ("an account
    // is loaded") on a test 3DS even offline. Suspend it and wait until it is (as Newtendo's account manager
    // does), tell Friends this app's SDK version, save its state, then unload.
    ndmDaemonStatus daemon = NDM_DAEMON_STATUS_BUSY;
    if (ndm) {
        step = NDMU_SuspendDaemons(NDM_DAEMON_MASK_FRIENDS);
        u64 asked = osGetTime();
        while (R_SUCCEEDED(NDMU_QueryStatus(NDM_DAEMON_FRIENDS, &daemon)) && daemon != NDM_DAEMON_STATUS_SUSPENDED &&
               osGetTime() - asked < 15000)
            svcSleepThread(50000000LL);
        log_line("nnid: switch: friends daemon suspend %08lX, status %d after %llu ms", step, (int)daemon, osGetTime() - asked);
    }
    log_line("nnid: switch: sdk %08lX, save %08lX", FRD_SetClientSdkVersion(0x70000C8), FRDA_Save());
    // "offline" can be reported while Friends is still dropping its connection (a test 3DS: online 0 after 0 ms,
    // then unload C960C4F6 = FRD invalid state): ask again until it lets go
    u64 tried = osGetTime();
    int tries = 0;
    do {
        if (tries++) svcSleepThread(250000000LL);
        r = FRDA_UnloadLocalAccount();
    } while (r == (Result)0xC960C4F6 && osGetTime() - tried < 15000);
    log_line("nnid: switch: unload friends %08lX (%d tries, %llu ms)", r, tries, osGetTime() - tried);
    if (R_SUCCEEDED(r)) {
        r = FRDA_LoadLocalAccount(want);
        log_line("nnid: switch: load friends %u %08lX", want, r);
    }
    if (R_FAILED(r)) {
        FRDA_LoadLocalAccount(before);  // as it was
        AccountPassword none;  // (libctru reads the password even when it isn't used: NULL crashed, PC in ACTA_LoadConsoleAccount)
        memset(&none, 0, sizeof none);
        if (was) ACTA_LoadConsoleAccount(was, false, &none, false, false);
        log_line("nnid: friends switch %08lX (online %d, offline mode %d)", r, online, exclusive);
        if (ndm) NDMU_ResumeDaemons(NDM_DAEMON_MASK_FRIENDS);
        if (exclusive) NDMU_LeaveExclusiveState();
        if (ndm) ndmuExit();
        frdExit();
        act_close();
        fail(pretendo ? "this 3DS has no Pretendo friends account yet (set it up once with Nimbus)" : "can't switch the friends account", r);
        return false;
    }
    frdExit();
    r = ACTA_SetDefaultAccount(slot);  // like Nimbus: only the default; the restart loads it (no loading while offline)
    log_line("nnid: switch: default account %u %08lX", slot, r);
    if (R_FAILED(r)) {
        act_close();
        fail("can't switch the account", r);
        return false;
    }
    act_close();
    log_line("nnid: switched to %s (Friends account %u, account %u)", pretendo ? "Pretendo" : "Nintendo", want, slot);
    return true;
}

// Every time the app opens: an out-of-step account breaks every sign-in with 022-5432 (act desc 432),
// even with a Network ID linked
bool nnid_fix_accounts(void) {
    if (R_FAILED(act_open())) return false;
    u8 slot;
    bool mixed = current_slot(&slot) && accounts_mixed_up(&slot);
    act_close();
    return mixed && (restart_needed || friends_wanted);
}

// Last thing at start-up (it takes the 3DS offline until the restart): Friends onto the account with the Network ID
bool nnid_friends_wanted(void) { return friends_wanted != 0; }
bool nnid_move_friends(void) {
    if (!friends_wanted) return false;
    u8 want = friends_wanted;
    friends_wanted = 0;
    bool ok = nnid_switch_mode(want == 2);
    if (!ok) log_line("nnid: moving Friends to %u failed: %s", want, error_text);
    return ok;
}

bool nnid_create(const char *login, const char *region, char *id, size_t id_size, char *password, size_t password_size) {
    error_text[0] = 0;
    Result r = act_open();
    if (R_FAILED(r)) { fail("can't open the account service", r); return false; }
    bool ok = false;
    Handle event = 0;
    u8 slot;
    if (!current_slot(&slot)) goto done;
    u32 pid = 0;
#ifdef NNID_TEST_UNBIND
    log_line("nnid: TEST unbind %08lX", ACTA_UnbindServerAccount(slot, true));
#endif
    if (R_SUCCEEDED(ACT_GetAccountInfo(&pid, sizeof pid, slot, INFO_TYPE_PRINCIPAL_ID)) && pid) {
        snprintf(error_text, sizeof error_text, "this 3DS already has a Network ID");
        goto done;
    }
    if (accounts_mixed_up(&slot)) goto done;
    if (R_SUCCEEDED(ACT_GetAccountInfo(&pid, sizeof pid, slot, INFO_TYPE_PRINCIPAL_ID)) && pid) {  // (the right one has an ID)
        snprintf(error_text, sizeof error_text, "this 3DS already has a Network ID");
        goto done;
    }
    if (R_FAILED(r = svcCreateEvent(&event, RESET_ONESHOT))) { fail("can't wait for the account service", r); goto done; }

    // the console's own details: Mii, country, birthday
    CFLStoreData mii;
    memset(&mii, 0, sizeof mii);
    ACT_GetAccountInfo(&mii, sizeof mii, slot, INFO_TYPE_MII);
    u8 gender = mii.miiData.mii_details.sex ? 0 : 1;  // the account module: 0 = F, 1 = M
    char country[3] = "";
    ACT_GetAccountInfo(country, sizeof country, slot, INFO_TYPE_COUNTRY_NAME);
    if (!country[0]) {  // the country picked in System Settings
        u8 place[4] = {0};
        u16 code = 0;
        CFGU_GetConfigInfoBlk2(sizeof place, 0xB0000, place);
        if (place[3] && R_SUCCEEDED(CFGU_GetCountryCodeString(place[3], &code)) && code)
            snprintf(country, sizeof country, "%c%c", code & 0xFF, code >> 8);
    }
    if (!country[0])
        snprintf(country, sizeof country, "%s", !strcmp(region, "CHN") ? "CN" : !strcmp(region, "TWN") ? "TW" : !strcmp(region, "KOR") ? "KR"
                 : !strcmp(region, "JPN") ? "JP" : !strcmp(region, "EUR") ? "GB" : !strcmp(region, "AUS") ? "AU" : "US");
    u8 birthday[2] = {1, 1};  // month, day
    CFGU_GetConfigInfoBlk2(sizeof birthday, 0xA0001, birthday);
    if (birthday[0] < 1 || birthday[0] > 12 || birthday[1] < 1 || birthday[1] > 31) birthday[0] = birthday[1] = 1;
    s64 birth = ms_since_2000(1995, birthday[0], birthday[1]);  // an adult: no parent's e-mail asked

    AccountTimezone zone;
    memset(&zone, 0, sizeof zone);
    // the account module sends the first of these as the account's time zone name (seen: "Asia"
    // went to the server as tz_name), so both get the full name
    const char *zone_name;
    s32 offset;
    zone_for(country, region, &zone_name, &offset);
    snprintf(zone.timezoneArea, sizeof zone.timezoneArea, "%s", zone_name);
    snprintf(zone.timezoneId, sizeof zone.timezoneId, "%s", zone_name);
    zone.utcOffset = offset;

    EulaInfo eula;
    memset(&eula, 0, sizeof eula);
    snprintf(eula.countryCode, sizeof eula.countryCode, "%s", country);
    static const char *const languages[] = {"ja", "en", "fr", "de", "it", "es", "zh", "ko", "nl", "pt", "ru", "zh"};
    u8 language = 1;
    CFGU_GetSystemLanguage(&language);
    snprintf(eula.languageCode, sizeof eula.languageCode, "%s", language < 12 ? languages[language] : "en");
    eula.eulaVersion = 300;  // what BadgeCade's agreement says (<version>0300</version>)
    // "region" is where the console says it is (country << 24 | state << 16), as System Settings sends it
    u32 address = 0;
    if (R_FAILED(ACT_GetAccountInfo(&address, sizeof address, slot, INFO_TYPE_SIMPLE_ADDRESS_ID)) || !address) {
        u8 place[4] = {0};
        CFGU_GetConfigInfoBlk2(sizeof place, 0xB0000, place);
        address = (u32)place[3] << 24 | (u32)place[2] << 16;
    }

    AccountId account_id;
    AccountPassword secret;
    AccountMailAddress mail;
    for (int attempt = 0; attempt < 5 && !ok; attempt++) {
        memset(account_id, 0, sizeof account_id);
        make_id(login, attempt, account_id, sizeof account_id);
        // free? (BadgeCade's server says no only for a login's own name)
        no_connection = false;
        if (!wait_for(event, ACTA_InquireAccountIdAvailability(slot, &account_id, event), "checking the name")) {
            if (attempt < 4 && !no_connection) continue;  // (another name doesn't help without a connection)
            goto done;
        }
        memset(secret, 0, sizeof secret);
        make_password(secret, sizeof secret);
        memset(mail, 0, sizeof mail);
        snprintf(mail, sizeof mail, "%s@3ds.badgecade.com", account_id);
        log_line("nnid: making %s (address %08lX, country %s)", account_id, address, country);
        ok = wait_for(event, ACTA_BindToNewServerAccount(slot, &account_id, &mail, &secret, false, false, false, birth, gender,
                                                       address, &zone, &eula, 0, 0, event), "making the Network ID");
        if (!ok) goto done;
    }
    if (!ok) goto done;
    // remember the password so Badge Arcade signs in without asking: a Korean 3DS has no
    // password screen to ask with
    remember_password(slot, &secret, event);
    ACT_Save();
    snprintf(id, id_size, "%s", account_id);
    snprintf(password, password_size, "%s", secret);
    log_line("nnid: made and linked %s", account_id);

done:
    if (event) svcCloseHandle(event);
    act_close();
    return ok;
}

// ---- the console's own Network ID details
// A fresh sign-in failed now and then (022-2421) because BadgeCade's profile had no readable Mii.
// A readable one is copied onto the console's Network ID (players' Miis became "Default" once),
// so the profile must be exactly the console's own: its Mii, ID, birthday, gender, country and
// time zone. The app reads them here and sends them with the login check; the proxy only uses
// them when the same Network ID signs in.
_Static_assert(sizeof(CFLStoreData) == 0x60, "the account module's Mii is 96 bytes");

static void base64(const u8 *data, size_t size, char *out) {
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < size; i += 3) {
        u32 v = data[i] << 16 | (i + 1 < size ? data[i + 1] << 8 : 0) | (i + 2 < size ? data[i + 2] : 0);
        out[o++] = digits[v >> 18 & 63];
        out[o++] = digits[v >> 12 & 63];
        out[o++] = i + 1 < size ? digits[v >> 6 & 63] : '=';
        out[o++] = i + 2 < size ? digits[v & 63] : '=';
    }
    out[o] = 0;
}

static u16 crc16(const u8 *data, size_t size) {  // CRC-16/XMODEM, as the Mii's own checksum
    u16 crc = 0;
    for (size_t i = 0; i < size; i++) {
        crc ^= data[i] << 8;
        for (int b = 0; b < 8; b++) crc = crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1;
    }
    return crc;
}

// the 3DS's own certificate (AM GetDeviceCert, 0x180 bytes), base64: the same one the account module sends as
// X-Nintendo-Device-Cert, so nex.badgecade.com can know this 3DS without the proxy ever having seen it
bool nnid_device_cert(char *out, size_t size) {
    static u8 cert[0x180];
    s32 internal = 0;
    if (size < sizeof cert / 3 * 4 + 1 || R_FAILED(AMNET_GetCTCert(&internal, cert, sizeof cert)) || internal < 0) return false;
    base64(cert, sizeof cert, out);
    return true;
}

unsigned long nnid_device_id(void) {
    s32 internal = 0;
    u32 device = 0;
    return R_SUCCEEDED(AM_GetDeviceId(&internal, &device)) ? device : 0;
}

json_t *nnid_console_info(void) {
    if (R_FAILED(act_open())) return NULL;
    json_t *info = NULL;
    u8 slot;
    u32 pid = 0;
    AccountId id = "";
    CFLStoreData mii;
    if (!current_slot(&slot)
        || R_FAILED(ACT_GetAccountInfo(&pid, sizeof pid, slot, INFO_TYPE_PRINCIPAL_ID)) || !pid
        || R_FAILED(ACT_GetAccountInfo(id, sizeof id, slot, INFO_TYPE_ACCOUNT_ID)) || !id[0]
        || R_FAILED(ACT_GetAccountInfo(&mii, sizeof mii, slot, INFO_TYPE_MII))) {
        log_line("nnid: no Network ID details to send");
        goto done;
    }
    // only a Mii that reads back right (its own checksum): never send a broken one
    if (crc16((const u8 *)&mii, 0x5E) != (u16)(((const u8 *)&mii)[0x5E] << 8 | ((const u8 *)&mii)[0x5F])) {
        log_line("nnid: the account's Mii doesn't check out, not sent");
        goto done;
    }
    char mii64[0x60 / 3 * 4 + 1];
    base64((const u8 *)&mii, sizeof mii, mii64);
    MiiScreenName screen;
    memset(&screen, 0, sizeof screen);
    char name[64] = "";
    if (R_SUCCEEDED(ACT_GetAccountInfo(&screen, sizeof screen, slot, INFO_TYPE_MII_NAME))) {
        ssize_t n = utf16_to_utf8((u8 *)name, (const u16 *)&screen, sizeof name - 1);  // libctru
        name[n > 0 && n < (ssize_t)sizeof name ? n : 0] = 0;
    }
    BirthDate birth = {0};
    ACT_GetAccountInfo(&birth, sizeof birth, slot, INFO_TYPE_BIRTH_DATE);
    u8 gender = 0xFF;
    ACT_GetAccountInfo(&gender, sizeof gender, slot, INFO_TYPE_GENDER);
    char country[3] = "";
    ACT_GetAccountInfo(country, sizeof country, slot, INFO_TYPE_COUNTRY_NAME);
    char zone[0x41] = "";
    ACT_GetAccountInfo(zone, sizeof zone, slot, INFO_TYPE_TIMEZONE_ID);
    s64 utc_offset = 0;
    ACT_GetAccountInfo(&utc_offset, sizeof utc_offset, slot, INFO_TYPE_UTC_OFFSET);
    static AccountMailAddress mail;
    memset(mail, 0, sizeof mail);
    ACT_GetAccountInfo(mail, sizeof mail, slot, INFO_TYPE_MAIL_ADDRESS);
    u64 transferable = 0;
    ACT_GetAccountInfo(&transferable, sizeof transferable, slot, INFO_TYPE_TRANSFERABLE_ID_BASE);
    s32 internal = 0;
    u32 device = 0;
    AM_GetDeviceId(&internal, &device);
    char birth_text[16] = "";
    if (birth.year && birth.month && birth.day) snprintf(birth_text, sizeof birth_text, "%04u-%02u-%02u", birth.year, birth.month, birth.day);
    char transferable_text[20];
    snprintf(transferable_text, sizeof transferable_text, "%016llx", (unsigned long long)transferable);
    info = json_pack("{s:s, s:I, s:I, s:s, s:s, s:s, s:s, s:s, s:s, s:s, s:I, s:s}",
                     "account_id", id, "principal_id", (json_int_t)pid, "device_id", (json_int_t)device,
                     "transferable_id_base", transferable_text, "mii", mii64, "mii_name", name,
                     "birth_date", birth_text, "gender", gender == 0 ? "F" : gender == 1 ? "M" : "",
                     "country", country, "tz_name", zone, "utc_offset_us", (json_int_t)utc_offset, "email", mail);
    log_line("nnid: details of %s (pid %lu, device %lu) ready to send", id, pid, device);
done:
    act_close();
    return info;
}

// Badge sets that homebrew badge tools (Anemone3DS, GYTB) wrote into HOME Menu's badge files, made
// safe for Badge Arcade:
//  - "Your HOME Menu badge data is corrupted and will be reset" (then the game deletes them all): the
//    set count at 0x04 is lower than the sets in the table (GYTB writes 0 with one set). The game's own
//    files have the count = the sets in the table; with that count the same file loads fine.
//  - a homebrew set's icon turning into an official set's: each set has a
//    place (u32 +0x14) that picks its name (BadgeData 0x8A0 * place) and icon (0x250F80 + 0x2000 * place),
//    and Badge Arcade gives its own sets places 0, 1, 2... over whatever is there. Anemone puts its sets
//    at 0, 1, 2... So homebrew sets move, with their names and icons, to free places from 99 down
//    (HOME Menu lists sets by number, not place, so they look the same; the game leaves them alone).
// A homebrew set is one whose badges all have the quantity both tools give (u16 +0x12 of the 0x28-byte
// badge entry = 0xFFFF; Badge Arcade's are real counts, at most 16 in a 1,000-badge file, and half its
// badges have 0 at +0, so that's no sign). First files kept on the SD card. 1 = changed.
#define MNG_SIZE 0xD4A8
#define MNG_SETS 0xA028
#define MNG_BADGES 0x3E8
#define SET_NAMES 0x8A0
#define SET_ICONS 0x250F80
#define SET_ICON_SIZE 0x2000

static int keep_first(const char *path, const void *data, size_t size) {
    FILE *f = fopen(path, "rb");
    if (f) {
        int ok = fseek(f, 0, SEEK_END) == 0 && ftell(f) >= 0 && (size_t)ftell(f) == size;
        fclose(f);
        return ok;
    }
    f = fopen(path, "wb");
    if (!f) return 0;
    int ok = fwrite(data, 1, size, f) == size && fflush(f) == 0;
    if (fclose(f) != 0) ok = 0;
    if (!ok) remove(path);
    return ok;
}

int nnid_badge_sets_fix(void) {
    FS_Archive archive;
    u32 path[3] = {MEDIATYPE_SD, 0x000014D1, 0};
    Result r = FSUSER_OpenArchive(&archive, ARCHIVE_EXTDATA, (FS_Path){PATH_BINARY, sizeof path, path});
    if (R_FAILED(r)) return 0;
    int changed = 0;
    u8 *mng = malloc(MNG_SIZE), *block = malloc(SET_ICON_SIZE), *before = NULL;
    Handle mf = 0, df = 0;
    u32 got = 0;
    u64 mng_size = 0;
    if (!mng || !block) {
        log_line("badges: not enough memory to inspect existing HOME Menu badge data; left alone");
        goto done;
    }
    if (R_FAILED(FSUSER_OpenFile(&mf, archive, fsMakePath(PATH_ASCII, "/BadgeMngFile.dat"), FS_OPEN_READ | FS_OPEN_WRITE, 0))
        || R_FAILED(FSFILE_GetSize(mf, &mng_size)) || mng_size != MNG_SIZE
        || R_FAILED(FSFILE_Read(mf, &got, 0, mng, MNG_SIZE)) || got != MNG_SIZE) {
        log_line("badges: existing HOME Menu badge index is missing, truncated, or unreadable; left alone");
        goto done;
    }
    u32 badges = 0, count = 0;
    memcpy(&badges, mng + 0x08, 4);
    memcpy(&count, mng + 0x04, 4);
    if (badges > 1000) badges = 1000;
    int used = 0, taken[100] = {0};
    for (int i = 0; i < 100; i++) {
        u32 id, place;
        memcpy(&id, mng + MNG_SETS + i * 0x30 + 0x10, 4);
        memcpy(&place, mng + MNG_SETS + i * 0x30 + 0x14, 4);
        if (id == 0xFFFFFFFF || id == 0) continue;  // an empty slot (GYTB leaves them all zero)
        used++;
        if (place < 100) taken[place] = 1;
    }
    before = malloc(MNG_SIZE);  // preserve the exact pre-repair index before changing external badge records
    if (!before) {
        log_line("badges: not enough memory to preserve the original badge index; left alone");
        goto done;
    }
    memcpy(before, mng, MNG_SIZE);
    log_line("badges: reading existing HOME Menu badge data: %lu badge records, %d set records (not limited to BadgeCade-created data)",
             badges, used);
    // The count must match the non-empty set records exactly. GYTB used to
    // leave it too low; removing sets with other injectors can leave it too
    // high. Either mismatch makes Badge Arcade reject the HOME Menu badge file.
    if (count != (u32)used) {
        log_line("badges: set count %lu but %d sets in the file: count fixed", count, used);
        count = (u32)used;
        memcpy(mng + 0x04, &count, 4);
        changed = 1;
    }
    int top = 99;
    for (int i = 0; i < 100; i++) {
        u8 *set = mng + MNG_SETS + i * 0x30;
        u32 id, place;
        memcpy(&id, set + 0x10, 4);
        memcpy(&place, set + 0x14, 4);
        if (id == 0xFFFFFFFF || id == 0 || place >= 50) continue;  // empty, or already moved up
        int mine = 0, nintendo = 0;
        for (u32 b = 0; b < badges; b++) {
            u32 sid;
            u16 quantity;
            memcpy(&sid, mng + MNG_BADGES + b * 0x28 + 0x08, 4);
            memcpy(&quantity, mng + MNG_BADGES + b * 0x28 + 0x12, 2);
            if (sid != id) continue;
            if (quantity == 0xFFFF) mine++; else nintendo++;
        }
        if (!mine || nintendo) continue;
        while (top >= 50 && taken[top]) top--;
        if (top < 50) break;
        if (!df) {
            u64 data_size = 0;
            if (R_FAILED(FSUSER_OpenFile(&df, archive, fsMakePath(PATH_ASCII, "/BadgeData.dat"), FS_OPEN_READ | FS_OPEN_WRITE, 0))
                || R_FAILED(FSFILE_GetSize(df, &data_size))
                || data_size < (u64)SET_ICONS + (u64)100 * SET_ICON_SIZE) {
                log_line("badges: existing HOME Menu badge artwork is missing, truncated, or unreadable; no set locations changed");
                if (df) { FSFILE_Close(df); df = 0; }
                break;
            }
            log_line("badges: reading existing HOME Menu badge artwork (%llu bytes), including sets installed by other homebrew",
                     (unsigned long long)data_size);
        }
        u32 io = 0;
        // the set's names, then its icon, from its place to the new one
        if (R_FAILED(FSFILE_Read(df, &io, (u64)place * SET_NAMES, block, SET_NAMES)) || io != SET_NAMES
            || R_FAILED(FSFILE_Write(df, &io, (u64)top * SET_NAMES, block, SET_NAMES, 0)) || io != SET_NAMES
            || R_FAILED(FSFILE_Read(df, &io, SET_ICONS + (u64)place * SET_ICON_SIZE, block, SET_ICON_SIZE)) || io != SET_ICON_SIZE
            || R_FAILED(FSFILE_Write(df, &io, SET_ICONS + (u64)top * SET_ICON_SIZE, block, SET_ICON_SIZE, FS_WRITE_FLUSH)) || io != SET_ICON_SIZE) {
            log_line("badges: couldn't move set %lu's name and icon", id);
            break;
        }
        log_line("badges: homebrew set %lu (%d badges) moved from place %lu to %d", id, mine, place, top);
        u32 to = top;
        memcpy(set + 0x14, &to, 4);
        taken[top] = 1;
        changed = 1;
    }
    if (changed) {
        if (!keep_first("sdmc:/3ds/BadgeCade/BadgeMngFile.before-sets-fix.dat", before, MNG_SIZE)) {
            log_line("badges: couldn't preserve the original badge index; index left unchanged");
            changed = 0;
            goto done;
        }
        u32 wrote = 0;
        r = FSFILE_Write(mf, &wrote, 0, mng, MNG_SIZE, FS_WRITE_FLUSH);
        if (R_FAILED(r) || wrote != MNG_SIZE) { log_line("badges: badge file not written (%08lX, %lu/%u bytes)", r, wrote, MNG_SIZE); changed = -1; }
    }
done:
    free(before);
    if (df) FSFILE_Close(df);
    if (mf) FSFILE_Close(mf);
    FSUSER_CloseArchive(archive);
    free(mng);
    free(block);
    return changed;
}

// Shortcut badges that open nothing (Discord: "Zelda badges for the camera ... just considered as
// a regular badge"): the EUR week served Zelda's shortcut badges with the USA ids of the 3DS's own apps, and
// the HOME Menu keeps the id a badge was caught with. Each one gets this console's id (bm_fix_shortcut_regions).
int nnid_badge_shortcut_fix(void) {
    u8 region = sys_region(NULL);  // the 3DS's own apps are its HOME Menu's region's, also after a region swap
    FS_Archive archive;
    u32 path[3] = {MEDIATYPE_SD, 0x000014D1, 0};
    if (R_FAILED(FSUSER_OpenArchive(&archive, ARCHIVE_EXTDATA, (FS_Path){PATH_BINARY, sizeof path, path}))) return 0;
    int changed = 0;
    u8 *mng = malloc(MNG_SIZE), *before = malloc(MNG_SIZE);
    Handle mf = 0;
    u32 got = 0;
    u64 size = 0;
    if (!mng || !before
        || R_FAILED(FSUSER_OpenFile(&mf, archive, fsMakePath(PATH_ASCII, "/BadgeMngFile.dat"), FS_OPEN_READ | FS_OPEN_WRITE, 0))
        || R_FAILED(FSFILE_GetSize(mf, &size)) || size != MNG_SIZE
        || R_FAILED(FSFILE_Read(mf, &got, 0, mng, MNG_SIZE)) || got != MNG_SIZE)
        goto done;
    memcpy(before, mng, MNG_SIZE);
    int fixed = bm_fix_shortcut_regions(mng, region);
    if (!fixed) goto done;
    if (!keep_first("sdmc:/3ds/BadgeCade/BadgeMngFile.before-shortcut-fix.dat", before, MNG_SIZE)) {
        log_line("badges: %d shortcut badges have another region's app, but the index couldn't be kept first; left alone", fixed);
        goto done;
    }
    u32 wrote = 0;
    Result r = FSFILE_Write(mf, &wrote, 0, mng, MNG_SIZE, FS_WRITE_FLUSH);
    if (R_FAILED(r) || wrote != MNG_SIZE) {
        log_line("badges: shortcut fix not written (%08lX, %lu/%u bytes)", r, wrote, MNG_SIZE);
        changed = -1;
    } else {
        log_line("badges: %d shortcut badges now open this 3DS's own apps (they had another region's)", fixed);
        changed = 1;
    }
done:
    if (mf) FSFILE_Close(mf);
    FSUSER_CloseArchive(archive);
    free(mng);
    free(before);
    return changed;
}

// Badge Arcade badges and homebrew badges (Anemone3DS, GYTB) in one badge box (players on
// Discord: "installing homebrew badges deletes the BadgeCade badges, only temporarily", "Anemone broke
// my badge box"). Anemone3DS writes a new BadgeMngFile.dat with only its own badges, in picture slots
// 0, 1, 2...; Badge Arcade later writes its badges back, over those slots. So each side is kept on the
// SD card (sdmc:/3ds/BadgeCade/badges/) while it's whole, and whichever went missing comes back:
//  - homebrew badges there and intact: kept (homebrew.mng + homebrew.dat: set names/icons, then each
//    badge's names and pictures), and only once they're there, Badge Arcade's too (official.mng/.dat),
//    so players without homebrew badges never pay for a 16 MB copy
//  - only homebrew badges (a tool just ran): Badge Arcade's come back from that copy, or from the copy
//    Anemone3DS made before its first install, if it's the same account's
//  - Badge Arcade's badges there, homebrew gone or their pictures written over: homebrew back from the copy
// Homebrew sets go to free places from 99 down and free picture slots from 999 down (badge_merge.c);
// a full badge box (1,000 badges or 100 sets) leaves them out. An empty index (the tool run with no
// badges) means the player removed theirs: the homebrew copy goes too. 1 = badges put back.
#define BM_DIR "sdmc:/3ds/BadgeCade/badges"
#define HB_MNG BM_DIR "/homebrew.mng"
#define HB_DAT BM_DIR "/homebrew.dat"
#define HB_SIG BM_DIR "/homebrew.sig"
#define OFF_MNG BM_DIR "/official.mng"
#define OFF_DAT BM_DIR "/official.dat"

static int sd_read_all(const char *path, void *buf, size_t size) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    int ok = fread(buf, 1, size, f) == size && fgetc(f) == EOF;
    fclose(f);
    return ok;
}

static int sd_write_all(const char *path, const void *buf, size_t size) {
    char tmp[96];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return 0;
    int ok = fwrite(buf, 1, size, f) == size && fflush(f) == 0;
    if (fclose(f) != 0) ok = 0;
    if (ok) { remove(path); ok = rename(tmp, path) == 0; }
    if (!ok) remove(tmp);
    return ok;
}

static int ext_io(Handle f, int write, u64 at, void *buf, u32 n) {
    u32 done = 0;
    Result r = write ? FSFILE_Write(f, &done, at, buf, n, 0) : FSFILE_Read(f, &done, at, buf, n);
    return R_SUCCEEDED(r) && done == n;
}

// what the homebrew badges look like: their first names and small pictures
static int homebrew_look(Handle df, const u8 *mng, u8 *block, u32 *hash) {
    u32 h = 2166136261u;
    u32 n = 0;
    memcpy(&n, mng + 0x08, 4);
    if (n > BM_MAX_BADGES) n = BM_MAX_BADGES;
    for (u32 r = 0; r < n; r++) {
        if (!bm_is_homebrew(mng, (int)r)) continue;
        u16 slot;
        memcpy(&slot, mng + 0x3E8 + r * 0x28 + 0x0C, 2);
        if (!ext_io(df, 0, BM_NAME_AT(slot), block, 0x8A) || !ext_io(df, 0, BM_SMALL_AT(slot) , block + 0x8A, 0x800)) return 0;
        for (u32 i = 0; i < 0x8A + 0x800; i++) { h ^= block[i]; h *= 16777619u; }
    }
    *hash = h;
    return 1;
}

// the homebrew sets and badges of `mng`, from BadgeData, to homebrew.dat. A full box is 14 MB: a badge at a time
// (3 small reads each) took 25-90 s, so neighbours are read together
#define KEEP_BADGES 32
static int homebrew_keep(Handle df, const u8 *mng, u8 *block) {
    int most = KEEP_BADGES;
    u8 *in = NULL, *joined = NULL;
    for (; most; most /= 2) {
        in = malloc(most * BM_BIG_SIZE);
        joined = malloc(most * BM_BADGE_DATA_SIZE);
        if (in && joined) break;
        free(in); free(joined);
        in = joined = NULL;
    }
    FILE *f = most ? fopen(HB_DAT ".tmp", "wb") : NULL;
    if (!f) { free(in); free(joined); return 0; }
    int ok = 1;
    for (int s = 0; ok && s < BM_MAX_SETS; s++) {
        if (bm_homebrew_set_position(mng, s) < 0) continue;
        u32 place;
        memcpy(&place, mng + 0xA028 + s * 0x30 + 0x14, 4);
        ok = place < BM_MAX_SETS && ext_io(df, 0, BM_SET_NAME_AT(place), block, BM_NAME_SIZE)
             && ext_io(df, 0, BM_SET_ICON_AT(place), block + BM_NAME_SIZE, BM_SET_ICON_SIZE)
             && fwrite(block, 1, BM_SET_DATA_SIZE, f) == BM_SET_DATA_SIZE;
    }
    static const struct { u32 at, size, to; } PART[3] = {
        {BM_NAME_AT(0), BM_NAME_SIZE, 0},
        {BM_BIG_AT(0), BM_BIG_SIZE, BM_NAME_SIZE},
        {BM_SMALL_AT(0), BM_SMALL_SIZE, BM_NAME_SIZE + BM_BIG_SIZE},
    };
    int record = 0, count = 0;
    u32 kept = 0, total = 0;
    memcpy(&total, mng + 0x08, 4);
    u16 slot = 0;
    while (ok && (count = bm_homebrew_run(mng, &record, most, &slot)) > 0) {
        for (int p = 0; ok && p < 3; p++) {
            ok = ext_io(df, 0, PART[p].at + (u64)slot * PART[p].size, in, count * PART[p].size);
            for (int i = 0; ok && i < count; i++)
                memcpy(joined + i * BM_BADGE_DATA_SIZE + PART[p].to, in + i * PART[p].size, PART[p].size);
        }
        ok = ok && fwrite(joined, BM_BADGE_DATA_SIZE, count, f) == (size_t)count && !ui_work_closed();
        kept += count;
        ui_progress("", kept, total, 0);
    }
    if (count < 0) ok = 0;
    if (fflush(f) != 0) ok = 0;
    if (fclose(f) != 0) ok = 0;
    if (ok) { remove(HB_DAT); ok = rename(HB_DAT ".tmp", HB_DAT) == 0; }
    if (!ok) remove(HB_DAT ".tmp");
    free(in); free(joined);
    return ok;
}

// all of BadgeData.dat to official.dat
static int official_keep(Handle df, u8 *block, u32 block_size) {
    FILE *f = fopen(OFF_DAT ".tmp", "wb");
    if (!f) return 0;
    int ok = 1;
    for (u32 at = 0; ok && at < BM_DATA_SIZE; at += block_size) {
        u32 n = BM_DATA_SIZE - at < block_size ? BM_DATA_SIZE - at : block_size;
        ok = ext_io(df, 0, at, block, n) && fwrite(block, 1, n, f) == n && !ui_work_closed();
        ui_progress("", at + n, BM_DATA_SIZE, 0);
    }
    if (fflush(f) != 0) ok = 0;
    if (fclose(f) != 0) ok = 0;
    if (ok) { remove(OFF_DAT); ok = rename(OFF_DAT ".tmp", OFF_DAT) == 0; }
    if (!ok) remove(OFF_DAT ".tmp");
    return ok;
}

// the screen comes on with a bar. Closing the app stops the copy; the next start makes it.
struct keep_job { Handle df; const u8 *mng; u8 *block; u32 block_size; int official, ok; };

static void keep_run(void *arg) {
    struct keep_job *job = arg;
    ui_work_steps(1);
    job->ok = job->official ? official_keep(job->df, job->block, job->block_size) : homebrew_keep(job->df, job->mng, job->block);
    ui_work_tick();
}

static int keep_on_screen(struct keep_job job) {
    u64 started = osGetTime();
    ui_reveal();
    ui_top("Your badges", "I'm making a copy of your badges, so none of them get lost. This can take a minute!");
    ui_work(keep_run, &job);
    log_line("badges: copy %s after %llu ms", job.ok ? "done" : ui_work_closed() ? "stopped (app closed)" : "failed",
             (unsigned long long)(osGetTime() - started));
    return job.ok;
}

static int sd_copy_to_ext(FILE *from, long at, Handle df, u64 to, u8 *block, u32 n) {
    return fseek(from, at, SEEK_SET) == 0 && fread(block, 1, n, from) == n && ext_io(df, 1, to, block, n);
}

int nnid_badge_homebrew_merge(void) {
    FS_Archive archive;
    u32 path[3] = {MEDIATYPE_SD, 0x000014D1, 0};
    if (R_FAILED(FSUSER_OpenArchive(&archive, ARCHIVE_EXTDATA, (FS_Path){PATH_BINARY, sizeof path, path}))) return 0;
    static bm_plan_t plan;
    enum { BLOCK = 0x10000 };
    int result = 0;
    Handle mf = 0, df = 0;
    FILE *offdat = NULL;
    u8 *cur = malloc(BM_MNG_SIZE), *out = malloc(BM_MNG_SIZE), *hbm = malloc(BM_MNG_SIZE),
       *offm = malloc(BM_MNG_SIZE), *block = malloc(BLOCK);
    u64 size = 0;
    if (!cur || !out || !hbm || !offm || !block) { log_line("badges: not enough memory to merge homebrew badges"); goto done; }
    if (R_FAILED(FSUSER_OpenFile(&mf, archive, fsMakePath(PATH_ASCII, "/BadgeMngFile.dat"), FS_OPEN_READ | FS_OPEN_WRITE, 0))
        || R_FAILED(FSFILE_GetSize(mf, &size)) || size != BM_MNG_SIZE || !ext_io(mf, 0, 0, cur, BM_MNG_SIZE)
        || R_FAILED(FSUSER_OpenFile(&df, archive, fsMakePath(PATH_ASCII, "/BadgeData.dat"), FS_OPEN_READ | FS_OPEN_WRITE, 0))
        || R_FAILED(FSFILE_GetSize(df, &size)) || size != BM_DATA_SIZE)
        goto done;  // missing or unusual files: the other fixes (and Badge Arcade's repair) deal with those
    bm_scan_t sc;
    bm_scan(cur, &sc);
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/BadgeCade", 0777);
    mkdir(BM_DIR, 0777);
    int have_hb = sd_read_all(HB_MNG, hbm, BM_MNG_SIZE);
    if (sc.empty) {
        if (have_hb) {
            remove(HB_MNG); remove(HB_DAT); remove(HB_SIG);
            log_line("badges: badge box emptied by a badge tool: kept homebrew badges forgotten");
        }
        goto done;
    }
    u32 owner = 0;
    memcpy(&owner, cur + 0x1C, 4);
    log_line("badges: %d Badge Arcade badges, %d homebrew badges%s%s", sc.official, sc.homebrew,
             sc.clobbered ? " (pictures written over)" : "", have_hb ? ", homebrew copy on the SD card" : "");

    // 1. homebrew badges intact: keep them, once per new set of badges
    if (sc.homebrew && !sc.clobbered && !sc.orphans) {
        u32 look = 0, sig = 0, kept = 0;
        if (!homebrew_look(df, cur, block, &look)) { log_line("badges: couldn't read the homebrew badges"); goto done; }
        sig = bm_homebrew_signature(cur, look);
        if (!have_hb || !sd_read_all(HB_SIG, &kept, 4) || kept != sig) {
            if (!keep_on_screen((struct keep_job){df, cur, block, BLOCK, 0, 0}) || !sd_write_all(HB_MNG, cur, BM_MNG_SIZE) || !sd_write_all(HB_SIG, &sig, 4)) {
                log_line("badges: couldn't keep a copy of the homebrew badges; left alone");
                remove(HB_SIG);
                goto done;
            }
            log_line("badges: %d homebrew badges in %d sets kept on the SD card", sc.homebrew, sc.homebrew_sets);
        }
        memcpy(hbm, cur, BM_MNG_SIZE);
        have_hb = 1;
    }
    // 2. Badge Arcade's badges, for players with homebrew badges, when they changed
    if (sc.official && have_hb) {
        int have_off = sd_read_all(OFF_MNG, offm, BM_MNG_SIZE);
        FILE *probe = fopen(OFF_DAT, "rb");
        if (probe) fclose(probe);
        if (!have_off || !probe || bm_official_signature(offm) != bm_official_signature(cur)) {
            remove(OFF_MNG);  // never a new index with old pictures
            if (keep_on_screen((struct keep_job){df, cur, block, BLOCK, 1, 0}) && sd_write_all(OFF_MNG, cur, BM_MNG_SIZE))
                log_line("badges: Badge Arcade's %d badges kept on the SD card", sc.official);
            else
                log_line("badges: couldn't keep a copy of Badge Arcade's badges");
        } else if (memcmp(offm, cur, BM_MNG_SIZE) != 0) {
            sd_write_all(OFF_MNG, cur, BM_MNG_SIZE);  // same badges and pictures, new counts
        }
    }

    // 3. what's missing
    const u8 *official = NULL;
    if (sc.official == 0 && sc.homebrew > 0) {
        static const char *mngs[] = {OFF_MNG, "sdmc:/3ds/Anemone3DS/BadgeMngFile.dat"};
        static const char *dats[] = {OFF_DAT, "sdmc:/3ds/Anemone3DS/BadgeData.dat"};
        for (int i = 0; i < 2 && !official; i++) {
            u32 their = 0;
            bm_scan_t os;
            if (!sd_read_all(mngs[i], offm, BM_MNG_SIZE)) continue;
            memcpy(&their, offm + 0x1C, 4);
            bm_scan(offm, &os);
            if (their != owner || !os.official) continue;
            offdat = fopen(dats[i], "rb");
            if (!offdat) continue;
            long dsize = fseek(offdat, 0, SEEK_END) == 0 ? ftell(offdat) : -1;
            if (dsize != (long)BM_DATA_SIZE) { fclose(offdat); offdat = NULL; continue; }
            official = offm;
            log_line("badges: Badge Arcade's %d badges are gone (a badge tool wrote only its own): back from %s",
                     os.official, mngs[i]);
        }
    }
    int homebrew_back = have_hb && sc.official > 0 && (sc.homebrew == 0 || sc.clobbered);
    if (!official && !homebrew_back) goto done;
    if (!official) official = cur;
    bm_merge(out, cur, official, have_hb ? hbm : NULL, &plan);
    if (plan.dropped)
        log_line("badges: %d homebrew badges left out: the badge box is full (1,000 badges, 100 sets)", plan.dropped);
    if (official == cur && !plan.badges) goto done;
    if (!sd_write_all("sdmc:/3ds/BadgeCade/BadgeMngFile.before-homebrew-merge.dat", cur, BM_MNG_SIZE)) {
        log_line("badges: couldn't back up the badge index; merge left out");
        goto done;
    }

    int ok = 1;
    if (official != cur) {  // Badge Arcade's pictures back into their own slots and places
        u32 n = 0;
        memcpy(&n, out + 0x08, 4);
        for (u32 r = 0; ok && r < n && r < BM_MAX_BADGES; r++) {
            if (bm_is_homebrew(out, (int)r)) continue;
            u16 slot;
            memcpy(&slot, out + 0x3E8 + r * 0x28 + 0x0C, 2);
            if (slot >= BM_MAX_BADGES) continue;
            ok = sd_copy_to_ext(offdat, BM_NAME_AT(slot), df, BM_NAME_AT(slot), block, BM_NAME_SIZE)
                 && sd_copy_to_ext(offdat, BM_BIG_AT(slot), df, BM_BIG_AT(slot), block, BM_BIG_SIZE)
                 && sd_copy_to_ext(offdat, BM_SMALL_AT(slot), df, BM_SMALL_AT(slot), block, BM_SMALL_SIZE);
        }
        for (int s = 0; ok && s < BM_MAX_SETS; s++) {
            u32 id, place;
            memcpy(&id, out + 0xA028 + s * 0x30 + 0x10, 4);
            memcpy(&place, out + 0xA028 + s * 0x30 + 0x14, 4);
            if (id == 0 || id == 0xFFFFFFFF || place >= BM_MAX_SETS) continue;
            int homebrew_place = 0;
            for (int k = 0; k < plan.sets; k++) homebrew_place |= plan.set_place[k] == place;
            if (homebrew_place) continue;
            ok = sd_copy_to_ext(offdat, BM_SET_NAME_AT(place), df, BM_SET_NAME_AT(place), block, BM_NAME_SIZE)
                 && sd_copy_to_ext(offdat, BM_SET_ICON_AT(place), df, BM_SET_ICON_AT(place), block, BM_SET_ICON_SIZE);
        }
    }
    if (ok && plan.badges) {  // homebrew pictures into their new slots and places
        FILE *hd = fopen(HB_DAT, "rb");
        bm_scan_t hs;
        bm_scan(hbm, &hs);
        long badges_at = (long)hs.homebrew_sets * BM_SET_DATA_SIZE;
        ok = hd != NULL;
        for (int k = 0; ok && k < plan.sets; k++) {
            long at = (long)bm_homebrew_set_position(hbm, plan.set_src[k]) * BM_SET_DATA_SIZE;
            ok = sd_copy_to_ext(hd, at, df, BM_SET_NAME_AT(plan.set_place[k]), block, BM_NAME_SIZE)
                 && sd_copy_to_ext(hd, at + BM_NAME_SIZE, df, BM_SET_ICON_AT(plan.set_place[k]), block, BM_SET_ICON_SIZE);
        }
        for (int k = 0; ok && k < plan.badges; k++) {
            long at = badges_at + (long)bm_homebrew_badge_position(hbm, plan.badge_src[k]) * BM_BADGE_DATA_SIZE;
            u16 slot = plan.badge_slot[k];
            ok = sd_copy_to_ext(hd, at, df, BM_NAME_AT(slot), block, BM_NAME_SIZE)
                 && sd_copy_to_ext(hd, at + BM_NAME_SIZE, df, BM_BIG_AT(slot), block, BM_BIG_SIZE)
                 && sd_copy_to_ext(hd, at + BM_NAME_SIZE + BM_BIG_SIZE, df, BM_SMALL_AT(slot), block, BM_SMALL_SIZE);
        }
        if (hd) fclose(hd);
    }
    if (!ok || R_FAILED(FSFILE_Flush(df))) {
        // the index still names the old slots; pictures written so far went to free slots or Badge Arcade's own
        log_line("badges: couldn't copy the badge pictures; badge index left as it was");
        result = -1;
        goto done;
    }
    u32 wrote = 0;
    if (R_FAILED(FSFILE_Write(mf, &wrote, 0, out, BM_MNG_SIZE, FS_WRITE_FLUSH)) || wrote != BM_MNG_SIZE) {
        log_line("badges: badge index not written (%lu bytes)", wrote);
        result = -1;
        goto done;
    }
    log_line("badges: merged: %s%d homebrew badges in %d sets back in the badge box",
             official != cur ? "Badge Arcade's badges and " : "", plan.badges, plan.sets);
    result = 1;
done:
    if (offdat) fclose(offdat);
    if (df) FSFILE_Close(df);
    if (mf) FSFILE_Close(mf);
    FSUSER_CloseArchive(archive);
    free(cur); free(out); free(hbm); free(offm); free(block);
    return result;
}

// Copy an extdata file to the SD card once (a later run keeps the first copy), in pieces: BadgeData.dat
// is 16 MB.
static int keep_step;  // where it stopped, for the log: 1 open, 2 SD card file, 3 size, 4 read, 5 write
static Result keep_result;
static int keep_first_file(FS_Archive archive, const char *name, const char *keep) {
    FILE *f = fopen(keep, "rb");
    if (f) { fclose(f); return 1; }
    Handle in = 0;
    u64 size = 0;
    keep_step = 1;
    if (R_FAILED(keep_result = FSUSER_OpenFile(&in, archive, fsMakePath(PATH_ASCII, name), FS_OPEN_READ, 0))) return 0;
    keep_step = 2;
    u8 *buf = malloc(0x10000);
    f = fopen(keep, "wb");
    int ok = buf && f;
    if (ok) {
        keep_step = 3;
        ok = R_SUCCEEDED(keep_result = FSFILE_GetSize(in, &size));
    }
    for (u64 at = 0; ok && at < size;) {
        u32 got = 0;
        keep_step = 4;
        ok = R_SUCCEEDED(keep_result = FSFILE_Read(in, &got, at, buf, 0x10000)) && got;
        if (ok) {
            keep_step = 5;
            ok = fwrite(buf, 1, got, f) == got;
        }
        at += got;
    }
    if (f && fclose(f) != 0) ok = 0;
    if (!ok) remove(keep);
    free(buf);
    FSFILE_Close(in);
    return ok;
}

int nnid_badge_home_reset_fix(void) {
    FS_Archive archive;
    u32 path[3] = {MEDIATYPE_SD, 0x000014D1, 0};
    if (R_FAILED(FSUSER_OpenArchive(&archive, ARCHIVE_EXTDATA, (FS_Path){PATH_BINARY, sizeof path, path}))) return 0;
    int changed = 0;
    u8 *mng = malloc(MNG_SIZE);
    Handle mf = 0;
    u64 size = 0;
    u32 got = 0;
    int reset = mng && R_SUCCEEDED(FSUSER_OpenFile(&mf, archive, fsMakePath(PATH_ASCII, "/BadgeMngFile.dat"), FS_OPEN_READ, 0))
                && R_SUCCEEDED(FSFILE_GetSize(mf, &size)) && size == MNG_SIZE
                && R_SUCCEEDED(FSFILE_Read(mf, &got, 0, mng, MNG_SIZE)) && got == MNG_SIZE
                && badge_home_was_reset(mng, MNG_SIZE);
    if (mf) FSFILE_Close(mf);
    if (reset) {
        u32 pictures = 0;
        memcpy(&pictures, mng + 0x18, 4);
        log_line("badges: HOME Menu emptied its badge files (0 sets, 0 badges, %lu pictures): "
                 "\"you don't have any badges yet\"", pictures);
        // A copy when it works, but the repair goes on without one: the index names no badge any more, so there is
        // nothing to lose. 8 players whose copy failed kept "you don't have any badges yet" (until 3.1.6).
        if (!keep_first_file(archive, "/BadgeMngFile.dat", "sdmc:/3ds/BadgeCade/BadgeMngFile.before-home-reset-fix.dat")
            || !keep_first_file(archive, "/BadgeData.dat", "sdmc:/3ds/BadgeCade/BadgeData.before-home-reset-fix.dat"))
            log_line("badges: no copy of the emptied badge files (step %d, %08lX)", keep_step, keep_result);
        // without the files Badge Arcade offers its own repair at the next start and writes them
        // again from the player's save
        Result a = FSUSER_DeleteFile(archive, fsMakePath(PATH_ASCII, "/BadgeMngFile.dat"));
        Result b = FSUSER_DeleteFile(archive, fsMakePath(PATH_ASCII, "/BadgeData.dat"));
        log_line("badges: emptied badge files removed (%08lX %08lX); Badge Arcade rewrites them", a, b);
        changed = R_SUCCEEDED(a) ? 1 : -1;
    }
    free(mng);
    FSUSER_CloseArchive(archive);
    return changed;
}

// HOME Menu's badge file (extdata 000014D1, BadgeMngFile.dat) keeps at 0x1C the principal ID of the
// account that last saved badges. Badge Arcade (v1.3.1 0x29072c: ACT slot 0xFE, info 0x0C) and HOME
// Menu compare it with the console's own: after a Nimbus mode switch or a new Network ID the file
// still names the old account, so HOME closes the badge box and then says the badges can't be
// recognized. The game patch only puts the right ID back at a badge
// save, which needs a play; this puts it back at once. The first file is kept on the SD card.
int nnid_badge_owner_fix(void) {
    if (R_FAILED(act_open())) return -1;
    u8 slot = 0;
    u32 pid = 0;
    if (!current_slot(&slot) || R_FAILED(ACT_GetAccountInfo(&pid, sizeof pid, slot, INFO_TYPE_PRINCIPAL_ID)) || !pid) {
        log_line("badges: no principal ID, badge file left alone");
        return 0;
    }
    FS_Archive archive;
    u32 path[3] = {MEDIATYPE_SD, 0x000014D1, 0};
    Result r = FSUSER_OpenArchive(&archive, ARCHIVE_EXTDATA, (FS_Path){PATH_BINARY, sizeof path, path});
    if (R_FAILED(r)) { log_line("badges: no badge data (%08lX)", r); return 0; }
    int changed = 0;
    Handle file;
    r = FSUSER_OpenFile(&file, archive, fsMakePath(PATH_ASCII, "/BadgeMngFile.dat"), FS_OPEN_READ | FS_OPEN_WRITE, 0);
    if (R_FAILED(r)) { log_line("badges: can't open BadgeMngFile (%08lX)", r); FSUSER_CloseArchive(archive); return -1; }
    u64 size = 0;
    u32 got = 0, owner = 0;
    if (R_FAILED(FSFILE_GetSize(file, &size)) || size != MNG_SIZE) {
        log_line("badges: existing HOME Menu badge index is truncated or has an unsupported size; owner left alone");
    } else if (R_SUCCEEDED(FSFILE_Read(file, &got, 0x1C, &owner, 4)) && got == 4) {
        if (owner == pid) {
            log_line("badges: badge file belongs to this account");
        } else {
            static const char *keep = "sdmc:/3ds/BadgeCade/BadgeMngFile.before-owner-fix.dat";
            u8 *all = malloc((size_t)size);
            u32 n = 0;
            if (!all || R_FAILED(FSFILE_Read(file, &n, 0, all, (u32)size)) || n != size) {
                log_line("badges: couldn't read original badge index for backup; owner left alone");
                free(all);
            } else if (!keep_first(keep, all, (size_t)size)) {
                log_line("badges: couldn't preserve original badge index; owner left alone");
                free(all);
            } else {
                free(all);
                u32 wrote = 0;
                r = FSFILE_Write(file, &wrote, 0x1C, &pid, 4, FS_WRITE_FLUSH);
                changed = R_SUCCEEDED(r) && wrote == 4;
                log_line("badges: badge file owner %lu -> %lu: %08lX", owner, pid, r);
                if (!changed) changed = -1;
            }
        }
    } else {
        log_line("badges: couldn't read badge file owner; left alone");
    }
    FSFILE_Close(file);
    FSUSER_CloseArchive(archive);
    return changed;
}
