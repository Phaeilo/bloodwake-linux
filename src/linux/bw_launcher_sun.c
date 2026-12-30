/* bw_launcher_sun.c - the launcher's background by the sun (bw_launcher_sun.h).
 *
 * The place from the time zone and the sun's position follow sunpos.c (an
 * example the port's maintainer supplied): the zone's principal city from
 * tzdata, and the Astronomical Almanac's low-precision solar position
 * (about 0.01 deg, 1950-2050). Reads only /etc and tzdata, which the host's
 * sandbox allows (bw_sandbox.c). */
#define _DEFAULT_SOURCE
#include "bw_launcher_sun.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DEG (M_PI / 180.0)

static const char *const k_zoneinfo[] = { "/usr/share/zoneinfo", "/etc/zoneinfo" /* NixOS */ };

static FILE *open_zoneinfo(const char *file)
{
    char path[PATH_MAX];
    const char *env = getenv("TZDIR");
    FILE *f;
    if (env && *env) {
        snprintf(path, sizeof path, "%s/%s", env, file);
        if ((f = fopen(path, "r")))
            return f;
    }
    for (size_t i = 0; i < sizeof k_zoneinfo / sizeof k_zoneinfo[0]; i++) {
        snprintf(path, sizeof path, "%s/%s", k_zoneinfo[i], file);
        if ((f = fopen(path, "r")))
            return f;
    }
    return NULL;
}

/* A zone name from a path or TZ value: without ".../zoneinfo/", "posix/",
 * "right/". */
static void set_zone(char *out, size_t len, const char *s)
{
    const char *p = strstr(s, "zoneinfo/");
    if (p)
        s = p + 9;
    if (!strncmp(s, "posix/", 6) || !strncmp(s, "right/", 6))
        s += 6;
    snprintf(out, len, "%s", s);
}

/* The system's IANA zone, e.g. "Europe/Berlin". 0 when found. */
static int zone_name(char *out, size_t len)
{
    const char *tz = getenv("TZ");
    char buf[PATH_MAX];
    ssize_t n;
    FILE *f;
    if (tz && *tz) {
        set_zone(out, len, tz + (*tz == ':'));
        return 0;
    }
    n = readlink("/etc/localtime", buf, sizeof buf - 1);
    if (n > 0) {
        buf[n] = 0;
        if (strstr(buf, "zoneinfo/")) {
            set_zone(out, len, buf);
            return 0;
        }
    }
    if ((f = fopen("/etc/timezone", "r")) != NULL) {     /* Debian's */
        int ok = fgets(out, (int)len, f) != NULL;
        fclose(f);
        if (ok) {
            out[strcspn(out, "\r\n \t")] = 0;
            if (*out)
                return 0;
        }
    }
    return -1;
}

/* An alias's zone ("L Target Alias" in tzdata.zi). 0 when found. */
static int resolve_link(const char *name, char *out, size_t len)
{
    FILE *f = open_zoneinfo("tzdata.zi");
    char line[512], target[256], alias[256];
    int found = -1;
    if (!f)
        return -1;
    while (found && fgets(line, sizeof line, f))
        if (line[0] == 'L' && sscanf(line, "L %255s %255s", target, alias) == 2
                && !strcmp(alias, name)) {
            snprintf(out, len, "%s", target);
            found = 0;
        }
    fclose(f);
    return found;
}

/* ISO 6709 +DDMM[SS] / +DDDMM[SS], in degrees. */
static double iso6709(const char *s, int degdigits, const char **end)
{
    int sign = *s++ == '-' ? -1 : 1, nd = 0;
    char tmp[4] = { 0 };
    double v;
    while (isdigit((unsigned char)s[nd]))
        nd++;
    *end = s + nd;
    if (nd < degdigits + 2)
        return 0;
    memcpy(tmp, s, (size_t)degdigits);
    v = atoi(tmp);
    memset(tmp, 0, sizeof tmp);
    memcpy(tmp, s + degdigits, 2);
    v += atoi(tmp) / 60.0;
    if (nd >= degdigits + 4) {
        memcpy(tmp, s + degdigits + 2, 2);
        v += atoi(tmp) / 3600.0;
    }
    return sign * v;
}

/* The zone's coordinates from a zone(1970).tab. 0 when found. */
static int lookup_tab(const char *file, const char *name, double *lat, double *lon)
{
    FILE *f = open_zoneinfo(file);
    char line[512];
    if (!f)
        return -1;
    while (fgets(line, sizeof line, f)) {
        char *save, *codes, *coord, *zone;
        const char *p;
        if (line[0] == '#')
            continue;
        codes = strtok_r(line, "\t", &save);
        coord = strtok_r(NULL, "\t", &save);
        zone = strtok_r(NULL, "\t\n", &save);
        if (!codes || !coord || !zone || strcmp(zone, name))
            continue;
        *lat = iso6709(coord, 2, &p);
        *lon = iso6709(p, 3, &p);
        fclose(f);
        return 0;
    }
    fclose(f);
    return -1;
}

static int lookup_zone(const char *name, double *lat, double *lon)
{
    return !lookup_tab("zone1970.tab", name, lat, lon) || !lookup_tab("zone.tab", name, lat, lon)
               ? 0 : -1;
}

void bw_sun_place(double *lat, double *lon, const char **src)
{
    static int done;
    static double s_lat, s_lon;
    static char s_src[300];
    if (!done) {
        const char *e = getenv("BW_LAUNCHER_LATLON");
        char zone[256] = "", real[256];
        if (e && sscanf(e, "%lf,%lf", &s_lat, &s_lon) == 2)
            snprintf(s_src, sizeof s_src, "BW_LAUNCHER_LATLON");
        else if (!zone_name(zone, sizeof zone)
                 && (!lookup_zone(zone, &s_lat, &s_lon)
                     || (!resolve_link(zone, real, sizeof real) && !lookup_zone(real, &s_lat, &s_lon))))
            snprintf(s_src, sizeof s_src, "timezone %s", zone);
        else {                          /* the standard time's offset: a longitude only */
            time_t now = time(NULL);
            struct tm lt;
            localtime_r(&now, &lt);
            s_lon = (lt.tm_gmtoff - (lt.tm_isdst > 0 ? 3600 : 0)) / 3600.0 * 15.0;
            s_lat = 0;
            snprintf(s_src, sizeof s_src, "UTC offset (no time zone city; on the equator)");
        }
        done = 1;
    }
    *lat = s_lat;
    *lon = s_lon;
    if (src)
        *src = s_src;
}

double bw_sun_elevation(time_t t, double lat, double lon, int *rising)
{
    double n = (double)t / 86400.0 + 2440587.5 - 2451545.0;    /* days since J2000 */
    double L = fmod(280.460 + 0.9856474 * n, 360.0);
    double g = fmod(357.528 + 0.9856003 * n, 360.0) * DEG;
    double lambda = (L + 1.915 * sin(g) + 0.020 * sin(2 * g)) * DEG;
    double eps = (23.439 - 0.0000004 * n) * DEG;
    double ra = atan2(cos(eps) * sin(lambda), cos(lambda));
    double dec = asin(sin(eps) * sin(lambda));
    double gmst = fmod(18.697374558 + 24.06570982441908 * n, 24.0) * 15.0;
    double ha = fmod(gmst + lon - ra / DEG, 360.0);
    if (ha < -180)
        ha += 360;
    if (ha > 180)
        ha -= 360;
    if (rising)
        *rising = ha < 0;
    return asin(sin(lat * DEG) * sin(dec) + cos(lat * DEG) * cos(dec) * cos(ha * DEG)) / DEG;
}

/* e in [e0, e1] onto [h0, h1], straight. */
static double span(double e, double e0, double e1, double h0, double h1)
{
    double t = (e - e0) / (e1 - e0);
    return h0 + (h1 - h0) * (t < 0 ? 0 : t > 1 ? 1 : t);
}

double bw_sun_scene_hour(double e, int rising)
{
    /* The scene's day (bw_launcher_scene.cpp's keys): night to 5, dawn 6 to
     * 7.5, day 9 to 17.5, dusk 19 to 20.5, night from 22; between them,
     * blends. Morning climbs that day's first half, evening its second.
     * Night from -12 (nautical twilight's end, dark enough), not -18: a
     * summer night that never gets there would turn from dusk to dawn at
     * midnight without one. */
    if (rising) {
        if (e <= -12) return 5.0;
        if (e <= -6) return span(e, -12, -6, 5.0, 6.0);
        if (e <= -0.833) return span(e, -6, -0.833, 6.0, 7.5);
        if (e <= 6) return span(e, -0.833, 6, 7.5, 9.0);
        return 12.0;
    }
    if (e <= -12) return 22.0;
    if (e <= -6) return span(e, -6, -12, 20.5, 22.0);
    if (e <= -0.833) return span(e, -0.833, -6, 19.0, 20.5);
    if (e <= 6) return span(e, 6, -0.833, 17.5, 19.0);
    return 12.0;
}

double bw_sun_hour_now(void)
{
    double lat, lon, e;
    const char *src;
    int rising;
    static int logged;
    bw_sun_place(&lat, &lon, &src);
    e = bw_sun_elevation(time(NULL), lat, lon, &rising);
    if (!logged) {
        fprintf(stderr, "[LAUNCHER] background by the sun: %.2f%c %.2f%c (%s), the sun at %+.1f deg, "
                "%s\n", fabs(lat), lat >= 0 ? 'N' : 'S', fabs(lon), lon >= 0 ? 'E' : 'W', src, e,
                rising ? "rising" : "setting");
        logged = 1;
    }
    return bw_sun_scene_hour(e, rising);
}
