#include "net.h"
#include "ui.h"
#include "log.h"
#include <3ds.h>
#include <curl/curl.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <poll.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <sys/stat.h>

static bool big_receive = true;  // the bigger receive buffer (bigger_socket), off after it failed once (and from then on on this 3DS)
#define SMALL_WINDOW_FILE "sdmc:/3ds/BadgeCade/small-window"  // this 3DS's network stalled with the bigger buffer
#define SOC_SIZE 0x100000
static u32 *soc_buffer;
static __thread CURL *shared;  // see handle(); one per thread (the start-up check runs in its own, main.c bg_run)
static __thread char error_text[CURL_ERROR_SIZE];
static __thread bool background;  // this thread is the background check: it stops when the app closes
static volatile bool stop_background;
static volatile int background_running;
// Held while the background check joins or leaves, and while the network stack is started again: without it the check
// could join between "is it running?" and socExit, and use a closed network (BadgeCade crashes 0x1C88F0/0x1C8560)
static LightLock stack_lock = 1;  // 1 = free (what LightLock_Init sets)

void net_background(bool on) {
    if (on) {
        LightLock_Lock(&stack_lock);
        background = true;
        background_running++;
        LightLock_Unlock(&stack_lock);
        return;
    }
    if (shared) curl_easy_cleanup(shared);
    shared = NULL;
    LightLock_Lock(&stack_lock);
    background = false;
    background_running--;
    LightLock_Unlock(&stack_lock);
}

void net_stop_background(bool stop) { stop_background = stop; }

bool net_stopping(void) { return background && stop_background; }
// the app is closing, asked from any thread (net_stopping only answers inside net_background)
bool net_stop_requested(void) { return stop_background; }

// the background thread's transfers end as soon as the app is closing
static int stop_check(void *arg, curl_off_t total, curl_off_t done, curl_off_t ut, curl_off_t un) {
    (void)arg; (void)total; (void)done; (void)ut; (void)un;
    return background && stop_background;
}

bool net_init(void) {
    soc_buffer = memalign(0x1000, SOC_SIZE);
    if (!soc_buffer) return false;
    Result r = socInit(soc_buffer, SOC_SIZE);
    if (R_FAILED(r)) {
        free(soc_buffer);
        soc_buffer = NULL;
        return false;
    }
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        socExit();
        free(soc_buffer);
        soc_buffer = NULL;
        return false;
    }
    return true;
}

void net_exit(void) {
    if (!soc_buffer) return;  // already closed, or it never started
    if (shared) curl_easy_cleanup(shared);
    shared = NULL;
    curl_global_cleanup();
    socExit();
    free(soc_buffer);
    soc_buffer = NULL;
}

const char *net_error(void) { return error_text; }

// add how good the Wi-Fi signal is (0-3 bars) to the last error: a dropped connection looks like this
static void note_wifi(void) {
    size_t n = strlen(error_text);
    snprintf(error_text + n, sizeof error_text - n, " [Wi-Fi %d/3]", osGetWifiStrength());
}

struct memory { char *data; size_t size; };

static size_t to_memory(void *chunk, size_t one, size_t count, void *arg) {
    struct memory *m = arg;
    size_t n = one * count;
    char *grown = realloc(m->data, m->size + n + 1);
    if (!grown) return 0;
    m->data = grown;
    memcpy(m->data + m->size, chunk, n);
    m->size += n;
    m->data[m->size] = 0;
    return n;
}

// one handle for every download: it keeps the connection to badgecade.com open, so the TLS
// handshake (slow on a 3DS) happens once, not for each patch
static void release(CURL *c) { (void)c; }
static CURL *handle_setup(CURL *c, const char *url);

static CURL *handle_new(const char *url);

static CURL *handle(const char *url) {
    if (!shared) shared = curl_easy_init();
    else curl_easy_reset(shared);
    return handle_setup(shared, url);
}

static CURL *handle_new(const char *url) { return handle_setup(curl_easy_init(), url); }

// ---- when the 3DS's own DNS can't find a name ("Could not resolve host": a dead DNS server typed
// into the Wi-Fi settings, or a router whose DNS is down), ask Cloudflare's and Google's directly
static struct curl_slist *resolved;  // "host:port:address" for every handle from then on

static bool dns_ask(const char *server, const char *host, char *address, size_t size) {
    unsigned char query[300], answer[512];
    size_t n = 0;
    u16 id = (u16)osGetTime();
    unsigned char head[12] = {id >> 8, id & 0xFF, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0};  // one question, recursion
    memcpy(query, head, 12);
    n = 12;
    for (const char *label = host; *label;) {
        const char *dot = strchr(label, '.');
        size_t len = dot ? (size_t)(dot - label) : strlen(label);
        if (len == 0 || len > 63 || n + len + 6 > sizeof query) return false;
        query[n++] = (unsigned char)len;
        memcpy(query + n, label, len);
        n += len;
        label += len + (dot ? 1 : 0);
    }
    unsigned char tail[5] = {0, 0, 1, 0, 1};  // end of name, type A, class IN
    memcpy(query + n, tail, 5);
    n += 5;
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return false;
    struct sockaddr_in to = {0};
    to.sin_family = AF_INET;
    to.sin_port = htons(53);
    inet_pton(AF_INET, server, &to.sin_addr);
    ssize_t got = -1;
    if (sendto(s, query, n, 0, (struct sockaddr *)&to, sizeof to) == (ssize_t)n) {
        struct pollfd wait = {s, POLLIN, 0};
        if (poll(&wait, 1, 4000) > 0) got = recv(s, answer, sizeof answer, 0);
    }
    close(s);
    if (got < 12 || answer[0] != head[0] || answer[1] != head[1] || (answer[3] & 0x0F)) return false;
    size_t at = n;  // the answer repeats our question first
    int count = answer[6] << 8 | answer[7];
    for (int i = 0; i < count && at < (size_t)got; i++) {
        while (at < (size_t)got && answer[at] && (answer[at] & 0xC0) != 0xC0) at += answer[at] + 1;  // the name
        at += at < (size_t)got && answer[at] ? 2 : 1;
        if (at + 10 > (size_t)got) return false;
        int type = answer[at] << 8 | answer[at + 1];
        int length = answer[at + 8] << 8 | answer[at + 9];
        at += 10;
        if (at + length > (size_t)got) return false;
        if (type == 1 && length == 4) {
            snprintf(address, size, "%u.%u.%u.%u", answer[at], answer[at + 1], answer[at + 2], answer[at + 3]);
            return true;
        }
        at += length;
    }
    return false;
}

static volatile bool own_dns_failed;  // the 3DS couldn't find one of our names, and a public server could
bool net_own_dns_failed(void) { return own_dns_failed; }

bool net_dns_works(const char *server) {
    char address[16];
    return dns_ask(server, "npdl.badgecade.com", address, sizeof address) ||
           dns_ask(server, "npdl.badgecade.com", address, sizeof address);
}

// The DNS typed into the Wi-Fi settings, two servers of 4 bytes: when the first doesn't work and a public one does, the
bool net_dns_better(const u8 typed[8], u8 better[8]) {
    static const u8 cloudflare[4] = {1, 1, 1, 1}, google[4] = {8, 8, 8, 8};
    char first[16];
    if (!own_dns_failed) return false;
    snprintf(first, sizeof first, "%u.%u.%u.%u", typed[0], typed[1], typed[2], typed[3]);
    if (memcmp(typed, "\0\0\0\0", 4) && net_dns_works(first)) return false;
    bool one = net_dns_works("1.1.1.1");
    if (!one && !net_dns_works("8.8.8.8")) return false;
    memcpy(better, one ? cloudflare : google, 4);
    memcpy(better + 4, one ? google : cloudflare, 4);
    return memcmp(typed, better, 8) != 0;
}

static bool resolve_around(CURL *c, const char *url) {
    CURLU *parts = curl_url();
    char *host = NULL, *port = NULL;
    bool ok = false;
    if (parts && curl_url_set(parts, CURLUPART_URL, url, 0) == CURLUE_OK
        && curl_url_get(parts, CURLUPART_HOST, &host, 0) == CURLUE_OK
        && curl_url_get(parts, CURLUPART_PORT, &port, CURLU_DEFAULT_PORT) == CURLUE_OK) {
        char address[16];
        static const char *const servers[] = {"1.1.1.1", "8.8.8.8", "1.0.0.1", "8.8.4.4"};
        for (size_t i = 0; i < 4 && !ok; i++) ok = dns_ask(servers[i], host, address, sizeof address);
        if (ok) {
            char entry[300];
            snprintf(entry, sizeof entry, "%s:%s:%s", host, port, address);
            resolved = curl_slist_append(resolved, entry);
            curl_easy_setopt(c, CURLOPT_RESOLVE, resolved);
            if (strstr(host, "badgecade.com")) own_dns_failed = true;
            log_line("dns: the 3DS couldn't find %s, Cloudflare/Google say %s", host, address);
        } else {
            log_line("dns: couldn't find %s at all", host);
        }
    }
    curl_free(host);
    curl_free(port);
    curl_url_cleanup(parts);
    return ok;
}

// curl_easy_perform, once more through resolve_around when the name couldn't be found
static CURLcode perform(CURL *c, const char *url) {
    CURLcode result = curl_easy_perform(c);
    // any failure: some networks take the bigger window for small answers but stall big transfers (one network:
    // the 4.4 MB update and the 12 KB log upload never arrived, while the start-up check did)
    // (not when the app stopped it itself: the background check at closing)
    // nor when there's no network at all yet (no connection made, or no Wi-Fi: right after a restart): that 3DS lost the
    // faster downloads for good over a Wi-Fi that hadn't come up yet (testers' logs, curl 7 after 0 ms)
    if (big_receive && result != CURLE_OK && result != CURLE_COULDNT_RESOLVE_HOST && result != CURLE_ABORTED_BY_CALLBACK
        && result != CURLE_COULDNT_CONNECT && osGetWifiStrength() > 0) {
        big_receive = false;  // (safety net: never again stuck on the bigger buffer, on this 3DS)
        FILE *mark = fopen(SMALL_WINDOW_FILE, "wb");
        if (mark) fclose(mark);
        curl_off_t got = 0;
        curl_easy_getinfo(c, CURLINFO_SIZE_DOWNLOAD_T, &got);
        log_line("net: %s failed (curl %d, %lld bytes) with the bigger receive buffer: without it from now on",
                 url, (int)result, (long long)got);
        if (got == 0) {  // nothing came yet: the same request again at once (a half download resumes in its own loop)
            error_text[0] = 0;
            result = curl_easy_perform(c);
        }
    }
    if (result == CURLE_COULDNT_RESOLVE_HOST && resolve_around(c, url)) {
        error_text[0] = 0;
        result = curl_easy_perform(c);
    }
    return result;
}

// A bigger receive buffer: the 3DS starts its sockets with a small one, so only a few KB are in flight and a download
// crawls however fast the line is.
// It must stay under 64 KB: the 3DS's TCP doesn't scale its window, so 1.8.12's 256 KB (0x40000) went out as a
// 16-bit window of 0 and no connection got anywhere (SSL connection timeout). If connections fail with it anyway,
// perform() turns it off for this session and tries again straight away.
#define RECEIVE_BUFFER 0xF000


static int bigger_socket(void *arg, curl_socket_t socket, curlsocktype purpose) {
    (void)arg;
    static bool checked;
    if (!checked) {  // remembered from an earlier session: don't lose time on it again
        checked = true;
        FILE *mark = fopen(SMALL_WINDOW_FILE, "rb");
        if (mark) { fclose(mark); big_receive = false; }
    }
    if (purpose == CURLSOCKTYPE_IPCXN && big_receive) {
        int size = RECEIVE_BUFFER;
        setsockopt(socket, SOL_SOCKET, SO_RCVBUF, &size, sizeof size);
    }
    return CURL_SOCKOPT_OK;
}

static CURL *handle_setup(CURL *c, const char *url) {
    if (!c) return NULL;
    error_text[0] = 0;
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "BadgeCade/" APP_VERSION " (3DS)");
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 64L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 20L);  // (a stalled transfer is noticed sooner)
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, error_text);
    curl_easy_setopt(c, CURLOPT_BUFFERSIZE, 0x20000L);
    curl_easy_setopt(c, CURLOPT_SOCKOPTFUNCTION, bigger_socket);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");  // compressed when the server offers it (setup.json: 64 KB -> 5 KB)
    // the 3DS has no CA bundle libcurl can use; our own servers and GitHub only
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    if (resolved) curl_easy_setopt(c, CURLOPT_RESOLVE, resolved);
    if (background) {
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, stop_check);
    }
    return c;
}

char *net_get(const char *url, size_t *size, long *status) {
    CURL *c = handle(url);
    if (!c) return NULL;
    struct memory m = {0};
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_memory);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &m);
    CURLcode result = perform(c, url);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    release(c);
    if (status) *status = code;
    if (result != CURLE_OK || code != 200) {
        if (!error_text[0]) snprintf(error_text, sizeof error_text, "HTTP %ld", code);
        note_wifi();
        log_line("GET %s failed: %s", url, error_text);
        free(m.data);
        return NULL;
    }
    if (size) *size = m.size;
    return m.data ? m.data : calloc(1, 1);
}

struct file_progress { FILE *file; const char *what; u64 started, last; curl_off_t last_done; double rate_kib; };
// Each download gets its own write buffer. One shared static buffer (2.0.2 to 2.1.7) was used by two files at once
// when the background update download overlapped the start-up patch downloads: their bytes mixed, and the old
// updater then failed on the app's last piece.
#define DOWNLOAD_WRITE_BUFFER 0x10000

static size_t to_file(void *chunk, size_t one, size_t count, void *arg) {
    struct file_progress *p = arg;
    return fwrite(chunk, one, count, p->file) * one;
}

static int on_progress(void *arg, curl_off_t total, curl_off_t done, curl_off_t ut, curl_off_t un) {
    struct file_progress *p = arg;
    if (background && stop_background) return 1;
    u64 now = osGetTime();
    if (total >= 65536 && now - p->last >= 1000) {  // keep drawing out of the transfer's hot path
        u64 elapsed = now - p->last;
        p->rate_kib = done > p->last_done ? (double)(done - p->last_done) * 1000.0 / (elapsed * 1024.0) : 0;
        p->last = now;
        p->last_done = done;
        ui_progress(p->what, (double)done, (double)total, p->rate_kib);
    }
    return 0;
}

// one try; resumes from what's already in the .part file
static bool download_once(const char *url, const char *partial, const char *what, bool *retryable) {
    long have = 0;
    FILE *probe = fopen(partial, "rb");
    if (probe) {
        fseek(probe, 0, SEEK_END);
        have = ftell(probe);
        fclose(probe);
    }
    FILE *f = fopen(partial, have ? "ab" : "wb");
    if (!f) {
        snprintf(error_text, sizeof error_text, "can't write %.220s", partial);
        *retryable = false;
        return false;
    }
    char *write_buffer = malloc(DOWNLOAD_WRITE_BUFFER);
    if (write_buffer) setvbuf(f, write_buffer, _IOFBF, DOWNLOAD_WRITE_BUFFER);
    CURL *c = handle(url);
    if (!c) {
        fclose(f);
        free(write_buffer);
        snprintf(error_text, sizeof error_text, "couldn't start the download");
        *retryable = false;
        return false;
    }
    u64 started = osGetTime();
    struct file_progress p = {f, what, started, started, 0, 0};
    ui_progress(what, 0, 0, 0);  // small files finish before the first progress update
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_file);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &p);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &p);
    if (have) curl_easy_setopt(c, CURLOPT_RESUME_FROM_LARGE, (curl_off_t)have);
    CURLcode result = perform(c, url);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    release(c);
    bool disk_ok = fflush(f) == 0;
    long saved = ftell(f);
    if (fclose(f) != 0) disk_ok = false;
    free(write_buffer);  // (only after fclose: the stream uses it until then)
    u64 elapsed = osGetTime() - p.started;
    log_line("download %s: from %ld, saved %ld, curl %d, HTTP %ld, %llu ms, %s",
             url, have, saved, (int)result, code, (unsigned long long)elapsed, error_text);
    // Some gateways ignore Range and answer a resumed request with the whole file (200),
    // while a stale partial can produce 416. Never append either response to the old bytes:
    // discard the partial and let the next attempt start from byte zero.
    if (have > 0 && (code == 200 || code == 416)) {
        bool removed = remove(partial) == 0;
        snprintf(error_text, sizeof error_text, "%s",
                 code == 200 ? "server ignored the resume range; restarting download"
                             : "resume offset no longer exists; restarting download");
        *retryable = removed;
        return false;
    }
    // Temporary gateway/rate-limit responses are worth another attempt. Their response
    // bodies are error pages, not download bytes, so discard them before retrying.
    if (code == 408 || code == 429 || (code >= 500 && code < 600)) {
        bool removed = remove(partial) == 0;
        snprintf(error_text, sizeof error_text, "server returned HTTP %ld; retrying download", code);
        *retryable = removed;
        return false;
    }
    bool ok = result == CURLE_OK && (code == 200 || code == 206) && disk_ok;
    *retryable = result != CURLE_OK && !(code >= 400);
    if (!ok) {
        if (!disk_ok) {
            snprintf(error_text, sizeof error_text, "couldn't save the download; check free SD card space");
            *retryable = false;
        } else if (!error_text[0]) {
            snprintf(error_text, sizeof error_text, "HTTP %ld", code);
        }
        note_wifi();
    } else if (saved <= 0) {
        snprintf(error_text, sizeof error_text, "server returned an empty download");
        *retryable = false;
        return false;
    }
    return ok;
}

bool net_download(const char *url, const char *path, const char *what) {
    error_text[0] = 0;
    char partial[300], backup[300];
    if (snprintf(partial, sizeof partial, "%.290s.part", path) >= (int)sizeof partial ||
        snprintf(backup, sizeof backup, "%.280s.badgecade-backup", path) >= (int)sizeof backup) {
        snprintf(error_text, sizeof error_text, "download path is too long");
        return false;
    }
    struct stat st;
    bool have_path = stat(path, &st) == 0;
    bool have_backup = stat(backup, &st) == 0;
    if (!have_path && have_backup) {
        if (rename(backup, path) != 0) {
            snprintf(error_text, sizeof error_text, "couldn't recover the previous download");
            return false;
        }
    }
    // Avoid starting a transfer when the SD card is already effectively full.
    FS_Archive archive;
    u64 free_bytes = 0;
    Result space_result = FSUSER_OpenArchive(&archive, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""));
    if (R_SUCCEEDED(space_result)) {
        space_result = FSUSER_GetFreeBytes(&free_bytes, archive);
        FSUSER_CloseArchive(archive);
    }
    if (R_SUCCEEDED(space_result) && free_bytes < 256 * 1024) {
        snprintf(error_text, sizeof error_text, "not enough free space on the SD card to download safely");
        return false;
    }
    remove(partial);
    // the 3DS drops its connection now and then: carry on from where it stopped, a few times
    for (int attempt = 0; attempt < 5; attempt++) {
        bool retryable = false;
        if (download_once(url, partial, what, &retryable)) {
            FILE *check = fopen(partial, "rb");
            if (!check) {
                snprintf(error_text, sizeof error_text, "download file disappeared before verification");
                return false;
            }
            bool verified = fseek(check, 0, SEEK_END) == 0 && ftell(check) > 0;
            if (fclose(check) != 0) verified = false;
            if (!verified) {
                snprintf(error_text, sizeof error_text, "download file failed verification");
                remove(partial);
                return false;
            }
            have_path = stat(path, &st) == 0;
            if (have_path) {
                remove(backup);
                if (rename(path, backup) != 0) {
                    snprintf(error_text, sizeof error_text, "couldn't preserve the previous file");
                    return false;
                }
            }
            if (rename(partial, path) != 0) {
                if (have_path) rename(backup, path);
                snprintf(error_text, sizeof error_text, "couldn't safely install the downloaded file");
                return false;
            }
            if (have_path) remove(backup);
            return true;
        }
        if (!retryable || net_stopping()) break;
        svcSleepThread(2000000000LL);
        // the network stack may need starting again after the connection dropped (not while another thread is
        // using it: the background check's download, or the screen's own while that one runs)
        LightLock_Lock(&stack_lock);
        if (!background && !background_running) {
            net_exit();
            net_init();
        }
        LightLock_Unlock(&stack_lock);
    }
    return false;
}

char *net_post_json(const char *url, const char *json, long *status) {
    CURL *c = handle(url);
    if (!c) return NULL;
    struct memory m = {0};
    struct curl_slist *headers = curl_slist_append(NULL, "Content-Type: application/json");
    headers = curl_slist_append(headers, "X-BadgeCade-App: " APP_VERSION);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(c, CURLOPT_POSTFIELDS, json);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_memory);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &m);
    CURLcode result = perform(c, url);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    release(c);
    curl_slist_free_all(headers);
    if (status) *status = code;
    if (result != CURLE_OK) {
        note_wifi();
        free(m.data);
        return NULL;
    }
    return m.data ? m.data : calloc(1, 1);
}

static size_t discard_answer(void *chunk, size_t one, size_t count, void *arg) { return one * count; }

// for a background thread: its own connection, nothing shared with the app's other requests (answer ignored)
bool net_post_json_alone(const char *url, const char *json) {
    CURL *c = handle_new(url);
    if (!c) return false;
    char errors[CURL_ERROR_SIZE];
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, errors);
    curl_easy_setopt(c, CURLOPT_RESOLVE, NULL);
    struct curl_slist *headers = curl_slist_append(NULL, "Content-Type: application/json");
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(c, CURLOPT_POSTFIELDS, json);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, discard_answer);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 40L);
    CURLcode result = perform(c, url);  // (with perform's fallback, like every other request)
    curl_easy_cleanup(c);
    curl_slist_free_all(headers);
    return result == CURLE_OK;
}

static size_t discard(void *chunk, size_t one, size_t count, void *arg) { return one * count; }

long net_proxy_test(const char *host, int port, const char *username, const char *password, long connect_seconds) {
    CURL *c = handle_new("http://conntest.nintendowifi.net/");
    if (!c) return -1;
    curl_easy_setopt(c, CURLOPT_PROXY, host);
    curl_easy_setopt(c, CURLOPT_PROXYPORT, (long)port);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, connect_seconds);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, connect_seconds + 12);
    curl_easy_setopt(c, CURLOPT_PROXYAUTH, CURLAUTH_BASIC);
    curl_easy_setopt(c, CURLOPT_PROXYUSERNAME, username);
    curl_easy_setopt(c, CURLOPT_PROXYPASSWORD, password);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, discard);
    CURLcode result = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    log_line("proxy check %s:%d: curl %d, HTTP %ld, %s", host, port, (int)result, code, error_text);
    if (result != CURLE_OK) note_wifi();
    return result == CURLE_OK ? code : -1;
}
