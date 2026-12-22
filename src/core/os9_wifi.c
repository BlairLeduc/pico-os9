/* os9_wifi.c — /os9/wifi.ini (design.md §7 M11). */
#include "os9_wifi.h"

#include <string.h>

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c; }

/* s[0..n-1] is `word`, in any case. */
static bool is_word(const char *s, size_t n, const char *word) {
    if (n != strlen(word)) return false;
    for (size_t i = 0; i < n; i++) {
        if (lower(s[i]) != word[i]) return false;
    }
    return true;
}

static bool is_blank(char c) { return c == ' ' || c == '\t'; }

static void trim(const char **s, size_t *n) {
    while (*n > 0u && is_blank(**s)) { (*s)++; (*n)--; }
    while (*n > 0u && is_blank((*s)[*n - 1u])) (*n)--;
}

/* Not os9.ini's rules: a password may hold '#', ';' or '"', so a comment is a whole
 * line, and only a pair of quotes round the value comes off. */
static const char *apply(os9_wifi_cfg_t *cfg, bool *auth_set, const char *s, size_t n) {
    trim(&s, &n);
    if (n == 0u || s[0] == '#' || s[0] == ';') return NULL;
    const char *eq = memchr(s, '=', n);
    if (eq == NULL) return "a line has no =";

    const char *key = s, *val = eq + 1;
    size_t      klen = (size_t)(eq - s), vlen = n - klen - 1u;
    trim(&key, &klen);
    trim(&val, &vlen);
    if (vlen >= 2u && val[0] == '"' && val[vlen - 1u] == '"') {
        val++;
        vlen -= 2u;
    }

    if (is_word(key, klen, "ssid")) {
        if (vlen > OS9_WIFI_SSID_MAX) return "ssid is over 32 characters";
        memcpy(cfg->ssid, val, vlen);
        cfg->ssid[vlen] = '\0';
    } else if (is_word(key, klen, "password")) {
        if (vlen != 0u && (vlen < 8u || vlen > OS9_WIFI_PASS_MAX)) {
            return "password is not 8 to 63 characters";
        }
        memcpy(cfg->pass, val, vlen);
        cfg->pass[vlen] = '\0';
    } else if (is_word(key, klen, "security")) {
        if (is_word(val, vlen, "wpa2"))      cfg->auth = OS9_WIFI_WPA2;
        else if (is_word(val, vlen, "wpa3")) cfg->auth = OS9_WIFI_WPA3;
        else                                 return "security is not wpa2 or wpa3";
        *auth_set = true;
    } else if (is_word(key, klen, "country")) {
        if (vlen != 2u) return "country is not two letters";
        for (size_t i = 0; i < 2u; i++) {
            char c = lower(val[i]);
            if (c < 'a' || c > 'z') return "country is not two letters";
            cfg->country[i] = (char)(c - ('a' - 'A'));
        }
    } else {
        return "a line is not ssid, password, security or country";
    }
    return NULL;
}

const char *os9_wifi_parse(os9_wifi_cfg_t *cfg, const char *data, size_t len) {
    memset(cfg, 0, sizeof(*cfg));
    if (len >= 3u && memcmp(data, "\xEF\xBB\xBF", 3u) == 0) { /* Windows Notepad's */
        data += 3;
        len  -= 3u;
    }

    const char *err      = NULL;
    bool        auth_set = false;
    for (size_t i = 0u; i < len && err == NULL;) {
        size_t end = i;
        while (end < len && data[end] != '\n' && data[end] != '\r') end++;
        err = memchr(data + i, '\0', end - i) != NULL ? "it is not text"
                                                      : apply(cfg, &auth_set, data + i, end - i);
        i   = end + 1u;
    }
    if (err == NULL && cfg->ssid[0] == '\0') err = "no ssid";
    if (err == NULL && auth_set && cfg->pass[0] == '\0') err = "security without a password";
    if (err != NULL) {
        memset(cfg, 0, sizeof(*cfg));
        return err;
    }
    if (cfg->pass[0] != '\0' && !auth_set) cfg->auth = OS9_WIFI_WPA2;
    return NULL;
}

bool os9_wifi_is_secret(const char *path) {
    const char *want = OS9_WIFI_INI;
    while (*want != '\0') {
        while (*path == '/') path++;
        want++; /* past its slash */
        size_t n = 0u, w = 0u;
        while (path[n] != '\0' && path[n] != '/') n++;
        while (want[w] != '\0' && want[w] != '/') w++;
        /* FatFs drops the dots and spaces a name ends in. */
        size_t kept = n;
        while (kept > 0u && (path[kept - 1u] == '.' || path[kept - 1u] == ' ')) kept--;
        if (kept != w) return false;
        for (size_t i = 0; i < w; i++) {
            if (lower(path[i]) != want[i]) return false;
        }
        path += n;
        want += w;
    }
    while (*path == '/') path++;
    return *path == '\0';
}
