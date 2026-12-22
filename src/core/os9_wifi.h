/* os9_wifi.h — /os9/wifi.ini, the network's name and password (design.md §7 M11).
 *
 * They are not in os9.ini because programs can read /sd. fm_pcf.c neither lists nor
 * opens this file, whatever its name's case or trailing dots.
 */
#ifndef PICO_OS9_WIFI_H
#define PICO_OS9_WIFI_H

#include <stdbool.h>
#include <stddef.h>

#include "config.h"

#define OS9_WIFI_INI "/os9/wifi.ini"

typedef enum {
    OS9_WIFI_OPEN = 0, /* no password */
    OS9_WIFI_WPA2 = 1, /* the default with one */
    OS9_WIFI_WPA3 = 2, /* WPA3, or WPA2 where that is all there is */
} os9_wifi_auth_t;

typedef struct {
    char            ssid[OS9_WIFI_SSID_MAX + 1u];
    char            pass[OS9_WIFI_PASS_MAX + 1u];
    char            country[3]; /* "CA", or empty for the channels allowed everywhere */
    os9_wifi_auth_t auth;
} os9_wifi_cfg_t;

/* NULL if data[0..len-1] names a network that can be joined; otherwise what is
 * wrong with it, and *cfg is empty. No message has any of the file in it. */
const char *os9_wifi_parse(os9_wifi_cfg_t *cfg, const char *data, size_t len);

/* Whether a path from the card's root ("os9/wifi.ini", with or without a leading
 * slash) is this file, as FatFs would match it. */
bool os9_wifi_is_secret(const char *path);

#endif /* PICO_OS9_WIFI_H */
