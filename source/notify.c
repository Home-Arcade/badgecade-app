// The dot on BadgeCade's HOME Menu icon when a newer version is out.
//
// The HOME Menu puts a dot on a title's icon while the SpotPass (BOSS) module says that title
// has new arrivals (boss:P GetAppNewFlag). So the app keeps a SpotPass task of its own,
// "bcappnw", that asks npdl.cdn.nintendowifi.net/p01/nsa/bcappnw/app/<this version>.dat
// (the proxy hands it to our content server). While this version is the newest, the server
// has nothing for it. Once a newer one is out it answers with a small SpotPass file whose
// flag 0x80 makes the 3DS mark the new arrival: the dot. Each version's file has its own
// serial, which the 3DS takes only once, so the dot comes once per new version
// (tools/app_notify.py). Whenever the app runs it clears the flag: the player has seen
// the news and the app updates itself from here.
#include "notify.h"

#include <3ds.h>
#include <stdio.h>
#include <string.h>

#include "log.h"

#define PROGRAM_ID 0x000400000BADCA00ULL  // meta/app.rsf UniqueId 0xBADCA
#define EXTDATA_ID 0xBADCAULL             // meta/app.rsf ExtSaveDataId: SpotPass keeps the file here
#define TASK_ID "bcappnw"
#define TASK_URL "https://npdl.cdn.nintendowifi.net/p01/nsa/" TASK_ID "/app/" APP_VERSION ".dat"
#define TASK_INTERVAL (6 * 60 * 60)       // seconds between checks, in the background and in sleep mode
#define TASK_FILE "sdmc:/3ds/BadgeCade/notify-task.txt"

static bool is_installed_app(void) {
    u64 id = 0;
    return R_SUCCEEDED(APT_GetProgramID(&id)) && id == PROGRAM_ID;  // not as a .3dsx
}

// boss:P SetAppNewFlag (0x0405) for this title: what the HOME Menu reads for the dot
static void clear_flag(void) {
    Handle boss = 0;
    Result open_result = srvGetServiceHandle(&boss, "boss:P");
    if (R_FAILED(open_result)) { log_result("srvGetServiceHandle(boss:P)", (u32)open_result); return; }
    u32 *cmd = getThreadCommandBuffer();
    cmd[0] = IPC_MakeHeader(0x401, 2, 2);  // InitializeSessionPrivileged(0 = this title)
    cmd[1] = 0;
    cmd[2] = 0;
    cmd[3] = IPC_Desc_CurProcessId();
    Result res = svcSendSyncRequest(boss);
    if (R_SUCCEEDED(res)) res = cmd[1];
    u8 had = 0;
    if (R_SUCCEEDED(res)) {
        cmd[0] = IPC_MakeHeader(0x404, 2, 0);  // GetAppNewFlag
        cmd[1] = (u32)PROGRAM_ID;
        cmd[2] = (u32)(PROGRAM_ID >> 32);
        if (R_SUCCEEDED(svcSendSyncRequest(boss)) && R_SUCCEEDED(cmd[1])) had = cmd[2] & 0xFF;
        cmd[0] = IPC_MakeHeader(0x405, 3, 0);  // SetAppNewFlag
        cmd[1] = (u32)PROGRAM_ID;
        cmd[2] = (u32)(PROGRAM_ID >> 32);
        cmd[3] = 0;
        res = svcSendSyncRequest(boss);
        if (R_SUCCEEDED(res)) res = cmd[1];
    }
    if (had || R_FAILED(res)) log_line("notify: dot was %d, cleared %08lX", had, res);
    if (R_FAILED(res)) log_result("boss:P clear app notification", (u32)res);
    svcCloseHandle(boss);
}

// SpotPass keeps the app's file in the app's own extdata, made once with the app's icon
// (build.sh copies it to romfs:/icon.smdh), as games make theirs
static Result make_storage(void) {
    FS_Archive archive;
    u32 path[3] = {MEDIATYPE_SD, (u32)EXTDATA_ID, (u32)(EXTDATA_ID >> 32)};
    if (R_SUCCEEDED(FSUSER_OpenArchive(&archive, ARCHIVE_EXTDATA, (FS_Path){PATH_BINARY, sizeof path, path}))) {
        FSUSER_CloseArchive(archive);
        return 0;
    }
    static u8 smdh[0x36C0];
    FILE *f = fopen("romfs:/icon.smdh", "rb");
    if (!f) return -1;
    bool ok = fread(smdh, 1, sizeof smdh, f) == sizeof smdh;
    fclose(f);
    if (!ok) return -2;
    FS_ExtSaveDataInfo info = {.mediaType = MEDIATYPE_SD, .saveId = EXTDATA_ID};
    return FSUSER_CreateExtSaveData(info, 8, 8, 0x100000, sizeof smdh, smdh);
}

// boss:U StartTask: the SpotPass scheduler runs it every TASK_INTERVAL from now on (on the HOME Menu, in sleep mode)
static Result start_task(void) {
#ifdef NOTIFY_TEST  // emulator test build: its SpotPass runs foreground tasks only (as Badge Arcade's)
    return bossStartTaskImmediate(TASK_ID);
#endif
    static char id[8] = TASK_ID;
    u32 *cmd = getThreadCommandBuffer();
    cmd[0] = IPC_MakeHeader(0x1C, 1, 2);
    cmd[1] = sizeof id;
    cmd[2] = IPC_Desc_Buffer(sizeof id, IPC_BUFFER_R);
    cmd[3] = (u32)id;
    Result res = svcSendSyncRequest(bossGetSessionHandle());
    return R_SUCCEEDED(res) ? (Result)cmd[1] : res;
}

static bool task_is_current(void) {
    char before[sizeof TASK_URL + 8] = "";
    FILE *f = fopen(TASK_FILE, "r");
    if (!f) return false;
    bool same = fgets(before, sizeof before, f) && !strcmp(before, TASK_URL);
    fclose(f);
    u8 status = 0;
    return same && R_SUCCEEDED(bossGetTaskState(TASK_ID, 0, &status, NULL, NULL));
}

static void register_task(void) {
    Result res = make_storage();
    if (R_FAILED(res)) {
        log_line("notify: no storage %08lX", res);
        log_result("notify make storage", (u32)res);
        return;
    }
    if (R_FAILED(res = bossInit(0, true))) {
        log_line("notify: boss %08lX", res);
        log_result("bossInit", (u32)res);
        return;
    }
    if (R_FAILED(res = bossSetStorageInfo(EXTDATA_ID, 0x10000, MEDIATYPE_SD))) {
        log_line("notify: storage info %08lX", res);
        log_result("bossSetStorageInfo", (u32)res);
    } else if (!task_is_current()) {
        bossDeleteTask(TASK_ID, 0);  // the last version's address
        static bossContext ctx;
        bossSetupContextDefault(&ctx, TASK_INTERVAL, TASK_URL);
        ctx.property[0x4] = 0;  // run count 0: for good, not 100 times
        if (R_FAILED(res = bossSendContextConfig(&ctx)) || R_FAILED(res = bossRegisterTask(TASK_ID, 0, 0)) ||
            R_FAILED(res = start_task())) {
            log_line("notify: task %08lX", res);
            log_result("BOSS task registration", (u32)res);
        } else {
            FILE *f = fopen(TASK_FILE, "w");
            if (f) {
                fputs(TASK_URL, f);
                fclose(f);
            }
            log_line("notify: task set for %s", APP_VERSION);
        }
    }
    bossExit();
}

void notify_start(void) {
    if (!is_installed_app()) return;
    clear_flag();
    register_task();
}

void notify_exit(void) {
    if (is_installed_app()) clear_flag();
}
