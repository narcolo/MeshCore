# Cardputer Zero GUI history storage

This document describes the history-storage implementation shipped in
`v1.19.0-cardputer-zero.4` (Debian package
`1.19.0.cardputer.zero.4`). The app version is supplied at build time through
`MESHCORE_APP_VERSION`; the package builder converts the same release string to
the Debian version.

## Format and compatibility

The GUI stores channel history in `MCH3` and direct-message history in `MCD2`.
Files remain keyed by the full local Companion public key and channel
configuration identity or remote contact public key. Older `MCH2` and `MCD1`
snapshots are read and migrated on first use; the old files are not treated as
higher-capacity versions. The current record streams have no total-record
count, file-size ceiling, or history-retention threshold. Records use a 64-bit
length and checksum. Unread fields and legacy draft lengths are 64-bit. The
legacy readers still honor their original 16-bit record counts and text
lengths during migration.

The index scan records file offsets and minimal metadata, not message bodies.
Opening a conversation selects the newest messages and reads a 16-message page;
F/X navigation reads earlier pages as needed. Rendering and message details use
that page cache. The test-only `messages()` inspection helper can materialize a
whole thread, but the GUI renderer does not call it.

New message records are appended and synchronized without reading or rewriting
the conversation. Unread counts are updated in place. Direct-message delivery
state changes are appended to a separate checksummed state journal and merged
when a page is read, so ACK updates do not rewrite history. Drafts are stored in
small per-conversation sidecar files; existing draft values embedded in old
channel snapshots remain available and seed the sidecar/editor after upgrade.
Drafts are keyed by the existing local identity plus channel configuration, or
by the local and remote full keys for DMs. Normal GUI launch restores saved
drafts; a successful send clears the draft that was sent.

A failed record append rolls the history file back to its previous valid end.
Atomic snapshot writes used for legacy conversion and offline backup merging
leave the previous snapshot in place if replacement fails. A failed operation
is shown as a history-save error. Recovery merge uses multiset matching, so it
restores missing occurrences while retaining newer current records and their
delivery states; applying the same merge again is idempotent.
