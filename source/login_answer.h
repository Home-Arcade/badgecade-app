// What the arcade's answer to a login check means (tests/test_login_answer.c). Only a clear "no" is a refusal: the server
// gives it as HTTP 200 with "ok": false (portal/server.py _app_account). No connection, a server fault or "too many
// tries" says nothing about the login.
#pragma once
#include <stdbool.h>

enum login_answer { LOGIN_NO_ANSWER, LOGIN_REFUSED, LOGIN_WORKS };

static inline enum login_answer login_answer(bool answered, long status, bool has_ok, bool ok) {
    if (!answered || status != 200 || !has_ok) return LOGIN_NO_ANSWER;
    return ok ? LOGIN_WORKS : LOGIN_REFUSED;
}
