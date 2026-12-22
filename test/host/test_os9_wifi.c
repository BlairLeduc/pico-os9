/* test_os9_wifi.c — /os9/wifi.ini: what it may say, and that no program can read it
 * through /sd (design.md §7 M11). */
#include <stdbool.h>
#include <string.h>

#include "fm_pcf.h"
#include "os9_wifi.h"
#include "test_util.h"

static os9_wifi_cfg_t cfg;

static const char *parse(const char *text) { return os9_wifi_parse(&cfg, text, strlen(text)); }

static int test_parse(void) {
    CHECK(parse("ssid = Home\npassword = correct horse\n") == NULL, "plain");
    CHECK(strcmp(cfg.ssid, "Home") == 0 && strcmp(cfg.pass, "correct horse") == 0 &&
          cfg.auth == OS9_WIFI_WPA2 && cfg.country[0] == '\0', "plain's values");

    /* A password is the owner's: nothing in it is a comment or an escape. */
    CHECK(parse("ssid=a#b;c\r\npassword= p#w;d=\"x\\ \r\n") == NULL, "punctuation");
    CHECK(strcmp(cfg.ssid, "a#b;c") == 0 && strcmp(cfg.pass, "p#w;d=\"x\\") == 0,
          "punctuation kept: '%s' '%s'", cfg.ssid, cfg.pass);
    CHECK(parse("ssid = \" two  \"\npassword = \"\"quoted\"\"\n") == NULL, "quotes");
    CHECK(strcmp(cfg.ssid, " two  ") == 0 && strcmp(cfg.pass, "\"quoted\"") == 0,
          "one pair comes off: '%s' '%s'", cfg.ssid, cfg.pass);

    /* OS-9's line ends, Notepad's mark, a last line with no end. */
    CHECK(parse("\xEF\xBB\xBF# mine\rSSID = x\r; and\rCountry = ca\rsecurity = WPA3\rpassword = 12345678") == NULL,
          "CR");
    CHECK(strcmp(cfg.ssid, "x") == 0 && strcmp(cfg.country, "CA") == 0 &&
          cfg.auth == OS9_WIFI_WPA3 && strcmp(cfg.pass, "12345678") == 0, "CR's values");

    CHECK(parse("ssid = cafe\n") == NULL && cfg.auth == OS9_WIFI_OPEN && cfg.pass[0] == '\0', "open");
    CHECK(parse("ssid = cafe\npassword =\n") == NULL && cfg.auth == OS9_WIFI_OPEN, "empty password");

    char text[160];
    snprintf(text, sizeof(text), "ssid = %.32s\npassword = %.63s\n",
             "0123456789012345678901234567890123",
             "0123456789012345678901234567890123456789012345678901234567890123456789");
    CHECK(parse(text) == NULL && strlen(cfg.ssid) == 32u && strlen(cfg.pass) == 63u, "longest");
    return 0;
}

static int test_refuse(void) {
    static const char *const bad[] = {
        "", "# nothing\n", "password = 12345678\n",
        "ssid = 012345678901234567890123456789012\n",               /* 33 */
        "ssid = x\npassword = 1234567\n",                           /* 7 */
        "ssid = x\npassword = 0123456789012345678901234567890123456789012345678901234567890123\n", /* 64 */
        "ssid = x\nsecurity = wep\npassword = 12345678\n",
        "ssid = x\nsecurity = wpa2\n",                              /* not joined as open */
        "ssid = x\ncountry = CAN\n", "ssid = x\ncountry = 1!\n",
        "ssid = x\npasword = 12345678\n",                           /* nor is a misspelling */
        "ssid = x\nsecret-word\n",
    };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        memset(&cfg, 0x55, sizeof(cfg));
        const char *err = parse(bad[i]);
        CHECK(err != NULL, "case %u accepted", i);
        CHECK(cfg.ssid[0] == '\0' && cfg.pass[0] == '\0', "case %u left something", i);
        CHECK(err == NULL || strstr(err, "secret") == NULL, "case %u: the file is in the message", i);
    }
    CHECK(os9_wifi_parse(&cfg, "ssid = a\0b\n", 11u) != NULL, "a NUL");
    return 0;
}

/* ---- /sd over a card that matches names as FatFs does ------------------- */

static bool fat_is(const char *path, const char *want) {
    for (;;) {
        size_t n = strcspn(path, "/"), w = strcspn(want, "/"), k = n;
        while (k > 0u && (path[k - 1u] == '.' || path[k - 1u] == ' ')) k--;
        if (k != w) return false;
        for (size_t i = 0; i < w; i++) {
            char c = path[i];
            if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
            if (c != want[i]) return false;
        }
        if (path[n] == '\0' || want[w] == '\0') return path[n] == want[w];
        path += n + 1u;
        want += w + 1u;
    }
}

static unsigned s_touched; /* times wifi.ini itself was reached */
static unsigned s_next;

static uint8_t fk_stat(void *ctx, const char *p, os9_hostfs_stat_t *st) {
    (void)ctx;
    memset(st, 0, sizeof(*st));
    st->is_dir = p[0] == '\0' || fat_is(p, "os9") || fat_is(p, "sub");
    if (st->is_dir || fat_is(p, "os9/os9.ini") || fat_is(p, "wifi.ini")) return OS9_E_OK;
    if (fat_is(p, "os9/wifi.ini")) { s_touched++; return OS9_E_OK; }
    return OS9_E_PNNF;
}
static uint8_t fk_open(void *ctx, const char *p, bool wr, bool create, int *h, os9_hostfs_stat_t *st) {
    (void)wr;
    *h = 1;
    uint8_t err = fk_stat(ctx, p, st);
    return create ? (err == OS9_E_OK ? OS9_E_CEF : OS9_E_OK) : err;
}
static uint8_t fk_read(void *ctx, int h, uint32_t o, uint8_t *b, uint16_t n, uint16_t *got) {
    (void)ctx; (void)h; (void)o; (void)b; (void)n;
    *got = 0u;
    return OS9_E_OK;
}
static uint8_t fk_path(void *ctx, const char *p) {
    os9_hostfs_stat_t st;
    return fk_stat(ctx, p, &st);
}
static uint8_t fk_close(void *ctx, int h) { (void)ctx; (void)h; return OS9_E_OK; }
static uint8_t fk_dir_open(void *ctx, const char *p, int *h) {
    (void)ctx; (void)p;
    *h = 1;
    s_next = 0u;
    return OS9_E_OK;
}
static uint8_t fk_dir_next(void *ctx, int h, os9_hostfs_dirent_t *out) {
    static const char *const names[] = { "a.dsk", "WiFi.INI", "os9.ini" };
    (void)ctx; (void)h;
    if (s_next == 3u) return OS9_E_EOF;
    memset(out, 0, sizeof(*out));
    strcpy(out->name, names[s_next++]);
    return OS9_E_OK;
}

/* The names in a directory of /sd, a space after each. */
static int list_dir(os9_pcf_vol_t *vol, const char *dir, char *out) {
    os9_pcf_path_t p;
    uint8_t        rec[OS9_DIR_SZ];
    uint16_t       got;
    out[0] = '\0';
    CHECK(os9_pcf_open(vol, 0u, dir, OS9_MODE_READ | OS9_MODE_DIR, &p) == OS9_E_OK, "open %s", dir);
    while (os9_pcf_read(&p, rec, sizeof(rec), false, &got) == OS9_E_OK) {
        for (unsigned i = 0; i < OS9_DIR_NM_MAX; i++) {
            strncat(out, &(char){ (char)(rec[i] & 0x7Fu) }, 1u);
            if ((rec[i] & 0x80u) != 0u) break;
        }
        strcat(out, " ");
    }
    return 0;
}

static int test_hidden(void) {
    static os9_pcf_vol_t vol;
    os9_hostfs_ops_t     ops = {
            .stat = fk_stat, .mkdir = fk_path, .unlink = fk_path, .rmdir = fk_path,
            .file_open = fk_open, .file_read = fk_read, .file_close = fk_close,
            .dir_open = fk_dir_open, .dir_next = fk_dir_next, .dir_close = fk_close,
    };
    CHECK(os9_pcf_mount(&vol, &ops) == OS9_E_OK, "mount");
    uint32_t os9_dir = 0u, odd_dir = 0u;
    CHECK(os9_pcf_chgdir(&vol, 0u, "OS9", &os9_dir) == OS9_E_OK, "chd");
    CHECK(os9_pcf_chgdir(&vol, 0u, "os9 ", &odd_dir) == OS9_E_OK, "chd by an odd name");

    const struct { uint32_t dir; const char *path; } ways[] = {
        { 0u, "os9/wifi.ini" }, { 0u, "OS9/WiFi.Ini" }, { 0u, "//os9//wifi.ini/" },
        { 0u, "os9/wifi.ini." }, { 0u, "os9/wifi.ini. ." }, { 0u, "os9./wifi.ini " },
        { 0u, "sub/../os9/./wifi.ini" }, { os9_dir, "wifi.ini" }, { os9_dir, "WIFI.INI.." },
        { odd_dir, "wifi.ini" }, { os9_dir, "../os9/wifi.ini" },
    };
    for (unsigned i = 0; i < sizeof(ways) / sizeof(ways[0]); i++) {
        os9_pcf_path_t p;
        uint32_t       id;
        CHECK(os9_pcf_open(&vol, ways[i].dir, ways[i].path, OS9_MODE_READ, &p) == OS9_E_PNNF, "open %u", i);
        CHECK(os9_pcf_create(&vol, ways[i].dir, ways[i].path, OS9_MODE_UPDAT, 0u, &p) == OS9_E_PNNF, "create %u", i);
        CHECK(os9_pcf_delete(&vol, ways[i].dir, ways[i].path) == OS9_E_PNNF, "delete %u", i);
        CHECK(os9_pcf_makdir(&vol, ways[i].dir, ways[i].path) == OS9_E_PNNF, "makdir %u", i);
        CHECK(os9_pcf_chgdir(&vol, ways[i].dir, ways[i].path, &id) == OS9_E_PNNF, "chgdir %u", i);
    }
    CHECK(s_touched == 0u, "the card was asked for it %u times", s_touched);

    /* The names beside it are as they were. */
    os9_pcf_path_t p;
    CHECK(os9_pcf_open(&vol, os9_dir, "os9.ini", OS9_MODE_READ, &p) == OS9_E_OK, "os9.ini");
    CHECK(os9_pcf_open(&vol, 0u, "wifi.ini", OS9_MODE_READ, &p) == OS9_E_OK, "one at the top");
    CHECK(!os9_wifi_is_secret("os9/wifi.ini2") && !os9_wifi_is_secret("os9/wifi.ini/x") &&
          !os9_wifi_is_secret("os9") && !os9_wifi_is_secret(""), "near misses");

    char names[128];
    if (list_dir(&vol, "os9", names) != 0) return 1;
    CHECK(strcmp(names, ".. . a.dsk os9.ini ") == 0, "dir: '%s'", names);
    if (list_dir(&vol, "sub", names) != 0) return 1;
    CHECK(strcmp(names, ".. . a.dsk WiFi.INI os9.ini ") == 0, "dir of another: '%s'", names);
    return 0;
}

int main(void) {
    if (test_parse() != 0 || test_refuse() != 0 || test_hidden() != 0) return 1;
    TEST_DONE();
}
