#include "spotpass_tidy.h"
#include <string.h>

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

bool spotpass_parse(const uint8_t *head, size_t n, uint64_t file_size, uint64_t program_id, spotpass_file *out) {
    if (n < SPOTPASS_HEADER) return false;
    uint64_t program = (uint64_t)be32(head + 0x18) << 32 | be32(head + 0x1C);
    uint32_t size = be32(head + 0x28);
    if (program != program_id || size == 0 || file_size != (uint64_t)size + SPOTPASS_HEADER) return false;
    out->datatype = be32(head + 0x24);
    out->ns_data_id = be32(head + 0x2C);
    out->size = file_size;
    out->remove = false;
    return true;
}

int spotpass_mark_old(spotpass_file *files, int count, int keep) {
    int marked = 0;
    for (int i = 0; i < count; i++) {
        int newer = 0;
        for (int j = 0; j < count; j++)
            if (j != i && files[j].datatype == files[i].datatype &&
                (files[j].ns_data_id > files[i].ns_data_id || (files[j].ns_data_id == files[i].ns_data_id && j < i)))
                newer++;
        files[i].remove = newer >= keep;
        marked += files[i].remove;
    }
    return marked;
}

#ifdef __3DS__
#include <3ds.h>
#include <stdio.h>
#include "log.h"

// On hardware SpotPass keeps its copies in its own storage, not in the game's extdata (3.0.9's
// listing of the extdata root: addSaveData, allbadge.sarc, BadgeCadeErr.dat, boss.sarc, savedata; boss/ never
// there), so they're listed and deleted the way SpotPass does it itself: boss:P with the game's program ID
// (GetNsDataIdListPrivileged 0x040D, GetNsDataHeaderInfoPrivileged 0x0416, DeleteNsDataPrivileged 0x0415).
// Returns false when SpotPass couldn't be asked (then the extdata is tidied the old way: the emulator).
static Result boss_call(Handle boss) {
    Result res = svcSendSyncRequest(boss);
    return R_SUCCEEDED(res) ? (Result)getThreadCommandBuffer()[1] : res;
}

static bool tidy_with_spotpass(u64 program) {
    Handle boss = 0;
    Result res = srvGetServiceHandle(&boss, "boss:P");
    if (R_FAILED(res)) { log_result("spotpass: boss:P", (u32)res); return false; }
    u32 *cmd = getThreadCommandBuffer();
    cmd[0] = IPC_MakeHeader(0x401, 2, 2);  // InitializeSessionPrivileged(0 = this app)
    cmd[1] = 0;
    cmd[2] = 0;
    cmd[3] = IPC_Desc_CurProcessId();
    if (R_FAILED(res = boss_call(boss))) { log_result("spotpass: boss:P session", (u32)res); svcCloseHandle(boss); return false; }

    static u32 ids[256];
    cmd = getThreadCommandBuffer();
    cmd[0] = IPC_MakeHeader(0x40D, 6, 2);  // GetNsDataIdListPrivileged
    cmd[1] = (u32)program;
    cmd[2] = (u32)(program >> 32);
    cmd[3] = 0xFFFFFFFF;  // every data type
    cmd[4] = 256;         // room, in words
    cmd[5] = 0;           // from the first
    cmd[6] = 0;
    cmd[7] = IPC_Desc_Buffer(sizeof ids, IPC_BUFFER_W);
    cmd[8] = (u32)ids;
    if (R_FAILED(res = boss_call(boss))) { log_result("spotpass: list copies", (u32)res); svcCloseHandle(boss); return false; }
    int count = (int)(getThreadCommandBuffer()[2] & 0xFFFF);
    if (count > 256) count = 256;
    if (count > SPOTPASS_MAX_FILES) count = SPOTPASS_MAX_FILES;

    static spotpass_file files[SPOTPASS_MAX_FILES];
    int known = 0;
    for (int i = 0; i < count; i++) {
        u32 datatype = 0, size = 0;
        u32 *c = getThreadCommandBuffer();
        c[0] = IPC_MakeHeader(0x416, 5, 2);  // GetNsDataHeaderInfoPrivileged: datatype (2)
        c[1] = (u32)program;
        c[2] = (u32)(program >> 32);
        c[3] = ids[i];
        c[4] = 2;
        c[5] = sizeof datatype;
        c[6] = IPC_Desc_Buffer(sizeof datatype, IPC_BUFFER_W);
        c[7] = (u32)&datatype;
        if (R_FAILED(boss_call(boss))) continue;
        c = getThreadCommandBuffer();
        c[0] = IPC_MakeHeader(0x416, 5, 2);  // payload size (3)
        c[1] = (u32)program;
        c[2] = (u32)(program >> 32);
        c[3] = ids[i];
        c[4] = 3;
        c[5] = sizeof size;
        c[6] = IPC_Desc_Buffer(sizeof size, IPC_BUFFER_W);
        c[7] = (u32)&size;
        boss_call(boss);
        files[known].datatype = datatype;
        files[known].ns_data_id = ids[i];
        files[known].size = size;
        files[known].remove = false;
        known++;
    }
    int old = spotpass_mark_old(files, known, SPOTPASS_KEEP), removed = 0;
    u64 freed = 0;
    for (int i = 0; i < known; i++) {
        if (!files[i].remove) continue;
        u32 *c = getThreadCommandBuffer();
        c[0] = IPC_MakeHeader(0x415, 3, 0);  // DeleteNsDataPrivileged
        c[1] = (u32)program;
        c[2] = (u32)(program >> 32);
        c[3] = files[i].ns_data_id;
        if (R_SUCCEEDED(res = boss_call(boss))) {
            removed++;
            freed += files[i].size;
        } else {
            log_result("spotpass: delete old copy", (u32)res);
        }
    }
    svcCloseHandle(boss);
    log_line("spotpass: SpotPass holds %d copies (%d read): removed %d of %d older ones (%llu KB)", count, known, removed,
             old, (unsigned long long)(freed / 1024));
    return true;
}

void spotpass_tidy(const char *game) {
    static const struct { const char *name; u32 ext; u64 program; } GAMES[] = {
        {"USA", 0x1535, 0x0004000000153500ULL},
        {"EUR", 0x1536, 0x0004000000153600ULL},
        {"JPN", 0x1346, 0x0004000000134600ULL},
    };
    int g = -1;
    for (int i = 0; game && i < 3; i++)
        if (!strcmp(game, GAMES[i].name)) g = i;
    if (g < 0) return;
    if (tidy_with_spotpass(GAMES[g].program)) return;

    FS_Archive archive;
    u32 path[3] = {MEDIATYPE_SD, GAMES[g].ext, 0};
    if (R_FAILED(FSUSER_OpenArchive(&archive, ARCHIVE_EXTDATA, (FS_Path){PATH_BINARY, sizeof path, path})))
        return;  // the game hasn't made it yet (or it was deleted): nothing to tidy
    Handle dir;
    Result res = FSUSER_OpenDirectory(&dir, archive, fsMakePath(PATH_ASCII, "/boss"));
    if (R_FAILED(res)) {
        log_result("spotpass: open boss/", (u32)res);
        // Boss/ is never there on hardware (639 reports, all Not found; it is in Tangelo): log what the
        // extdata's top holds instead, so the real place of the SpotPass copies is known (004-6006 still happens)
        Handle root;
        if (R_SUCCEEDED(FSUSER_OpenDirectory(&root, archive, fsMakePath(PATH_ASCII, "/")))) {
            static FS_DirectoryEntry top;
            u32 got = 0;
            for (int n = 0; n < 24 && R_SUCCEEDED(FSDIR_Read(root, &got, 1, &top)) && got == 1; n++) {
                char name[64];
                int k = 0;
                for (; k < 63 && top.name[k]; k++) name[k] = top.name[k] < 0x80 ? (char)top.name[k] : '?';
                name[k] = 0;
                log_line("spotpass: extdata / %s%s %llu", name, (top.attributes & FS_ATTRIBUTE_DIRECTORY) ? "/" : "",
                         (unsigned long long)top.fileSize);
            }
            FSDIR_Close(root);
        } else {
            log_line("spotpass: extdata / can't be listed either");
        }
        FSUSER_CloseArchive(archive);
        return;
    }
    static FS_DirectoryEntry entry;
    static spotpass_file files[SPOTPASS_MAX_FILES];
    static u16 names[SPOTPASS_MAX_FILES][0x10C];  // "/boss/" + the entry's name (at most 0x106 UTF-16 units)
    static const u16 BOSS[6] = {'/', 'b', 'o', 's', 's', '/'};
    int count = 0, others = 0;
    u32 read = 0;
    while (count < SPOTPASS_MAX_FILES && R_SUCCEEDED(FSDIR_Read(dir, &read, 1, &entry)) && read == 1) {
        if (entry.attributes & FS_ATTRIBUTE_DIRECTORY) continue;
        size_t len = 0;
        while (len < 0x105 && entry.name[len]) len++;
        u16 *full = names[count];
        memcpy(full, BOSS, sizeof BOSS);
        memcpy(&full[6], entry.name, len * 2);
        full[6 + len] = 0;
        FS_Path file = {PATH_UTF16, (6 + len + 1) * 2, full};
        Handle h;
        u8 head[SPOTPASS_HEADER];
        u32 got = 0;
        u64 size = 0;
        bool ok = false;
        if (R_SUCCEEDED(FSUSER_OpenFile(&h, archive, file, FS_OPEN_READ, 0))) {
            ok = R_SUCCEEDED(FSFILE_GetSize(h, &size)) && R_SUCCEEDED(FSFILE_Read(h, &got, 0, head, sizeof head)) &&
                 spotpass_parse(head, got, size, GAMES[g].program, &files[count]);
            FSFILE_Close(h);
        }
        if (ok)
            count++;  // names[count] keeps its path
        else
            others++;
    }
    FSDIR_Close(dir);

    int old = spotpass_mark_old(files, count, SPOTPASS_KEEP), removed = 0;
    u64 freed = 0;
    for (int i = 0; i < count; i++) {
        if (!files[i].remove) continue;
        size_t len = 0;
        while (names[i][len]) len++;
        res = FSUSER_DeleteFile(archive, (FS_Path){PATH_UTF16, (len + 1) * 2, names[i]});
        if (R_SUCCEEDED(res)) {
            removed++;
            freed += files[i].size;
        } else {
            log_result("spotpass: delete old copy", (u32)res);
        }
    }
    FSUSER_CloseArchive(archive);
    if (old)
        log_line("spotpass: boss/ had %d copies + %d other files: removed %d of %d older copies (%llu KB)", count,
                 others, removed, old, (unsigned long long)(freed / 1024));
    else
        log_line("spotpass: boss/ %d copies + %d other files, nothing old", count, others);
}
#endif
