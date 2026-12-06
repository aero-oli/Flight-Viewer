"""GPS week/milliseconds to UTC. Effective leap seconds begin at UTC midnight."""

from datetime import UTC, datetime, timedelta

GPS_EPOCH = datetime(1980, 1, 6, tzinfo=UTC)
LEAP_DATES = (
    "1981-07-01",
    "1982-07-01",
    "1983-07-01",
    "1985-07-01",
    "1988-01-01",
    "1990-01-01",
    "1991-01-01",
    "1992-07-01",
    "1993-07-01",
    "1994-07-01",
    "1996-01-01",
    "1997-07-01",
    "1999-01-01",
    "2006-01-01",
    "2009-01-01",
    "2012-07-01",
    "2015-07-01",
    "2017-01-01",
)
GPS_LEAPS = tuple(
    (datetime.fromisoformat(day).replace(tzinfo=UTC) - GPS_EPOCH).total_seconds() + i
    for i, day in enumerate(LEAP_DATES, 1)
)


def gps_utc(week: float, milliseconds: float) -> datetime | None:
    if not 1024 <= week < 8192 or week != int(week) or not 0 <= milliseconds < 604_800_000:
        return None
    seconds = week * 604800 + milliseconds / 1000
    if any(leap - 1 <= seconds < leap for leap in GPS_LEAPS):
        return None  # datetime cannot represent 23:59:60.
    return GPS_EPOCH + timedelta(seconds=seconds - sum(leap <= seconds for leap in GPS_LEAPS))
