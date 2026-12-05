// Migration of the earlier firmware's library file (the "Rev 3" format, /library.json on the panel's LittleFS).
// Read only: the source bytes are never changed.
//
// Rev 3 file: {"schema":1,"next_uid":N,"entries":[{"r":{...},"src":0|1,"fav":..,"rev":..,...}]} followed by
// "\n#crc xxxxxxxx\n" (CRC-32 of everything before that line). A file whose CRC does not match is refused;
// the caller then tries /library.json.bak, exactly as Rev 3 did.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "xbp/recipe.hpp"

namespace xbp::lib {

struct Rev3Report {
  bool crc_ok = false;
  int schema = 0;
  uint32_t next_uid = 0;
  int entries = 0, imported = 0;
  int skipped = 0;     // unreadable entries or a duplicate uid (none expected)
  int rounded = 0;     // values not on the 0.1 grid or out of range, rounded or clamped
  int names_cut = 0;   // names over kNameMaxBytes
  int conflicts = 0;   // entries in conflict: the panel copy is imported, the account copy waits for N5
  int deleted = 0;     // deletion markers, imported with kDeleted
  int hwtest = 0;      // names starting "HWTEST ": recipes made by the legacy test mode, not by the owner
  std::string error;   // why the file was refused
};

// Streams each recipe to `sink` as it is read (false from the sink stops the migration). The CRC and the schema
// are checked before the first recipe is passed on; a later JSON error still returns false, so the caller must
// treat what it received as incomplete (Store::import_abort).
bool import_rev3(const uint8_t *file, size_t n, const std::function<bool(Recipe &)> &sink, Rev3Report &rep);
bool import_rev3(const uint8_t *file, size_t n, std::vector<Recipe> &out, Rev3Report &rep);  // collects them

}  // namespace xbp::lib
