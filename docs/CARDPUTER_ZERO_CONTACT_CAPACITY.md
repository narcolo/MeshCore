# Cardputer Zero Companion contact capacity

The native Linux Companion uses a dynamically growing contact table. It has no
Linux `MAX_CONTACTS` ceiling and does not evict a saved contact when manual add
or Advert auto-add adds another one. The eight temporary anonymous-request
slots remain separate and are not included in the persistent contact count.
The Linux implementation leaves the microcontroller fixed-array capacity and
overwrite behavior unchanged.

Contacts continue to use the existing `/contacts3` fixed-record format (152
bytes per record). Linux writes a complete new snapshot to a temporary file,
syncs it, and renames it over `/contacts3` only after all records were written.
A failed temporary write leaves the previous snapshot in place. The contact
record schema and field offsets are unchanged.

`CMD_GET_CONTACTS` reports a 32-bit count and streams the complete list. The
Companion emits at most one contact response frame per runtime loop pass, so a
large list sync does not turn into a blocking radio-side loop. The Linux GUI
and TCP client retain the complete response; the GUI scrolls the returned
contacts rather than imposing a separate row limit.

The older `CMD_DEVICE_QUERY` capacity hint is one byte and reports half the
contact capacity. Linux advertises `255` (the largest non-wrapping hint, or
510 contacts under that convention). This field is advisory; it is not the
enumeration count and does not cap `CMD_GET_CONTACTS`. Actual discovery of
1,000 records in the official Android app over BLE remains a hardware/client
acceptance check; this change does not add a mobile-client limit or change the
BLE protocol.
