/*
 * ClipLinks.cpp - the link relation between clips (feature-list row 6,
 *                 board task #645). The decisions are recorded in
 *                 include/ClipLinks.h and docs/LINKED-CLIPS.md.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#include "ClipLinks.h"

#include <algorithm>

#include <QDomDocument>
#include <QDomElement>
#include <QStringList>
#include <QTextStream>

#include "Clip.h"
#include "Engine.h"
#include "MidiClip.h"
#include "Note.h"
#include "ProjectIds.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "Track.h"
#include "TrackContainer.h"

namespace lmms
{

namespace ClipLinks
{

namespace
{

/*! How many mirrors are in flight. Non-zero while a member is being written,
 *  which is what makes the nested call from the member's own note entry point
 *  (MidiClip::addNote -> this file -> MidiClip::addNote) a no-op instead of an
 *  infinite recursion. UI-thread only, like every other write path here. */
int g_mirrorDepth = 0;
//! Re-entrant guard for the group-wide name/colour setters.
int g_presentationMirrorDepth = 0;
/*! How many load passes have suspended mirroring (MirroringSuspension). */
int g_suspendDepth = 0;

bool mirroringAllowed() { return g_mirrorDepth == 0 && g_suspendDepth == 0; }

//! The clips of one track, in the order clip-<n> enumerates them (start
//! position, the track's own order on a tie) - ControlEditSupport's
//! clipOrderOf(), which is the arrangement order the whole surface reports.
QVector<Clip*> clipsOfTrack(Track* track)
{
	QVector<Clip*> clips;
	for (int c = 0; c < track->numOfClips(); ++c)
	{
		clips.append(track->getClip(c));
	}
	std::stable_sort(clips.begin(), clips.end(),
		[](const Clip* a, const Clip* b) { return a->startPosition() < b->startPosition(); });
	return clips;
}

struct ContentSections
{
	QString notes;
	QString lanes;
	QString combined;
};

/*! The fingerprint of \p midi split by channel, through the exporter the
 *  project file uses. Split (cluster 5138 round 2) so a mirror can rewrite
 *  only the channel that actually differs: rewriting notes for a lane-only
 *  edit recreated every peer note under a fresh stable id. */
ContentSections fingerprintSections(MidiClip* midi)
{
	ContentSections sections;
	if (midi == nullptr) { return sections; }
	QDomDocument doc;
	QDomElement holder = doc.createElement(QStringLiteral("linkfingerprint"));
	doc.appendChild(holder);
	midi->exportToXML(doc, holder);

	QStringList notes;
	QStringList lanes;
	for (QDomElement child = holder.firstChildElement(); !child.isNull();
			child = child.nextSiblingElement())
	{
		const bool isLanes = child.tagName() == QStringLiteral("controllers");
		// The note's IDENTITY is not part of its content (see
		// contentFingerprint): a copied note carries a fresh id by design.
		if (!isLanes) { child.removeAttribute(QStringLiteral("id")); }
		QString text;
		QTextStream stream(&text);
		child.save(stream, 0);
		(isLanes ? lanes : notes).append(text);
	}
	sections.notes = notes.join(QLatin1Char('\n'));
	sections.lanes = lanes.join(QLatin1Char('\n'));
	QStringList combined = notes;
	combined += lanes;
	sections.combined = combined.join(QLatin1Char('\n'));
	return sections;
}

} // namespace

QVector<Clip*> group(int linkId)
{
	QVector<Clip*> members;
	if (linkId <= 0) { return members; }
	Song* song = Engine::getSong();
	if (song == nullptr) { return members; }
	for (Track* track : song->tracks())
	{
		if (track == nullptr) { continue; }
		for (Clip* clip : clipsOfTrack(track))
		{
			if (clip != nullptr && clip->linkId() == linkId) { members.append(clip); }
		}
	}
	return members;
}

QVector<Clip*> groupOf(const Clip* clip)
{
	return clip == nullptr ? QVector<Clip*>() : group(clip->linkId());
}

int allocateGroupId()
{
	// The project-scoped counter, so a group number is never handed out twice in
	// one document and never reused after a reload (the counter rides the
	// project's own `next-id` attribute). Never 0: 0 is "unlinked". Skip it by
	// allocating again so the remapped value is consumed too: returning 1 for
	// an allocated 0 would hand 1 out again to the next group.
	int id = ProjectIds::allocate();
	while (id <= 0) { id = ProjectIds::allocate(); }
	return id;
}

QVector<MidiClip*> contentMembersOf(const Clip* clip)
{
	QVector<MidiClip*> members;
	for (Clip* member : groupOf(clip))
	{
		if (member == clip) { continue; }
		if (auto* midi = dynamic_cast<MidiClip*>(member)) { members.append(midi); }
	}
	return members;
}

QString contentFingerprint(Clip* clip)
{
	auto* midi = dynamic_cast<MidiClip*>(clip);
	if (midi == nullptr) { return QString(); }

	// The clip's own serialisation, through the exporter the project file
	// uses: two members compare equal exactly when a save would write the same
	// <note> elements (and the same <controllers> element) for them. The
	// element holding them is thrown away, so the clip's placement
	// (pos/len/off/name/...) cannot make two in-sync members look different.
	// A note's IDENTITY is not part of its content: every note element carries
	// `id` (SPEC-stable-ids.md slice 2) and R4 makes a copy a NEW object, so a
	// member writeContent() just filled from the source carries the same
	// notes under DIFFERENT ids (fingerprintSections strips the attribute).
	return fingerprintSections(midi).combined;
}

QString notesFingerprint(Clip* clip)
{
	auto* midi = dynamic_cast<MidiClip*>(clip);
	return midi == nullptr ? QString() : fingerprintSections(midi).notes;
}

QString lanesFingerprint(Clip* clip)
{
	auto* midi = dynamic_cast<MidiClip*>(clip);
	return midi == nullptr ? QString() : fingerprintSections(midi).lanes;
}

namespace
{

/*! Splits \p members into the ones that must be rewritten and the ones that
 *  already carry the source's content, counting both on \p report. False when
 *  \p sourceMidi is null - a group whose source has no content channel.
 *
 *  Split out of mirrorContent() for the same reason everything else here is: the
 *  per-method complexity target is CCN 10 and the ratchet is not moved for a new
 *  feature (tests/complexity-gate.sh). */
bool collectStaleMembers(MidiClip* sourceMidi, const QVector<Clip*>& members,
	const QString& wanted, MirrorReport* report, QVector<MidiClip*>* stale)
{
	if (sourceMidi == nullptr) { return false; }
	for (Clip* member : members)
	{
		auto* midi = dynamic_cast<MidiClip*>(member);
		if (midi == nullptr) { ++report->skipped; continue; }
		if (midi == sourceMidi) { continue; }
		if (contentFingerprint(midi) == wanted) { ++report->alreadyInSync; continue; }
		stale->append(midi);
	}
	return true;
}

/*! Copies \p source's shared content onto \p member without changing the member's
 *  independent position, length, offset or auto-resize setting - channel by
 *  channel (cluster 5138 round 2): the note list is rewritten only when the
 *  notes section differs, and the lanes are synced only when the lanes section
 *  differs. A controller-only edit therefore never recreates the peer's notes
 *  (a copied note is a new object with a fresh stable id), and a note-only
 *  edit never touches the peer's lanes or their send caches. */
void writeContent(MidiClip* source, MidiClip* member)
{
	const ContentSections wanted = fingerprintSections(source);
	const ContentSections current = fingerprintSections(member);
	const bool autoResize = member->getAutoResize();
	member->setAutoResize(false);
	if (wanted.notes != current.notes)
	{
		member->clearNotes();
		for (const Note* note : source->notes())
		{
			if (note != nullptr) { member->addNote(*note, false); }
		}
	}
	if (wanted.lanes != current.lanes) { member->replaceControllerLanes(source->controllers()); }
	member->setAutoResize(autoResize);
	member->dataChanged();
}

} // namespace

MirrorReport mirrorContent(Clip* source)
{
	MirrorReport report;
	if (source == nullptr)
	{
		report.ok = false;
		report.reason = QStringLiteral("there is no source clip");
		return report;
	}
	if (!mirroringAllowed())
	{
		// Either a mirror is already in flight (a member's own note entry point
		// called back into here) or a load pass has suspended propagation.
		report.reason = QStringLiteral("mirroring is already in flight or suspended");
		return report;
	}
	if (source->linkId() <= 0)
	{
		report.reason = QStringLiteral("the clip is not linked");
		return report;
	}

	const QVector<Clip*> members = group(source->linkId());
	report.members = static_cast<int>(members.size());

	auto* sourceMidi = dynamic_cast<MidiClip*>(source);
	const QString wanted = sourceMidi == nullptr ? QString() : contentFingerprint(sourceMidi);

	QVector<MidiClip*> stale;
	if (!collectStaleMembers(sourceMidi, members, wanted, &report, &stale))
	{
		report.ok = false;
		report.reason = QStringLiteral("a link group's content channel is a note list, and this "
			"clip has none");
		return report;
	}
	if (stale.isEmpty())
	{
		report.reason = QStringLiteral("every member already carries the source's content");
		return report;
	}

	// ONE checkpoint covering every member that is about to be written, taken
	// BEFORE the first write: the engine's own undo (Ctrl+Z and control.undo)
	// restores the whole group from it, and the control surface's
	// mergeCheckpointsFrom() folds it into the one step the calling command makes.
	QVector<JournallingObject*> toCheckpoint;
	for (MidiClip* member : stale) { toCheckpoint.append(member); }
	if (ProjectJournal* journal = Engine::projectJournal(); journal != nullptr)
	{
		journal->addJournalCheckPoint(toCheckpoint);
	}

	++g_mirrorDepth;
	for (MidiClip* member : stale)
	{
		writeContent(sourceMidi, member);
		++report.written;
	}
	--g_mirrorDepth;

	report.reason = QStringLiteral("wrote %1 of %2 members").arg(report.written).arg(report.members);
	return report;
}

void mirrorPresentation(Clip* source)
{
	if (source == nullptr || source->linkId() <= 0 || g_suspendDepth > 0 || g_presentationMirrorDepth > 0)
	{
		return;
	}

	++g_presentationMirrorDepth;
	for (Clip* member : group(source->linkId()))
	{
		if (member == source) { continue; }
		if (member->name() != source->name()) { member->setName(source->name()); }
		if (member->color() != source->color()) { member->setColor(source->color()); }
	}
	--g_presentationMirrorDepth;
}

void suspendMirroring() { ++g_suspendDepth; }
void resumeMirroring()
{
	if (g_suspendDepth > 0) { --g_suspendDepth; }
}

} // namespace ClipLinks

} // namespace lmms
