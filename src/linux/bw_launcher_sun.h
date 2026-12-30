/* bw_launcher_sun.h - the launcher's background by the sun: where the sun
 * stands at this computer's place, from its time zone.
 *
 * The place: BW_LAUNCHER_LATLON=<lat>,<lon> (degrees, north and east
 * positive), else the time zone's principal city in tzdata's zone1970.tab /
 * zone.tab (TZ, the /etc/localtime link or /etc/timezone; aliases through
 * tzdata.zi), else the UTC offset's longitude on the equator.
 *
 * The scene's times (bw_launcher_scene.h) hold by an hour of a fixed day:
 * bw_sun_hour gives the hour of that day the sun's height and direction
 * match, so dawn and dusk come at the real sunrise and sunset, through the
 * year. */
#ifndef BW_LAUNCHER_SUN_H
#define BW_LAUNCHER_SUN_H

#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The place (cached after the first call). src: what it came from, for
 * the log ("timezone Europe/Berlin", "BW_LAUNCHER_LATLON", ...). */
void bw_sun_place(double *lat, double *lon, const char **src);

/* The sun's elevation (degrees) at time t and the place; *rising: before
 * the sun's highest point of the day. */
double bw_sun_elevation(time_t t, double lat, double lon, int *rising);

/* The scene's hour (0..24) for an elevation and direction:
 *   above 6 deg: day; 6 to -0.833 (the sun's rim at the horizon): day to
 *   dawn or dusk; to -6 (civil twilight): dawn or dusk; to -12: to night;
 *   below: night. */
double bw_sun_scene_hour(double elevation, int rising);

/* All of it for now: the scene's hour by the sun at this place. */
double bw_sun_hour_now(void);

#ifdef __cplusplus
}
#endif
#endif
