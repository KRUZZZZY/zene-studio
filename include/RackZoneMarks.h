/*! RackZoneMark / RackZoneMarks: the racks that have played one note instance's zone sample to its end.
 *
 *  The mark is keyed by (rack, note instance) and lives on the note (NotePlayHandle), not on a rack: the
 *  memory ends with the note instead of taking one of a rack's voices, every rack reads only the marks that
 *  name it, and a pool keeps no table whose entries another note's finish could overwrite. A note's own play
 *  handle is constructed afresh per note, so a pooled handle reused for a new note starts with no marks.
 *
 *  Cross-thread by design: the racks of different mixer channels render on different workers, so the two
 *  words of a mark are atomics (RackZoneInputs::playedOut/markPlayedOut hold the protocol).
 */
#ifndef LMMS_RACK_ZONE_MARKS_H
#define LMMS_RACK_ZONE_MARKS_H

#include <array>
#include <atomic>
#include <cstdint>

namespace lmms
{

//! One rack that has played THIS note instance's zone sample to its end.
struct RackZoneMark
{
	std::atomic<std::uint64_t> rack{0};        //!< RackZoneInputs::id() of the pool that played it out
	std::atomic<std::uint64_t> generation{0};  //!< the note instance (NotePlayHandle::generation) it was for
};

//! How many racks a note remembers playing its zone sample out in - a fixed set, so nothing allocates.
inline constexpr int RackZoneMarkCount = 4;
using RackZoneMarks = std::array<RackZoneMark, RackZoneMarkCount>;

} // namespace lmms

#endif // LMMS_RACK_ZONE_MARKS_H
