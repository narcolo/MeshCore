# GUI 0.2.1 fix list

## Resolved

- [x] **Share position destination labels.** Public displays as `Public`,
  even if Companion returns `#Public`. Hashtag channels retain their stored
  prefix, while ordinary/private channel names are not prefixed automatically.
  Destination, confirmation, waiting, and result screens use the same label.
- [x] **Padded Neighbours responses.** Decode the declared count of 11-byte
  entries and accept the expected zero padding from AES block alignment. Keep
  rejecting truncated records, incorrect padding lengths, and nonzero padding.
  The nine-entry case passes simulator coverage and was verified on device.
- [x] **Repeater login guard.** Require a successful login to the selected
  repeater before sending Status or Neighbours requests. Show “Please log in
  first” otherwise, and clear the session after Companion disconnects.
