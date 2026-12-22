/*
 * DawProjectSession.cpp - the session and the DAWproject model, both ways.
 *
 * The engine-coupling half of feature row 37 (docs/FEATURE-LIST-0.3.0.md
 * section 7). It is its own translation unit for the reason the SMF module's
 * reader is: gate 7 measures a file, not a feature.
 *
 * WHAT IT READS, and where each number comes from - the point being that every
 * value is the ENGINE's own accessor rather than a second implementation of it:
 *
 *   tempo, metre       Song::getTempo(), Song::getTimeSigModel()
 *   the map            Song::tempoMap().map(), TempoMapEvent for event
 *   tracks             Song::tracks(), in container order
 *   the track's type   control::trackTypeNameOf(Track::type())
 *   the track's name   Track::name(), Track::color()
 *   clips              Track::getClips(), MidiClip::notes()
 *   clip geometry      Clip::startPosition(), length(), startTimeOffset()
 *   notes              Note::pos(), length(), key(), getVolume()
 *   mixer strip        Track::mixerChannelModel() -> Mixer::mixerChannel(n),
 *                      then MixerChannel::m_volumeModel / m_muteModel /
 *                      m_soloModel / m_name (the same four the mixer group's
 *                      own get_state publishes)
 *   pan                InstrumentTrack::panningModel() /
 *                      SampleTrack::panningModel() - LOSSY #6, because LMMS'
 *                      MixerChannel has no pan of its own
 *
 * WHAT IT WRITES BACK. `applyDawProjectModel` REPLACES the session: it
 * announces aboutToClearTracks() (the views go first - docs/UNDO-RELEASE-CONFIG.md,
 * BUG-DAW-SMF-CRASH) and clears every track, writes the global tempo and metre,
 * replaces the tempo map and creates one track per model track with its clips
 * and notes, then applies each track's mixer strip. The caller owns the inverse
 * (see the `dawproject.import` handler, which captured the previous session).
 *
 * A NOTE ON TRACK TYPES. Track::create() supports Instrument, Pattern, Sample,
 * Automation, HiddenAutomation and Folder; Event and Video have no
 * implementation (src/core/Track.cpp's switch leaves them null) - the same
 * limit the project loader has. A model track naming a type the engine cannot
 * create is a refusal here rather than a silently missing track.
 *
 * A NOTE ON CLIPS. A folder and a neutral row own no clips at all - their
 * createClip() returns null (src/tracks/TrackFolder.cpp:209,
 * src/tracks/NeutralTrack.cpp:51) - while the reader keeps a <Clip> for
 * whichever track its lane names. A clip on such a track is a refusal here too,
 * asked before the session is touched, rather than a clip that disappears while
 * the import reports success (cluster new-p11-85). Both questions live in
 * DawProjectApplyShared.h, next to the type table they ask about.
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
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#include <QColor>
#include <QString>

#include <algorithm>
#include <cmath>
#include <limits>

#include "lmmsversion.h"

#include "AudioEngine.h"
#include "Clip.h"
#include "ControlEdit.h"
#include "DawProjectApplyShared.h"
#include "DawProjectInterchange.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MeterModel.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "Note.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TempoMap.h"
#include "TimePos.h"
#include "Track.h"
#include "TrackFolder.h"
#include "TrackContainer.h"

namespace lmms
{
namespace interchange
{

namespace
{

QString colorText(const std::optional<QColor>& color)
{
	if (!color.has_value() || !color->isValid()) { return QString(); }
	return color->name(QColor::HexRgb);
}

QString defaultMixerChannelName(int position)
{
	if (position == 0) { return Mixer::tr("Master"); }
	return Mixer::tr("Channel %1").arg(position);
}

//! The engine's own panning scale is -100..100 with 0 centre (include/panning.h);
//! the format's Pan is normalized 0..1 with 0.5 centre. Both are linear and
//! centred at the same place, so the conversion is exact in both directions.
double panFromEngine(double panning) { return (panning + 100.0) / 200.0; }
double panToEngine(double pan) { return pan * 200.0 - 100.0; }

//! The centre of a mixer STRIP's balance: MixerChannel::m_panModel is -1 hard left ..
//! +1 hard right with 0 at the centre (include/Mixer.h:129-134, src/core/Mixer.cpp:403),
//! a different scale from the track panning model panToEngine speaks. The format's
//! <Pan> is normalized 0..1 with 0.5 at the centre, so a declared 0.5 is exactly this
//! value - the one declared pan the strip's own model can take as written.
constexpr float StripPanCentre = 0.f;

//! The product's own creation path for a type: a Pattern track goes through
//! Song::addPatternTrack (which the container needs), everything else through
//! Track::create - the same two arms the arrangement group uses.
Track* createTrackOfType(Track::Type type, Song* song)
{
	if (type == Track::Type::Pattern) { song->addPatternTrack(); return song->tracks().back(); }
	return Track::create(type, song);
}

//! The panning model a track type exposes, or nullptr. MixerChannel carries
//! volume, mute and solo but no pan, so the format's <Pan> value comes from the
//! track. InstrumentTrack and SampleTrack both expose their panning models.
FloatModel* panningModelForTrack(Track* track)
{
	if (auto* instrument = dynamic_cast<InstrumentTrack*>(track))
	{
		return instrument->panningModel();
	}
	if (auto* sample = dynamic_cast<SampleTrack*>(track))
	{
		return sample->panningModel();
	}
	return nullptr;
}

//! The volume model a track type exposes, or nullptr - the same seam as the
//! panning one, and for the same reason.
FloatModel* volumeModelForTrack(Track* track)
{
	if (auto* instrument = dynamic_cast<InstrumentTrack*>(track))
	{
		return instrument->volumeModel();
	}
	return nullptr;
}

/*! LMMS has TWO volume scales and the format has ONE. A MixerChannel's fader is
 *  0..2 with 1.0 at unity (what `mixer.set_volume` takes); an
 *  InstrumentTrack's own volume is 0..200 with 100 at unity
 *  (include/volume.h: MinVolume 0, MaxVolume 200, DefaultVolume 100). The
 *  format's <Volume> is `unit="linear"` min 0 max 2, so the mixer fader is
 *  written as-is and the TRACK volume is divided by this. Getting it wrong would
 *  put every track 100x too loud, which is exactly the kind of mapping the
 *  release contract asks to have written down. */
constexpr double TrackVolumeUnity = 100.0;

QString roleForMixerChannel(MixerChannel* channel)
{
	if (channel->index() == 0) { return QStringLiteral("master"); }
	if (channel->isBus()) { return QStringLiteral("submix"); }
	return QStringLiteral("regular");
}

/*! Restore the strip's role. The exporter writes a bus (MixerChannel::isBus) as
 *  "submix"; every other non-master strip is "regular". The engine has exactly
 *  that one role flag, so "submix" sets it and any other role clears it, which
 *  also drops a bus flag left on a strip the replaced session had at this
 *  position. Slot 0 is always the master and an absent role (a file from before
 *  roles were read) leaves the strip as it is. The flag is read by the render
 *  thread (Mixer::mixToChannel), so it is written inside a change window. */
void applyMixerChannelRole(MixerChannel* channel, const QString& role)
{
	if (channel->index() == 0 || role.isEmpty()) { return; }
	const bool bus = role == QStringLiteral("submix");
	if (channel->isBus() == bus) { return; }
	AudioEngine* audioEngine = Engine::audioEngine();
	audioEngine->requestChangeInModel();
	channel->setIsBus(bus);
	audioEngine->doneChangeInModel();
}

void resetMasterForEmptyMixerModel(Mixer* mixer, const DawProjectModel& model)
{
	if (!model.mixerChannels.isEmpty()) { return; }
	MixerChannel* master = mixer->mixerChannel(0);
	master->m_soloModel.setValue(false);
	master->m_muteModel.setValue(false);
	master->m_volumeModel.setValue(1.0f);
	master->m_name = Mixer::tr("Master");
}

//! The last tick a clip or note end may reach. The engine adds a start and a length in tick_t, so
//! every sum an import makes must stay at or below it.
constexpr qint64 LastTick = std::numeric_limits<tick_t>::max();

bool timelineEndpointsFit(const DawProjectModel& model, QString* error)
{
	const auto fits = [&](double startBeats, double durationBeats) {
		const qint64 start = std::clamp<qint64>(dawProjectTicksFromBeats(startBeats), 0, LastTick);
		if (dawProjectTicksFromBeats(durationBeats) <= LastTick - start) { return true; }
		if (error) { *error = QStringLiteral("a clip or note start plus duration exceeds the engine's tick range"); }
		return false;
	};
	for (const DawProjectTrack& track : model.tracks) for (const DawProjectClip& clip : track.clips)
	{
		if (!fits(clip.time, clip.duration)) { return false; }
		for (const DawProjectNote& note : clip.notes)
			if (!fits(note.time, note.duration)) { return false; }
	}
	return true;
}

//! A note's start and length in ticks. The start is held to the tick range, and the length to the room
//! after it, so the end the engine adds (position plus length) stays in range.
struct NoteSpan
{
	qint64 start;
	qint64 length;
};

NoteSpan noteSpan(const DawProjectNote& note)
{
	const qint64 start = std::clamp<qint64>(dawProjectTicksFromBeats(note.time), 0, LastTick);
	return {start, std::clamp<qint64>(dawProjectTicksFromBeats(note.duration), 0, LastTick - start)};
}

//! The length MidiClip::updateLength() picks for notes: one bar, or the latest note end rounded up to a
//! whole bar. It is worked out in qint64 because the engine's TimePos::nextFullBar() adds a bar's
//! remainder in tick_t, which overflows near the end of the range.
qint64 autoLengthForNotes(const QVector<DawProjectNote>& notes)
{
	const qint64 bar = TimePos::ticksPerBar();
	qint64 latestEnd = bar;
	for (const DawProjectNote& note : notes)
	{
		const NoteSpan span = noteSpan(note);
		if (span.length > 0) { latestEnd = std::max(latestEnd, span.start + span.length); }
	}
	return (latestEnd + bar - 1) / bar * bar;
}

//! Adds an imported clip's notes with the engine's auto-resize off. With it on, each addNote() runs
//! MidiClip::updateLength(), which rounds the latest note end up to a whole bar in tick_t. That is the
//! overflow this avoids. placeImportedClip() gives the clip the length that run would have chosen, and
//! the start offset it resets.
void addImportedNotes(MidiClip& midi, const QVector<DawProjectNote>& notes)
{
	const bool autoResize = midi.getAutoResize();
	midi.setAutoResize(false);
	for (const DawProjectNote& noteEntry : notes)
	{
		const NoteSpan span = noteSpan(noteEntry);
		Note note(TimePos(static_cast<tick_t>(span.length)),
			TimePos(static_cast<tick_t>(span.start)),
			noteEntry.key,
			static_cast<volume_t>(std::lround(noteEntry.vel * MaxVolume)));
		// FALSE: the clip does not quantise a note an agent placed by
		// tick, and the quantiser reads the piano roll's GUI, which a
		// headless instance does not have.
		Note* placed = midi.addNote(note, false);
		// The note-off velocity the document carried, when it says
		// anything the note-on velocity does not: the engine's Note
		// holds one (`relvel`) and the format's `rel` is required, so a
		// distinct value is a fact, not a default. Equal rel and vel is
		// left alone, which is the engine's own default.
		if (placed != nullptr && noteEntry.rel != noteEntry.vel)
		{
			placed->setReleaseVelocity(static_cast<int>(std::lround(noteEntry.rel * MaxVolume)));
		}
	}
	midi.setAutoResize(autoResize);
	// The engine's auto-resize also resets the clip's start offset once notes are added. Keep that result.
	if (autoResize && !notes.isEmpty()) { midi.setStartTimeOffset(TimePos(0)); }
}

//! Gives an imported clip its length and its place. The clip was created at the origin, where the
//! engine's start-plus-length sums are small, and it moves to its start last. Its length is the
//! document's, or without one the auto length of its notes, and either way it is held to the room
//! after the start.
void placeImportedClip(Clip* clip, const DawProjectClip& clipEntry, qint64 start)
{
	const qint64 room = LastTick - start;
	qint64 length = dawProjectTicksFromBeats(clipEntry.duration);
	if (length <= 0)
	{
		const bool midi = dynamic_cast<MidiClip*>(clip) != nullptr;
		length = midi && !clipEntry.notes.isEmpty()
			? autoLengthForNotes(clipEntry.notes)
			: clip->length().getTicks();
	}
	const TimePos wanted(static_cast<tick_t>(std::min(length, room)));
	if (clip->length().getTicks() != wanted.getTicks()) { clip->changeLength(wanted); }
	clip->movePosition(TimePos(static_cast<tick_t>(start)));
}

//! Imports one clip of an imported track: its name, colour, start offset and notes, then its place.
//! False when the track cannot create a clip at all: the caller refuses the document rather than
//! dropping the clip, because the format retained it and the engine has nowhere to put it.
bool importClip(Track* track, const DawProjectClip& clipEntry, QString* error)
{
	Clip* clip = track->createClip(TimePos(0));
	if (clip == nullptr)
	{
		if (error) { *error = QStringLiteral("the engine could not create a clip on this track"); }
		return false;
	}
	if (!clipEntry.name.isEmpty()) { clip->setName(clipEntry.name); }
	if (!clipEntry.color.isEmpty()) { clip->setColor(QColor(clipEntry.color)); }
	clip->setStartTimeOffset(TimePos(static_cast<tick_t>(dawProjectTicksFromBeats(clipEntry.playStart))));
	if (auto* midi = dynamic_cast<MidiClip*>(clip)) { addImportedNotes(*midi, clipEntry.notes); }
	const qint64 start = std::clamp<qint64>(dawProjectTicksFromBeats(clipEntry.time), 0, LastTick);
	placeImportedClip(clip, clipEntry, start);
	return true;
}

} // namespace

//! How many parent-child relations this track's export loses: every track of a
//! folder (LOSSY #4 - the format nests and LMMS' container is flat). An EMPTY
//! folder loses nothing, and a folder of five loses five - the counter reports
//! relations, not folders.
int lostFolderChildren(Track* track)
{
	auto* folder = dynamic_cast<TrackFolder*>(track);
	return folder == nullptr ? 0 : folder->childCount();
}

//! The strips the model does not name are not part of the imported document: a
//! session of four strips taking a file that carries one must not keep three of
//! the previous project's strips, with their names, faders, mute and solo,
//! looking as though they were imported. Deleted from the top down, because a
//! deletion shifts the indices below it. Never below one: the master is index 0.
void removeMixerChannelsPast(Mixer* mixer, int keep)
{
	for (int index = static_cast<int>(mixer->numChannels()) - 1; index >= keep; index--)
	{
		mixer->deleteChannel(index);
	}
}

DawProjectModel dawProjectModelFromSong(Song* song, DawProjectLossReport* loss)
{
	DawProjectLossReport local;
	DawProjectModel model;
	model.formatVersion = QString::fromLatin1(DawProjectVersionAttribute);
	model.applicationName = QStringLiteral("Zene Studio");
	model.applicationVersion = QString::fromUtf8(LMMS_VERSION);
	model.tempo = static_cast<double>(song->getTempo());
	model.numerator = song->getTimeSigModel().numeratorModel().value();
	model.denominator = song->getTimeSigModel().denominatorModel().value();

	// The mixer's own strips: one bare <Channel> per MixerChannel, in mixer
	// order, carrying the fader, its mute and its solo. A track POINTS at the
	// strip it feeds (below) rather than owning it, because an LMMS MixerChannel
	// is a summing strip several tracks may share. The strip's pan is deliberately
	// left at hasPan false: the writer emits no strip <Pan> (LOSSY #6), so the
	// session path has nothing to say about one, and entry.pan stays the default.
	Mixer* mixer = Engine::mixer();
	for (int index = 0; index < static_cast<int>(mixer->numChannels()); index++)
	{
		MixerChannel* channel = mixer->mixerChannel(index);
		DawProjectMixerChannel entry;
		entry.index = index;
		entry.id = QStringLiteral("mixer%1").arg(index);
		entry.name = channel->m_name;
		entry.role = roleForMixerChannel(channel);
		entry.volume = static_cast<double>(channel->m_volumeModel.value());
		entry.mute = channel->m_muteModel.value();
		entry.solo = channel->m_soloModel.value();
		model.mixerChannels.append(entry);
	}

	// A track's destination is an IDREF, so several tracks can retain the same
	// strip reference without losing their shared mixer assignment.

	for (Track* track : song->tracks())
	{
		DawProjectTrack entry;
		entry.typeName = control::trackTypeNameOf(track->type());
		entry.contentType = dawProjectContentTypeForType(entry.typeName,
			&entry.lostContentType);
		if (entry.lostContentType) { local.unmappedTrackTypes++; }
		entry.name = track->name();
		entry.color = colorText(track->color());
		entry.channelId = QStringLiteral("strip%1").arg(model.tracks.size() + 1);
		entry.mute = track->isMuted();
		entry.solo = track->isSolo();

		if (FloatModel* volume = volumeModelForTrack(track))
		{
			entry.hasVolume = true;
			entry.volume = static_cast<double>(volume->value()) / TrackVolumeUnity;
		}

		if (IntModel* channelModel = track->mixerChannelModel())
		{
			entry.mixerChannelIndex = channelModel->value();
			if (entry.mixerChannelIndex >= 0
				&& entry.mixerChannelIndex < model.mixerChannels.size())
			{
				entry.destinationChannelId =
					model.mixerChannels[entry.mixerChannelIndex].id;
			}
		}

		if (FloatModel* panning = panningModelForTrack(track))
		{
			entry.pan = panFromEngine(static_cast<double>(panning->value()));
			entry.hasPan = true;
		}
		else { local.panNotWritten++; }

		for (Clip* clip : track->getClips())
		{
			DawProjectClip clipEntry;
			clipEntry.time = dawProjectBeatsFromTicks(clip->startPosition().getTicks());
			clipEntry.duration = dawProjectBeatsFromTicks(clip->length().getTicks());
			clipEntry.playStart = dawProjectBeatsFromTicks(
				clip->startTimeOffset().getTicks());
			clipEntry.name = clip->name();
			clipEntry.color = colorText(clip->color());
			if (!clip->clipEdits().isNeutral())
			{
				// Fades / clip gain exist in the format and are deliberately
				// not written (LOSSY #1): they are counted so a session that
				// uses them says so rather than exporting as if it did not.
				local.fadesNotWritten++;
			}

			if (auto* midi = dynamic_cast<MidiClip*>(clip))
			{
				for (const Note* note : midi->notes())
				{
					DawProjectNote noteEntry;
					noteEntry.time = dawProjectBeatsFromTicks(note->pos().getTicks());
					noteEntry.duration = dawProjectBeatsFromTicks(
						note->length().getTicks());
					noteEntry.channel = 0;
					noteEntry.key = note->key();
					// LMMS' note volume is 0..200 (include/volume.h); the
					// format's vel is 0..1. MaxVolume is the format's 1.0.
					noteEntry.vel = static_cast<double>(note->getVolume()) / MaxVolume;
					// The note-off velocity, which the engine DOES carry (Note's
					// `relvel`): -1 means the note carries none, and a note with
					// none writes the format's own default - rel equal to vel.
					noteEntry.rel = note->releaseVelocity() >= 0
						? static_cast<double>(note->releaseVelocity()) / MaxVolume
						: noteEntry.vel;
					clipEntry.notes.append(noteEntry);
				}
				entry.clips.append(clipEntry);
			}
			else if (entry.typeName == QLatin1String("sample"))
			{
				local.audioClipsSkipped++;
			}
			else { local.automationClipsSkipped++; }
		}

		local.folderChildrenLost += lostFolderChildren(track);
		model.tracks.append(entry);
	}

	// LMMS' mixer routes other than the implicit "every channel sums into
	// master" are not expressible in one IDREF (LOSSY #7).
	local.routingLost = static_cast<int>(Engine::mixer()->m_mixerRoutes.size());

	// The map's two arms. An event carrying both halves becomes two points
	// (LOSSY #2) - counted, because a reader of the file then sees two points
	// where the session had one event.
	for (const TempoMapEvent& event : song->tempoMap().map().all())
	{
		if (event.hasTempo)
		{
			DawProjectPoint point;
			point.time = dawProjectBeatsFromTicks(event.tick);
			point.value = static_cast<double>(event.tempo);
			model.tempoPoints.append(point);
		}
		if (event.hasTimeSignature)
		{
			DawProjectPoint point;
			point.time = dawProjectBeatsFromTicks(event.tick);
			point.isMeter = true;
			point.numerator = event.numerator;
			point.denominator = event.denominator;
			model.meterPoints.append(point);
		}
		if (event.hasTempo && event.hasTimeSignature)
		{
			model.splitEvents++;
			local.splitMapEvents++;
		}
	}

	if (loss != nullptr) { *loss = local; }
	return model;
}

//! The refusal a beat the engine cannot place on its own grid gets. The value
//! is named because the file named it: a refusal that does not say WHICH value
//! it is about is a refusal the caller cannot act on.
QString beatNotABeat(double beats, const QString& kind)
{
	return QStringLiteral("a %1-map point at time %2 is not a time this engine's "
		"48-tick-per-beat grid can express")
		.arg(kind)
		.arg(beats, 0, 'g', 17);
}

//! The tempo arm of the model's automation, into @a rebuilt. False with error
//! set when a point's beat is not one the grid can express, or when the events
//! do not fit the engine's map.
bool addTempoPoints(const QVector<DawProjectPoint>& points, TempoMap& rebuilt, QString* error)
{
	for (const DawProjectPoint& point : points)
	{
		if (!dawProjectBeatRepresentable(point.time))
		{
			if (error) { *error = beatNotABeat(point.time, QStringLiteral("tempo")); }
			return false;
		}
		TempoMapEvent event;
		event.tick = static_cast<tick_t>(dawProjectTicksFromBeats(point.time));
		event.hasTempo = true;
		// Check finiteness and the rounding-equivalent range before floor or the int
		// cast. The half-step endpoints preserve the old rounding rule: 9.5 rounds
		// to the minimum tempo, while 999.5 rounds past the maximum.
		const double minValueThatRoundsInRange = DawProjectMinTempo - 0.5;
		const double firstValueThatRoundsOutOfRange = DawProjectMaxTempo + 0.5;
		if (!std::isfinite(point.value) || point.value < minValueThatRoundsInRange
			|| point.value >= firstValueThatRoundsOutOfRange)
		{
			if (error)
			{
				*error = QStringLiteral("a tempo-map point at beat %1 carries %2 bpm, outside the "
					"engine's own %3..%4")
					.arg(point.time, 0, 'g', 17).arg(point.value, 0, 'g', 17)
					.arg(DawProjectMinTempo).arg(DawProjectMaxTempo);
			}
			return false;
		}
		const double bpm = std::floor(point.value + 0.5);
		event.tempo = static_cast<int>(bpm);
		if (!rebuilt.addEvent(event))
		{
			if (error)
			{
				*error = QStringLiteral("the file's tempo automation does not fit the engine's "
					"map (at most %1 events, tempos %2..%3)")
					.arg(TempoMap::MaxEvents).arg(DawProjectMinTempo).arg(DawProjectMaxTempo);
			}
			return false;
		}
	}
	return true;
}

//! The time-signature arm, under the same two refusals.
bool addMeterPoints(const QVector<DawProjectPoint>& points, TempoMap& rebuilt, QString* error)
{
	for (const DawProjectPoint& point : points)
	{
		if (!dawProjectBeatRepresentable(point.time))
		{
			if (error) { *error = beatNotABeat(point.time, QStringLiteral("time-signature")); }
			return false;
		}
		TempoMapEvent event;
		event.tick = static_cast<tick_t>(dawProjectTicksFromBeats(point.time));
		event.hasTimeSignature = true;
		event.numerator = point.numerator;
		event.denominator = point.denominator;
		if (!rebuilt.addEvent(event))
		{
			if (error)
			{
				*error = QStringLiteral("the file's time-signature automation does not fit the "
					"engine's map (at most %1 events)").arg(TempoMap::MaxEvents);
			}
			return false;
		}
	}
	return true;
}

bool applyDawProjectModel(Song* song, const DawProjectModel& model, QString* error)
{
	// Build the map before touching the live session. A map-capacity refusal must
	// leave the tracks and global settings that were already there intact.
	TempoMap rebuilt;
	if (!addTempoPoints(model.tempoPoints, rebuilt, error)) { return false; }
	if (!addMeterPoints(model.meterPoints, rebuilt, error)) { return false; }
	if (rebuilt.size() > 0) { rebuilt.setActive(true); }

	// Ask the engine about every track type BEFORE the session is touched, so the
	// refusal below is one the caller sees with its tracks, tempo and metre still
	// in place rather than after they have been cleared and rewritten.
	if (!applydetail::allTrackTypesCreatable(model, error)) { return false; }
	if (!applydetail::allClipsCreatable(model, error)) { return false; }
	if (!timelineEndpointsFit(model, error)) { return false; }

	song->aboutToClearTracks();
	song->clearAllTracks();
	song->setTempo(static_cast<bpm_t>(model.tempo));
	song->getTimeSigModel().numeratorModel().setValue(model.numerator);
	song->getTimeSigModel().denominatorModel().setValue(model.denominator);
	song->tempoMap().edit([&rebuilt](TempoMap& map) { map = rebuilt; return true; });

	// The mixer's strips, by POSITION: the bare <Channel> elements of <Structure>
	// are the mixer's own channels in mixer order, so the n-th one is LMMS'
	// channel n. Creating what is missing is how a session with a one-channel
	// mixer takes a file that carries more.
	Mixer* mixer = Engine::mixer();
	for (int position = 0; position < model.mixerChannels.size(); position++)
	{
		while (static_cast<int>(mixer->numChannels()) <= position) { mixer->createChannel(); }
		MixerChannel* channel = mixer->mixerChannel(position);
		const DawProjectMixerChannel& entry = model.mixerChannels[position];
		if (entry.name.isEmpty()) { channel->m_name = defaultMixerChannelName(position); }
		else { channel->m_name = entry.name; }
		channel->m_volumeModel.setValue(static_cast<float>(entry.volume));
		channel->m_muteModel.setValue(entry.mute);
		channel->m_soloModel.setValue(entry.solo);
		applyMixerChannelRole(channel, entry.role);
		// A declared pan is applied when it says what the strip's own model means
		// exactly - the centre, which is what puts a strip a previous session left off
		// centre back where the document says it is. Every other declared pan is counted
		// at the reader (panNotWritten), so a declared pan is either applied or counted,
		// never neither.
		if (entry.hasPan && entry.pan == 0.5)
		{
			channel->m_panModel.setValue(StripPanCentre);
		}
	}
	resetMasterForEmptyMixerModel(mixer, model);
	removeMixerChannelsPast(mixer, qMax(1, model.mixerChannels.size()));

	for (const DawProjectTrack& entry : model.tracks)
	{
		Track* track = createTrackOfType(applydetail::trackTypeFromName(entry.typeName), song);
		if (track == nullptr)
		{
			if (error)
			{
				*error = QStringLiteral("the engine cannot create a '%1' track")
					.arg(entry.typeName);
			}
			return false;
		}
		if (!entry.name.isEmpty()) { track->setName(entry.name); }
		if (!entry.color.isEmpty()) { track->setColor(QColor(entry.color)); }
		track->setMuted(entry.mute);
		track->setSolo(entry.solo);

		if (entry.hasVolume)
		{
			if (FloatModel* volume = volumeModelForTrack(track))
			{
				volume->setValue(static_cast<float>(entry.volume * TrackVolumeUnity));
			}
		}

		// The strip this track feeds: the format's one routing fact that maps
		// onto LMMS. `mixerChannelModel()` returns nullptr for a track type with
		// no channel (a folder), which is not a failure - the format has no way
		// to say a track has none either.
		if (!entry.destinationChannelId.isEmpty())
		{
			int destination = -1;
			for (int position = 0; position < model.mixerChannels.size(); position++)
			{
				if (model.mixerChannels[position].id == entry.destinationChannelId)
				{
					destination = position;
					break;
				}
			}
			if (destination >= 0 && destination < static_cast<int>(mixer->numChannels()))
			{
				if (IntModel* channelModel = track->mixerChannelModel())
				{
					channelModel->setValue(destination);
				}
			}
		}

		if (entry.hasPan)
		{
			if (FloatModel* panning = panningModelForTrack(track))
			{
				panning->setValue(static_cast<float>(panToEngine(entry.pan)));
			}
		}

		for (const DawProjectClip& clipEntry : entry.clips)
		{
			// allClipsCreatable() answered this before the session was touched,
			// so a track that cannot hold a clip cannot be reached here; if one
			// ever is, the import fails instead of losing the clip without a
			// word (the silent drop cluster new-p11-85 found).
			if (!importClip(track, clipEntry, error)) { return false; }
		}
	}
	return true;
}

} // namespace interchange
} // namespace lmms
