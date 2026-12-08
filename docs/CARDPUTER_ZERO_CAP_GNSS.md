# CardputerZero CAP GNSS status

The real-radio Linux Companion controls the CAP LoRa-1262 GNSS receiver from
`/dev/ttyS0` as its sole application reader. It is off by default on a fresh
installation. Setup includes a persistent GPS receiver On/Off row; Companion's
existing `gps on` and `gps off` commands save that choice, so it survives
restarts. An existing saved On preference is preserved during upgrades.

When enabled, the UART is opened nonblocking at 115200 baud, 8N1; a bounded
512-byte poll runs after the radio and Companion protocol loops. `TIOCEXCL`
prevents a later process from opening the tty while Companion owns it. When
disabled, Companion briefly opens the port to send the receiver's documented
CASIC `$PCAS12,65535*1E` timed-standby command, then closes it and stops reading
NMEA. The standby request is refreshed every 12 hours because the receiver's
timed standby period is limited to 65535 seconds. Turning GNSS on reopens the
UART and sends the receiver's hot-start command. A missing, inaccessible, or
already exclusive tty is reported as unavailable and does not fail Companion
or radio startup.

This does not switch the CAP's shared 5 V rail: that rail also powers the LoRa
radio. The provider does not toggle the CAP power rail, SPI, expander, or LoRa
reset. While off, GNSS does not continuously consume UART bandwidth or process
NMEA, and LoRa continues running.

The provider uses the Linux/glibc encoded 115200 termios value and checks both
speed-setting calls. Some ARM64 build headers define public `B115200` as the
numeric value `115200`, which the Cardputer's `cfset*speed()` rejects; ignoring
that error had left the port at its inherited 9600 baud and yielded no valid
NMEA. The PTY test reads the configured input and output speeds back to guard
against that regression.

This local status integration does not toggle the CAP's shared 5 V rail, SPI,
or LoRa reset. It does not update node coordinates, Advert location policy,
telemetry preferences, or telemetry payloads. The GUI asks the Companion for
the local `gps diag` CLI response and displays receiver state, satellites used,
coordinates, and fix age. Coordinates are not sent over MeshCore by this
feature.

The UI reports receiver off, unavailable, searching, valid, and stale. A valid
fix becomes stale after five seconds without a newer valid NMEA fix. GGA and
RMC sentences are checksum-validated; invalid records do not replace the last
valid coordinates. If GNSS is enabled but the UART is unavailable at startup,
the provider retries its nonblocking open every two seconds and can recover
after another reader exits. Setup's On/Off value is read from the persisted
Companion preference; it does not open the GNSS status screen or start the
receiver.

## Share my position

Tools → Share position is an explicit, one-message action. Choose a configured
channel or saved Chat contact, review the destination, and select Send. A fresh
fix (no more than five seconds old) is sent immediately. Otherwise, the GUI
shows a two-minute wait; Esc cancels it. When the saved GPS preference is Off,
the GUI requests Companion's `gps once` acquisition. The CAP provider keeps the
saved preference unchanged, stops after its first valid fix, and enforces a
two-minute lease so a closed GUI cannot leave it running indefinitely. Cancel,
timeout, local send failure, and a lost GUI connection attempt `gps off`; the
existing On preference is left alone.

The outgoing body is plain text in Solo's `[LOC]latitude,longitude` form, with
five decimal places. For a DM, the local node name is appended after a space,
as Solo expects for contact location messages. Channel and DM sends use the
normal Companion text commands. Merely opening Tools or selecting a destination
sends neither a message nor an Advert; only the explicit Send selection starts
the acquisition/send flow. No position is added to Adverts or telemetry.

## One-time Advert location

Flood Advert and Zero-hop Advert each open a choice for Without coordinates,
With coordinates, or Cancel. Cancel is selected initially. With coordinates
uses only a fresh fix (five seconds or newer); otherwise, the GUI uses the same
two-minute `gps once` flow described above. If the stored GPS preference is
Off, the temporary acquisition is stopped after send, cancel, or timeout, and
the saved preference remains Off. A timeout presents `No GPS fix` with Cancel
selected; sending an Advert without coordinates requires a second, explicit
confirmation.

Coordinates use the standard AdvertDataBuilder latitude/longitude fields in
microdegrees and are applied to that packet only. The local companion's
`advert.loc` preference and node coordinates are not changed. Zero-hop remains
zero-hop; Flood remains scoped with the configured default flood scope. Existing
clients that send the original two-byte `CMD_SEND_SELF_ADVERT` request retain
their existing `advert.loc` behavior. The GUI's optional request extension is
`[CMD_SEND_SELF_ADVERT, mode, 0x4c, has_location, ...]`, where mode is 1 for
Flood and 0 for Zero-hop, `has_location` is 0 for no coordinates or 1 followed
by signed little-endian `int32` latitude and longitude in microdegrees.

## Hardware acceptance plan

1. Close the standalone GPS viewer so Companion is the only process opening
   `/dev/ttyS0`; keep the CAP attached and Companion running.
2. Launch MeshCore from AppLaunch and open Tools → GNSS Status outdoors with a
   clear sky view. Confirm Searching transitions to Fix valid and that the
   satellite count, coordinates, and age update.
3. Keep the GNSS screen open while a second node sends one channel message and
   one DM in the agreed test network. Verify both arrive, the radio remains
   available, and no Advert or telemetry contains coordinates.
4. Observe fix loss by shielding or leaving the sky view, then restore the
   view and verify Stale (after five seconds) and recovery. Confirm Companion
   remains active throughout.
5. Repeat with the UART deliberately unavailable only in a controlled service
   test: Companion and LoRa must remain operational, and the GUI should show
   Receiver unavailable. Restore the normal serial owner afterward.

Native tests use checksum-valid generic GGA capture lines in
`tests/fixtures/cap_gnss_nmea.txt` to cover fix,
no-fix, recovery, stale age, and invalid checksum behavior. They do not replace
the physical concurrent GNSS/LoRa acceptance test above.
