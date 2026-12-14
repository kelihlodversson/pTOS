/* XFS Unix timestamps to GEMDOS local time. GPL-2.0-or-later. */
#ifndef XFS_TIME_H
#define XFS_TIME_H

#include "portab.h"

/* Packed GEMDOS dates use a two-second local time field. A zero date
 * denotes an unavailable timestamp. */
static inline QUAD xfs_unix_time(UWORD date, UWORD time, LONG seconds_west)
{
    static const UWORD month_days[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    unsigned year = 1980 + (date >> 9);
    unsigned month = (date >> 5) & 15;
    unsigned day = date & 31;
    ULONG days;

    if (!month || month > 12 || !day)
        return 0;
    days = 365 * (year - 1970) + (year - 1969) / 4 - (year > 2100);
    days += month_days[month - 1] + day - 1;
    if (month > 2 && !(year % 4) && year != 2100)
        days++;
    return (QUAD)days * 86400 + (time >> 11) * 3600 +
           ((time >> 5) & 63) * 60 + (time & 31) * 2 + seconds_west;
}

/* Subtract the DOS epoch before narrowing, keeping all dates through
 * 2107 representable without a freestanding 64-bit division helper.
 * Gregorian calendar calculation from Howard Hinnant's civil_from_days. */
static inline void xfs_dos_time(QUAD utc, LONG seconds_west, UWORD *outdate, UWORD *outtime)
{
    LONG days, secs, z, era, doe, yoe, y, doy, mp, d, m;
    UWORD hh, mm, ss;
    ULONG elapsed;
    QUAD epoch = (QUAD)315532800L + seconds_west;

    if (utc < epoch)
        elapsed = 0;
    else if (utc >= epoch + (QUAD)4039286400UL) /* 2108-01-01 */
        elapsed = 4039286399UL;
    else
        elapsed = (ULONG)(utc - epoch);
    days = elapsed / 86400UL + 3652; /* 1970-01-01 to 1980-01-01 */
    secs = elapsed % 86400UL;

    z = days + 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe/1460 + doe/36524 - doe/146096) / 365;
    y = yoe + era * 400;
    doy = doe - (365*yoe + yoe/4 - yoe/100);
    mp = (5*doy + 2) / 153;
    d = doy - (153*mp + 2)/5 + 1;
    m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2) ? 1 : 0;

    hh = (UWORD)(secs / 3600);
    mm = (UWORD)((secs / 60) % 60);
    ss = (UWORD)(secs % 60);

    *outdate = (UWORD)(((y - 1980) << 9) | (m << 5) | d);
    *outtime = (UWORD)((hh << 11) | (mm << 5) | (ss / 2));
}

#endif
