// MeshSonar Firmware (GPL-3.0). The decisions of the data guard (MSGuard.h) without any hardware, so that every case is
// unit tested (test/test_guard).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace MSGuardCore {

// ---- storage: MeshCore's start-up erases a storage it cannot read. We look first
enum Storage : uint8_t { STORE_OK, STORE_FORMAT_EMPTY, STORE_STOP };
// mounted: it could be read as it is; blank: every byte of the partition is 0xFF
inline Storage storage(bool mounted, bool blank) { return mounted ? STORE_OK : blank ? STORE_FORMAT_EMPTY : STORE_STOP; }
bool isBlank(const uint8_t* p, size_t n);

// ---- identity: 32 bytes public key + 64 bytes private key, as in /identity/_main.id
static const size_t ID_LEN = 96;
// Reads a key copy in any layout seen in MeshCore firmwares (public first, private first, or private first after an
// 11-byte header). A copy counts only when its private key gives its public key. out gets public + private.
bool identityFrom(const uint8_t* p, size_t n, uint8_t out[ID_LEN]);

enum IdAction : uint8_t {
  ID_KEEP,        // the radio has its key
  ID_RESTORE,     // take the copy found inside the radio
  ID_ASK_CARD,    // a copy is on the memory card, which may come from another radio: ask
  ID_ASK_NEW,     // contacts or settings but no key anywhere: ask before a new one is made
  ID_NEW          // nothing here: a new radio
};
inline IdAction identity(bool in_flash, bool copy_in_radio, bool copy_on_card, bool has_data) {
  if (in_flash) return ID_KEEP;
  if (copy_in_radio) return ID_RESTORE;
  if (copy_on_card) return ID_ASK_CARD;
  return has_data ? ID_ASK_NEW : ID_NEW;
}

// ---- contacts: 152-byte records
static const size_t CONTACT_LEN = 152;
inline size_t contactCount(size_t file_size) { return file_size / CONTACT_LEN; }
// Contacts and channels from the card, first start only. card_is_ours: the card holds this radio's key, the key was just
// taken from it, or this radio's last firmware kept its lists on the card.
inline bool takeFromCard(bool first_start, bool card_is_ours, size_t in_flash, size_t on_card) {
  return first_start && card_is_ours && on_card > in_flash;
}
// More contacts than the radio holds: moves the ones to keep to the front (favorites first, then the last changed), in
// their old order, and returns how many. recs holds n records.
size_t trimContacts(uint8_t* recs, size_t n, size_t max);

// ---- settings: a firmware that writes only /new_prefs leaves an older /prefs.json behind, which would win
inline bool setOldPrefsAside(bool first_start, bool other_firmware_was_here, bool prefs_json, bool new_prefs) {
  return first_start && other_firmware_was_here && prefs_json && new_prefs;
}

}  // namespace MSGuardCore
