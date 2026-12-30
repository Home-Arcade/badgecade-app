#include "diagnostics.h"
#include "log.h"
#include "net.h"
#include "nnid.h"
#include "setup.h"
#include "ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool diagnostics_send_report(json_t *state) {
    const char *token = json_string_value(json_object_get(state, "diagnostic_token"));
    if (!token || strlen(token) < 32) return false;

    log_close();
    FILE *f = fopen("sdmc:/3ds/BadgeCade/log.txt", "rb");
    if (!f) {
        ui_mood("TalkApologize_M00");
        ui_top("No log to send", "I couldn't read /3ds/BadgeCade/log.txt. Nothing was sent.");
        ui_ok("OK");
        return false;
    }

    static char report[12001];
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long size = ftell(f);
    long from = size > 12000 ? size - 12000 : 0;
    if (from < 0 || fseek(f, from, SEEK_SET) != 0) { fclose(f); return false; }
    size_t n = fread(report, 1, sizeof report - 1, f);
    fclose(f);
    report[n] = 0;
    if (!n) {
        ui_mood("TalkApologize_M00");
        ui_top("The log is empty", "There isn't a BadgeCade log to send yet. Nothing was sent.");
        ui_ok("OK");
        return false;
    }

    json_t *body = json_pack("{s:s,s:I,s:s,s:s}", "token", token,
                             "device_id", (json_int_t)nnid_device_id(),
                             "app_version", APP_VERSION, "report", report);
    char *text = body ? json_dumps(body, JSON_COMPACT) : NULL;
    if (body) json_decref(body);
    if (!text) return false;

    ui_mood("TalkNod_M00");
    ui_top("Sending diagnostic report", "Sending the latest BadgeCade log now. Luma crash dumps and save files are not included.");
    long status = 0;
    char *answer = net_post_json(ACCOUNTS "/api/app/diagnostics/report", text, &status);
    free(text);
    json_t *reply = answer ? json_loads(answer, 0, NULL) : NULL;
    free(answer);
    bool ok = status == 200 && json_is_object(reply) && json_is_true(json_object_get(reply, "ok"));
    const char *message = json_is_object(reply) ? json_string_value(json_object_get(reply, "message")) : NULL;
    ui_mood(ok ? "TalkGladSmile_M00" : "TalkApologize_M00");
    ui_top(ok ? "Report sent" : "Couldn't send the report", "%s",
           message ? message : (ok ? "Thanks. The report was received." : "Check your Wi-Fi and try again."));
    if (reply) json_decref(reply);
    ui_ok("OK");
    return ok;
}
