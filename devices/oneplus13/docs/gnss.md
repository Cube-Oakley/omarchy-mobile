# GNSS — October 14, 2026

The receiver is part of the modem and is reached through its QMI location
service (LOC, service 16) over QRTR. It works on the native kernel: a
standalone session indoors reported a fix within about
45 seconds of a cold start and settled near 4–5 m horizontal uncertainty,
with satellite reports every second. No SIM or network assistance is needed.

## Quirks of this modem's LOC service

- The client must first tell its interface revision (`INFORM_CLIENT_REVISION`,
  0x0020; 0xA0 works).
- `REG_EVENTS` (0x0021) must carry the client type "framework"
  (TLV 0x11 = 1, AFW). Without it every event mask is refused with
  InvalidArgument, and the session start then fails (GeneralError). This is
  why `qmicli --loc-follow-*` cannot be used here; ModemManager's location
  support will likely hit the same.
- Fresh boots restore the engine lock to `all`. The bridge now reads it and
  temporarily permits mobile-initiated sessions (`all` → `mt`, `mi` → `none`),
  preserving the restriction on mobile-terminated sessions. It restores the
  original lock after the last client disconnects, on failed starts, and on
  orderly termination, provided another client has not changed it. EFS remains
  read-only with the existing rmtfs RAM shadow; no persistent NV write is needed.
- It produces no NMEA itself (setting NMEA types: NotSupported).

## `op13-gnss` (`adapter/gnss/op13-gnss.py`)

Started by the session once the modem is running. It serves NMEA lines on
`/run/gnss-share.sock` (the path and plain-line protocol of postmarketOS's
gnss-share, which GeoClue's NMEA source reads) and runs a GNSS session only
while a client is connected; with none, the engine is stopped. GGA and RMC
are built from the position reports (time from the report's UTC timestamp,
satellites used, HDOP, altitude above mean sea level and the geoid
separation, speed and course when present). Locations are never logged.

Verified: one client received GGA and RMC once a second from the first
second (7 satellites, HDOP 1.6); the engine stopped when it disconnected.

## GeoClue

GeoClue 2.8.2 and its standard notification-based authorization agent are now
installed from signed Arch Linux ARM packages. The native session starts the
agent on the desktop bus. GeoClue 2.8 waits for that agent even when an
application is already authorized. `20-native-nmea.conf` enables the local
socket source and disables network location providers and location submission;
normal application authorization remains enabled.

A bounded D-Bus acceptance probe (`scripts/gnss-geoclue-probe.py`) received a
valid location and timestamp in about 65 seconds. During the session the modem
lock read back `mt`; after disconnect it read back `all`. Only fix status,
reported accuracy and timestamp presence were printed, never coordinates.
The probe's temporary authorization was removed. After a normal reboot, both
services started automatically; the first indoor acquisition timed out after
90 seconds, and a second bounded attempt obtained a fix after 44 seconds.
The engine lock again returned to `all` on disconnect. GeoClue's reported 1 m
accuracy is its NMEA estimate, not a measured positioning error.

## Not yet

- Interactive application permission prompts and application-specific location
  behavior need owner confirmation.
- Satellite (GSV) sentences, assisted GNSS (time/position injection, XTRA).
- Resume behavior and extended cold-start/reacquisition testing.
