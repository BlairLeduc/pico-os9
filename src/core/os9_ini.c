/* os9_ini.c — Portable `/os9/os9.ini` boot configuration parser & formatter
 * (design.md §7 M9).
 */
#include "os9_ini.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os9_defs.h"

static bool streq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool parse_bool(const char *val, bool *out) {
    if (streq_ci(val, "on") || streq_ci(val, "true") ||
        streq_ci(val, "yes") || strcmp(val, "1") == 0) {
        *out = true;
        return true;
    }
    if (streq_ci(val, "off") || streq_ci(val, "false") ||
        streq_ci(val, "no") || strcmp(val, "0") == 0) {
        *out = false;
        return true;
    }
    return false;
}

static bool parse_u32(const char *val, uint32_t *out) {
    /* L1: reject signs, whitespace, and overflow beyond UINT32_MAX. */
    if (val == NULL || !isdigit((unsigned char)val[0])) return false;
    errno = 0;
    char *endp = NULL;
    unsigned long v = strtoul(val, &endp, 10);
    if (errno == ERANGE || endp == val || *endp != '\0' || v > (unsigned long)UINT32_MAX) {
        return false;
    }
    *out = (uint32_t)v;
    return true;
}

static bool parse_tz_offset_min(const char *val, int16_t *out_min, bool *out_explicit) {
    if (val == NULL || val[0] == '\0') return false;
    if (streq_ci(val, "default") || streq_ci(val, "auto")) {
        *out_min      = 0;
        *out_explicit = false;
        return true;
    }
    const char *p = val;
    if ((p[0] == 'u' || p[0] == 'U' || p[0] == 'g' || p[0] == 'G') &&
        (p[1] == 't' || p[1] == 'T' || p[1] == 'm' || p[1] == 'M') &&
        (p[2] == 'c' || p[2] == 'C' || p[2] == 't' || p[2] == 'T')) {
        bool is_utc = ((p[0] == 'u' || p[0] == 'U') &&
                       (p[1] == 't' || p[1] == 'T') &&
                       (p[2] == 'c' || p[2] == 'C'));
        bool is_gmt = ((p[0] == 'g' || p[0] == 'G') &&
                       (p[1] == 'm' || p[1] == 'M') &&
                       (p[2] == 't' || p[2] == 'T'));
        if (is_utc || is_gmt) {
            p += 3;
            if (*p == '\0') {
                *out_min      = 0;
                *out_explicit = true;
                return true;
            }
        }
    }

    int sign = 1;
    if (*p == '+') {
        p++;
    } else if (*p == '-') {
        sign = -1;
        p++;
    }
    if (!isdigit((unsigned char)*p)) return false;

    /* Parse first unsigned number (hours, or minutes if followed by 'm'/'min'). */
    uint32_t a = 0u;
    while (isdigit((unsigned char)*p)) {
        a = a * 10u + (uint32_t)(*p - '0');
        if (a > 1000u) return false;
        p++;
    }

    int total_min = 0;
    if (*p == '\0') {
        /* Plain integer hours (-14..+14). */
        if (a > 14u) return false;
        total_min = sign * (int)(a * 60u);
    } else if (*p == ':') {
        /* HH:MM format. */
        p++;
        if (!isdigit((unsigned char)p[0]) || !isdigit((unsigned char)p[1]) || p[2] != '\0') {
            return false;
        }
        uint32_t m = (uint32_t)(p[0] - '0') * 10u + (uint32_t)(p[1] - '0');
        if (a > 14u || m >= 60u) return false;
        total_min = sign * (int)(a * 60u + m);
    } else if (streq_ci(p, "m") || streq_ci(p, "min")) {
        /* Explicit minutes (-840..+840). */
        if (a > 840u) return false;
        total_min = sign * (int)a;
    } else {
        return false;
    }

    if (total_min < -840 || total_min > 840) return false;
    *out_min      = (int16_t)total_min;
    *out_explicit = true;
    return true;
}

static void copy_path(char dst[OS9_INI_PATH_MAX], const char *src) {
    if (src == NULL || src[0] == '\0' || streq_ci(src, "none") || streq_ci(src, "auto")) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, OS9_INI_PATH_MAX, "%s", src);
}

static size_t trim_span(const char *s, size_t len, const char **out_start) {
    size_t a = 0u;
    size_t b = len;
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) a++;
    while (b > a && (s[b - 1u] == ' ' || s[b - 1u] == '\t' || s[b - 1u] == '\r')) b--;
    *out_start = s + a;
    return b - a;
}

void os9_ini_defaults(os9_ini_t *cfg) {
    if (cfg == NULL) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->cpu_mode     = OS9_VM_CPU_6309_NAT;
    cfg->console_sty  = OS9_STY_PC_64X32;
    cfg->status_bar   = true;
    cfg->subpixel     = true;
    cfg->artifacts      = OS9_ARTIFACTS_SIMPLE;
    cfg->artifact_phase = OS9_PHASE_BLUE;
    cfg->joystick     = OS9_JOY_OFF;
    cfg->ramdisk_mode = OS9_RAMDISK_PRESERVE;
    cfg->clock_mhz    = 0u; /* use build default (150 MHz unless built at 300) */
    cfg->lcd_bkl      = 0u; /* keep MCU default */
    cfg->kbd_bkl      = OS9_INI_KBD_UNSET;
    cfg->startup      = true;
    cfg->loaded       = false;
}

static bool apply_kv(os9_ini_t *cfg, const char *key, const char *val) {
    if (streq_ci(key, "dd") || streq_ci(key, "default_drive")) {
        const char *v = (val[0] == '/') ? (val + 1) : val;
        if (v[0] == '\0' || streq_ci(v, "auto") || streq_ci(v, "default") ||
            streq_ci(v, "h0")) {
            cfg->dd_dev[0] = '\0';
            return true;
        }
        if (streq_ci(v, "d0") || streq_ci(v, "d1") || streq_ci(v, "d2") ||
            streq_ci(v, "d3") || streq_ci(v, "r0") || streq_ci(v, "sd")) {
            cfg->dd_dev[0] = (char)tolower((unsigned char)v[0]);
            cfg->dd_dev[1] = (char)tolower((unsigned char)v[1]);
            cfg->dd_dev[2] = '\0';
            return true;
        }
        return false;
    }
    if (streq_ci(key, "boot_disk") || streq_ci(key, "h0")) {
        copy_path(cfg->boot_disk, val);
        return true;
    }
    if ((key[0] == 'd' || key[0] == 'D') &&
        key[1] >= '0' && key[1] <= '3' && key[2] == '\0') {
        unsigned idx = (unsigned)(key[1] - '0');
        cfg->drives_explicit[idx] = !streq_ci(val, "auto");
        copy_path(cfg->drives[idx], val);
        return true;
    }
    if (streq_ci(key, "cpu") || streq_ci(key, "cpu_mode")) {
        if (streq_ci(val, "6809")) {
            cfg->cpu_mode = OS9_VM_CPU_6809;
            return true;
        }
        if (streq_ci(val, "6309_emu") || streq_ci(val, "6309-emu") || streq_ci(val, "6309e")) {
            cfg->cpu_mode = OS9_VM_CPU_6309_EMU;
            return true;
        }
        if (streq_ci(val, "6309") || streq_ci(val, "6309_nat") || streq_ci(val, "6309-nat")) {
            cfg->cpu_mode = OS9_VM_CPU_6309_NAT;
            return true;
        }
        return false;
    }
    if (streq_ci(key, "console_sty") || streq_ci(key, "font") || streq_ci(key, "console")) {
        uint32_t v = 0u;
        if (parse_u32(val, &v)) {
            if (v == 40u || v == OS9_STY_PC_40X32) {
                cfg->console_sty = OS9_STY_PC_40X32;
                return true;
            }
            if (v == 53u || v == OS9_STY_PC_53X32) {
                cfg->console_sty = OS9_STY_PC_53X32;
                return true;
            }
            if (v == 64u || v == OS9_STY_PC_64X32) {
                cfg->console_sty = OS9_STY_PC_64X32;
                return true;
            }
            if (v == 80u || v == OS9_STY_PC_80X32) {
                cfg->console_sty = OS9_STY_PC_80X32;
                return true;
            }
        }
        return false;
    }
    if (streq_ci(key, "status_bar") || streq_ci(key, "bar")) {
        bool b = true;
        if (parse_bool(val, &b)) {
            cfg->status_bar = b;
            return true;
        }
        return false;
    }
    if (streq_ci(key, "view")) {
        bool sub = streq_ci(val, "subpixel");
        if (!sub && !streq_ci(val, "averaged")) return false;
        cfg->subpixel = sub;
        return true;
    }
    if (streq_ci(key, "artifacts")) {
        for (unsigned a = 0; a < OS9_ARTIFACTS_COUNT; a++) {
            if (streq_ci(val, os9_artifacts_key((os9_artifacts_t)a))) {
                cfg->artifacts = (os9_artifacts_t)a;
                return true;
            }
        }
        return false;
    }
    if (streq_ci(key, "artifact_phase")) {
        for (unsigned p = 0; p < OS9_PHASE_COUNT; p++) {
            if (streq_ci(val, os9_artifact_phase_key((os9_artifact_phase_t)p))) {
                cfg->artifact_phase = (os9_artifact_phase_t)p;
                return true;
            }
        }
        return false;
    }
    if (streq_ci(key, "joystick")) {
        for (unsigned m = 0; m < OS9_JOY_MODES; m++) {
            if (streq_ci(val, os9_joy_mode_key((os9_joy_mode_t)m))) {
                cfg->joystick = (os9_joy_mode_t)m;
                return true;
            }
        }
        return false;
    }
    if (streq_ci(key, "ramdisk") || streq_ci(key, "r0")) {
        if (val[0] == '\0' || streq_ci(val, "preserve") || streq_ci(val, "auto")) {
            cfg->ramdisk_mode    = OS9_RAMDISK_PRESERVE;
            cfg->ramdisk_path[0] = '\0';
            return true;
        }
        if (streq_ci(val, "format") || streq_ci(val, "blank") || streq_ci(val, "clear")) {
            cfg->ramdisk_mode    = OS9_RAMDISK_FORMAT;
            cfg->ramdisk_path[0] = '\0';
            return true;
        }
        cfg->ramdisk_mode = OS9_RAMDISK_PRELOAD;
        snprintf(cfg->ramdisk_path, sizeof(cfg->ramdisk_path), "%s", val);
        return true;
    }
    if (streq_ci(key, "clock_mhz") || streq_ci(key, "clock")) {
        uint32_t v = 0u;
        if (streq_ci(val, "default") || streq_ci(val, "auto")) {
            cfg->clock_mhz = 0u;
            return true;
        }
        if (parse_u32(val, &v) && (v == 150u || v == 300u)) {
            cfg->clock_mhz = (uint16_t)v;
            return true;
        }
        return false;
    }
    if (streq_ci(key, "vm_speed") || streq_ci(key, "speed")) {
        if (streq_ci(val, "max") || streq_ci(val, "off") ||
            streq_ci(val, "default") || streq_ci(val, "auto") ||
            strcmp(val, "0") == 0) {
            cfg->vm_speed_khz = 0u;
            return true;
        }
        if (streq_ci(val, "coco") || streq_ci(val, "1.79")) {
            cfg->vm_speed_khz = 1790u;
            return true;
        }
        if (streq_ci(val, "3.58")) {
            cfg->vm_speed_khz = 3580u;
            return true;
        }
        if (streq_ci(val, "0.89")) {
            cfg->vm_speed_khz = 895u;
            return true;
        }
        uint32_t v = 0u;
        if (parse_u32(val, &v) && v >= 100u && v <= 20000u) {
            cfg->vm_speed_khz = v;
            return true;
        }
        return false;
    }
    if (streq_ci(key, "lcd_bkl") || streq_ci(key, "backlight")) {
        uint32_t v = 0u;
        if (streq_ci(val, "default") || streq_ci(val, "auto")) {
            cfg->lcd_bkl = 0u;
            return true;
        }
        if (parse_u32(val, &v) && v >= 16u && v <= 240u) {
            cfg->lcd_bkl = (uint8_t)v;
            return true;
        }
        return false;
    }
    if (streq_ci(key, "kbd_bkl") || streq_ci(key, "key_backlight")) {
        uint32_t v = 0u;
        if (streq_ci(val, "default") || streq_ci(val, "auto")) {
            cfg->kbd_bkl = OS9_INI_KBD_UNSET;
            return true;
        }
        if (parse_u32(val, &v) && v <= 240u) {
            cfg->kbd_bkl = (uint8_t)v;
            return true;
        }
        return false;
    }
    if (streq_ci(key, "net_listen")) return parse_bool(val, &cfg->net_listen);
    if (streq_ci(key, "t1_shell") || streq_ci(key, "serial_shell")) {
        bool b = false;
        if (parse_bool(val, &b)) {
            cfg->t1_shell = b;
            return true;
        }
        return false;
    }
    if (streq_ci(key, "startup")) {
        bool b = true;
        if (parse_bool(val, &b)) {
            cfg->startup = b;
            return true;
        }
        return false;
    }
    if (streq_ci(key, "tz_offset") || streq_ci(key, "tz") || streq_ci(key, "timezone")) {
        int16_t mins = 0;
        bool    exp  = false;
        if (parse_tz_offset_min(val, &mins, &exp)) {
            cfg->tz_offset_min = mins;
            cfg->tz_offset_set = exp;
            return true;
        }
        return false;
    }
    return false;
}

unsigned os9_ini_parse(os9_ini_t *cfg, const char *data, size_t len) {
    if (cfg == NULL) return 0u;
    cfg->loaded = true;
    if (data == NULL || len == 0u) return 0u;

    unsigned applied = 0u;
    size_t pos = 0u;
    while (pos < len) {
        size_t line_start = pos;
        /* Accept LF (Unix), CRLF (Windows), and bare CR (native OS-9 editors). */
        while (pos < len && data[pos] != '\n' && data[pos] != '\r') pos++;
        size_t line_len = pos - line_start;
        if (pos < len) {
            if (data[pos] == '\r' && pos + 1u < len && data[pos + 1u] == '\n') {
                pos += 2u;
            } else {
                pos++;
            }
        }

        const char *line = NULL;
        line_len = trim_span(data + line_start, line_len, &line);
        if (line_len == 0u || line[0] == '#' || line[0] == ';' || line[0] == '[') {
            continue;
        }

        /* Find '=' separator. */
        size_t eq = 0u;
        while (eq < line_len && line[eq] != '=') eq++;
        if (eq == 0u || eq >= line_len) continue;

        /* Trim key. */
        const char *kp = NULL;
        size_t klen = trim_span(line, eq, &kp);
        if (klen == 0u || klen >= 32u) continue;
        char key[32];
        memcpy(key, kp, klen);
        key[klen] = '\0';

        /* Trim value, stopping at unquoted inline '#' or ';' only at start or
         * after whitespace so FAT paths containing '#' or ';' parse intact (M1). */
        const char *vp = NULL;
        size_t vlen = trim_span(line + eq + 1u, line_len - (eq + 1u), &vp);
        bool in_q = false;
        char qch  = '\0';
        for (size_t i = 0u; i < vlen; i++) {
            char c = vp[i];
            if (!in_q && i == 0u && (c == '"' || c == '\'')) {
                in_q = true;
                qch  = c;
            } else if (in_q && c == qch) {
                in_q = false;
            } else if (!in_q && (c == '#' || c == ';') &&
                       (i == 0u || vp[i - 1u] == ' ' || vp[i - 1u] == '\t')) {
                vlen = i;
                break;
            }
        }
        vlen = trim_span(vp, vlen, &vp);
        /* L2: strip matching outer quotes BEFORE clamping length so a long
         * quoted path never loses its closing quote and retains its opening one. */
        if (vlen >= 2u && ((vp[0] == '"' && vp[vlen - 1u] == '"') ||
                           (vp[0] == '\'' && vp[vlen - 1u] == '\''))) {
            vp++;
            vlen -= 2u;
        }
        if (vlen >= OS9_INI_PATH_MAX) vlen = OS9_INI_PATH_MAX - 1u;
        char val[OS9_INI_PATH_MAX];
        memcpy(val, vp, vlen);
        val[vlen] = '\0';

        if (apply_kv(cfg, key, val)) {
            applied++;
        }
    }
    return applied;
}

static void fmt_append(char *out, size_t cap, size_t *pos, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static void fmt_append(char *out, size_t cap, size_t *pos, const char *fmt, ...) {
    if (cap == 0u || *pos + 1u >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out + *pos, cap - *pos, fmt, ap);
    va_end(ap);
    if (n > 0) {
        size_t avail = cap - 1u - *pos;
        *pos += ((size_t)n < avail) ? (size_t)n : avail;
    }
}

const char *os9_ini_cpu_name(os9_vm_cpu_mode_t mode) {
    switch (mode) {
    case OS9_VM_CPU_6809:     return "6809";
    case OS9_VM_CPU_6309_EMU: return "6309_emu";
    case OS9_VM_CPU_6309_NAT:
    default:                  return "6309";
    }
}

unsigned os9_ini_sty_cols(uint8_t sty) {
    switch (sty) {
    case OS9_STY_PC_40X32: return 40u;
    case OS9_STY_PC_53X32: return 53u;
    case OS9_STY_PC_80X32: return 80u;
    case OS9_STY_PC_64X32:
    default:               return 64u;
    }
}

static bool path_needs_quotes(const char *s) {
    size_t n = strlen(s);
    if (n == 0u) return false;
    if (s[0] == ' ' || s[0] == '\t' || s[n - 1u] == ' ' || s[n - 1u] == '\t') {
        return true;
    }
    for (size_t i = 0u; i < n; i++) {
        if (s[i] == '#' || s[i] == ';' || s[i] == '\'' || s[i] == '"') {
            return true;
        }
    }
    return false;
}

static void fmt_path_kv(char *out, size_t cap, size_t *pos, const char *key, const char *val) {
    /* M1: quote paths containing '#', ';', quotes, or edge spaces (FAT forbids '"'). */
    if (path_needs_quotes(val)) {
        fmt_append(out, cap, pos, "%s = \"%s\"\n", key, val);
    } else {
        fmt_append(out, cap, pos, "%s = %s\n", key, val);
    }
}

size_t os9_ini_format(const os9_ini_t *cfg, char *out, size_t cap) {
    if (out == NULL || cap == 0u) return 0u;
    out[0] = '\0';
    if (cfg == NULL) return 0u;

    size_t pos = 0u;
    fmt_append(out, cap, &pos, "# pico-os9 configuration (/os9/os9.ini)\n");
    fmt_append(out, cap, &pos, "[pico-os9]\n");
    if (cfg->dd_dev[0] != '\0' && !streq_ci(cfg->dd_dev, "h0")) {
        fmt_append(out, cap, &pos, "dd = %s\n", cfg->dd_dev);
    }
    if (cfg->boot_disk[0] != '\0') {
        fmt_path_kv(out, cap, &pos, "boot_disk", cfg->boot_disk);
    }
    for (unsigned d = 0u; d < OS9_INI_DRIVES; d++) {
        char dkey[4] = { 'd', (char)('0' + d), '\0', '\0' };
        if (cfg->drives[d][0] != '\0') {
            fmt_path_kv(out, cap, &pos, dkey, cfg->drives[d]);
        } else if (cfg->drives_explicit[d]) {
            fmt_append(out, cap, &pos, "%s = none\n", dkey);
        }
    }
    fmt_append(out, cap, &pos, "cpu = %s\n", os9_ini_cpu_name(cfg->cpu_mode));
    fmt_append(out, cap, &pos, "console_sty = %u\n", os9_ini_sty_cols(cfg->console_sty));
    fmt_append(out, cap, &pos, "status_bar = %s\n", cfg->status_bar ? "on" : "off");
    fmt_append(out, cap, &pos, "view = %s\n", cfg->subpixel ? "subpixel" : "averaged");
    fmt_append(out, cap, &pos, "artifacts = %s\n", os9_artifacts_key(cfg->artifacts));
    fmt_append(out, cap, &pos, "artifact_phase = %s\n",
               os9_artifact_phase_key(cfg->artifact_phase));
    fmt_append(out, cap, &pos, "joystick = %s\n", os9_joy_mode_key(cfg->joystick));

    if (cfg->ramdisk_mode == OS9_RAMDISK_FORMAT) {
        fmt_append(out, cap, &pos, "ramdisk = format\n");
    } else if (cfg->ramdisk_mode == OS9_RAMDISK_PRELOAD && cfg->ramdisk_path[0] != '\0') {
        fmt_path_kv(out, cap, &pos, "ramdisk", cfg->ramdisk_path);
    } else {
        fmt_append(out, cap, &pos, "ramdisk = preserve\n");
    }

    if (cfg->clock_mhz == 150u || cfg->clock_mhz == 300u) {
        fmt_append(out, cap, &pos, "clock_mhz = %u\n", (unsigned)cfg->clock_mhz);
    }
    if (cfg->vm_speed_khz >= 100u && cfg->vm_speed_khz <= 20000u) {
        fmt_append(out, cap, &pos, "vm_speed = %lu\n", (unsigned long)cfg->vm_speed_khz);
    }
    if (cfg->lcd_bkl >= 16u && cfg->lcd_bkl <= 240u) {
        fmt_append(out, cap, &pos, "lcd_bkl = %u\n", (unsigned)cfg->lcd_bkl);
    }
    if (cfg->kbd_bkl <= 240u) {
        fmt_append(out, cap, &pos, "kbd_bkl = %u\n", (unsigned)cfg->kbd_bkl);
    }
    if (cfg->t1_shell) {
        fmt_append(out, cap, &pos, "t1_shell = on\n");
    }
    if (cfg->net_listen) {
        fmt_append(out, cap, &pos, "net_listen = on\n");
    }
    if (!cfg->startup) {
        fmt_append(out, cap, &pos, "startup = off\n");
    }
    if (cfg->tz_offset_set) {
        int tz  = (int)cfg->tz_offset_min;
        char sg = (tz < 0) ? '-' : '+';
        int atz = (tz < 0) ? -tz : tz;
        fmt_append(out, cap, &pos, "tz_offset = %c%02d:%02d\n", sg, atz / 60, atz % 60);
    }
    return pos;
}
