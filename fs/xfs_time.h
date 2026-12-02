/* XFS Unix timestamps to GEMDOS local time. GPL-2.0-or-later. */
#ifndef XFS_TIME_H
#define XFS_TIME_H

#include "portab.h"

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
