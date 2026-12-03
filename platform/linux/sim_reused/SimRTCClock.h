#pragma once

#include <MeshCore.h>
#include <ctime>

// mesh::RTCClock backed by the real host wall clock (time(nullptr)), with
// setCurrentTime() applying an offset so DataStore::restoreRTCTime()
// (persisted last-known time) and the CLI's `time` command still work.
//
// Real, confirmed bug fixed here (this file is this project's own copy
// of the MeshCore-Solo fork's native sim platform code, not an official,
// pinned MeshCore source -- adapting it is the same "Linux-specific code
// where safe" category every other platform/linux/ file already is, not
// a change to any protocol file): official, unmodified
// BaseChatMesh::bootstrapRTCfromContacts() (src/helpers/BaseChatMesh.cpp)
// unconditionally calls setCurrentTime(latest_contact_lastmod + 1) once,
// in MyMesh::begin(), on every boot -- a sensible fallback on real
// hardware with no reliable clock of its own (the best available guess,
// from the most recently seen packet, beats nothing), but actively
// harmful here: this class is already backed by the real, NTP-synced
// host wall clock, and a single stale contact `lastmod` (e.g. a contact
// not re-seen in the last several minutes) would silently move this
// already-correct clock *backward* for the entire remaining process
// lifetime. Confirmed directly: measured an 822-second backward skew
// this way, and every self-advert sent while skewed carried a stale
// embedded timestamp (src/Mesh.cpp's own createAdvert()) that a
// receiving node plausibly rejected as too old -- a real, independent
// MeshCore device successfully received an advert FROM this node
// earlier (this clock wasn't skewed yet then), but stopped recognizing
// this node's own self-adverts once it was.
//
// Fix: only accept a setCurrentTime() call that would move the clock
// *forward* (or leave it unchanged) -- exactly preserves the original
// "bootstrap from the best available guess when there is no real clock"
// intent (a board with no RTC starts at/near zero, so any contact
// timestamp is an improvement), while never letting an already-good
// clock regress because of one stale contact.
class SimRTCClock : public mesh::RTCClock {
  long _offset = 0;   // added to real wall-clock time()
public:
  uint32_t getCurrentTime() override {
    return (uint32_t)((long)time(NULL) + _offset);
  }
  void setCurrentTime(uint32_t t) override {
    if ((long)t <= (long)getCurrentTime()) return;  // never move an already-good clock backward
    _offset = (long)t - (long)time(NULL);
  }
};
