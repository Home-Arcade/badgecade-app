#include "bunny.h"
#include <3ds.h>
#include <citro3d.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bunny_shbin.h"

#define FPS 30.0f
#define FADE 0.4f
#define IDLE "TalkWaitNormal_S00"
#define PIC_W 256
#define PIC_H 256

enum { M_BODY, M_FACE, M_SHOES, M_EYE_L, M_EYE_R, M_MOUTH, M_EARBASE, M_COUNT };

typedef struct { float x, y, z; } vec3;
typedef struct { float x, y, z, w; } quat;
typedef struct { float m[3][4]; } mat34;  // rows, column vectors: p' = M * (p, 1)

typedef struct {
    char name[24];
    int parent;
    vec3 t, s;
    quat q;
    mat34 ibm;
} Bone;

typedef struct { float pos[3], nrm[3], uv[2]; u8 joint[4], weight[4]; } SrcVertex;
typedef struct { float pos[3], uv[2], color[4]; } GpuVertex;

typedef struct {
    int material, vcount, icount;
    SrcVertex *src;
    GpuVertex *gpu;  // linear memory
    u16 *index;      // linear memory
} Mesh;

typedef struct { u8 kind; u16 count; float *data; } Track;  // kind 0 rest, 1 one value, 2 per frame
typedef struct {
    char name[40];
    int frames;
    Track *tracks;  // bones * 3 (p, q, s)
    u8 *face[3];
    int face_n[3];
    u8 *blob;
} Clip;

static Bone *bones;
static int bone_count;
static Mesh *meshes;
static int mesh_count;
static u8 *model_blob;

static DVLB_s *shader_dvlb;
static shaderProgram_s program;
static int u_projection;
static C3D_AttrInfo attr;
static C3D_Tex tex[M_COUNT];
static C3D_Tex eye_l[40], eye_r[40], mouth[40];
static bool eye_l_ok[40], eye_r_ok[40], mouth_ok[40];

static C3D_Tex picture;
static C3D_RenderTarget *target;
static Tex3DS_SubTexture picture_sub = {PIC_W, PIC_H, 0.0f, 1.0f, 1.0f, 0.0f};
static C3D_Mtx projection;

#define CLIPS_MAX 40
static Clip clips[CLIPS_MAX];
static int clip_count;
static Clip *current, *previous;
static float current_time, previous_time, fade;
static bool current_once;
static float talk_left, blink_left, next_blink = 2.5f;
static float since_start;

static void *read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    if (n <= 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    void *data = malloc((size_t)n);
    if (!data || fread(data, 1, (size_t)n, f) != (size_t)n) {
        free(data);
        fclose(f);
        return NULL;
    }
    fclose(f);
    if (size) *size = (size_t)n;
    return data;
}

static bool load_texture(C3D_Tex *t, const char *name, GPU_TEXTURE_WRAP_PARAM ws, GPU_TEXTURE_WRAP_PARAM wt) {
    char path[96];
    snprintf(path, sizeof path, "romfs:/gfx/bunny_%s.t3x", name);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    Tex3DS_Texture t3x = Tex3DS_TextureImportStdio(f, t, NULL, false);
    fclose(f);
    if (!t3x) return false;
    Tex3DS_TextureFree(t3x);
    C3D_TexSetFilter(t, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(t, ws, wt);
    return true;
}

// ---- math
static quat q_slerp(quat a, quat b, float t) {
    float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (d < 0) { b.x = -b.x; b.y = -b.y; b.z = -b.z; b.w = -b.w; d = -d; }
    float wa, wb;
    // Normalized linear blending is much cheaper than acos/sin on 3DS. At this
    // angle the visual error is negligible; keep spherical blending for larger turns.
    if (d > 0.95f) { wa = 1 - t; wb = t; }
    else {
        float th = acosf(d), s = sinf(th);
        wa = sinf((1 - t) * th) / s;
        wb = sinf(t * th) / s;
    }
    quat r = {a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb};
    float n = sqrtf(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
    if (n > 0) { r.x /= n; r.y /= n; r.z /= n; r.w /= n; }
    return r;
}

static vec3 v_lerp(vec3 a, vec3 b, float t) {
    return (vec3){a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

static mat34 trs(vec3 t, quat q, vec3 s) {
    float x = q.x, y = q.y, z = q.z, w = q.w;
    mat34 m = {{
        {(1 - 2 * (y * y + z * z)) * s.x, (2 * (x * y - z * w)) * s.y, (2 * (x * z + y * w)) * s.z, t.x},
        {(2 * (x * y + z * w)) * s.x, (1 - 2 * (x * x + z * z)) * s.y, (2 * (y * z - x * w)) * s.z, t.y},
        {(2 * (x * z - y * w)) * s.x, (2 * (y * z + x * w)) * s.y, (1 - 2 * (x * x + y * y)) * s.z, t.z},
    }};
    return m;
}

static mat34 mul(const mat34 *a, const mat34 *b) {
    mat34 r;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++)
            r.m[i][j] = a->m[i][0] * b->m[0][j] + a->m[i][1] * b->m[1][j] + a->m[i][2] * b->m[2][j] + (j == 3 ? a->m[i][3] : 0);
    return r;
}

// ---- loading
static bool load_model(void) {
    size_t size;
    u8 *d = model_blob = read_file("romfs:/bunny/model.bin", &size);
    if (!d || memcmp(d, "BNY1", 4)) return false;
    u8 *p = d + 4;
    bone_count = *(u16 *)p; p += 2;
    if (bone_count <= 0 || bone_count > 64) return false;
    bones = calloc((size_t)bone_count, sizeof(Bone));
    if (!bones) return false;
    for (int i = 0; i < bone_count; i++) {
        memcpy(bones[i].name, p, 24); p += 24;
        bones[i].parent = *(s16 *)p; p += 2;
        if (bones[i].parent < -1 || bones[i].parent >= i) return false;
        float f[22];
        memcpy(f, p, sizeof f); p += sizeof f;
        bones[i].t = (vec3){f[0], f[1], f[2]};
        bones[i].q = (quat){f[3], f[4], f[5], f[6]};
        bones[i].s = (vec3){f[7], f[8], f[9]};
        memcpy(bones[i].ibm.m, f + 10, 12 * sizeof(float));
    }
    mesh_count = *(u16 *)p; p += 2;
    meshes = calloc(mesh_count, sizeof(Mesh));
    for (int i = 0; i < mesh_count; i++) {
        Mesh *m = &meshes[i];
        m->material = p[0];
        m->vcount = *(u16 *)(p + 2);
        m->icount = *(u16 *)(p + 4);
        p += 6;
        m->src = (SrcVertex *)malloc(m->vcount * sizeof(SrcVertex));
        memcpy(m->src, p, m->vcount * sizeof(SrcVertex));
        p += m->vcount * sizeof(SrcVertex);
        m->index = linearAlloc(m->icount * sizeof(u16));
        memcpy(m->index, p, m->icount * sizeof(u16));
        p += m->icount * sizeof(u16);
        while ((p - d) % 4) p++;
        m->gpu = linearAlloc(m->vcount * sizeof(GpuVertex));
        // lighting and texture coordinates don't change: set them once (a soft light from the
        // upper right, like the website; his rest-pose normals, turned half round like pose())
        for (int v = 0; v < m->vcount; v++) {
            const SrcVertex *sv = &m->src[v];
            float lit = -sv->nrm[0] * 0.318f + sv->nrm[1] * 0.636f - sv->nrm[2] * 0.763f;
            float shade = 0.78f + 0.30f * (lit > 0 ? lit : 0);
            if (shade > 1) shade = 1;
            GpuVertex *g = &m->gpu[v];
            g->uv[0] = sv->uv[0];
            g->uv[1] = sv->uv[1];
            g->color[0] = g->color[1] = g->color[2] = shade;
            g->color[3] = 1;
        }
    }
    return true;
}

static void pose(void);

static Clip *clip(const char *name) {
    for (int i = 0; i < clip_count; i++)
        if (!strcmp(clips[i].name, name)) return &clips[i];
    if (clip_count == CLIPS_MAX) return NULL;
    char path[96];
    snprintf(path, sizeof path, "romfs:/bunny/%s.anm", name);
    size_t size;
    u8 *d = read_file(path, &size);
    if (!d || memcmp(d, "ANM1", 4)) { free(d); return NULL; }
    Clip *c = &clips[clip_count];
    memset(c, 0, sizeof *c);
    c->tracks = calloc((size_t)bone_count * 3, sizeof(Track));
    if (!c->tracks) {
        free(d);
        return NULL;
    }
    clip_count++;
    snprintf(c->name, sizeof c->name, "%s", name);
    c->blob = d;
    u8 *p = d + 4;
    c->frames = *(u16 *)p;
    int count = *(u16 *)(p + 2);
    p += 4;
    for (int b = 0; b < count && b < bone_count; b++) {
        for (int k = 0; k < 3; k++) {
            Track *t = &c->tracks[b * 3 + k];
            t->kind = *p++;
            if (!t->kind) continue;
            t->count = p[0] | (p[1] << 8);
            p += 2;
            size_t values_size = (size_t)t->count * (size_t)(k == 1 ? 4 : 3) * sizeof(float);
            t->data = (float *)malloc(values_size);
            if (!t->data) {
                for (int i = 0; i <= b * 3 + k; i++) free(c->tracks[i].data);
                free(c->tracks);
                free(c->blob);
                memset(c, 0, sizeof *c);
                clip_count--;
                return NULL;
            }
            memcpy(t->data, p, values_size);
            p += values_size;
        }
    }
    for (int k = 0; k < 3; k++) {
        c->face_n[k] = p[0] | (p[1] << 8);
        p += 2;
        c->face[k] = p;
        p += c->face_n[k];
    }
    return c;
}

static C3D_Tex *face_texture(int part, int n) {
    C3D_Tex *set = part == 0 ? eye_l : part == 1 ? eye_r : mouth;
    bool *ok = part == 0 ? eye_l_ok : part == 1 ? eye_r_ok : mouth_ok;
    static bool tried[3][40];
    if (n < 0 || n >= 40) n = 0;
    if (!ok[n]) {
        if (tried[part][n]) return n ? face_texture(part, 0) : NULL;  // one try per picture
        tried[part][n] = true;
        char name[32];
        snprintf(name, sizeof name, "%s_%d", part == 0 ? "ChEyeL" : part == 1 ? "ChEyeR" : "ChMouth", n);
        ok[n] = load_texture(&set[n], name, GPU_REPEAT, GPU_REPEAT);
        if (!ok[n]) return n ? face_texture(part, 0) : NULL;
    }
    return &set[n];
}

bool bunny_init(void) {
    if (!load_model()) return false;
    shader_dvlb = DVLB_ParseFile((u32 *)bunny_shbin, bunny_shbin_size);
    shaderProgramInit(&program);
    shaderProgramSetVsh(&program, &shader_dvlb->DVLE[0]);
    u_projection = shaderInstanceGetUniformLocation(program.vertexShader, "projection");
    AttrInfo_Init(&attr);
    AttrInfo_AddLoader(&attr, 0, GPU_FLOAT, 3);
    AttrInfo_AddLoader(&attr, 1, GPU_FLOAT, 2);
    AttrInfo_AddLoader(&attr, 2, GPU_FLOAT, 4);  // precomputed vertex lighting used by the Bunny shader
    load_texture(&tex[M_BODY], "Body_0", GPU_MIRRORED_REPEAT, GPU_REPEAT);
    load_texture(&tex[M_FACE], "Face_0", GPU_MIRRORED_REPEAT, GPU_MIRRORED_REPEAT);
    load_texture(&tex[M_SHOES], "Shoes", GPU_MIRRORED_REPEAT, GPU_MIRRORED_REPEAT);
    tex[M_EARBASE] = tex[M_FACE];
    // his picture: a texture he's drawn into, with its own depth buffer
    C3D_TexInitVRAM(&picture, PIC_W, PIC_H, GPU_RGBA8);
    C3D_TexSetFilter(&picture, GPU_LINEAR, GPU_LINEAR);  // he's drawn smaller than his picture: smooth, not blocky
    target = C3D_RenderTargetCreateFromTex(&picture, GPU_TEXFACE_2D, 0, GPU_RB_DEPTH24_STENCIL8);
    // frame him like the website: feet at the bottom, room above his ears for jumps
    // his size in his idle pose, ears and all
    current = clip(IDLE);
    pose();
    float low = 1e9f, top = -1e9f;
    for (int i = 0; i < mesh_count; i++)
        for (int v = 0; v < meshes[i].vcount; v++) {
            float y = meshes[i].gpu[v].pos[1];
            if (y < low) low = y;
            if (y > top) top = y;
        }
    float ground = low, tall = (top - low) * 1.02f, high = tall * 1.06f;
    Mtx_Ortho(&projection, -high / 2, high / 2, ground - tall * 0.01f, ground - tall * 0.01f + high, -500, 500, true);
    // the moves he'll use: read them now, not in the middle of a screen
    static const char *preload[] = {"ActFrameInBottom_M00", "ActAskTiltHead_M00", "ActBowDeeply_M00", "TalkApologize_M00",
        "TalkDisappoint_M00", "TalkEarnest_M00", "TalkEcstasy_M00", "TalkEmbarrass_M00", "TalkGladSmile_M00",
        "TalkGladWaveHand_M00", "TalkGreetingsWaveHand_M00", "TalkGrin_M00", "TalkNod_M00", "TalkRecommend_M00",
        "TalkThinkCrossHand_M00"};
    for (unsigned i = 0; i < sizeof preload / sizeof *preload; i++) clip(preload[i]);
    bunny_act("ActFrameInBottom_M00");
    return current != NULL;
}

void bunny_exit(void) {
    C3D_RenderTargetDelete(target);
    C3D_TexDelete(&picture);
    shaderProgramFree(&program);
    DVLB_Free(shader_dvlb);
}

static void play(const char *name, bool once) {
    Clip *c = clip(name);
    if (!c || (c == current && !once)) return;
    previous = current;
    previous_time = current_time;
    current = c;
    current_time = 0;
    current_once = once;
    fade = previous ? 0 : 1;
}

void bunny_act(const char *name) { play(name, true); }
void bunny_talk(float seconds) { talk_left = seconds; }
bool bunny_acting(void) { return current_once; }

static void sample(const Clip *c, float time, int b, vec3 *t, quat *q, vec3 *s) {
    *t = bones[b].t;
    *q = bones[b].q;
    *s = bones[b].s;
    if (!c) return;
    float f = time * FPS;
    for (int k = 0; k < 3; k++) {
        const Track *tr = &c->tracks[b * 3 + k];
        if (!tr->kind) continue;
        int n = tr->count, i0 = 0, i1 = 0;
        float u = 0;
        if (n > 1) {
            if (f >= n - 1) { i0 = i1 = n - 1; }
            else { i0 = (int)f; i1 = i0 + 1; u = f - i0; }
        }
        int w = k == 1 ? 4 : 3;
        const float *a = tr->data + i0 * w, *z = tr->data + i1 * w;
        if (k == 1) *q = q_slerp((quat){a[0], a[1], a[2], a[3]}, (quat){z[0], z[1], z[2], z[3]}, u);
        else {
            vec3 v = v_lerp((vec3){a[0], a[1], a[2]}, (vec3){z[0], z[1], z[2]}, u);
            if (k == 0) *t = v; else *s = v;
        }
    }
}

void bunny_update(float dt) {
    if (dt > 0.1f) dt = 0.1f;
    since_start += dt;
    current_time += dt;
    previous_time += dt;
    fade += dt / FADE;
    if (fade > 1) { fade = 1; previous = NULL; }
    float length = current ? current->frames / FPS : 0;
    if (current_once && current_time >= length - FADE) play(IDLE, false);
    else if (!current_once && length > 0 && current_time >= length) current_time -= length;
    if (talk_left > 0) talk_left -= dt;
    if (blink_left > 0) blink_left -= dt;
    next_blink -= dt;
    if (next_blink <= 0) { blink_left = 0.13f; next_blink = 2.2f + (rand() % 3200) / 1000.0f; }
}

static int face_frame(int part, bool *has) {
    *has = false;
    if (!current || !current->face_n[part]) return 0;
    *has = true;
    int f = (int)(current_time * FPS);
    if (f >= current->face_n[part]) f = current->face_n[part] - 1;
    if (f < 0) f = 0;
    return current->face[part][f];
}

static void pose(void) {
    // pose: every bone's local transform (cross-faded), then down the hierarchy
    mat34 world[64] = {0}, skin[64] = {0};
    for (int b = 0; b < bone_count && b < 64; b++) {
        vec3 t, s;
        quat q;
        sample(current, current_time, b, &t, &q, &s);
        if (previous && fade < 1) {
            vec3 t0, s0;
            quat q0;
            sample(previous, previous_time, b, &t0, &q0, &s0);
            t = v_lerp(t0, t, fade);
            s = v_lerp(s0, s, fade);
            q = q_slerp(q0, q, fade);
        }
        mat34 local = trs(t, q, s);
        int parent = bones[b].parent;
        world[b] = parent >= 0 && parent < b ? mul(&world[parent], &local) : local;
        skin[b] = mul(&world[b], &bones[b].ibm);
    }
    // skin every vertex (positions only: lighting and texture coordinates are set at load)
    for (int i = 0; i < mesh_count; i++) {
        Mesh *m = &meshes[i];
        for (int v = 0; v < m->vcount; v++) {
            const SrcVertex *s = &m->src[v];
            float p[3] = {0};
            for (int k = 0; k < 4; k++) {
                if (!s->weight[k]) continue;
                const mat34 *j = &skin[s->joint[k]];
                float w = s->weight[k] / 255.0f;
                for (int r = 0; r < 3; r++)
                    p[r] += w * (j->m[r][0] * s->pos[0] + j->m[r][1] * s->pos[1] + j->m[r][2] * s->pos[2] + j->m[r][3]);
            }
            GpuVertex *g = &m->gpu[v];
            g->pos[0] = -p[0];  // turned half round: he faces us
            g->pos[1] = p[1];
            g->pos[2] = -p[2];
        }
        GSPGPU_FlushDataCache(m->gpu, m->vcount * sizeof(GpuVertex));
    }
}

void bunny_render(void) {
    pose();
    // face: the move's own expression, else blinks and a talking mouth
    bool has;
    int eye_l_n = face_frame(0, &has);
    if (!has) eye_l_n = blink_left > 0 ? 1 : 0;
    int eye_r_n = face_frame(1, &has);
    if (!has) eye_r_n = blink_left > 0 ? 1 : 0;
    bool talking = talk_left > 0;
    int mouth_n = face_frame(2, &has);
    if (!has || (!current_once && !talking)) mouth_n = talking && ((int)(since_start * 9)) % 2 == 0 ? 1 : 0;

    C3D_RenderTargetClear(target, C3D_CLEAR_ALL, 0x00000000, 0);
    C3D_FrameDrawOn(target);
    C3D_BindProgram(&program);
    C3D_SetAttrInfo(&attr);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_projection, &projection);
    C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_AlphaTest(true, GPU_GREATER, 0x66);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
    C3D_TexEnvFunc(env, C3D_RGB, GPU_MODULATE);
    C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
    for (int i = 1; i < 6; i++) C3D_TexEnvInit(C3D_GetTexEnv(i));
    for (int i = 0; i < mesh_count; i++) {
        Mesh *m = &meshes[i];
        C3D_Tex *t = m->material == M_EYE_L ? face_texture(0, eye_l_n)
                   : m->material == M_EYE_R ? face_texture(1, eye_r_n)
                   : m->material == M_MOUTH ? face_texture(2, mouth_n)
                   : &tex[m->material];
        if (!t) continue;
        C3D_TexBind(0, t);
        C3D_BufInfo *buf = C3D_GetBufInfo();
        BufInfo_Init(buf);
        BufInfo_Add(buf, m->gpu, sizeof(GpuVertex), 3, 0x210);
        C3D_DrawElements(GPU_TRIANGLES, m->icount, C3D_UNSIGNED_SHORT, m->index);
    }
}

C2D_Image bunny_image(void) {
    return (C2D_Image){&picture, &picture_sub};
}
