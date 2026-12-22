/*
 * ClipEditsMenu.cpp - a sample clip's Gain and fades: clip gain, fade lengths and the fade shape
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

#include "ClipEditsMenu.h"

#include <cmath>
#include <limits>

#include <QActionGroup>
#include <QApplication>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>

#include "Clip.h"
#include "ClipEdits.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "EditLocks.h"
#include "Engine.h"
#include "MidiClip.h"
#include "Note.h"
#include "SampleClip.h"
#include "Song.h"
#include "TimePos.h"
#include "UnattendedRun.h"
#include "WarpMarkers.h"

namespace lmms::gui
{

namespace
{

std::function<std::optional<double>(double)> s_gainPrompt;

std::optional<double> promptGain(double currentDb)
{
	if (s_gainPrompt) { return s_gainPrompt(currentDb); }
	bool ok = false;
	const double db = QInputDialog::getDouble(QApplication::activeWindow(), QMenu::tr("Clip Gain"),
		QMenu::tr("Gain (dB):"), currentDb, -96.0, 24.0, 1, &ok);
	return ok ? std::optional<double>(db) : std::nullopt;
}

double gainDb(const Clip* clip)
{
	const float gain = clip->clipEdits().gain;
	return gain > 0.0f ? 20.0 * std::log10(static_cast<double>(gain)) : -96.0;
}

//! Runs @a command on @a clip; a refusal is shown (or logged when nobody is there). True when it ran.
bool run(const Clip* clip, const QString& command, QJsonObject args)
{
	args.insert(QStringLiteral("clip"), control::clipIdOf(clip));
	const ControlResult result = ControlRegistry::instance()->invoke(command, args);
	if (result.ok) { return true; }
	if (isUnattendedRun()) { qWarning("%s refused: %s", qPrintable(command), qPrintable(result.errorMessage)); }
	else { QMessageBox::warning(QApplication::activeWindow(), QMenu::tr("Clip edit refused"), result.errorMessage); }
	return false;
}

/*! The source offset a slip of @a step ticks writes, or nothing when the sum leaves the tick range.
 *
 *  The clip's offset is the `off` attribute a file states and every clip loader takes it unbounded
 *  (SampleClip::loadSettings, AutomationClip::loadSettings), so the sum is formed in a wider type
 *  here rather than in the int clip.slip's schema would validate afterwards - the same checked
 *  addition clip.trim's planTrim makes on the command side.
 */
std::optional<tick_t> slippedOffset(const Clip* clip, int step)
{
	const qint64 target = static_cast<qint64>(clip->startTimeOffset().getTicks()) + step;
	if (target < std::numeric_limits<tick_t>::min() || target > std::numeric_limits<tick_t>::max())
	{
		return std::nullopt;
	}
	return static_cast<tick_t>(target);
}

//! Whether @a clip is locked itself or through its track (EditLocks): the trim and slip items are
//! not offered on such a clip, like the arranger's cut and delete.
bool isLocked(const Clip* clip) { return EditLocks::instance().locks(clip); }

//! Slips @a clip by @a step ticks; the item is disabled for a locked clip or an offset no beat fits
//! onto, and a stale menu that triggers one anyway writes nothing.
void slipBy(const Clip* clip, int step)
{
	if (isLocked(clip)) { return; }
	const std::optional<tick_t> slipped = slippedOffset(clip, step);
	if (!slipped) { return; }
	run(clip, QStringLiteral("clip.slip"), {{QStringLiteral("offset"), static_cast<int>(*slipped)}});
}

//! Trims @a clip with @a args; a stale menu (built unlocked, locked before the trigger) writes nothing.
void trimTo(Clip* clip, const QJsonObject& args)
{
	if (isLocked(clip)) { return; }
	run(clip, QStringLiteral("clip.trim"), args);
}

void addFadeMenu(QMenu* parent, Clip* clip, const QString& title, const QString& key, int current)
{
	QMenu* menu = parent->addMenu(title);
	auto* group = new QActionGroup(menu);
	const int beat = DefaultTicksPerBar / 4;
	const std::pair<QString, int> lengths[] = {
		{QMenu::tr("None"), 0}, {QMenu::tr("1 beat"), beat}, {QMenu::tr("2 beats"), 2 * beat},
		{QMenu::tr("1 bar"), DefaultTicksPerBar}};
	for (const auto& [text, ticks] : lengths)
	{
		QAction* action = menu->addAction(text);
		action->setCheckable(true);
		action->setChecked(ticks == current);
		action->setData(QStringLiteral("clip.set_fade"));
		group->addAction(action);
		QObject::connect(action, &QAction::triggered, menu, [clip, key, ticks = ticks] {
			run(clip, QStringLiteral("clip.set_fade"), {{key, ticks}});
		});
	}
}

/*! Q050-162: the Repeat / Gate interval - tempo divisions that follow the
 *  project tempo, and free intervals that do not. Each item re-issues
 *  warp.stretch with the clip's current mode and the new rate (one undo step);
 *  the rate is kept in every mode, so it can be chosen before the mode. */
void addRepeatRateMenu(QMenu* menu, SampleClip* audio)
{
	QMenu* rates = menu->addMenu(QMenu::tr("Repeat rate"));
	auto* group = new QActionGroup(rates);
	const TransientRepeatRate current = audio->transientRepeatRate();
	const auto add = [&](const QString& text, const TransientRepeatRate& rate) {
		QAction* action = rates->addAction(text);
		action->setCheckable(true);
		action->setChecked(current == rate);
		action->setData(QStringLiteral("warp.stretch"));
		group->addAction(action);
		const QJsonObject args = rate.synced()
			? QJsonObject{{QStringLiteral("rate_division"), rate.divisionName()}}
			: QJsonObject{{QStringLiteral("rate_ms"), rate.intervalMs()}};
		QObject::connect(action, &QAction::triggered, rates, [audio, args] {
			QJsonObject withMode = args;
			withMode.insert(QStringLiteral("mode"), warpStretchModeName(audio->warpStretchMode()));
			run(audio, QStringLiteral("warp.stretch"), withMode);
		});
	};
	for (const int division : {4, 8, 16, 32})
	{
		add(QMenu::tr("Synced %1").arg(TransientRepeatRate::syncedTo(division).divisionName()),
			TransientRepeatRate::syncedTo(division));
	}
	rates->addSeparator();
	for (const int ms : {50, 100, 250, 500})
	{
		add(QMenu::tr("Free %1 ms").arg(ms), TransientRepeatRate::freeInterval(ms));
	}
}

} // namespace

void addClipRecordAction(QMenu* menu, Clip* clip)
{
	auto* audio = dynamic_cast<SampleClip*>(clip);
	if (audio == nullptr) { return; }
	QAction* record = menu->addAction(QMenu::tr("Record into this clip"));
	record->setCheckable(true);
	record->setChecked(audio->isRecord());
	record->setData(QStringLiteral("clip.set_record"));
	record->setToolTip(QMenu::tr("Take the input into this clip the next time the song plays with "
		"Record while playing"));
	QObject::connect(record, &QAction::triggered, menu, [clip](bool on) {
		run(clip, QStringLiteral("clip.set_record"), {{QStringLiteral("record"), on}});
	});
}

void addClipTrimActions(QMenu* menu, Clip* clip)
{
	if (clip == nullptr) { return; }
	const int playhead = static_cast<int>(Engine::getSong()->getPlayPos().getTicks());
	const int start = clip->startPosition().getTicks();
	const int end = clip->endPosition().getTicks();
	const bool inside = playhead > start && playhead < end;
	const bool locked = isLocked(clip);
	QAction* trimStart = menu->addAction(QMenu::tr("Trim start to playhead"));
	trimStart->setData(QStringLiteral("clip.trim"));
	trimStart->setEnabled(inside && !locked);
	QObject::connect(trimStart, &QAction::triggered, menu, [clip, playhead] {
		trimTo(clip, {{QStringLiteral("start"), playhead}});
	});
	QAction* trimEnd = menu->addAction(QMenu::tr("Trim end to playhead"));
	trimEnd->setData(QStringLiteral("clip.trim"));
	trimEnd->setEnabled(inside && !locked);
	QObject::connect(trimEnd, &QAction::triggered, menu, [clip, start, playhead] {
		trimTo(clip, {{QStringLiteral("start"), start}, {QStringLiteral("end"), playhead}});
	});
	const int beat = DefaultTicksPerBar / 4;
	for (const int step : {-beat, beat})
	{
		QAction* slip = menu->addAction(step < 0 ? QMenu::tr("Slip content -1 beat") : QMenu::tr("Slip content +1 beat"));
		slip->setData(QStringLiteral("clip.slip"));
		// Nothing to offer for a locked clip, or for an offset a beat would take past the tick
		// range: the item says so rather than the sum overflowing.
		slip->setEnabled(!locked && slippedOffset(clip, step).has_value());
		QObject::connect(slip, &QAction::triggered, menu, [clip, step] {
			slipBy(clip, step);
		});
	}
}

void setClipGainPrompt(std::function<std::optional<double>(double)> prompt) { s_gainPrompt = std::move(prompt); }

void addClipWarpModeMenu(QMenu* menu, Clip* clip)
{
	auto* audio = dynamic_cast<SampleClip*>(clip);
	if (audio == nullptr) { return; }
	QMenu* sub = menu->addMenu(QMenu::tr("Warp mode"));
	// The five spec modes in the order the spec names them, then the WSOLA
	// engine the pitch-preserving modes fall back to and files have called
	// "wsola" since row 30 (Q050-036). Every item drives warp.stretch - the
	// same registered command the agent surface takes - so a refusal (a linear
	// clip with no rate change, a build without librubberband) is its typed one.
	const std::pair<QString, WarpStretchMode> modes[] = {
		{QMenu::tr("Beats"), WarpStretchMode::Beats},
		{QMenu::tr("Tones"), WarpStretchMode::Tones},
		{QMenu::tr("Texture"), WarpStretchMode::Texture},
		{QMenu::tr("Re-Pitch"), WarpStretchMode::Resample},
		{QMenu::tr("Complex"), WarpStretchMode::Complex},
		{QMenu::tr("Pitch-preserving (WSOLA)"), WarpStretchMode::PreservePitch},
		// Q050-162: the two transient modes, rated by the submenu below.
		{QMenu::tr("Repeat transients"), WarpStretchMode::Repeat},
		{QMenu::tr("Gate transients"), WarpStretchMode::Gate}};
	auto* group = new QActionGroup(sub);
	for (const auto& [text, mode] : modes)
	{
		QAction* action = sub->addAction(text);
		action->setCheckable(true);
		action->setChecked(audio->warpStretchMode() == mode);
		action->setData(QStringLiteral("warp.stretch"));
		group->addAction(action);
		const QString name = warpStretchModeName(mode);
		QObject::connect(action, &QAction::triggered, sub, [clip, name] {
			run(clip, QStringLiteral("warp.stretch"), {{QStringLiteral("mode"), name}});
		});
	}
	addRepeatRateMenu(sub, audio);
}

void addClipEditsMenu(QMenu* menu, Clip* clip)
{
	if (clip == nullptr) { return; }
	const ClipEdits& edits = clip->clipEdits();
	QMenu* sub = menu->addMenu(QMenu::tr("Gain and fades"));

	const double db = gainDb(clip);
	QAction* gain = sub->addAction(QMenu::tr("Clip gain (%1 dB)...").arg(db, 0, 'f', 1));
	gain->setData(QStringLiteral("clip.set_gain"));
	QObject::connect(gain, &QAction::triggered, sub, [clip] {
		if (const auto wanted = promptGain(gainDb(clip)))
		{
			run(clip, QStringLiteral("clip.set_gain"), {{QStringLiteral("gain_db"), *wanted}});
		}
	});
	QAction* reset = sub->addAction(QMenu::tr("Reset gain"));
	reset->setData(QStringLiteral("clip.set_gain"));
	reset->setEnabled(edits.gain != 1.0f);
	QObject::connect(reset, &QAction::triggered, sub, [clip] {
		run(clip, QStringLiteral("clip.set_gain"), {{QStringLiteral("gain_db"), 0.0}});
	});
	sub->addSeparator();

	addFadeMenu(sub, clip, QMenu::tr("Fade in"), QStringLiteral("fade_in"), edits.fadeInTicks);
	addFadeMenu(sub, clip, QMenu::tr("Fade out"), QStringLiteral("fade_out"), edits.fadeOutTicks);

	// Q050-125: the polarity, in the same submenu as the gain it scales. The item is checkable and
	// drives clip.set_polarity - the same registered command the agent surface takes.
	sub->addSeparator();
	QAction* polarity = sub->addAction(QMenu::tr("Invert polarity"));
	polarity->setCheckable(true);
	polarity->setChecked(edits.hasPolarity());
	polarity->setData(QStringLiteral("clip.set_polarity"));
	polarity->setToolTip(QMenu::tr("Render the clip with its sign flipped; the source sample keeps its samples"));
	QObject::connect(polarity, &QAction::triggered, sub, [clip](bool on) {
		run(clip, QStringLiteral("clip.set_polarity"), {{QStringLiteral("inverted"), on}});
	});

	QMenu* shape = sub->addMenu(QMenu::tr("Fade shape"));
	auto* group = new QActionGroup(shape);
	const std::pair<QString, FadeShape> shapes[] = {{QMenu::tr("Linear"), FadeShape::Linear},
		{QMenu::tr("Exponential"), FadeShape::Exponential}, {QMenu::tr("Logarithmic"), FadeShape::Logarithmic},
		{QMenu::tr("S-curve"), FadeShape::SCurve}, {QMenu::tr("Equal power"), FadeShape::EqualPower}};
	for (const auto& [text, value] : shapes)
	{
		QAction* action = shape->addAction(text);
		action->setCheckable(true);
		action->setChecked(edits.fadeInShape == value && edits.fadeOutShape == value);
		action->setData(QStringLiteral("clip.set_fade"));
		group->addAction(action);
		const QString name = fadeShapeName(value);
		QObject::connect(action, &QAction::triggered, shape, [clip, name] {
			run(clip, QStringLiteral("clip.set_fade"),
				{{QStringLiteral("fade_in_shape"), name}, {QStringLiteral("fade_out_shape"), name}});
		});
	}
}

void addStepEditsMenu(QMenu* menu, MidiClip* clip, int step)
{
	const Note* note = clip != nullptr ? clip->noteAtStep(step) : nullptr;
	if (note == nullptr) { return; }
	const QString id = control::noteIdOf(note);
	QMenu* chance = menu->addMenu(QMenu::tr("Step %1 Chance").arg(step + 1));
	for (const int percent : {100, 75, 50, 25})
	{
		QAction* action = chance->addAction(QStringLiteral("%1 %").arg(percent));
		action->setCheckable(true);
		action->setChecked(std::lround(note->probability() * 100.f) == percent);
		action->setData(QStringLiteral("note.probability_set"));
		QObject::connect(action, &QAction::triggered, chance, [clip, id, percent] {
			run(clip, QStringLiteral("note.probability_set"), {{QStringLiteral("note"), id}, {QStringLiteral("probability"), percent / 100.0}});
		});
	}
	QMenu* ratchet = menu->addMenu(QMenu::tr("Step %1 Ratchet").arg(step + 1));
	for (const int count : {2, 3, 4})
	{
		QAction* action = ratchet->addAction(QStringLiteral("x%1").arg(count));
		action->setData(QStringLiteral("note.ratchet"));
		QObject::connect(action, &QAction::triggered, ratchet, [clip, id, count] {
			// Only this step's note: a refused select would leave the old selection for the ratchet to split.
			if (!run(clip, QStringLiteral("note.select"), {{QStringLiteral("notes"), QJsonArray{id}}})) { return; }
			run(clip, QStringLiteral("note.ratchet"), {{QStringLiteral("scope"), QStringLiteral("selection")}, {QStringLiteral("count"), count}});
		});
	}
}

} // namespace lmms::gui
