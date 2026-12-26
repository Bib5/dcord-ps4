// SPDX-License-Identifier: AGPL-3.0-or-later
#include "dcord_test.h"
#include "files.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <cJSON.h>

#include "chat.h"
#include "http.h"
#include "leaving.h"
#include "log.h"
#include "prefs.h"
#include "tls.h"

#define GALLERY "/user/av_contents/"
#define SHARED "/NPXS20001/" // the console's app that saves the captures
#define VOICE_NOTE "/data/ps4-discord" DCORD_SPACE "-ui/voice-message" // recorded by the app; deleted after it is sent
#define FONTS "/preinst/common/font/" // the console's own, which a game cannot read
#define ITEMS_MAX 3000
#ifndef WATCH_US // the test does not wait
#define WATCH_US 1000000
#endif
#define FILES_MAX 10
#define IMAGE_MAX (24 * 1024 * 1024)

const char *files_program = "";
static char base[128];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static const char *str(const cJSON *o, const char *key) { return cJSON_GetStringValue(cJSON_GetObjectItem(o, key)); }

// On the disk, a path from the API. NULL: not allowed (our session, "..", anything but the user's
// files).
static const char *real(const char *path, char out[1024])
{
    static const char *const allowed[] = {GALLERY, "/mnt/usb", "/data/", NULL};
    if (!path || strstr(path, "/.") || strstr(path, "//") || strncmp(path, "/data/ps4-discord/", 18) == 0) return NULL;
    for (int i = 0; allowed[i]; i++)
        if (strncmp(path, allowed[i], strlen(allowed[i])) == 0 || strcmp(path, "/data") == 0)
            return snprintf(out, 1024, "%s%s", base, path) < 1024 ? out : NULL;
    return NULL;
}

static const char *kind_of(const char *name)
{
    static const char *const kinds[][2] = {{"jpg", "image"}, {"jpeg", "image"}, {"png", "image"}, {"gif", "image"}, {"webp", "image"},
                                           {"mp4", "video"}, {"webm", "video"}, {"mov", "video"}, {"mkv", "video"},
                                           {"mp3", "audio"}, {"ogg", "audio"}, {"wav", "audio"}, {"m4a", "audio"}, {"flac", "audio"}};
    const char *dot = strrchr(name, '.');
    for (size_t i = 0; dot && i < sizeof kinds / sizeof *kinds; i++)
        if (strcasecmp(dot + 1, kinds[i][0]) == 0) return kinds[i][1];
    return "file";
}

// ---- the gallery: <kind>/NPXS20001/<game>/<three digits>/<YYYYMMDD_HHMMSS_nr>.jpg

// The game's name, from its record (param.sfo); without one, the title ID.
static void game_name(const char *title, char *out, size_t cap)
{
    snprintf(out, cap, "%s", strcmp(title, "DCPS00001") == 0 ? "Dcord" : strcmp(title, "IFPS00001") == 0 ? "Orbita" : strcmp(title, "NPXS20001") == 0 ? "PS4" : title);
    char path[256];
    static const char *const places[] = {"/system_data/priv/appmeta/%s/param.sfo", "/user/appmeta/%s/param.sfo"};
    unsigned char sfo[8192];
    ssize_t n = -1;
    for (int i = 0; i < 2 && n < 20; i++) {
        char at[128];
        snprintf(at, sizeof at, places[i], title);
        snprintf(path, sizeof path, "%s%s", base, at);
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        n = read(fd, sfo, sizeof sfo - 1);
        close(fd);
    }
    if (n < 20 || memcmp(sfo, "\0PSF", 4) != 0) return;
    sfo[n] = 0;
    uint32_t keys, data, count;
    memcpy(&keys, sfo + 8, 4), memcpy(&data, sfo + 12, 4), memcpy(&count, sfo + 16, 4);
    for (uint32_t i = 0; i < count && 20 + 16 * (i + 1) <= (uint32_t)n; i++) {
        uint16_t key;
        uint32_t at;
        memcpy(&key, sfo + 20 + 16 * i, 2), memcpy(&at, sfo + 20 + 16 * i + 12, 4);
        if (keys + key < (uint32_t)n && data + at < (uint32_t)n && strcmp((char *)sfo + keys + key, "TITLE") == 0)
            snprintf(out, cap, "%s", (char *)sfo + data + at);
    }
}

// "20261223_202508_…" -> "23 Dec 2026, 20:25"
static void when_of(const char *name, char out[40])
{
    static const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int y, mo, d, h, mi;
    out[0] = 0;
    if (sscanf(name, "%4d%2d%2d_%2d%2d", &y, &mo, &d, &h, &mi) == 5 && mo >= 1 && mo <= 12)
        snprintf(out, 40, "%d %s %d, %02d:%02d", d, months[mo - 1], y, h, mi);
}

// The console's thumbnail for a capture; its path in the API, or "" if there is none.
static void thumb_of(const char *path, char out[640])
{
    char at[1024];
    struct stat st;
    out[0] = 0;
    if (strncmp(path, GALLERY, sizeof GALLERY - 1) != 0) return;
    snprintf(out, 640, GALLERY "thumbnails/%s.jpg", path + sizeof GALLERY - 1);
    if (!real(out, at) || stat(at, &st) != 0) out[0] = 0;
}

typedef struct {
    char name[96], path[256], title[16];
    long long size;
} shot;
static int newest_first(const void *a, const void *b) { return strcmp(((const shot *)b)->name, ((const shot *)a)->name); }

// A game's captures newer than after (by name, which is the time); since: only from the folders
// changed since then. Returns how many are in out.
static int shots_of(const char *what, const char *title, const char *after, time_t since, shot *out, int max)
{
    char dir[256], at[1024];
    int n = 0;
    struct stat st;
    snprintf(dir, sizeof dir, GALLERY "%s" SHARED "%s", what, title);
    snprintf(at, sizeof at, "%s%s", base, dir);
    DIR *d = opendir(at);
    for (struct dirent *e; d && (e = readdir(d));) {
        if (e->d_name[0] == '.' || strlen(e->d_name) > 16) continue;
        char sub[1024];
        snprintf(sub, sizeof sub, "%s/%s", at, e->d_name);
        if (stat(sub, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_mtime < since) continue;
        DIR *in = opendir(sub);
        for (struct dirent *f; in && (f = readdir(in)) && n < max;) {
            if (strcmp(kind_of(f->d_name), what[0] == 'p' ? "image" : "video") != 0 || strcmp(f->d_name, after) <= 0 ||
                strlen(f->d_name) >= sizeof out->name) continue;
            shot *s = &out[n];
            char file[1300];
            snprintf(file, sizeof file, "%s/%s", sub, f->d_name);
            if (stat(file, &st) != 0 || st.st_size == 0) continue;
            snprintf(s->name, sizeof s->name, "%s", f->d_name);
            snprintf(s->path, sizeof s->path, "%s/%s/%s", dir, e->d_name, f->d_name);
            snprintf(s->title, sizeof s->title, "%s", title);
            s->size = st.st_size;
            n++;
        }
        if (in) closedir(in);
    }
    if (d) closedir(d);
    return n;
}

static int gallery(const char *what, cJSON *items)
{
    char at[1024];
    snprintf(at, sizeof at, "%s" GALLERY "%s" SHARED, base, what);
    shot *all = calloc(ITEMS_MAX, sizeof *all);
    DIR *d = all ? opendir(at) : NULL;
    int n = 0;
    for (struct dirent *e; d && (e = readdir(d));)
        if (e->d_name[0] != '.' && strlen(e->d_name) < sizeof all->title)
            n += shots_of(what, e->d_name, "", 0, all + n, ITEMS_MAX - n);
    if (all) qsort(all, (size_t)n, sizeof *all, newest_first);
    struct { char title[16], name[96]; } known[64];
    int knowns = 0;
    for (int i = 0; i < n; i++) {
        int k = 0;
        while (k < knowns && strcmp(known[k].title, all[i].title) != 0) k++;
        if (k == knowns && knowns < 64) {
            strcpy(known[k].title, all[i].title);
            game_name(all[i].title, known[k].name, sizeof known[k].name);
            knowns++;
        }
        char when[40], thumb[640];
        when_of(all[i].name, when);
        thumb_of(all[i].path, thumb);
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", all[i].name);
        cJSON_AddStringToObject(o, "path", all[i].path);
        cJSON_AddStringToObject(o, "kind", what[0] == 'p' ? "image" : "video");
        cJSON_AddNumberToObject(o, "size", (double)all[i].size);
        cJSON_AddStringToObject(o, "when", when);
        cJSON_AddStringToObject(o, "game", k < 64 ? known[k].name : all[i].title);
        cJSON_AddStringToObject(o, "thumb", thumb);
        cJSON_AddItemToArray(items, o);
    }
    if (d) closedir(d);
    free(all);
    return d ? 0 : -1;
}

// ---- the folders

typedef struct { char *name; long long size; int folder; } entry;
static int by_name(const void *a, const void *b)
{
    const entry *x = a, *y = b;
    return x->folder != y->folder ? y->folder - x->folder : strcasecmp(x->name, y->name);
}

static int folder(const char *path, cJSON *items)
{
    char at[1024];
    if (!real(path, at)) return -1;
    DIR *d = opendir(at);
    if (!d) return -1;
    entry *all = calloc(ITEMS_MAX, sizeof *all);
    int n = 0;
    for (struct dirent *e; all && n < ITEMS_MAX && (e = readdir(d));) {
        if (e->d_name[0] == '.' || (strcmp(path, "/data") == 0 && strcmp(e->d_name, "ps4-discord") == 0)) continue;
        char file[1300];
        struct stat st;
        snprintf(file, sizeof file, "%s/%s", at, e->d_name);
        if (stat(file, &st) != 0 || !(S_ISDIR(st.st_mode) || S_ISREG(st.st_mode))) continue;
        all[n++] = (entry){strdup(e->d_name), st.st_size, S_ISDIR(st.st_mode)};
    }
    closedir(d);
    if (all) qsort(all, (size_t)n, sizeof *all, by_name);
    for (int i = 0; i < n; i++) {
        char full[1024];
        snprintf(full, sizeof full, "%s/%s", path, all[i].name);
        cJSON *o = cJSON_CreateObject();
        const char *kind = all[i].folder ? "folder" : kind_of(all[i].name);
        cJSON_AddStringToObject(o, "name", all[i].name);
        cJSON_AddStringToObject(o, "path", full);
        cJSON_AddStringToObject(o, "kind", kind);
        cJSON_AddNumberToObject(o, "size", (double)all[i].size);
        // Small pictures show themselves; large ones are not decoded just for a thumbnail.
        cJSON_AddStringToObject(o, "thumb", strcmp(kind, "image") == 0 && all[i].size < 4 * 1024 * 1024 ? full : "");
        cJSON_AddItemToArray(items, o);
        free(all[i].name);
    }
    free(all);
    return 0;
}

static void place(cJSON *items, const char *name, const char *path)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", name);
    cJSON_AddStringToObject(o, "path", path);
    cJSON_AddStringToObject(o, "kind", "folder");
    cJSON_AddItemToArray(items, o);
}

char *files_list(const char *at, const char *channel)
{
    cJSON *out = cJSON_CreateObject(), *items = cJSON_AddArrayToObject(out, "items");
    int rc = 0;
    if (!at || !*at) {
        place(items, "Screenshots", "shots:");
        place(items, "Videos", "videos:");
        for (int i = 0; i < 8; i++) { // a USB drive taken out leaves an empty folder
            char path[1024], name[16];
            snprintf(path, sizeof path, "%s/mnt/usb%d", base, i);
            DIR *d = opendir(path);
            int any = 0;
            for (struct dirent *e; d && !any && (e = readdir(d));) any = e->d_name[0] != '.';
            if (d) closedir(d);
            snprintf(name, sizeof name, "USB %d", i + 1);
            if (any) place(items, name, path + strlen(base));
        }
        place(items, "Storage", "/data");
    } else if (strcmp(at, "shots:") == 0 || strcmp(at, "videos:") == 0) {
        rc = gallery(at[0] == 's' ? "photo" : "video", items);
    } else {
        rc = folder(at, items);
    }
    cJSON_AddNumberToObject(out, "limit", chat_upload_limit(channel));
    cJSON_AddBoolToObject(out, "denied", rc != 0);
    char *text = cJSON_PrintUnformatted(out);
    cJSON_Delete(out);
    return text;
}

char *files_read(const char *path, size_t *len)
{
    char at[1024];
    struct stat st;
    const char *font = path && strncmp(path, FONTS, strlen(FONTS)) == 0 ? path + strlen(FONTS) : NULL;
    if (font ? strchr(font, '/') || snprintf(at, sizeof at, "%s%s", base, path) >= (int)sizeof at
             : strcmp(kind_of(path ? path : ""), "image") != 0 || !real(path, at)) return NULL;
    if (stat(at, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size > IMAGE_MAX) return NULL;
    int fd = open(at, O_RDONLY);
    char *out = fd >= 0 ? malloc((size_t)st.st_size + 1) : NULL;
    ssize_t n = 0;
    for (*len = 0; out && *len < (size_t)st.st_size && (n = read(fd, out + *len, (size_t)st.st_size - *len)) > 0;) *len += (size_t)n;
    if (fd >= 0) close(fd);
    if (out && *len == (size_t)st.st_size) return out;
    free(out);
    return NULL;
}

// ---- the upload

enum { WAITING, SENDING, DONE, FAILED };
typedef struct {
    int id, n;
    cJSON *in; // the app's request; the paths and names live as long as it does
    struct { const char *path; long long size; } f[FILES_MAX];
    long long total, before; // before: the files already uploaded
    _Atomic long long sent;
    _Atomic int state;
    char error[160];
} job;
static job jobs[8];
static int next_id = 1, working;

static int progress(void *ctx, long long sent)
{
    job *j = ctx;
    j->sent = j->before + sent;
    return 1;
}

static const char *base_name(const char *path) { return strrchr(path, '/') ? strrchr(path, '/') + 1 : path; }

static const char *type_of(const char *name)
{
    const char *dot = strrchr(name, '.'), *kind = kind_of(name);
    if (dot && strcasecmp(dot, ".ogg") == 0) return "audio/ogg";
    if (dot && strcasecmp(dot, ".png") == 0) return "image/png";
    if (dot && strcasecmp(dot, ".mp4") == 0) return "video/mp4";
    return strcmp(kind, "image") == 0 && dot && strncasecmp(dot, ".jp", 3) == 0 ? "image/jpeg" : "application/octet-stream";
}

// What Discord answered, in short, for the user.
static void explain(job *j, const http_response *r, const char *what)
{
    cJSON *body = r->body ? cJSON_Parse(r->body) : NULL;
    const char *why = str(body, "message");
    LOG("files: %s, HTTP %d, code %d", what, r->status, (int)cJSON_GetNumberValue(cJSON_GetObjectItem(body, "code")));
    snprintf(j->error, sizeof j->error, "%s", r->status < 0  ? "Could not reach Discord."
                                              : why && *why ? why
                                                            : "Discord did not accept the file.");
    cJSON_Delete(body);
}

static http_response ask(const char *path, cJSON *body)
{
    char token[256];
    char *text = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);
    chat_token(token, sizeof token);
    http_response r = http_request("POST", path, text, token);
    memset(token, 0, sizeof token);
    free(text);
    return r;
}

static int send_job(job *j)
{
    const char *channel = str(j->in, "channel"), *content = str(j->in, "content"), *reply_to = str(j->in, "reply_to"),
               *waveform = str(j->in, "waveform");
    char path[80];
    int rc = -1;
    // 1. Discord gives one address for each file.
    cJSON *b = cJSON_CreateObject(), *files = cJSON_AddArrayToObject(b, "files");
    for (int i = 0; i < j->n; i++) {
        cJSON *f = cJSON_CreateObject();
        char id[4];
        snprintf(id, sizeof id, "%d", i);
        cJSON_AddStringToObject(f, "id", id);
        cJSON_AddStringToObject(f, "filename", waveform ? "voice-message.ogg" : base_name(j->f[i].path));
        cJSON_AddNumberToObject(f, "file_size", (double)j->f[i].size);
        cJSON_AddItemToArray(files, f);
    }
    snprintf(path, sizeof path, "/channels/%s/attachments", channel);
    http_response r = ask(path, b);
    cJSON *got = r.status == 200 ? cJSON_Parse(r.body) : NULL, *slots = cJSON_GetObjectItem(got, "attachments");
    if (cJSON_GetArraySize(slots) != j->n) {
        explain(j, &r, "gave no addresses");
        free(r.body);
        cJSON_Delete(got);
        return -1;
    }
    free(r.body);
    // 2. The files, one by one.
    char *text = chat_message_json(channel, content ? content : "", str(j->in, "nonce"), NULL, reply_to);
    cJSON *msg = cJSON_Parse(text), *list = cJSON_AddArrayToObject(msg, "attachments");
    free(text);
    int ok = 1;
    for (int i = 0; ok && i < j->n; i++) {
        cJSON *slot = cJSON_GetArrayItem(slots, i), *a = cJSON_CreateObject();
        const char *url = str(slot, "upload_url"), *stored = str(slot, "upload_filename"), *name = base_name(j->f[i].path);
        char at[1024], id[4];
        int fd = url && stored && real(j->f[i].path, at) ? open(at, O_RDONLY) : -1;
        const int status = fd >= 0 ? http_put_file(url, type_of(name), fd, j->f[i].size, progress, j) : -1;
        if (fd >= 0) close(fd);
        ok = status == 200;
        if (!ok) {
            LOG("files: the upload stopped, HTTP %d", status);
            snprintf(j->error, sizeof j->error, fd < 0 ? "%s can't be read any more." : "%s: the upload stopped. Try again.", name);
        }
        j->before += j->f[i].size;
        snprintf(id, sizeof id, "%d", i);
        cJSON_AddStringToObject(a, "id", id);
        cJSON_AddStringToObject(a, "filename", waveform ? "voice-message.ogg" : name);
        cJSON_AddStringToObject(a, "uploaded_filename", stored ? stored : "");
        if (waveform) { // a voice message
            cJSON_AddItemToObject(a, "duration_secs", cJSON_Duplicate(cJSON_GetObjectItem(j->in, "seconds"), 0));
            cJSON_AddStringToObject(a, "waveform", waveform);
        }
        cJSON_AddItemToArray(list, a);
    }
    if (waveform) cJSON_ReplaceItemInObject(msg, "flags", cJSON_CreateNumber(8192));
    // 3. The message that holds them.
    if (ok) {
        snprintf(path, sizeof path, "/channels/%s/messages", channel);
        r = ask(path, msg);
        msg = NULL;
        if (r.status >= 200 && r.status < 300) rc = 0;
        else explain(j, &r, "the message with files");
        free(r.body);
    }
    cJSON_Delete(msg);
    cJSON_Delete(got);
    return rc;
}

static void *worker(void *unused)
{
    (void)unused;
    for (;;) {
        job *j = NULL;
        pthread_mutex_lock(&lock);
        for (size_t i = 0; i < sizeof jobs / sizeof *jobs; i++)
            if (jobs[i].id && jobs[i].state == WAITING && (!j || jobs[i].id < j->id)) j = &jobs[i];
        if (j) j->state = SENDING;
        else working = 0;
        pthread_mutex_unlock(&lock);
        if (!j) return NULL;
        const int64_t start = tls_now_ms();
        const int ok = send_job(j) == 0;
        LOG("files: %d, %lld KB in %d ms, %s", j->n, j->total / 1024, (int)(tls_now_ms() - start), ok ? "sent" : "not sent");
        for (int i = 0; ok && i < j->n; i++) {
            char at[1024];
            if (strncmp(j->f[i].path, VOICE_NOTE, sizeof VOICE_NOTE - 1) == 0 && real(j->f[i].path, at)) unlink(at);
        }
        j->state = ok ? DONE : FAILED;
    }
}

static char *error(const char *text)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", text);
    char *out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return out;
}

static int digits(const char *s) { return s && *s && strlen(s) < 24 && s[strspn(s, "0123456789")] == 0; }

char *files_upload(const char *body)
{
    cJSON *in = cJSON_Parse(body ? body : ""), *files = cJSON_GetObjectItem(in, "files"), *f;
    const char *channel = str(in, "channel"), *nonce = str(in, "nonce"), *reply_to = str(in, "reply_to"), *waveform = str(in, "waveform");
    const int n = cJSON_GetArraySize(files);
    char why[200] = "";
    if (!digits(channel) || (nonce && !digits(nonce)) || (reply_to && !digits(reply_to)) || n < 1) snprintf(why, sizeof why, "Nothing to send.");
    else if (n > FILES_MAX) snprintf(why, sizeof why, "Discord takes at most %d files in a message.", FILES_MAX);
    else if (waveform && n != 1) snprintf(why, sizeof why, "A voice message goes on its own.");
    const long long limit = (long long)chat_upload_limit(channel) << 20;
    job fresh = {.in = in, .state = WAITING};
    cJSON_ArrayForEach(f, files)
    {
        const char *path = cJSON_GetStringValue(f);
        char at[1024];
        struct stat st;
        if (why[0]) break;
        if (!real(path, at) || stat(at, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size == 0)
            snprintf(why, sizeof why, "%s can't be read.", path ? base_name(path) : "A file");
        else if (st.st_size > limit)
            snprintf(why, sizeof why, "%s is too large: the limit here is %lld MB.", base_name(path), limit >> 20);
        else {
            fresh.f[fresh.n].path = path;
            fresh.f[fresh.n++].size = st.st_size;
            fresh.total += st.st_size;
        }
    }
    if (!why[0] && fresh.total > 500ll << 20) snprintf(why, sizeof why, "Together the files are over 500 MB.");
    int start = 0;
    pthread_mutex_lock(&lock);
    job *slot = NULL;
    for (size_t i = 0; !why[0] && i < sizeof jobs / sizeof *jobs; i++) // free, or the oldest one that is finished
        if ((!jobs[i].id || jobs[i].state >= DONE) && (!slot || jobs[i].id < slot->id)) slot = &jobs[i];
    if (!why[0] && !slot) snprintf(why, sizeof why, "Too many uploads at once. Wait for one to finish.");
    if (slot) {
        cJSON_Delete(slot->in);
        *slot = fresh;
        slot->id = next_id++;
        start = !working;
        working = 1;
    }
    pthread_mutex_unlock(&lock);
    if (!slot) {
        cJSON_Delete(in);
        return error(why);
    }
    if (start) {
        pthread_t t;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 512 * 1024);
        if (pthread_create(&t, &attr, worker, NULL) != 0) working = 0;
        pthread_attr_destroy(&attr);
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "id", slot->id);
    char *out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return out;
}

// ---- the new screenshot

static shot held;
static int held_id;
static int64_t held_at;
static char watched[16];

void files_title(const char *title)
{
    pthread_mutex_lock(&lock);
    snprintf(watched, sizeof watched, "%s", title);
    pthread_mutex_unlock(&lock);
}

void files_shot_used(void)
{
    pthread_mutex_lock(&lock);
    held_at = 0;
    pthread_mutex_unlock(&lock);
}

// The newest screenshot on the disk: what was there before we started is not new.
static void newest_now(char out[96])
{
    char at[1024];
    snprintf(at, sizeof at, "%s" GALLERY "photo" SHARED, base);
    shot *all = calloc(ITEMS_MAX, sizeof *all);
    DIR *d = all ? opendir(at) : NULL;
    int n = 0;
    for (struct dirent *e; d && (e = readdir(d));)
        if (e->d_name[0] != '.' && strlen(e->d_name) < sizeof all->title) n += shots_of("photo", e->d_name, "", 0, all + n, ITEMS_MAX - n);
    if (d) closedir(d);
    strcpy(out, "0");
    for (int i = 0; i < n; i++)
        if (strcmp(all[i].name, out) > 0) strcpy(out, all[i].name);
    free(all);
}

static void *watcher(void *unused)
{
    static shot found[32];
    static char newest[96];
    static long long size; // of the one found last time: the same size means it is written whole
    (void)unused;
    newest_now(newest);
    time_t since = time(NULL) - 5;
    for (; !core_leaving; usleep(WATCH_US)) {
        const time_t now = time(NULL);
        char titles[3][16] = {"DCPS00001", "", "IFPS00001"}; // the last one: Dcord as a part of Orbita
        pthread_mutex_lock(&lock);
        strcpy(titles[1], watched);
        pthread_mutex_unlock(&lock);
        if (!prefs_get("share_shots")) continue;
        int n = 0;
        for (int i = 0; i < 3; i++)
            if (titles[i][0]) n += shots_of("photo", titles[i], newest, since, found + n, 32 - n);
        if (n == 0) {
            since = now - 5;
            continue;
        }
        qsort(found, (size_t)n, sizeof *found, newest_first);
        if (found[0].size != size) {
            size = found[0].size;
            continue;
        }
        snprintf(newest, sizeof newest, "%s", found[0].name);
        size = 0;
        pthread_mutex_lock(&lock);
        held = found[0];
        held_at = tls_now_ms();
        held_id++;
        pthread_mutex_unlock(&lock);
        LOG("files: new screenshot, %lld KB", found[0].size / 1024);
    }
    return NULL;
}

char *files_status(void)
{
    cJSON *o = cJSON_CreateObject(), *list = cJSON_AddArrayToObject(o, "jobs");
    cJSON_AddStringToObject(o, "program", files_program);
    pthread_mutex_lock(&lock);
    const int64_t left = held_at ? held_at + FILES_SHOT_MINUTES * 60000ll - tls_now_ms() : 0;
    if (left > 0) {
        cJSON *s = cJSON_AddObjectToObject(o, "shot");
        char thumb[640];
        thumb_of(held.path, thumb);
        cJSON_AddNumberToObject(s, "id", held_id);
        cJSON_AddStringToObject(s, "path", held.path);
        cJSON_AddStringToObject(s, "name", held.name);
        cJSON_AddStringToObject(s, "thumb", thumb[0] ? thumb : held.path);
        cJSON_AddNumberToObject(s, "size", (double)held.size);
        cJSON_AddNumberToObject(s, "left", (double)(left / 1000));
    } else {
        cJSON_AddNullToObject(o, "shot");
    }
    static const char *const states[] = {"waiting", "sending", "done", "failed"};
    for (size_t i = 0; i < sizeof jobs / sizeof *jobs; i++) {
        const job *j = &jobs[i];
        if (!j->id) continue;
        cJSON *q = cJSON_CreateObject();
        cJSON_AddNumberToObject(q, "id", j->id);
        cJSON_AddStringToObject(q, "nonce", str(j->in, "nonce") ? str(j->in, "nonce") : "");
        cJSON_AddStringToObject(q, "channel", str(j->in, "channel"));
        cJSON_AddStringToObject(q, "state", states[j->state]);
        cJSON_AddNumberToObject(q, "sent", (double)j->sent);
        cJSON_AddNumberToObject(q, "total", (double)j->total);
        cJSON_AddStringToObject(q, "error", j->state == FAILED ? j->error : "");
        cJSON_AddItemToArray(list, q);
    }
    pthread_mutex_unlock(&lock);
    char *out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return out;
}

void files_start(const char *root)
{
    snprintf(base, sizeof base, "%s", root);
    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    if (pthread_create(&t, &attr, watcher, NULL) != 0) LOG("files: not watching the screenshots");
    pthread_attr_destroy(&attr);
}
