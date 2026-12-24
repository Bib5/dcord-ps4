// SPDX-License-Identifier: AGPL-3.0-or-later
// ps4/ui/files.c on a disk laid out like the console's: the gallery, the folders, what is not
// allowed, uploading with a simulated Discord, the new screenshot and how it expires.
#define WATCH_US 20000
#include "../ui/files.c"
#include <assert.h>
#include <sys/wait.h>

void log_printf(const char *fmt, ...) { (void)fmt; }
static _Atomic int64_t skip_ms;
int64_t tls_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000 + skip_ms;
}
static _Atomic int wanted = 1;
int prefs_get(const char *key) { return strcmp(key, "share_shots") == 0 ? wanted : 1; }
void chat_token(char *out, size_t cap) { snprintf(out, cap, "fake.token"); }
int chat_upload_limit(const char *channel) { return channel && strcmp(channel, "77") == 0 ? 50 : 1; }
char *chat_message_json(const char *channel, const char *content, const char *nonce, const char *sticker, const char *reply_to)
{
    (void)sticker;
    char out[512];
    snprintf(out, sizeof out, "{\"content\":\"%s\",\"nonce\":\"%s\",\"flags\":0,\"tts\":false,\"channel\":\"%s\",\"to\":\"%s\"}", content, nonce ? nonce : "", channel, reply_to ? reply_to : "");
    return strdup(out);
}

// ---- Discord
static char asked[2][4096], put[4096];
static int put_status = 200, message_status = 200;
static long long put_bytes;
http_response http_request(const char *method, const char *path, const char *json, const char *token)
{
    assert(strcmp(method, "POST") == 0 && strcmp(token, "fake.token") == 0);
    const int message = strstr(path, "/messages") != NULL;
    snprintf(asked[message], sizeof asked[message], "%s %s", path, json);
    char out[2048] = "{\"attachments\":[";
    cJSON *in = cJSON_Parse(json);
    for (int i = 0; !message && i < cJSON_GetArraySize(cJSON_GetObjectItem(in, "files")); i++)
        snprintf(out + strlen(out), sizeof out - strlen(out), "%s{\"id\":%d,\"upload_url\":\"https://x.storage/u%d\",\"upload_filename\":\"g/u%d\"}", i ? "," : "", i, i, i);
    cJSON_Delete(in);
    strcat(out, "]}");
    if (message) snprintf(out, sizeof out, "%s", message_status == 200 ? "{\"id\":\"9\"}" : "{\"message\":\"Missing Permissions\",\"code\":50013}");
    return (http_response){message ? message_status : 200, strdup(out), strlen(out)};
}
int http_put_file(const char *url, const char *type, int fd, long long size, int (*step)(void *, long long), void *ctx)
{
    char buf[4096];
    snprintf(put + strlen(put), sizeof put - strlen(put), "%s %s %lld;", url, type, size);
    for (ssize_t n; (n = read(fd, buf, sizeof buf)) > 0;) step(ctx, put_bytes += n);
    put_bytes = 0;
    return put_status;
}

// ---- the disk
static char root[] = "/tmp/files-test-XXXXXX";
static void file(const char *path, size_t size, const void *body)
{
    char at[1024];
    snprintf(at, sizeof at, "%s%s", root, path);
    for (char *p = at + strlen(root) + 1; (p = strchr(p, '/')); p++) *p = 0, mkdir(at, 0755), *p = '/';
    int fd = open(at, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    assert(fd >= 0);
    if (body) assert(write(fd, body, size) == (ssize_t)size);
    else assert(ftruncate(fd, (off_t)size) == 0);
    close(fd);
}
static int exists(const char *path)
{
    char at[1024];
    snprintf(at, sizeof at, "%s%s", root, path);
    return access(at, F_OK) == 0;
}
static cJSON *take(char *text)
{
    cJSON *o = cJSON_Parse(text);
    assert(o);
    free(text);
    return o;
}
static const char *item(cJSON *list, int i, const char *key) { return str(cJSON_GetArrayItem(cJSON_GetObjectItem(list, "items"), i), key); }
static int count(cJSON *list) { return cJSON_GetArraySize(cJSON_GetObjectItem(list, "items")); }
static cJSON *last_job(void)
{
    static cJSON *status;
    for (int i = 0; i < 300; i++, usleep(10000)) {
        cJSON_Delete(status);
        status = take(files_status());
        cJSON *j, *last = NULL;
        cJSON_ArrayForEach(j, cJSON_GetObjectItem(status, "jobs")) if (!last || cJSON_GetObjectItem(j, "id")->valueint > cJSON_GetObjectItem(last, "id")->valueint) last = j;
        if (last && (strcmp(str(last, "state"), "done") == 0 || strcmp(str(last, "state"), "failed") == 0)) return last;
    }
    assert(!"the upload does not finish");
    return NULL;
}

#define PHOTO "/user/av_contents/photo/NPXS20001/"
int main(void)
{
    assert(mkdtemp(root));
    file(PHOTO "CUSA00419/1c3/20261222_101500_00000001.jpg", 1000, NULL);
    file(PHOTO "CUSA00419/1c3/20261222_101500_00000001.dat", 592, NULL);
    file(PHOTO "CUSA00419/2a0/20261223_202508_00000002.jpg", 2000, NULL);
    file(PHOTO "CUSA13529/011/20261223_090000_00000003.png", 3000, NULL);
    file("/user/av_contents/thumbnails/photo/NPXS20001/CUSA00419/2a0/20261223_202508_00000002.jpg.jpg", 10, NULL);
    file("/user/av_contents/video/NPXS20001/CUSA00419/0aa/20261220_120000_00000004.mp4", 3 << 20, NULL);
    // param.sfo: a header, a TITLE_ID, a TITLE
    unsigned char sfo[128] = {0, 'P', 'S', 'F', 1, 1, 0, 0, 52, 0, 0, 0, 72, 0, 0, 0, 2, 0, 0, 0, 0, 0, 4, 2, 10, 0, 0, 0, 12, 0, 0, 0, 0, 0, 0, 0,
                              9, 0, 4, 2, 20, 0, 0, 0, 20, 0, 0, 0, 12, 0, 0, 0};
    memcpy(sfo + 52, "TITLE_ID\0TITLE", 15), memcpy(sfo + 72, "CUSA00419", 10), memcpy(sfo + 84, "Grand Theft Auto V", 19);
    file("/system_data/priv/appmeta/CUSA00419/param.sfo", 112, sfo);
    file("/mnt/usb0/pictures/a.jpg", 100, NULL), file("/mnt/usb0/B.txt", 5, "hello"), file("/mnt/usb0/a.txt", 5, "hello");
    file("/data/note.txt", 11, "hello world!"), file("/data/ps4-discord/token", 5, "secret"), file("/data/ps4-discord-ui/prefs", 5, "something.");
    char empty_usb[256];
    snprintf(empty_usb, sizeof empty_usb, "%s/mnt/usb1", root), mkdir(empty_usb, 0755);
    snprintf(base, sizeof base, "%s", root);

    // the places: an empty USB drive is not listed
    cJSON *l = take(files_list("", NULL));
    assert(count(l) == 4 && strcmp(item(l, 2, "name"), "USB 1") == 0 && strcmp(item(l, 2, "path"), "/mnt/usb0") == 0);
    cJSON_Delete(l);
    // the captures, newest first, with the game's name, the time and the thumbnail
    l = take(files_list("shots:", "77"));
    assert(count(l) == 3 && cJSON_GetObjectItem(l, "limit")->valueint == 50 && cJSON_IsFalse(cJSON_GetObjectItem(l, "denied")));
    assert(strcmp(item(l, 0, "game"), "Grand Theft Auto V") == 0 && strcmp(item(l, 0, "when"), "23 Dec 2026, 20:25") == 0);
    assert(strstr(item(l, 0, "thumb"), "/thumbnails/photo/") && strcmp(item(l, 1, "game"), "CUSA13529") == 0 && !*item(l, 2, "thumb"));
    cJSON_Delete(l);
    l = take(files_list("videos:", NULL));
    assert(count(l) == 1 && strcmp(item(l, 0, "kind"), "video") == 0);
    cJSON_Delete(l);
    // a folder: the folders first, then by name
    l = take(files_list("/mnt/usb0", NULL));
    assert(count(l) == 3 && strcmp(item(l, 0, "kind"), "folder") == 0 && strcmp(item(l, 1, "name"), "a.txt") == 0 && strcmp(item(l, 2, "name"), "B.txt") == 0);
    cJSON_Delete(l);
    // the session is not listed, not read, not sent
    l = take(files_list("/data", NULL));
    for (int i = 0; i < count(l); i++) assert(strcmp(item(l, i, "name"), "ps4-discord") != 0);
    cJSON_Delete(l);
    static const char *const closed[] = {"/data/ps4-discord/token", "/data/x/../ps4-discord/token", "/data//ps4-discord/token", "/data/./ps4-discord/token", "/etc/passwd", "/system_data/priv/a.jpg", ""};
    size_t len;
    for (int i = 0; i < 7; i++) {
        char at[1024], body[256];
        assert(!real(closed[i], at) && !files_read(closed[i], &len));
        snprintf(body, sizeof body, "{\"channel\":\"77\",\"files\":[\"%s\"]}", closed[i]);
        l = take(files_upload(body));
        assert(str(l, "error"));
        cJSON_Delete(l);
    }
    char *image = files_read(PHOTO "CUSA00419/2a0/20261223_202508_00000002.jpg", &len);
    assert(image && len == 2000);
    free(image);
    assert(!files_read("/data/note.txt", &len)); // only pictures
    file("/preinst/common/font/SSTJpPro-Regular.otf", 300, NULL);
    image = files_read("/preinst/common/font/SSTJpPro-Regular.otf", &len); // and the console's fonts
    assert(image && len == 300);
    free(image);
    assert(!files_read("/preinst/common/font/../../a.otf", &len) && !files_read("/preinst/common/font/..", &len) && !files_read("/preinst/common/font/", &len));

    // too large for this channel, fine for another
    l = take(files_upload("{\"channel\":\"30\",\"files\":[\"/user/av_contents/video/NPXS20001/CUSA00419/0aa/20261220_120000_00000004.mp4\"]}"));
    assert(strstr(str(l, "error"), "too large: the limit here is 1 MB"));
    cJSON_Delete(l);
    l = take(files_upload("{\"channel\":\"77\",\"content\":\"look\",\"nonce\":\"123\",\"reply_to\":\"456\",\"files\":[\"/data/note.txt\",\"" PHOTO "CUSA00419/2a0/20261223_202508_00000002.jpg\"]}"));
    assert(cJSON_GetObjectItem(l, "id") && !str(l, "error"));
    cJSON_Delete(l);
    cJSON *j = last_job();
    assert(strcmp(str(j, "state"), "done") == 0 && cJSON_GetObjectItem(j, "sent")->valueint == 2011 && cJSON_GetObjectItem(j, "total")->valueint == 2011 && strcmp(str(j, "nonce"), "123") == 0);
    assert(strncmp(asked[0], "/channels/77/attachments ", 25) == 0 && strstr(asked[0], "\"filename\":\"note.txt\",\"file_size\":11"));
    assert(strcmp(put, "https://x.storage/u0 application/octet-stream 11;https://x.storage/u1 image/jpeg 2000;") == 0);
    assert(strstr(asked[1], "\"content\":\"look\"") && strstr(asked[1], "\"to\":\"456\"") && strstr(asked[1], "\"flags\":0"));
    assert(strstr(asked[1], "{\"id\":\"1\",\"filename\":\"20261223_202508_00000002.jpg\",\"uploaded_filename\":\"g/u1\"}"));
    assert(exists("/data/note.txt"));

    // a voice message: alone, with its length and waveform; our file is deleted afterwards
    file("/data/ps4-discord-ui/voice-message-5.ogg", 700, NULL);
    put[0] = 0;
    l = take(files_upload("{\"channel\":\"30\",\"nonce\":\"124\",\"waveform\":\"AAEC\",\"seconds\":2.5,\"files\":[\"/data/ps4-discord-ui/voice-message-5.ogg\"]}"));
    cJSON_Delete(l);
    j = last_job();
    assert(strcmp(str(j, "state"), "done") == 0 && !exists("/data/ps4-discord-ui/voice-message-5.ogg") && exists("/data/ps4-discord-ui/prefs"));
    assert(strstr(asked[1], "\"flags\":8192") && strstr(asked[1], "\"filename\":\"voice-message.ogg\"") && strstr(asked[1], "\"duration_secs\":2.5,\"waveform\":\"AAEC\""));
    assert(strcmp(put, "https://x.storage/u0 audio/ogg 700;") == 0);

    // refusals: a failed upload and a rejected message; the reason reaches the user
    put_status = 503;
    cJSON_Delete(take(files_upload("{\"channel\":\"30\",\"files\":[\"/data/note.txt\"]}")));
    j = last_job();
    assert(strcmp(str(j, "state"), "failed") == 0 && strstr(str(j, "error"), "note.txt: the upload stopped"));
    put_status = 200, message_status = 403;
    cJSON_Delete(take(files_upload("{\"channel\":\"30\",\"files\":[\"/data/note.txt\"]}")));
    j = last_job();
    assert(strcmp(str(j, "state"), "failed") == 0 && strcmp(str(j, "error"), "Missing Permissions") == 0);

    // the new screenshot: earlier ones do not count, nor another game's
    files_start(root);
    usleep(100000);
    l = take(files_status());
    assert(cJSON_IsNull(cJSON_GetObjectItem(l, "shot")));
    cJSON_Delete(l);
    files_title("CUSA00419");
    file(PHOTO "CUSA13529/012/20261223_210000_00000005.jpg", 500, NULL);
    usleep(150000);
    l = take(files_status());
    assert(cJSON_IsNull(cJSON_GetObjectItem(l, "shot")));
    cJSON_Delete(l);
    file(PHOTO "CUSA00419/2a0/20261223_210500_00000006.jpg", 500, NULL); // a folder that already existed
    usleep(200000);
    l = take(files_status());
    cJSON *s = cJSON_GetObjectItem(l, "shot");
    assert(strstr(str(s, "path"), "00000006.jpg") && cJSON_GetObjectItem(s, "id")->valueint == 1 && cJSON_GetObjectItem(s, "left")->valueint > 1790);
    cJSON_Delete(l);
    skip_ms = (FILES_SHOT_MINUTES * 60 + 1) * 1000ll; // expired
    l = take(files_status());
    assert(cJSON_IsNull(cJSON_GetObjectItem(l, "shot")));
    cJSON_Delete(l);
    file(PHOTO "DCPS00001/001/20261223_213000_00000007.jpg", 500, NULL); // of Dcord itself
    usleep(200000);
    l = take(files_status());
    assert(cJSON_GetObjectItem(cJSON_GetObjectItem(l, "shot"), "id")->valueint == 2);
    cJSON_Delete(l);
    files_shot_used();
    wanted = 0; // turned off in Settings
    file(PHOTO "DCPS00001/002/20261223_214000_00000008.jpg", 500, NULL);
    usleep(200000);
    l = take(files_status());
    assert(cJSON_IsNull(cJSON_GetObjectItem(l, "shot")));
    cJSON_Delete(l);

    char cmd[64];
    snprintf(cmd, sizeof cmd, "rm -r %s", root);
    assert(system(cmd) == 0);
    puts("files_test: ok");
    return 0;
}
