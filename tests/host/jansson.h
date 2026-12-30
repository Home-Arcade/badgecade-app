// The few jansson calls luma_old.c makes, for tests on this computer (no jansson installed here)
#pragma once
#include <stdlib.h>
#include <string.h>
typedef long long json_int_t;
typedef struct json_t { int object; json_int_t value; size_t count; struct { char key[80]; struct json_t *v; } at[16]; } json_t;
static inline json_t *json_object(void) { json_t *j = calloc(1, sizeof *j); j->object = 1; return j; }
static inline json_t *json_integer(json_int_t v) { json_t *j = calloc(1, sizeof *j); j->value = v; return j; }
static inline json_int_t json_integer_value(const json_t *j) { return j && !j->object ? j->value : 0; }
static inline int json_is_object(const json_t *j) { return j && j->object; }
static inline size_t json_object_size(const json_t *j) { return j ? j->count : 0; }
static inline json_t *json_object_get(const json_t *j, const char *k) {
    for (size_t i = 0; j && i < j->count; i++) if (!strcmp(j->at[i].key, k)) return j->at[i].v;
    return NULL;
}
static inline int json_object_del(json_t *j, const char *k) {
    for (size_t i = 0; j && i < j->count; i++) if (!strcmp(j->at[i].key, k)) { j->at[i] = j->at[--j->count]; return 0; }
    return -1;
}
static inline int json_object_set_new(json_t *j, const char *k, json_t *v) {
    json_object_del(j, k);
    strcpy(j->at[j->count].key, k);
    j->at[j->count++].v = v;
    return 0;
}
