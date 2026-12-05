// Search keys for recipe names (STORAGE_FORMAT.md §4, test T33). Portable, host-tested.
//
// search_key() turns a name (or what the user typed) into lower-case words separated by one space:
//   - Arabic: alef forms → ا, ة → ه, ى → ي, ؤ → و, ئ → ي, Persian ک/ی → ك/ي; diacritics and tatweel removed.
//   - Arabic-Indic and Persian digits → ASCII; a run of digits is its own word ("V60" → "v 60", "١٨ج" → "18 ج").
//   - Latin: case folded; Latin-1 accents removed ("Café" → "cafe").
//   - Emoji are separators, except a keycap, which keeps its digit ("1️⃣" → "1").
//   - Punctuation and invisible format characters (bidi controls, ZWJ/ZWNJ, BOM) never split or hide a word:
//     punctuation separates words, invisible characters are dropped.
// match_score(): every word of the query must match a word of the name: exact 3, prefix 2, inside the name 1.
// Returns the sum, or -1 if some query word does not match. An empty query matches everything with 0.
#pragma once
#include <string>
#include <string_view>

namespace xbp::lib {

std::string search_key(const char *utf8);
int match_score(std::string_view name_key, std::string_view query_key);
// The order of search results: higher score first; for an equal score the shorter name key (the closer match), then
// the name key in order. Never the storage order, which kept every account recipe ahead of every shared one, so
// shared results sank below the keyboard (2026-11-30). Same rule for every library (created, account, shared).
bool ranks_before(int score_a, std::string_view key_a, int score_b, std::string_view key_b);

}  // namespace xbp::lib
