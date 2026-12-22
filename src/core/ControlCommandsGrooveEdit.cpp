/*
 * ControlCommandsGrooveEdit.cpp - the CLIP half of the groove.* command
 *                                 group's mutating verbs (SPEC A11-A16):
 *                                 groove.apply / groove.quantize.
 *
 * Both move the NOTES of one MIDI clip and nothing else, and both are
 * reversible through the clip's own journal checkpoint: a MidiClip is a
 * JournallingObject whose serialized state IS its note list, so the checkpoint
 * taken before the edit restores every position and velocity it moved - the
 * mechanism note.move and note.velocity_set reverse with (SPEC A16 class
 * `true_inverse`). The pool-editing verbs (groove.set / remove / rename, in
 * ControlCommandsGroovePool.cpp) have a different inverse - a recorded action
 * checkpoint - which is why the two halves are separate translation units.
 *
 * The arithmetic itself is engine code and is NOT here: applyGroove lives in
 * src/core/GrooveTemplate.cpp and quantizeNotes in src/core/NoteTransform.cpp,
 * both plain functions over a note list so they can be tested with no Engine at
 * all. What this file owns is the surface: the schemas, the refusals, and the
 * one-command-one-undo-step bookkeeping.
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

#include <cmath>
#include <limits>
#include <vector>

#include <QJsonObject>
#include <QString>

#include "ControlEdit.h" // ClipRef, resolveMidiClip, clipId, trackIdOf
#include "ControlGrooveSupport.h"
#include "ControlRegistry.h"
#include "MidiClip.h"
#include "NoteTransform.h"
#include "Song.h" // MaxSongLength

namespace lmms
{

using namespace control; // the shared vocabulary lives in ControlVocabulary.h

namespace control
{

namespace
{

//! The largest tick value the schema subset can carry.
constexpr int kMaxSchemaInteger = 2147483647;

/*! The before-state of a CLIP edit.
 *
 *  Deliberately the clip's identity and its note COUNT, not its note list: the
 *  inverse of a clip edit is the clip's own journal checkpoint, a clip may hold
 *  an unbounded number of notes, and a record that grew with the clip would be
 *  the one thing control::MaxTransactionBytes cannot bound. The checkpoint
 *  restores the notes; this descriptor says which clip was touched.
 */
QJsonObject grooveClipBefore(const ClipRef& ref, const MidiClip& clip)
{
	QJsonObject before;
	before.insert(QStringLiteral("clip"), clipId(ref.id));
	before.insert(QStringLiteral("track"), trackIdOf(ref.track));
	before.insert(QStringLiteral("note_count"), static_cast<int>(clip.notes().size()));
	return before;
}


/*! The recorded inverse of a clip edit.
 *
 *  The mechanism is the checkpoint, so the recorded op is `control.undo` - a
 *  command the surface really implements and a reader can RE-ISSUE. It takes no
 *  arguments at all (ControlCommandsControl.cpp registers it with an empty
 *  schema), so the record carries an EMPTY argument object: the operation's own
 *  fields ('clip', 'name', 'grid', the jitter) describe the call that ran, and
 *  they travel in the record as its `command`, not as the inverse's arguments -
 *  passed as those arguments they would make a record the registry refuses
 *  before any handler runs ("args: unexpected property 'clip'"). It is
 *  deliberately NOT "groove.apply with the same arguments": that would be a
 *  descriptor that does not undo anything (an apply at strength 1 is
 *  idempotent, and a quantise has already moved the notes it would move again).
 */
QJsonObject grooveClipInverse(const QJsonObject& before)
{
	return transactionPayload(before, QStringLiteral("control.undo"), {}, true,
		grooveClipMechanism());
}


//! Reads the optional mode name; absent reads as the nearest grid step.
bool readQuantizeMode(const QJsonObject& args, NoteTransform::QuantizeMode* out,
	ControlResult* error)
{
	const QString mode = args.value(QStringLiteral("mode")).toString();
	if (mode.isEmpty() || mode == QLatin1String("nearest"))
	{
		*out = NoteTransform::QuantizeMode::Nearest;
		return true;
	}
	if (mode == QLatin1String("floor")) { *out = NoteTransform::QuantizeMode::Floor; return true; }
	if (mode == QLatin1String("ceil")) { *out = NoteTransform::QuantizeMode::Ceil; return true; }
	*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
		QStringLiteral("'mode' is '%1'; it is 'nearest', 'floor' or 'ceil'").arg(mode));
	return false;
}

//! The mode name readQuantizeMode accepts, for echoing the applied mode in the reply.
QString quantizeModeName(NoteTransform::QuantizeMode mode)
{
	switch (mode)
	{
	case NoteTransform::QuantizeMode::Floor: return QStringLiteral("floor");
	case NoteTransform::QuantizeMode::Ceil: return QStringLiteral("ceil");
	case NoteTransform::QuantizeMode::Nearest: return QStringLiteral("nearest");
	}
	return QStringLiteral("nearest");
}


/*! The notes a quantise may move: which ones ('scope') and where they may start
 *  ('start'..'end', half-open).
 *
 *  A SUPPLIED window must be forward. Both bounds pass their own schema - each
 *  is a tick in 0..INT_MAX - so a reversed pair such as {start: 1000, end: 500}
 *  is well-typed and still selects no note at all; the command would then report
 *  success having moved nothing, AFTER it had checkpointed the clip. So a reversed
 *  or empty window is a REFUSAL, taken before anything is read or journalled - the
 *  rule the comp.* range check applies (ControlCommandsCompEdits.cpp:91), and the
 *  I4 rule that a violated bound is rejected rather than guessed at.
 */
struct QuantizeWindow
{
	bool selection = false;
	int start = 0;
	int end = std::numeric_limits<int>::max();
};

bool readQuantizeWindow(const QJsonObject& args, QuantizeWindow* out, ControlResult* error)
{
	out->selection = args.value(QStringLiteral("scope")).toString() == QStringLiteral("selection");
	const bool supplied = args.contains(QStringLiteral("start")) || args.contains(QStringLiteral("end"));
	out->start = args.value(QStringLiteral("start")).toInt(0);
	out->end = args.value(QStringLiteral("end")).toInt(std::numeric_limits<int>::max());
	if (supplied && out->end <= out->start)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'end' (%1) must be greater than 'start' (%2); the window is half-open, "
				"so a reversed or empty one selects no note").arg(out->end).arg(out->start));
		return false;
	}
	return true;
}

//! The scope name readQuantizeWindow accepts, for echoing the applied scope in the reply.
QString quantizeScopeName(const QuantizeWindow& window)
{
	return window.selection ? QStringLiteral("selection") : QStringLiteral("clip");
}


/*! Reads the optional humanise arguments.
 *
 *  The timing jitter is capped at `(grid - 1) / 2`: past that a jittered note
 *  can land nearer a DIFFERENT grid step than its own, which is a rearrangement
 *  and not a humanisation - the next call to quantise would take it to the other
 *  step. The velocity jitter is bounded by the engine's own volume range, and
 *  the seed by what the schema subset can carry (it travels as an integer).
 */
bool readHumanise(const QJsonObject& args, tick_t grid, NoteTransform::QuantizeOptions* options,
	ControlResult* error)
{
	if (args.contains(QStringLiteral("humanise_ticks"))
		&& !readTicks(args, QStringLiteral("humanise_ticks"), 0, (grid - 1) / 2,
			&options->humaniseTicks, error))
	{
		return false;
	}
	if (args.contains(QStringLiteral("humanise_velocity")))
	{
		tick_t velocity = 0;
		if (!readTicks(args, QStringLiteral("humanise_velocity"), 0, MaxVolume, &velocity, error))
		{
			return false;
		}
		options->humaniseVelocity = static_cast<int>(velocity);
	}
	if (!args.contains(QStringLiteral("seed"))) { return true; }

	const QJsonValue seed = args.value(QStringLiteral("seed"));
	const double value = seed.toDouble(-1.0);
	if (!seed.isDouble() || value < 0.0 || value > static_cast<double>(kMaxSchemaInteger))
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'seed' is %1; the humanise jitter is a pure function of it and of "
				"each note's own identity, so it is a whole number in 0..%2")
				.arg(value).arg(kMaxSchemaInteger));
		return false;
	}
	options->seed = static_cast<uint32_t>(value);
	return true;
}


//! groove.apply's optional random amount. OFF when absent, which is what every
//! existing caller already had. It is drawn from each note's own identity and the
//! seed given here, so the same call on the same notes reproduces the same take:
//! an agent can reproduce a take it liked, and a taken-back edit is control.undo
//! rather than a second apply.
struct GrooveRandom
{
	tick_t ticks = 0;
	int velocity = 0;
	std::uint32_t seed = 0;
};

bool readGrooveRandom(const QJsonObject& args, GrooveRandom* out, ControlResult* error)
{
	if (args.contains(QStringLiteral("random_ticks"))
		&& !readTicks(args, QStringLiteral("random_ticks"), 0,
			static_cast<tick_t>(GrooveTemplate::MaxStepTicks), &out->ticks, error))
	{
		return false;
	}
	if (args.contains(QStringLiteral("random_velocity")))
	{
		const double value = args.value(QStringLiteral("random_velocity")).toDouble(-1.0);
		if (value < 0.0 || value > 200.0)
		{
			*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("'random_velocity' is %1; it is a jitter in the engine's own "
					"note-volume range 0..200").arg(value));
			return false;
		}
		out->velocity = static_cast<int>(value);
	}
	if (args.contains(QStringLiteral("seed")))
	{
		const double value = args.value(QStringLiteral("seed")).toDouble(-1.0);
		if (value < 0.0 || value > static_cast<double>(kMaxSchemaInteger))
		{
			*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("'seed' is %1; it is the whole number the jitter is drawn from")
					.arg(value));
			return false;
		}
		out->seed = static_cast<std::uint32_t>(value);
	}
	return true;
}

//! The notes an apply moves: every note of the clip, or only the selected ones
//! when 'scope' is 'selection' - the same scope groove.quantize takes below.
//! Absent reads as the whole clip, which is what every existing caller asked for.
NoteVector applyTargets(const MidiClip& clip, const QJsonObject& args)
{
	const bool selection = args.value(QStringLiteral("scope")).toString() == QStringLiteral("selection");
	NoteVector targets;
	for (Note* note : clip.notes())
	{
		if (!selection || note->selected()) { targets.push_back(note); }
	}
	return targets;
}

ControlResult grooveApply(const QJsonObject& args)
{
	GroovePool* pool = projectGroovePool();
	if (pool == nullptr)
	{
		return ControlResult::failure(ControlErrorKind::Busy,
			QStringLiteral("the song is not up yet, so there is no groove pool to read"));
	}
	ControlResult error;
	ClipRef ref;
	MidiClip* clip = resolveGrooveClip(args, &ref, &error);
	if (clip == nullptr) { return error; }

	const QString name =
		GrooveTemplate::normalisedName(args.value(QStringLiteral("name")).toString());
	const GrooveTemplate* groove = pool->find(name);
	if (groove == nullptr)
	{
		return ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("no groove called '%1' (the pool holds %2)")
				.arg(name).arg(pool->size()));
	}
	float strength = 1.0f;
	if (!readStrength(args, &strength, &error)) { return error; }

	// The RANDOM amount, optional and OFF when absent (readGrooveRandom).
	GrooveRandom random;
	if (!readGrooveRandom(args, &random, &error)) { return error; }
	const tick_t randomTicks = random.ticks;
	const int randomVelocity = random.velocity;
	const std::uint32_t seed = random.seed;

	// The groove is captured BY VALUE: the pool can be edited through another
	// command while this one runs, and the edit below must apply the groove
	// this call found.
	const GrooveTemplate applied = *groove;

	const NoteSnapshot before = snapshotNotes(*clip);
	const QJsonObject beforeState = grooveClipBefore(ref, *clip);
	clip->addJournalCheckPoint();
	const NoteVector targets = applyTargets(*clip, args);
	applyGroove(targets, applied, strength, randomTicks, randomVelocity, seed);
	// The notes moved, so the clip's own order (position, then key) has to be
	// restored - the call note.move makes after it moves one note.
	clip->rearrangeAllNotes();
	clip->dataChanged();

	QJsonObject result;
	result.insert(QStringLiteral("clip"), clipId(ref.id));
	result.insert(QStringLiteral("track"), trackIdOf(ref.track));
	result.insert(QStringLiteral("name"), name);
	result.insert(QStringLiteral("strength"), static_cast<double>(strength));
	// The jitter the edit was made with, so an agent that liked the take can
	// read the amount and the seed back out and ask for it again - the three
	// values the resultSchema declares and 'target' already carries.
	result.insert(QStringLiteral("random_ticks"), static_cast<int>(randomTicks));
	result.insert(QStringLiteral("random_velocity"), randomVelocity);
	result.insert(QStringLiteral("seed"), static_cast<int>(seed));
	result.insert(QStringLiteral("note_count"), static_cast<int>(clip->notes().size()));
	addMoveCounts(before, *clip, &result);
	result.insert(QStringLiteral("__transaction"), grooveClipInverse(beforeState));
	return ControlResult::success(result);
}


/*! 0.5.0 L07 quantise options: the notes a quantise moves - every note, or the selection
 *  ('scope'), and only those starting inside the window read by readQuantizeWindow. */
NoteVector quantizeTargets(const MidiClip& clip, const QuantizeWindow& window)
{
	NoteVector out;
	for (Note* note : clip.notes())
	{
		const int pos = note->pos().getTicks();
		if ((!window.selection || note->selected()) && pos >= window.start && pos < window.end)
		{
			out.push_back(note);
		}
	}
	return out;
}

//! The grid step each note's quantise takes it to, read BEFORE the quantise moves it - the same
//! rounding NoteTransform::quantizeNotes uses - so the swing's odd/even choice cannot be flipped by
//! a partial strength or the humanise jitter (review L06-L07a #8).
std::vector<tick_t> quantizeSteps(const NoteVector& notes, const NoteTransform::QuantizeOptions& options)
{
	std::vector<tick_t> steps;
	const tick_t grid = std::max<tick_t>(1, options.grid);
	for (const Note* note : notes)
	{
		const tick_t pos = note->pos().getTicks();
		switch (options.mode)
		{
		case NoteTransform::QuantizeMode::Floor: steps.push_back(pos / grid); break;
		case NoteTransform::QuantizeMode::Ceil: steps.push_back((pos + grid - 1) / grid); break;
		case NoteTransform::QuantizeMode::Nearest: steps.push_back((pos + grid / 2) / grid); break;
		}
	}
	return steps;
}

//! Swing (0..1): a note quantised to an odd grid step is delayed by swing x half a step - 0 straight,
//! 1 nearly halfway to the next step. Applied after the quantise. Keep the integer delay strictly below
//! half a step: on odd grids, half a step is not a whole number of ticks; on even grids, the midpoint
//! tie would quantise to the following even step on a repeated call. This cap keeps the note on the odd
//! side of the nearest-step boundary, so the same full-strength swing is stable when repeated.
void applySwing(const NoteVector& notes, const std::vector<tick_t>& steps, tick_t grid, double swing)
{
	if (swing <= 0.0 || grid <= 1) { return; }
	const tick_t asked = static_cast<tick_t>(std::lround(std::min(swing, 1.0) * grid / 2.0));
	const tick_t delay = std::min(asked, (grid - 1) / 2);
	for (std::size_t i = 0; i < notes.size() && i < steps.size(); ++i)
	{
		if (steps[i] % 2 == 0) { continue; }
		notes[i]->rememberTiming();
		notes[i]->setPos(TimePos(notes[i]->pos().getTicks() + delay));
	}
}

ControlResult grooveQuantize(const QJsonObject& args)
{
	ControlResult error;
	ClipRef ref;
	MidiClip* clip = resolveGrooveClip(args, &ref, &error);
	if (clip == nullptr) { return error; }

	NoteTransform::QuantizeOptions options;
	// No grid is longer than a song: the bound keeps the rounding (position + grid) inside tick_t.
	if (!readTicks(args, QStringLiteral("grid"), 1, MaxSongLength, &options.grid, &error))
	{
		return error;
	}
	if (!readStrength(args, &options.strength, &error)) { return error; }
	if (!readQuantizeMode(args, &options.mode, &error)) { return error; }
	// The window, read BEFORE the checkpoint: a reversed one is a refusal, so it
	// must not leave an undo step behind for an edit it never made.
	QuantizeWindow window;
	if (!readQuantizeWindow(args, &window, &error)) { return error; }
	if (!readHumanise(args, options.grid, &options, &error)) { return error; }
	// Like 'strength', a value that is not a number reads as -1 and is refused rather than read as 0.
	const double swing = args.contains(QStringLiteral("swing")) ? args.value(QStringLiteral("swing")).toDouble(-1.0) : 0.0;
	if (swing < 0.0 || swing > 1.0)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'swing' is %1; it is a fraction in 0..1").arg(swing));
	}

	const NoteSnapshot before = snapshotNotes(*clip);
	const QJsonObject beforeState = grooveClipBefore(ref, *clip);
	clip->addJournalCheckPoint();
	const NoteVector targets = quantizeTargets(*clip, window);
	const std::vector<tick_t> steps = quantizeSteps(targets, options);
	NoteTransform::quantizeNotes(targets, options);
	applySwing(targets, steps, options.grid, swing);
	clip->rearrangeAllNotes();
	clip->dataChanged();

	QJsonObject result;
	result.insert(QStringLiteral("clip"), clipId(ref.id));
	result.insert(QStringLiteral("track"), trackIdOf(ref.track));
	result.insert(QStringLiteral("grid"), static_cast<qint64>(options.grid));
	result.insert(QStringLiteral("strength"), static_cast<double>(options.strength));
	// The other applied options, so a caller can inspect the settings that
	// determined the targets and timing - as groove.apply already reports its
	// jitter (random_ticks / random_velocity / seed) above. Defaults echo the
	// parsers: swing 0, mode 'nearest', scope 'clip', start 0, end INT_MAX
	// (which tickProperty's 0..INT_MAX range carries exactly).
	result.insert(QStringLiteral("swing"), swing);
	result.insert(QStringLiteral("mode"), quantizeModeName(options.mode));
	result.insert(QStringLiteral("scope"), quantizeScopeName(window));
	result.insert(QStringLiteral("start"), static_cast<qint64>(window.start));
	result.insert(QStringLiteral("end"), static_cast<qint64>(window.end));
	result.insert(QStringLiteral("humanise_ticks"), static_cast<qint64>(options.humaniseTicks));
	result.insert(QStringLiteral("humanise_velocity"), options.humaniseVelocity);
	result.insert(QStringLiteral("seed"), static_cast<qint64>(options.seed));
	result.insert(QStringLiteral("note_count"), static_cast<int>(clip->notes().size()));
	addMoveCounts(before, *clip, &result);
	result.insert(QStringLiteral("__transaction"), grooveClipInverse(beforeState));
	return ControlResult::success(result);
}


//! One registration step per verb, because a description this long beside its
//! schema buries both.
void registerGrooveApply(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("groove.apply");
	cmd.group = QStringLiteral("groove");
	cmd.verb = QStringLiteral("apply");
	cmd.description = QStringLiteral("Apply a named groove to a MIDI clip's notes: each note is "
		"snapped to the slot it is nearest to and given that slot's tick and that slot's "
		"velocity. 'strength' (0..1, default 1) is how far each note travels toward both, so "
		"0.5 is half the feel and 1 is the groove exactly - at which point a second apply has "
		"nothing left to do. 'random_ticks' (0..192, default 0) and 'random_velocity' "
		"(0..200, default 0) add a jitter on top of the groove, drawn from each note's own "
		"identity and 'seed', so the same call on the same notes reproduces the same take. "
		"'scope' ('clip' default, or 'selection') limits the apply to the clip's selected "
		"notes. Reversible through the ProjectJournal (MidiClip checkpoint): one control.undo "
		"restores every position and velocity.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("clip"), stringProperty()},
		{QStringLiteral("name"), stringProperty()},
		{QStringLiteral("scope"), enumProperty({QStringLiteral("clip"), QStringLiteral("selection")})},
		{QStringLiteral("strength"), numberProperty()},
		{QStringLiteral("random_ticks"), integerProperty(0, GrooveTemplate::MaxStepTicks)},
		{QStringLiteral("random_velocity"), integerProperty(0, 200)},
		{QStringLiteral("seed"), integerProperty(0, kMaxSchemaInteger)},
	}, {QStringLiteral("clip"), QStringLiteral("name")});
	cmd.resultSchema = grooveStateSchema({
		{QStringLiteral("clip"), stringProperty()},
		{QStringLiteral("track"), stringProperty()},
		{QStringLiteral("name"), stringProperty()},
		{QStringLiteral("strength"), numberProperty()},
		{QStringLiteral("random_ticks"), integerProperty(0, GrooveTemplate::MaxStepTicks)},
		{QStringLiteral("random_velocity"), integerProperty(0, 200)},
		{QStringLiteral("seed"), integerProperty(0, kMaxSchemaInteger)},
		{QStringLiteral("note_count"), integerProperty(0, kMaxSchemaInteger)},
		{QStringLiteral("positions_moved"), integerProperty(0, kMaxSchemaInteger)},
		{QStringLiteral("velocities_moved"), integerProperty(0, kMaxSchemaInteger)},
		{QStringLiteral("notes_moved"), integerProperty(0, kMaxSchemaInteger)},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) { return grooveApply(args); };
	registry.registerCommand(cmd);
}


void registerGrooveQuantize(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("groove.quantize");
	cmd.group = QStringLiteral("groove");
	cmd.verb = QStringLiteral("quantize");
	cmd.description = QStringLiteral("Quantise a MIDI clip's notes onto a grid of 'grid' "
		"ticks, with 'strength' (0..1, default 1) for how far each note travels and a "
		"'humanise_ticks' / 'humanise_velocity' amount added afterwards. 'mode' is 'nearest' "
		"(default), 'floor' or 'ceil'. The jitter is a pure function of 'seed' (default 0) and "
		"each note's own identity, so the SAME call on the same notes reproduces the same "
		"take; and it is a jitter, so applying it again on top of itself rolls again rather "
		"than being a no-op. 0.5.0: 'swing' (0..1) delays the notes on odd grid steps by up to half "
		"a step; 'scope' (clip or selection) and 'start'/'end' (ticks) limit which notes move, and a "
		"window must be FORWARD ('end' greater than 'start') - a reversed or empty one is refused "
		"rather than silently moving nothing. "
		"Reversible through the ProjectJournal (MidiClip checkpoint).");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("clip"), stringProperty()},
		{QStringLiteral("grid"), integerProperty(1, kMaxSchemaInteger)},
		{QStringLiteral("swing"), numberProperty()},
		{QStringLiteral("scope"), enumProperty({QStringLiteral("clip"), QStringLiteral("selection")})},
		{QStringLiteral("start"), tickProperty()},
		{QStringLiteral("end"), tickProperty()},
		{QStringLiteral("strength"), numberProperty()},
		{QStringLiteral("humanise_ticks"), integerProperty(0, kMaxSchemaInteger)},
		{QStringLiteral("humanise_velocity"), integerProperty(0, static_cast<int>(MaxVolume))},
		{QStringLiteral("seed"), integerProperty(0, kMaxSchemaInteger)},
		{QStringLiteral("mode"), enumProperty({QStringLiteral("nearest"), QStringLiteral("floor"),
			QStringLiteral("ceil")})},
	}, {QStringLiteral("clip"), QStringLiteral("grid")});
	cmd.resultSchema = grooveStateSchema({
		{QStringLiteral("clip"), stringProperty()},
		{QStringLiteral("track"), stringProperty()},
		{QStringLiteral("grid"), integerProperty(1, kMaxSchemaInteger)},
		{QStringLiteral("strength"), numberProperty()},
		{QStringLiteral("swing"), numberProperty()},
		{QStringLiteral("mode"), enumProperty({QStringLiteral("nearest"), QStringLiteral("floor"),
			QStringLiteral("ceil")})},
		{QStringLiteral("scope"), enumProperty({QStringLiteral("clip"), QStringLiteral("selection")})},
		{QStringLiteral("start"), tickProperty()},
		{QStringLiteral("end"), tickProperty()},
		{QStringLiteral("humanise_ticks"), integerProperty(0, kMaxSchemaInteger)},
		{QStringLiteral("humanise_velocity"), integerProperty(0, static_cast<int>(MaxVolume))},
		{QStringLiteral("seed"), integerProperty(0, kMaxSchemaInteger)},
		{QStringLiteral("note_count"), integerProperty(0, kMaxSchemaInteger)},
		{QStringLiteral("positions_moved"), integerProperty(0, kMaxSchemaInteger)},
		{QStringLiteral("velocities_moved"), integerProperty(0, kMaxSchemaInteger)},
		{QStringLiteral("notes_moved"), integerProperty(0, kMaxSchemaInteger)},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) { return grooveQuantize(args); };
	registry.registerCommand(cmd);
}

} // namespace


} // namespace control

void registerGrooveEditCommands(ControlRegistry& registry)
{
	// The clip-editing half: the inverse of both verbs is the clip's own
	// journal checkpoint.
	registerGrooveApply(registry);
	registerGrooveQuantize(registry);
}

} // namespace lmms
