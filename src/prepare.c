/* Pitfall recomp — preparation: extracts the game files and music tracks from the player's CD copy into {data}/game.
 *
 *   pitfall --prepare  --game=<path>    (RecompLauncher contract; the first-run choice uses this too)
 *   pitfall --identify --game=<path>
 *
 * Accepted inputs:
 *   .cue (+ one or more .bin; Redump-style one file per track also works), .ccd (+ .img; the .cue next to it if present),
 *   .img/.bin on its own (raw 2352-byte data track), .iso (data only: no music),
 *   a folder (a copy of the CD or a mounted CD drive: ASSETS\PITFALL.EXE is searched for; no music).
 * Output: {data}/game/ASSETS/* and {data}/game/cdaudio/trackNN.wav (44.1 kHz 16-bit stereo; tracks 2..24).
 * Music tracks are taken from INDEX 01 up to the next track's INDEX 00 (without the pregap) - the CD frame-counter
 * offset in winmm.c is tuned to this cut.
 * Messages: "progress <0..1> <message>", error "wrong-input game <reason>"; exit code 0 ok, 3 wrong input, 4 write error. */
#include "prepare.h"
#include "runtime/tables.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#ifndef _WIN32
#define _fseeki64 fseeko          /* off_t is 64-bit on the platforms we build for */
#endif

/* ------------------------------------------------------------ SHA-256 (verification) */
typedef struct { uint32_t h[8]; uint64_t n; uint8_t b[64]; size_t k; } Sha;
static const uint32_t SK[64] = {
 0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
 0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
 0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
 0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
 0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
 0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
 0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
 0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
#define ROR(x,n) (((x) >> (n)) | ((x) << (32 - (n))))
static void sha_blk(Sha *s, const uint8_t *p) {
    uint32_t w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4*i] << 24 | p[4*i+1] << 16 | p[4*i+2] << 8 | p[4*i+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i-15],7) ^ ROR(w[i-15],18) ^ (w[i-15] >> 3);
        uint32_t s1 = ROR(w[i-2],17) ^ ROR(w[i-2],19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    a=s->h[0]; b=s->h[1]; c=s->h[2]; d=s->h[3]; e=s->h[4]; f=s->h[5]; g=s->h[6]; h=s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (ROR(e,6) ^ ROR(e,11) ^ ROR(e,25)) + ((e & f) ^ (~e & g)) + SK[i] + w[i];
        uint32_t t2 = (ROR(a,2) ^ ROR(a,13) ^ ROR(a,22)) + ((a & b) ^ (a & c) ^ (b & c));
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    s->h[0]+=a; s->h[1]+=b; s->h[2]+=c; s->h[3]+=d; s->h[4]+=e; s->h[5]+=f; s->h[6]+=g; s->h[7]+=h;
}
void sha256_hex(const uint8_t *d, size_t n, char out[65]) {
    Sha s = {{0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19}, 0, {0}, 0};
    size_t i = 0;
    for (; i + 64 <= n; i += 64) sha_blk(&s, d + i);
    uint8_t t[128] = {0}; size_t r = n - i;
    memcpy(t, d + i, r); t[r] = 0x80;
    size_t L = r < 56 ? 64 : 128; uint64_t bits = (uint64_t)n * 8;
    for (int k = 0; k < 8; k++) t[L - 1 - k] = (uint8_t)(bits >> (8 * k));
    sha_blk(&s, t); if (L == 128) sha_blk(&s, t + 64);
    for (int k = 0; k < 8; k++) sprintf(out + 8 * k, "%08x", s.h[k]);
}

/* ------------------------------------------------------------ helpers */
void (*prepare_progress_cb)(double, const char *);
static void progress(double o, const char *m) {
    if (prepare_progress_cb) { prepare_progress_cb(o, m); return; }
    printf("progress %.2f %s\n", o, m); fflush(stdout);
}
static int64_t file_size(const char *p) { SDL_PathInfo i; return SDL_GetPathInfo(p, &i) ? (int64_t)i.size : -1; }
static const char *extension(const char *p) { const char *n = strrchr(p, '.'); const char *s = strrchr(p, '/'), *t = strrchr(p, '\\');
    if (t > s) s = t;
    return n && (!s || n > s) ? n + 1 : ""; }
static void folder_of(const char *p, char *o, size_t n) {
    SDL_strlcpy(o, p, n);
    char *s = strrchr(o, '/'), *t = strrchr(o, '\\'); if (t > s) s = t;
    if (s) s[1] = 0; else o[0] = 0;
}
/* Case-insensitive name lookup in a folder */
static bool find_in_folder(const char *folder, const char *name, char *o, size_t n) {
    int count = 0; bool b = false;
    char **l = SDL_GlobDirectory(folder, NULL, SDL_GLOB_CASEINSENSITIVE, &count);
    for (int i = 0; l && i < count; i++)
        if (!SDL_strcasecmp(l[i], name)) { SDL_snprintf(o, n, "%s%s%s", folder, (folder[0] && folder[strlen(folder) - 1] != '/' && folder[strlen(folder) - 1] != '\\') ? "/" : "", l[i]); b = true; break; }
    SDL_free(l);
    return b;
}

/* ------------------------------------------------------------ disc model */
#define TRACK_MAX 100
typedef struct {
    int no, audio;           /* audio: 1 = AUDIO */
    char file[1024];
    int sector_size;            /* 2352 or 2048 */
    int data_offset;          /* position of the user data inside a sector of a data track (16 / 24 / 0) */
    int64_t start, end;      /* sectors inside the file: [start, end) - start = INDEX 01 */
    int64_t i0;            /* INDEX 00 (-1 if absent) */
} Track;
static Track tracks[TRACK_MAX]; static int track_count;

static int msf(const char *s) { int m = 0, sn = 0, f = 0; sscanf(s, "%d:%d:%d", &m, &sn, &f); return (m * 60 + sn) * 75 + f; }

static bool read_cue(const char *path, char *reason, size_t reason_size) {
    FILE *f = fopen(path, "rb"); if (!f) { SDL_snprintf(reason, reason_size, "Cannot open %s", path); return false; }
    char folder[1024]; folder_of(path, folder, sizeof folder);
    char line[1200], file[1024] = ""; Track *c = NULL; track_count = 0;
    while (fgets(line, sizeof line, f)) {
        char *p = line; if (!strncmp(p, "\xEF\xBB\xBF", 3)) p += 3;   /* UTF-8 byte order mark */
        while (isspace((unsigned char)*p)) p++;
        if (!SDL_strncasecmp(p, "FILE", 4)) {
            char name[1024] = ""; char *q = strchr(p, '"');
            if (q) { char *r = strchr(q + 1, '"'); if (r) { *r = 0; SDL_strlcpy(name, q + 1, sizeof name); } }
            else sscanf(p + 4, " %1023s", name);
            if (!find_in_folder(folder[0] ? folder : ".", name, file, sizeof file)) SDL_snprintf(file, sizeof file, "%s%s", folder, name);
        } else if (!SDL_strncasecmp(p, "TRACK", 5) && track_count < TRACK_MAX) {
            c = &tracks[track_count++]; memset(c, 0, sizeof *c);
            char kind[32] = ""; sscanf(p + 5, "%d %31s", &c->no, kind);
            SDL_strlcpy(c->file, file, sizeof c->file);
            c->audio = !SDL_strcasecmp(kind, "AUDIO");
            c->sector_size = strstr(kind, "2048") ? 2048 : 2352;
            c->data_offset = c->sector_size == 2048 ? 0 : (SDL_strncasecmp(kind, "MODE2", 5) ? 16 : 24);
            c->i0 = -1; c->start = -1;
        } else if (!SDL_strncasecmp(p, "INDEX", 5) && c) {
            int k = 0; char t[32] = ""; sscanf(p + 5, "%d %31s", &k, t);
            if (k == 0) c->i0 = msf(t); else if (k == 1) c->start = msf(t);
        }
    }
    fclose(f);
    /* ends: the next track's INDEX 00 in the same file (else 01), otherwise end of file */
    for (int i = 0; i < track_count; i++) {
        if (tracks[i].start < 0) { SDL_snprintf(reason, reason_size, "Track %d has no INDEX 01", tracks[i].no); return false; }
        if (i + 1 < track_count && !strcmp(tracks[i + 1].file, tracks[i].file))
            tracks[i].end = tracks[i + 1].i0 >= 0 ? tracks[i + 1].i0 : tracks[i + 1].start;
        else {
            int64_t b = file_size(tracks[i].file);
            if (b < 0) { SDL_snprintf(reason, reason_size, "Missing file %s", tracks[i].file); return false; }
            tracks[i].end = b / tracks[i].sector_size;
        }
    }
    if (!track_count) SDL_snprintf(reason, reason_size, "No tracks listed in %s", path);
    return track_count > 0;
}

static bool read_ccd(const char *path, char *reason, size_t reason_size) {
    /* use the same-named .cue next to it if there is one */
    char alt[1100]; SDL_strlcpy(alt, path, sizeof alt); char *u = strrchr(alt, '.');
    if (u) { strcpy(u, ".cue"); if (file_size(alt) > 0) return read_cue(alt, reason, reason_size); }
    FILE *f = fopen(path, "rb"); if (!f) { SDL_snprintf(reason, reason_size, "Cannot open %s", path); return false; }
    char img[1100]; SDL_strlcpy(img, path, sizeof img); u = strrchr(img, '.'); if (u) strcpy(u, ".img");
    if (file_size(img) < 0) { fclose(f); SDL_snprintf(reason, reason_size, "The .img file next to the .ccd is missing"); return false; }
    char line[512]; Track *c = NULL; track_count = 0;
    while (fgets(line, sizeof line, f)) {
        int n;
        if (sscanf(line, "[TRACK %d]", &n) == 1 && track_count < TRACK_MAX) {
            c = &tracks[track_count++]; memset(c, 0, sizeof *c); c->no = n; c->i0 = -1; c->start = -1;
            SDL_strlcpy(c->file, img, sizeof c->file); c->sector_size = 2352; c->data_offset = 16;
        } else if (c && sscanf(line, "MODE=%d", &n) == 1) { c->audio = n == 0; c->data_offset = n == 2 ? 24 : 16; }
        else if (c && sscanf(line, "INDEX 0=%d", &n) == 1) c->i0 = n;
        else if (c && sscanf(line, "INDEX 1=%d", &n) == 1) c->start = n;
    }
    fclose(f);
    int64_t total = file_size(img) / 2352;
    for (int i = 0; i < track_count; i++)
        tracks[i].end = i + 1 < track_count ? (tracks[i + 1].i0 >= 0 ? tracks[i + 1].i0 : tracks[i + 1].start) : total;
    if (!track_count) SDL_snprintf(reason, reason_size, "No tracks listed in %s", path);
    return track_count > 0;
}

/* single image file (.iso / .img / .bin): infer the sector format from the ISO9660 signature */
static bool read_single(const char *path, char *reason, size_t reason_size) {
    FILE *f = fopen(path, "rb"); if (!f) { SDL_snprintf(reason, reason_size, "Cannot open %s", path); return false; }
    uint8_t b[8]; int format = 0;
    if (!fseek(f, 16 * 2048 + 1, SEEK_SET) && fread(b, 1, 5, f) == 5 && !memcmp(b, "CD001", 5)) format = 2048;
    else if (!fseek(f, 16 * 2352 + 16 + 1, SEEK_SET) && fread(b, 1, 5, f) == 5 && !memcmp(b, "CD001", 5)) format = 2352;
    fclose(f);
    if (!format) { SDL_snprintf(reason, reason_size, "Not a CD image (no ISO 9660 data track found)"); return false; }
    track_count = 1; memset(tracks, 0, sizeof tracks[0]);
    tracks[0].no = 1; SDL_strlcpy(tracks[0].file, path, sizeof tracks[0].file); tracks[0].sector_size = format; tracks[0].data_offset = format == 2048 ? 0 : 16;
    tracks[0].i0 = -1; tracks[0].end = file_size(path) / format;
    return true;
}

/* ------------------------------------------------------------ ISO9660 */
static FILE *vf; static Track *vi;
static bool read_sector(uint32_t lba, uint8_t *o) {
    int64_t s = vi->start + lba;   /* data track INDEX 01 = file system LBA 0 */
    if (_fseeki64(vf, s * vi->sector_size + vi->data_offset, SEEK_SET)) return false;
    return fread(o, 1, 2048, vf) == 2048;
}
typedef struct { char name[64]; uint32_t lba, size; } IsoEntry;
static int read_dir(uint32_t lba, uint32_t size, IsoEntry *o, int max_entries) {
    int n = 0; uint8_t s[2048];
    for (uint32_t k = 0; k < (size + 2047) / 2048; k++) {
        if (!read_sector(lba + k, s)) return -1;
        for (int p = 0; p < 2048 && s[p];) {
            int l = s[p];
            if (p + l > 2048 || l < 34) break;
            int nl = s[p + 32];
            if (!(nl == 1 && (s[p + 33] == 0 || s[p + 33] == 1)) && n < max_entries) {
                IsoEntry *g = &o[n++];
                int m = nl < 63 ? nl : 63; memcpy(g->name, s + p + 33, m); g->name[m] = 0;
                char *sc = strchr(g->name, ';'); if (sc) *sc = 0;
                if (s[p + 25] & 2) { size_t L = strlen(g->name); if (L < 62) { g->name[L] = '/'; g->name[L + 1] = 0; } }
                memcpy(&g->lba, s + p + 2, 4); memcpy(&g->size, s + p + 10, 4);
            }
            p += l;
        }
    }
    return n;
}
static uint8_t *iso_read_file(const IsoEntry *g) {
    uint8_t *d = malloc(g->size + 2048), s[2048];
    if (!d) return NULL;
    for (uint32_t k = 0; k * 2048 < g->size; k++) {
        if (!read_sector(g->lba + k, s)) { free(d); return NULL; }
        memcpy(d + k * 2048, s, 2048);
    }
    return d;
}

/* ------------------------------------------------------------ folder input */
static bool folder_assets(const char *path, char *o, size_t n) {
    char a[1100];
    if (find_in_folder(path, "ASSETS", a, sizeof a) && find_in_folder(a, "PITFALL.EXE", o, n)) { SDL_strlcpy(o, a, n); return true; }
    if (find_in_folder(path, "PITFALL.EXE", a, sizeof a)) { SDL_strlcpy(o, path, n); return true; }
    return false;
}

/* ------------------------------------------------------------ writing */
static bool write_all(const char *p, const void *d, size_t n) {
    SDL_IOStream *s = SDL_IOFromFile(p, "wb"); if (!s) return false;
    bool ok = SDL_WriteIO(s, d, n) == n; return SDL_CloseIO(s) && ok;
}
static bool write_wav(const char *p, Track *z) {
    FILE *g = fopen(z->file, "rb"); if (!g) return false;
    FILE *o = fopen(p, "wb"); if (!o) { fclose(g); return false; }
    uint32_t pcm_bytes = (uint32_t)((z->end - z->start) * 2352);
    uint8_t h[44] = "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0\x44\xac\0\0\x10\xb1\x02\0\x04\0\x10\0data";
    uint32_t r = pcm_bytes + 36; memcpy(h + 4, &r, 4); memcpy(h + 40, &pcm_bytes, 4);
    bool ok = fwrite(h, 1, 44, o) == 44 && !_fseeki64(g, z->start * 2352, SEEK_SET);
    static uint8_t buffer[2352 * 64];
    for (uint32_t remaining = pcm_bytes; ok && remaining;) {
        uint32_t k = remaining < sizeof buffer ? remaining : (uint32_t)sizeof buffer;
        ok = fread(buffer, 1, k, g) == k && fwrite(buffer, 1, k, o) == k;
        remaining -= k;
    }
    fclose(g);
    return !fclose(o) && ok;
}

/* ------------------------------------------------------------ main flow */
static char g_data_dir[1024];
const char *data_dir(void) {
    if (g_data_dir[0]) return g_data_dir;
    const char *e = SDL_getenv("RECOMPLAUNCHER_DATA");
    if (e && *e) SDL_snprintf(g_data_dir, sizeof g_data_dir, "%s", e);
#ifdef __APPLE__
    else {      /* the app bundle must stay untouched: ~/Library/Application Support/Xibalba */
        char *p = SDL_GetPrefPath(NULL, "Xibalba"); SDL_strlcpy(g_data_dir, p ? p : ".", sizeof g_data_dir); SDL_free(p);
    }
#else
    else { const char *b = SDL_GetBasePath(); SDL_snprintf(g_data_dir, sizeof g_data_dir, "%srecompdata", b ? b : ""); }
#endif
    size_t L = strlen(g_data_dir); while (L && (g_data_dir[L - 1] == '/' || g_data_dir[L - 1] == '\\')) g_data_dir[--L] = 0;
    SDL_CreateDirectory(g_data_dir);
    return g_data_dir;
}

/* Resolve the input: fills the track table, or gives the assets path for a folder input. */
static int resolve_input(const char *path, char *folder, size_t kn, char *reason, size_t reason_size) {
    folder[0] = 0;
    SDL_PathInfo pi;
    if (!path || !SDL_GetPathInfo(path, &pi)) { SDL_snprintf(reason, reason_size, "Choose your Pitfall CD image (.cue, .ccd or .iso) or the CD's folder."); return 3; }
    if (pi.type == SDL_PATHTYPE_DIRECTORY) {
        if (!folder_assets(path, folder, kn)) { SDL_snprintf(reason, reason_size, "No ASSETS\\PITFALL.EXE in this folder. Choose the Pitfall CD or a copy of it."); return 3; }
        track_count = 0; return 0;
    }
    const char *u = extension(path); bool ok;
    if (!SDL_strcasecmp(u, "cue")) ok = read_cue(path, reason, reason_size);
    else if (!SDL_strcasecmp(u, "ccd")) ok = read_ccd(path, reason, reason_size);
    else if (!SDL_strcasecmp(u, "img") || !SDL_strcasecmp(u, "bin") || !SDL_strcasecmp(u, "iso")) {
        /* if there is a .cue/.ccd next to the .img/.bin, use it for the music */
        char alt[1100]; SDL_strlcpy(alt, path, sizeof alt); char *n = strrchr(alt, '.');
        strcpy(n, ".cue"); if (file_size(alt) > 0) ok = read_cue(alt, reason, reason_size);
        else { strcpy(n, ".ccd"); ok = file_size(alt) > 0 ? read_ccd(alt, reason, reason_size) : read_single(path, reason, reason_size); }
    } else if (!SDL_strcasecmp(u, "zip") || !SDL_strcasecmp(u, "7z") || !SDL_strcasecmp(u, "rar")) {
        SDL_snprintf(reason, reason_size, "Please extract the archive first, then choose the .cue/.ccd/.iso file inside it."); return 3;
    } else { SDL_snprintf(reason, reason_size, "Unsupported file type .%s (use .cue, .ccd, .iso or a folder)", u); return 3; }
    if (!ok) return 3;
    if (tracks[0].audio) { SDL_snprintf(reason, reason_size, "Track 1 is audio: this is not the Pitfall PC CD"); return 3; }
    return 0;
}

static int check_exe(const uint8_t *d, size_t n, char *reason, size_t reason_size) {
    char h[65]; sha256_hex(d, n, h);
    if (strcmp(h, EXE_SHA256)) {
        SDL_snprintf(reason, reason_size, "PITFALL.EXE is a different version (SHA-256 %.16s...). Supported: the US Windows 95 CD.", h);
        return 3;
    }
    return 0;
}

static int run_prepare(const char *game, bool identify_only, char *reason, size_t reason_size) {
    char folder[1100];
    int r = resolve_input(game, folder, sizeof folder, reason, reason_size); if (r) return r;
    const char *data = data_dir();
    char dest[1200], tmp[1200], assets_dir[1300], audio_dir[1300];
    SDL_snprintf(dest, sizeof dest, "%s/game", data);
    SDL_snprintf(tmp, sizeof tmp, "%s/game.tmp", data);
    if (!identify_only) { SDL_RemovePath(tmp); SDL_CreateDirectory(tmp); }
    SDL_snprintf(assets_dir, sizeof assets_dir, "%s/ASSETS", tmp);
    SDL_snprintf(audio_dir, sizeof audio_dir, "%s/cdaudio", tmp);
    if (!identify_only) { SDL_CreateDirectory(assets_dir); SDL_CreateDirectory(audio_dir); }
    int audio_tracks = 0, written = 0;

    if (folder[0]) {   /* folder input: copy the files */
        char exe[1300]; SDL_snprintf(exe, sizeof exe, "%s/PITFALL.EXE", folder);
        if (!find_in_folder(folder, "PITFALL.EXE", exe, sizeof exe)) { SDL_snprintf(reason, reason_size, "PITFALL.EXE not found"); return 3; }
        size_t n; uint8_t *d = SDL_LoadFile(exe, &n);
        if (!d) { SDL_snprintf(reason, reason_size, "Cannot read PITFALL.EXE"); return 3; }
        r = check_exe(d, n, reason, reason_size); SDL_free(d); if (r) return r;
        if (identify_only) { SDL_snprintf(reason, reason_size, "Pitfall: The Mayan Adventure (Windows 95, US) — folder copy, no CD music"); return 0; }
        int count = 0; char **l = SDL_GlobDirectory(folder, NULL, 0, &count);
        for (int i = 0; l && i < count; i++) {
            char k[1400], h[1400]; SDL_snprintf(k, sizeof k, "%s/%s", folder, l[i]); SDL_snprintf(h, sizeof h, "%s/%s", assets_dir, l[i]);
            SDL_PathInfo pi; if (!SDL_GetPathInfo(k, &pi) || pi.type != SDL_PATHTYPE_FILE) continue;
            if (!SDL_CopyFile(k, h)) { SDL_free(l); printf("Could not write to %s (%s)\n", assets_dir, SDL_GetError()); return 4; }
            progress(0.1 + 0.8 * (i + 1) / count, l[i]); written++;
        }
        SDL_free(l);
    } else {           /* image: ASSETS from ISO9660, then the audio tracks */
        vi = &tracks[0]; vf = fopen(vi->file, "rb");
        if (!vf) { SDL_snprintf(reason, reason_size, "Cannot open %s", vi->file); return 3; }
        uint8_t pvd[2048];
        if (!read_sector(16, pvd) || memcmp(pvd + 1, "CD001", 5)) { fclose(vf); SDL_snprintf(reason, reason_size, "Data track is not ISO 9660"); return 3; }
        uint32_t root_lba, root_size; memcpy(&root_lba, pvd + 156 + 2, 4); memcpy(&root_size, pvd + 156 + 10, 4);
        static IsoEntry root[256], assets[512];
        int nroot = read_dir(root_lba, root_size, root, 256), nassets = -1;
        for (int i = 0; i < nroot; i++)
            if (!SDL_strcasecmp(root[i].name, "ASSETS/")) nassets = read_dir(root[i].lba, root[i].size, assets, 512);
        if (nassets <= 0) { fclose(vf); SDL_snprintf(reason, reason_size, "No ASSETS folder on this disc: not the Pitfall CD"); return 3; }
        int exe_idx = -1; for (int i = 0; i < nassets; i++) if (!SDL_strcasecmp(assets[i].name, "PITFALL.EXE")) exe_idx = i;
        if (exe_idx < 0) { fclose(vf); SDL_snprintf(reason, reason_size, "No PITFALL.EXE on this disc"); return 3; }
        uint8_t *exe = iso_read_file(&assets[exe_idx]);
        r = exe ? check_exe(exe, assets[exe_idx].size, reason, reason_size) : 3; free(exe);
        if (r) { fclose(vf); if (!exe) SDL_snprintf(reason, reason_size, "Cannot read PITFALL.EXE from the image"); return r; }
        for (int i = 1; i < track_count; i++) audio_tracks += tracks[i].audio;
        if (identify_only) {
            fclose(vf);
            SDL_snprintf(reason, reason_size, "Pitfall: The Mayan Adventure (Windows 95, US), %d music tracks", audio_tracks);
            return 0;
        }
        for (int i = 0; i < nassets; i++) {
            if (strchr(assets[i].name, '/')) continue;
            uint8_t *d = iso_read_file(&assets[i]); char h[1400]; SDL_snprintf(h, sizeof h, "%s/%s", assets_dir, assets[i].name);
            if (!d || !write_all(h, d, assets[i].size)) { free(d); fclose(vf); printf("Could not write to %s\n", assets_dir); return 4; }
            free(d); written++;
            progress(0.05 + 0.15 * (i + 1) / nassets, assets[i].name);
        }
        fclose(vf);
        int64_t total = 0, done = 0;
        for (int i = 1; i < track_count; i++) if (tracks[i].audio) total += tracks[i].end - tracks[i].start;
        for (int i = 1; i < track_count; i++) {
            if (!tracks[i].audio) continue;
            char h[1400], m[64]; SDL_snprintf(h, sizeof h, "%s/track%02d.wav", audio_dir, tracks[i].no);
            if (!write_wav(h, &tracks[i])) { printf("Could not write to %s\n", audio_dir); return 4; }
            done += tracks[i].end - tracks[i].start;
            SDL_snprintf(m, sizeof m, "Music track %d", tracks[i].no);
            progress(0.2 + 0.78 * (double)done / (total ? total : 1), m);
        }
    }
    if (!written) { SDL_snprintf(reason, reason_size, "Nothing was copied"); return 3; }
    /* remove the old install and put the new one in place (a scanner may lock it: retry a few times) */
    char old_dir[1300]; SDL_snprintf(old_dir, sizeof old_dir, "%s/game.old", data);
    SDL_RenamePath(dest, old_dir);
    bool moved = false;
    for (int d = 0; d < 40 && !(moved = SDL_RenamePath(tmp, dest)); d++) SDL_Delay(100);
    if (!moved) { printf("Could not move %s to %s (%s)\n", tmp, dest, SDL_GetError()); SDL_RenamePath(old_dir, dest); return 4; }
    /* delete game.old (only the layout we wrote: files in ASSETS and cdaudio) */
    const char *alt[] = { "ASSETS", "cdaudio" };
    for (int k = 0; k < 2; k++) {
        char d[1400]; SDL_snprintf(d, sizeof d, "%s/%s", old_dir, alt[k]);
        int count = 0; char **l = SDL_GlobDirectory(d, NULL, 0, &count);
        for (int i = 0; l && i < count; i++) { char p[1600]; SDL_snprintf(p, sizeof p, "%s/%s", d, l[i]); SDL_RemovePath(p); }
        SDL_free(l); SDL_RemovePath(d);
    }
    SDL_RemovePath(old_dir);
    SDL_snprintf(reason, reason_size, audio_tracks ? "Ready" : "Ready (no CD music in this copy)");
    return 0;
}

static int arg_value(int argc, char **argv, const char *name, const char **deger) {
    size_t n = strlen(name);
    for (int i = 1; i < argc; i++) if (!strncmp(argv[i], name, n) && argv[i][n] == '=') { *deger = argv[i] + n + 1; return 1; }
    return 0;
}
static int has_flag(int argc, char **argv, const char *name) { for (int i = 1; i < argc; i++) if (!strcmp(argv[i], name)) return 1; return 0; }

int prepare_run(const char *game, char *reason, size_t reason_size) { return run_prepare(game, false, reason, reason_size); }

int prepare_command(int argc, char **argv) {
    int h = has_flag(argc, argv, "--prepare"), t = has_flag(argc, argv, "--identify");
    if (!h && !t) return -1;
    const char *game = NULL; arg_value(argc, argv, "--game", &game);
    char reason[512];
    /* already set up: finish at once, also when the launcher passes the kept copy again after an update */
    if (h && game_is_ready()) { progress(1, "Already built"); return 0; }
    progress(0.02, "Reading your copy");
    int r = run_prepare(game, t != 0, reason, sizeof reason);
    if (r == 3) { printf("wrong-input game %s\n", reason); return 3; }
    if (r) return r;
    if (t) printf("identified game %s\n", reason); else progress(1, reason);
    return 0;
}

bool game_is_ready(void) {
    char p[1300]; SDL_snprintf(p, sizeof p, "%s/game/ASSETS/PITFALL.EXE", data_dir());
    return file_size(p) > 0;
}
