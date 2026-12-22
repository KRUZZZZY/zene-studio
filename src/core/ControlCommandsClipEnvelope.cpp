/*
 * ControlCommandsClipEnvelope.cpp - clip.gain_envelope_*: a sample clip's gain envelope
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
 *
 */

/*! ED-042 (0.5.0 L04): a sample clip's gain envelope - up to 32 breakpoints (tick from the clip's
 *  start, gain in dB), applied by the play handle at block rate on top of the clip's gain and
 *  fades, saved with the clip. A replace is one Clip journal checkpoint. */

#include <algorithm>
#include <cmath>
#include <limits>

#include <QJsonArray>
#include <QJsonObject>

#include "ClipAudioLoop.h"
#include "ClipEdits.h"
#include "ControlCommandDef.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlVocabulary.h"
#include "MidiClip.h"
#include "RubberBandStretch.h"
#include "SampleClip.h"

namespace lmms
{

using namespace control;

namespace
{

constexpr double MinDb = -60.0;
constexpr double MaxDb = 24.0;

QJsonArray pointsJson(const ClipEdits& edits)
{
	QJsonArray out;
	for (int i = 0; i < edits.envelopeCount; ++i)
	{
		out.append(QJsonObject{{QStringLiteral("tick"), edits.envelope[i].tick},
			{QStringLiteral("gain_db"), static_cast<double>(edits.envelope[i].gainDb)}});
	}
	return out;
}

bool resolveSample(const QJsonObject& args, ClipRef* ref, ControlResult* error)
{
	if (!resolveClip(args.value(QStringLiteral("clip")).toString(), ref, error)) { return false; }
	if (dynamic_cast<SampleClip*>(ref->clip) != nullptr) { return true; }
	*error = ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("a gain envelope applies to sample clips"));
	return false;
}

//! @a value as an int, but ONLY when it is a JSON number that is exactly one.
//! QJsonValue::toInt() answers its DEFAULT - 0 - for a fractional, a string, a
//! missing key or a value outside the int range, and 0 is a legal tick here, so
//! without this the wrong shape would become a real edit at tick 0 instead of a
//! typed refusal. Read off the wire before a tick is ever written.
bool exactInt(const QJsonValue& value, int* out)
{
	if (!value.isDouble()) { return false; }
	const double number = value.toDouble();
	if (number != std::trunc(number)
		|| number < static_cast<double>(std::numeric_limits<int>::lowest())
		|| number > static_cast<double>(std::numeric_limits<int>::max()))
	{
		return false;
	}
	*out = static_cast<int>(number);
	return true;
}

//! One envelope point read off the wire: an object carrying a whole 'tick' and a
//! numeric 'gain_db'. false with @a error on any other shape - toObject() answers
//! an EMPTY object for a non-object, and a missing key answers 0, so a wrong shape
//! would otherwise be written as a breakpoint at tick 0 / 0 dB.
bool readPoint(const QJsonValue& value, int clipTicks, GainPoint* point, ControlResult* error)
{
	if (!value.isObject())
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("each point must be an object {'tick': <whole number>, 'gain_db': <number>}"));
		return false;
	}
	const QJsonObject object = value.toObject();
	int tick = 0;
	const QJsonValue dbValue = object.value(QStringLiteral("gain_db"));
	if (!exactInt(object.value(QStringLiteral("tick")), &tick) || !dbValue.isDouble())
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("each point needs a whole-number 'tick' and a numeric 'gain_db'"));
		return false;
	}
	const double db = dbValue.toDouble();
	if (tick < 0 || tick > clipTicks || !std::isfinite(db) || db < MinDb || db > MaxDb)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("a point needs 0 <= tick <= %1 and %2 <= gain_db <= %3").arg(clipTicks).arg(MinDb).arg(MaxDb));
		return false;
	}
	*point = {tick, static_cast<float>(db)};
	return true;
}

//! @a points as an envelope; false (with @a error) on a point outside the clip or the dB range.
bool readPoints(const QJsonArray& points, int clipTicks, ClipEdits* edits, ControlResult* error)
{
	if (points.size() > MaxGainPoints)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("at most %1 points").arg(MaxGainPoints));
		return false;
	}
	edits->envelopeCount = 0;
	for (const QJsonValue& value : points)
	{
		GainPoint point;
		if (!readPoint(value, clipTicks, &point, error)) { return false; }
		edits->envelope[edits->envelopeCount++] = point;
	}
	// Stable: two points on one tick are a jump, from the first given to the second, in the order given.
	std::stable_sort(edits->envelope.begin(), edits->envelope.begin() + edits->envelopeCount,
		[](const GainPoint& a, const GainPoint& b) { return a.tick < b.tick; });
	return true;
}

ControlResult setEnvelope(const QJsonObject& args)
{
	ClipRef ref;
	ControlResult error;
	if (!resolveSample(args, &ref, &error)) { return error; }
	const ClipEdits before = ref.clip->clipEdits();
	ClipEdits after = before;
	if (!readPoints(args.value(QStringLiteral("points")).toArray(), ref.clip->length().getTicks(), &after, &error)) { return error; }
	// Luna cluster new-p22-7: the points the clip already has are no edit - Clip::setClipEdits drops
	// an identical write, so all that was left was a journal step that takes nothing back. Compared
	// AFTER readPoints' sort, so the same points in another wire order are equal too. No step, no
	// transaction: ControlRegistry's changedNothing rule, and note.resize takes the same guard.
	if (after == before)
	{
		return ControlResult::success({{QStringLiteral("clip"), clipId(ref.id)}, {QStringLiteral("points"), pointsJson(before)}});
	}
	ref.clip->addJournalCheckPoint();
	ref.clip->setClipEdits(after);
	QJsonObject result{{QStringLiteral("clip"), clipId(ref.id)}, {QStringLiteral("points"), pointsJson(after)}};
	result.insert(QStringLiteral("__transaction"), transactionPayload({{QStringLiteral("points"), pointsJson(before)}},
		QStringLiteral("clip.gain_envelope_set"), {{QStringLiteral("clip"), clipId(ref.id)}, {QStringLiteral("points"), pointsJson(before)}},
		true, QStringLiteral("Clip journal checkpoint: undo restores the clip's previous edits")));
	return ControlResult::success(result);
}

ControlResult getEnvelope(const QJsonObject& args)
{
	ClipRef ref;
	ControlResult error;
	if (!resolveSample(args, &ref, &error)) { return error; }
	return ControlResult::success({{QStringLiteral("clip"), clipId(ref.id)}, {QStringLiteral("points"), pointsJson(ref.clip->clipEdits())},
		{QStringLiteral("max_points"), MaxGainPoints}});
}

ControlResult setTranspose(const QJsonObject& args)
{
	ClipRef ref;
	ControlResult error;
	if (!resolveClip(args.value(QStringLiteral("clip")).toString(), &ref, &error)) { return error; }
	const int semitones = args.value(QStringLiteral("semitones")).toInt();
	auto* sample = dynamic_cast<SampleClip*>(ref.clip);
	if (sample != nullptr && semitones != 0 && !RubberBandPool::available())
	{
		return ControlResult::failure(ControlErrorKind::Requires,
			QStringLiteral("transposing a sample clip keeps its timing through Rubber Band, which this build does not have"));
	}
	const ClipEdits before = ref.clip->clipEdits();
	ClipEdits after = before;
	after.transpose = semitones;
	// One checkpoint covers both: the edits and the warp element (the stretch mode) are the clip's.
	ref.clip->addJournalCheckPoint();
	ref.clip->setClipEdits(after);
	if (sample != nullptr && semitones != 0) { sample->setWarpStretchMode(WarpStretchMode::Complex); }
	QJsonObject result{{QStringLiteral("clip"), clipId(ref.id)}, {QStringLiteral("semitones"), semitones},
		{QStringLiteral("previous"), before.transpose}};
	result.insert(QStringLiteral("__transaction"), transactionPayload({{QStringLiteral("semitones"), before.transpose}},
		QStringLiteral("clip.set_transpose"), {{QStringLiteral("clip"), clipId(ref.id)}, {QStringLiteral("semitones"), before.transpose}},
		true, QStringLiteral("Clip journal checkpoint: undo restores the clip's previous edits and stretch mode")));
	return ControlResult::success(result);
}

//! 0.5.0 ED-029 (audio): a sample clip's audio looped - 'start' and 'length' ticks from its in-point, kept in source frames.
ControlResult setAudioLoop(const ClipRef& ref, SampleClip* sample, const QJsonObject& args)
{
	const int length = args.value(QStringLiteral("length")).toInt();
	const int start = args.value(QStringLiteral("start")).toInt();
	const QString refusal = audioloop::refusal(*sample);
	if (length > 0 && !refusal.isEmpty()) { return ControlResult::failure(ControlErrorKind::Refused, refusal); }
	ClipEdits after = ref.clip->clipEdits();
	QString message;
	if (!audioloop::withLoop(*sample, start, length, &after, &message)) { return ControlResult::failure(ControlErrorKind::InvalidArgs, message); }
	ref.clip->addJournalCheckPoint();
	ref.clip->setClipEdits(after);
	return ControlResult::success({{QStringLiteral("clip"), clipId(ref.id)}, {QStringLiteral("length"), length > 0 ? length : 0},
		{QStringLiteral("start"), length > 0 ? start : 0}, {QStringLiteral("loop_from_frame"), static_cast<double>(after.audioLoopStart)},
		{QStringLiteral("loop_frames"), static_cast<double>(after.audioLoopFrames)}});
}

//! 0.5.0 ED-029: a MIDI clip's content repeating every 'length' ticks across the clip (0 stops it); a sample clip's audio
//! looped (setAudioLoop).
ControlResult setLoop(const QJsonObject& args)
{
	ClipRef ref;
	ControlResult error;
	if (!resolveClip(args.value(QStringLiteral("clip")).toString(), &ref, &error)) { return error; }
	if (auto* sample = dynamic_cast<SampleClip*>(ref.clip)) { return setAudioLoop(ref, sample, args); }
	if (dynamic_cast<MidiClip*>(ref.clip) == nullptr) { return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("looped content belongs to MIDI and audio clips")); }
	if (args.value(QStringLiteral("start")).toInt() != 0)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("a MIDI clip's loop starts at the clip's start; 'start' is for audio clips"));
	}
	ClipEdits after = ref.clip->clipEdits();
	after.loopTicks = args.value(QStringLiteral("length")).toInt();
	ref.clip->addJournalCheckPoint();
	ref.clip->setClipEdits(after);
	return ControlResult::success({{QStringLiteral("clip"), clipId(ref.id)}, {QStringLiteral("length"), after.loopTicks}});
}

//! 0.5.0 ED-022: the point inside a clip that lands on the grid when it is dragged.
ControlResult setSnapPoint(const QJsonObject& args)
{
	ClipRef ref;
	ControlResult error;
	if (!resolveClip(args.value(QStringLiteral("clip")).toString(), &ref, &error)) { return error; }
	int ticks = 0;
	if (!exactInt(args.value(QStringLiteral("ticks")), &ticks))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'ticks' must be a whole number of ticks"));
	}
	if (ticks < 0 || ticks >= ref.clip->length().getTicks())
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("the snap point must be inside the clip"));
	}
	ClipEdits after = ref.clip->clipEdits();
	// The point the clip already has is not an edit: no checkpoint, so no undo step (Rune W13).
	const bool changed = after.snapTicks != ticks;
	if (changed)
	{
		after.snapTicks = ticks;
		ref.clip->addJournalCheckPoint();
		ref.clip->setClipEdits(after);
	}
	return ControlResult::success({{QStringLiteral("clip"), clipId(ref.id)}, {QStringLiteral("ticks"), ticks},
		{QStringLiteral("changed"), changed}});
}

//! 0.5.0 ED-153: a sample clip's formants - kept while it is transposed, and shifted on their own.
ControlResult setFormant(const QJsonObject& args)
{
	ClipRef ref;
	ControlResult error;
	if (!resolveSample(args, &ref, &error)) { return error; }
	if (!RubberBandPool::available())
	{
		return ControlResult::failure(ControlErrorKind::Requires, QStringLiteral("formants are handled by Rubber Band, which this build does not have"));
	}
	ClipEdits after = ref.clip->clipEdits();
	after.keepFormants = args.value(QStringLiteral("keep")).toBool(after.keepFormants);
	after.formant = args.value(QStringLiteral("semitones")).toInt(after.formant);
	ref.clip->addJournalCheckPoint();
	ref.clip->setClipEdits(after);
	if (after.keepFormants || after.formant != 0) { static_cast<SampleClip*>(ref.clip)->setWarpStretchMode(WarpStretchMode::Complex); }
	return ControlResult::success({{QStringLiteral("clip"), clipId(ref.id)}, {QStringLiteral("keep"), after.keepFormants},
		{QStringLiteral("semitones"), after.formant}});
}

} // namespace

void registerClipEnvelopeCommands(ControlRegistry& registry)
{
	ControlCommand loop;
	loop.id = QStringLiteral("clip.set_loop");
	loop.group = QStringLiteral("clip");
	loop.verb = QStringLiteral("set_loop");
	loop.description = QStringLiteral("Loop a clip's content: a MIDI clip's notes from the start to 'length' ticks repeat across the whole "
		"clip, however long it is drawn (0 stops the loop). An audio clip's audio from 'start' ticks after its in-point (0 when left out) "
		"for 'length' ticks repeats the same way once the clip plays past it - kept in source frames, so a tempo change keeps it on the "
		"same audio; refused, typed, for a warped, transposed, sped or recording audio clip. Saved with the clip. Reversible through "
		"the ProjectJournal (Clip checkpoint).");
	loop.argsSchema = objectSchema({{QStringLiteral("clip"), stringProperty()}, {QStringLiteral("length"), integerProperty(0, 192 * 256)},
		{QStringLiteral("start"), integerProperty(0, 192 * 256)}}, {QStringLiteral("clip"), QStringLiteral("length")});
	loop.resultSchema = objectProperty();
	loop.mutating = true;
	loop.handler = setLoop;
	registry.registerCommand(loop);

	defineCommand(registry, QStringLiteral("clip.set_snap_point"), QStringLiteral("Set the point inside a clip, 'ticks' from its "
		"start, that lands on the grid when the clip is dragged - a sample's downbeat after a pickup (0 snaps by the start, as "
		"before). Read back as `snap_ticks` by clip.get_state and clip.list. `changed` is false, and there is no undo step, "
		"when the clip already has that point. Saved with the clip. Reversible through the ProjectJournal (Clip checkpoint)."),
		{{QStringLiteral("clip"), stringProperty()}, {QStringLiteral("ticks"), integerProperty()}}, {QStringLiteral("clip"), QStringLiteral("ticks")},
		true, setSnapPoint);

	ControlCommand formant;
	formant.id = QStringLiteral("clip.set_formant");
	formant.group = QStringLiteral("clip");
	formant.verb = QStringLiteral("set_formant");
	formant.description = QStringLiteral("A sample clip's formants (Rubber Band): 'keep' holds them where they were while the clip "
		"is transposed (a voice stays a voice), 'semitones' (-24..24) shifts them on their own. Both off is the plain pitch "
		"shift. The clip's stretch mode becomes Rubber Band; refused, typed, in a build without it. Saved with the clip. "
		"Reversible through the ProjectJournal (Clip checkpoint).");
	formant.argsSchema = objectSchema({{QStringLiteral("clip"), stringProperty()}, {QStringLiteral("keep"), booleanProperty()},
		{QStringLiteral("semitones"), integerProperty(-24, 24)}}, {QStringLiteral("clip")});
	formant.resultSchema = objectProperty();
	formant.mutating = true;
	formant.handler = setFormant;
	registry.registerCommand(formant);

	ControlCommand transpose;
	transpose.id = QStringLiteral("clip.set_transpose");
	transpose.group = QStringLiteral("clip");
	transpose.verb = QStringLiteral("set_transpose");
	transpose.description = QStringLiteral("Transpose a clip by 'semitones' (-48..+48, 0 resets), non-destructively: a "
		"MIDI clip's notes play transposed and keep their keys; a sample clip is pitch-shifted with its timing kept "
		"(its stretch mode becomes Rubber Band; refused, typed, in a build without it). Saved with the clip. "
		"Reversible through the ProjectJournal (Clip checkpoint).");
	transpose.argsSchema = objectSchema({{QStringLiteral("clip"), stringProperty()}, {QStringLiteral("semitones"), integerProperty(-48, 48)}},
		{QStringLiteral("clip"), QStringLiteral("semitones")});
	transpose.resultSchema = objectSchema({{QStringLiteral("clip"), stringProperty()}, {QStringLiteral("semitones"), integerProperty()},
		{QStringLiteral("previous"), integerProperty()}});
	transpose.mutating = true;
	transpose.handler = setTranspose;
	registry.registerCommand(transpose);

	ControlCommand set;
	set.id = QStringLiteral("clip.gain_envelope_set");
	set.group = QStringLiteral("clip");
	set.verb = QStringLiteral("gain_envelope_set");
	set.description = QStringLiteral("Replace a sample clip's gain envelope with 'points' ([{tick, gain_db}], tick from the "
		"clip's start, -60..+24 dB, at most 32; [] clears it). Between points the gain moves linearly in dB, before the "
		"first and after the last it holds; it multiplies the clip's own gain and fades. Saved with the clip. Reversible "
		"through the ProjectJournal (Clip checkpoint).");
	set.argsSchema = objectSchema({{QStringLiteral("clip"), stringProperty()}, {QStringLiteral("points"), arrayProperty()}},
		{QStringLiteral("clip"), QStringLiteral("points")});
	set.resultSchema = objectSchema({{QStringLiteral("clip"), stringProperty()}, {QStringLiteral("points"), arrayProperty()}});
	set.mutating = true;
	set.handler = setEnvelope;
	registry.registerCommand(set);

	ControlCommand get;
	get.id = QStringLiteral("clip.gain_envelope_get");
	get.group = QStringLiteral("clip");
	get.verb = QStringLiteral("gain_envelope_get");
	get.description = QStringLiteral("A sample clip's gain envelope points.");
	get.argsSchema = objectSchema({{QStringLiteral("clip"), stringProperty()}}, {QStringLiteral("clip")});
	get.resultSchema = objectSchema({{QStringLiteral("clip"), stringProperty()}, {QStringLiteral("points"), arrayProperty()},
		{QStringLiteral("max_points"), integerProperty()}});
	get.handler = getEnvelope;
	registry.registerCommand(get);
}

} // namespace lmms
