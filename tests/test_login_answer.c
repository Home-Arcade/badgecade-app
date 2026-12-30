// cc -std=c11 -Wall -Wextra -Werror tests/test_login_answer.c -o T && ./T
#include "../source/login_answer.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    assert(login_answer(true, 200, true, true) == LOGIN_WORKS);
    assert(login_answer(true, 200, true, false) == LOGIN_REFUSED);
    assert(login_answer(false, 0, false, false) == LOGIN_NO_ANSWER);    // no Wi-Fi, server not found, timed out
    assert(login_answer(true, 200, false, false) == LOGIN_NO_ANSWER);   // a hotel's or school's Wi-Fi page
    long others[] = {302, 400, 403, 404, 429, 500, 502, 503, 504};      // server faults, "too many tries"
    for (unsigned i = 0; i < sizeof others / sizeof *others; i++) {
        assert(login_answer(true, others[i], true, false) == LOGIN_NO_ANSWER);
        assert(login_answer(true, others[i], false, false) == LOGIN_NO_ANSWER);
    }
    puts("PASS");
    return 0;
}
