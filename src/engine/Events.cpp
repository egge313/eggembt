// DeepSeek V4.1 Flash: the stored-note size policy (v0.2.7, TODO.md item 7).
// See Events.h for the contract.
#include "engine/Events.h"

#include <string>

namespace pn {

std::string boundedEventNote(const std::string &note, bool *truncated)
{
    if (truncated)
        *truncated = false;
    if (note.size() <= kMaxStoredNoteBytes)
        return note;

    // The marker is part of the stored note, so its length comes out of the
    // same 64 KiB. Build it first, then keep as much of the original as fits.
    const std::string marker = "\n[truncated: note was " + std::to_string(note.size())
                               + " bytes; the stored-note limit is "
                               + std::to_string(kMaxStoredNoteBytes) + " bytes]";
    std::size_t cut = kMaxStoredNoteBytes - marker.size();

    // Keep whole UTF-8 sequences: if the first dropped byte is a continuation
    // byte, walk back to the lead byte and drop that character as well.
    while (cut > 0 && (static_cast<unsigned char>(note[cut]) & 0xC0) == 0x80)
        --cut;

    if (truncated)
        *truncated = true;
    return note.substr(0, cut) + marker;
}

}  // namespace pn
