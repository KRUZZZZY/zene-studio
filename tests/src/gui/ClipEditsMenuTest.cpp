/*
 * ClipEditsMenuTest.cpp - a sample clip's Gain and fades menu drives clip.set_gain / clip.set_fade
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

/*! On a four-bar sample clip: Clip gain... sets the prompted dB (a cancelled prompt changes nothing)
 *  and the item names the current value, Reset gain returns to unity, Fade in / Fade out set the
 *  chosen length and check it, Fade shape sets both ramps, and one control.undo takes a change
 *  back. A fade longer than the clip is refused and leaves the clip alone. */

#include <limits>

#include <QtTest>

#include <QAction>
#include <QJsonObject>
#include <QMenu>
#include <QTemporaryDir>

#include "ClipEdits.h"
#include "ClipEditsMenu.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "EditLocks.h"
#include "Engine.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QAction* item(QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
	}
	return nullptr;
}

QMenu* submenu(QMenu* menu, const QString& text)
{
	QAction* action = item(menu, text);
	return action != nullptr ? action->menu() : nullptr;
}

//! A fresh menu for @a clip, as the context menu builds one each time it opens.
QMenu* editsMenu(QMenu& parent, Clip* clip)
{
	parent.clear();
	addClipEditsMenu(&parent, clip);
	return submenu(&parent, QStringLiteral("Gain and fades"));
}

//! The trim/slip part of a fresh menu for @a clip, and the slip item @a text in it.
QAction* slipItem(QMenu& menu, Clip* clip, const QString& text)
{
	menu.clear();
	addClipTrimActions(&menu, clip);
	return item(&menu, text);
}

/*! Renders @a menu as the interface shows it to <ZENE_CLIP_MENU_SHOT_DIR>/<name>.png when that directory
 *  is named, and does nothing otherwise. The slip items' enabled state IS the fix, and a QMenu popup can
 *  be neither opened nor captured over the control socket (`window.tool_menu` is headless by design), so
 *  this GUI harness is what a reviewer can look at. */
void captureMenu(QMenu& menu, const QString& name)
{
	const QString dir = QString::fromLocal8Bit(qgetenv("ZENE_CLIP_MENU_SHOT_DIR"));
	if (dir.isEmpty()) { return; }
	menu.ensurePolished();
	menu.adjustSize();
	menu.grab().save(dir + QLatin1Char('/') + name + QStringLiteral(".png"), "PNG");
}

} // namespace

class ClipEditsMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		ConfigManager::inst()->loadConfigFile(m_home.filePath(QStringLiteral("zene.xml")));
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanup()
	{
		EditLocks::instance().clear();
	}

	void cleanupTestCase()
	{
		setClipGainPrompt({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void gainAndFadesAreSetFromTheMenu()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->setAutoResize(false);
		clip->changeLength(TimePos(4 * DefaultTicksPerBar));

		QMenu parent;
		QMenu* menu = editsMenu(parent, clip);
		QVERIFY(menu != nullptr);
		setClipGainPrompt([](double) { return std::nullopt; });
		item(menu, QStringLiteral("Clip gain (0.0 dB)..."))->trigger();
		QCOMPARE(clip->clipEdits().gain, 1.0f);
		setClipGainPrompt([](double current) { return current - 6.0; });
		item(menu, QStringLiteral("Clip gain (0.0 dB)..."))->trigger();
		QVERIFY(std::abs(clip->clipEdits().gain - 0.501187f) < 1e-4f);

		menu = editsMenu(parent, clip);
		QVERIFY(item(menu, QStringLiteral("Clip gain (-6.0 dB)...")) != nullptr);
		QAction* reset = item(menu, QStringLiteral("Reset gain"));
		QVERIFY(reset->isEnabled());
		reset->trigger();
		QCOMPARE(clip->clipEdits().gain, 1.0f);

		menu = editsMenu(parent, clip);
		item(submenu(menu, QStringLiteral("Fade in")), QStringLiteral("1 beat"))->trigger();
		item(submenu(menu, QStringLiteral("Fade out")), QStringLiteral("1 bar"))->trigger();
		QCOMPARE(clip->clipEdits().fadeInTicks, DefaultTicksPerBar / 4);
		QCOMPARE(clip->clipEdits().fadeOutTicks, DefaultTicksPerBar);
		item(submenu(menu, QStringLiteral("Fade shape")), QStringLiteral("Equal power"))->trigger();
		QCOMPARE(clip->clipEdits().fadeInShape, FadeShape::EqualPower);
		QCOMPARE(clip->clipEdits().fadeOutShape, FadeShape::EqualPower);

		menu = editsMenu(parent, clip);
		QVERIFY(item(submenu(menu, QStringLiteral("Fade in")), QStringLiteral("1 beat"))->isChecked());
		QVERIFY(item(submenu(menu, QStringLiteral("Fade out")), QStringLiteral("1 bar"))->isChecked());
		QVERIFY(item(submenu(menu, QStringLiteral("Fade shape")), QStringLiteral("Equal power"))->isChecked());

		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo"), QJsonObject{}).ok);
		QCOMPARE(clip->clipEdits().fadeInShape, FadeShape::Linear);
		QCOMPARE(clip->clipEdits().fadeOutTicks, DefaultTicksPerBar);

		// A clip one beat long cannot hold a one-bar fade out beside its one-beat fade in.
		clip->changeLength(TimePos(DefaultTicksPerBar / 4));
		menu = editsMenu(parent, clip);
		const ClipEdits before = clip->clipEdits();
		item(submenu(menu, QStringLiteral("Fade out")), QStringLiteral("2 beats"))->trigger();
		QVERIFY(clip->clipEdits() == before);
	}

	//! clip.set_record from the menu: the item arms and disarms the clip, one control.undo takes an
	//! arm back, and a MIDI clip gets no item and a typed refusal from the command itself.
	void aClipIsArmedToRecordFromTheMenu()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		QVERIFY(!clip->isRecord());

		QMenu menu;
		addClipRecordAction(&menu, clip);
		QAction* record = item(&menu, QStringLiteral("Record into this clip"));
		QVERIFY(record != nullptr);
		QVERIFY(record->isCheckable() && !record->isChecked());
		record->trigger();
		QVERIFY(clip->isRecord());
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo"), QJsonObject{}).ok);
		QVERIFY(!clip->isRecord());

		QMenu again;
		clip->setRecord(true);
		addClipRecordAction(&again, clip);
		QAction* armed = item(&again, QStringLiteral("Record into this clip"));
		QVERIFY(armed->isChecked());
		armed->trigger();
		QVERIFY(!clip->isRecord());

		Track* instrument = Track::create(Track::Type::Instrument, Engine::getSong());
		Clip* notes = instrument->createClip(TimePos(0));
		QMenu none;
		addClipRecordAction(&none, notes);
		QVERIFY(none.actions().isEmpty());
		const ControlResult refused = ControlRegistry::instance()->invoke(QStringLiteral("clip.set_record"),
			{{QStringLiteral("clip"), control::clipIdOf(notes)}, {QStringLiteral("record"), true}});
		QVERIFY(!refused.ok);
		QVERIFY(refused.errorMessage.contains(QStringLiteral("piano roll")));
	}

	//! Trim to the playhead and slip by a beat: each runs its command and one control.undo takes it
	//! back; with the playhead outside the clip the trims are not offered.
	void aClipIsTrimmedAndSlippedFromTheMenu()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->setAutoResize(false);
		clip->changeLength(TimePos(4 * DefaultTicksPerBar));
		const auto seek = [](int ticks) {
			QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("transport.seek"),
				{{QStringLiteral("ticks"), ticks}}).ok);
		};

		seek(DefaultTicksPerBar);
		QMenu menu;
		addClipTrimActions(&menu, clip);
		item(&menu, QStringLiteral("Trim start to playhead"))->trigger();
		QCOMPARE(clip->startPosition().getTicks(), DefaultTicksPerBar);
		QCOMPARE(clip->endPosition().getTicks(), 4 * DefaultTicksPerBar);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo"), QJsonObject{}).ok);
		QCOMPARE(clip->startPosition().getTicks(), 0);

		QMenu again;
		addClipTrimActions(&again, clip);
		item(&again, QStringLiteral("Trim end to playhead"))->trigger();
		QCOMPARE(clip->startPosition().getTicks(), 0);
		QCOMPARE(clip->endPosition().getTicks(), DefaultTicksPerBar);

		const int offset = clip->startTimeOffset().getTicks();
		item(&again, QStringLiteral("Slip content +1 beat"))->trigger();
		QCOMPARE(clip->startTimeOffset().getTicks(), offset + DefaultTicksPerBar / 4);
		QCOMPARE(clip->startPosition().getTicks(), 0);
		QCOMPARE(clip->endPosition().getTicks(), DefaultTicksPerBar);

		seek(8 * DefaultTicksPerBar);
		QMenu outside;
		addClipTrimActions(&outside, clip);
		QVERIFY(!item(&outside, QStringLiteral("Trim start to playhead"))->isEnabled());
		QVERIFY(!item(&outside, QStringLiteral("Trim end to playhead"))->isEnabled());
		seek(0);
	}

	/*! BUG 9 (cluster new-p16-323): "Slip content +-1 beat" adds a beat to the clip's own source offset,
	 *  and that offset is the `off` attribute a file states, which SampleClip::loadSettings and
	 *  AutomationClip::loadSettings take unbounded (the command's own schema is the only limit). At the
	 *  edge of the tick range the sum left the int the menu computed it in, so the item is disabled
	 *  instead - the same checked addition clip.trim's planTrim makes on the command side - and only
	 *  the offsets that would leave the range lose it. A MIDI clip holds the same `off` through the
	 *  base Clip without a frame conversion in the way, so it is what an edge offset is driven on. */
	void slipStopsAtTheTickRange()
	{
		const tick_t highest = std::numeric_limits<tick_t>::max();
		const tick_t lowest = std::numeric_limits<tick_t>::min();
		const int beat = DefaultTicksPerBar / 4;
		Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
		QVERIFY(track != nullptr);
		Clip* clip = track->createClip(TimePos(0));
		QVERIFY(clip != nullptr);
		QMenu menu;

		// The top edge: one more beat than the tick type can hold is not offered, and not written.
		clip->setStartTimeOffset(TimePos(highest));
		QAction* up = slipItem(menu, clip, QStringLiteral("Slip content +1 beat"));
		QVERIFY(up != nullptr && !up->isEnabled());
		captureMenu(menu, QStringLiteral("clip-slip-menu-at-the-limit"));
		qInfo("offset %d: 'Slip content +1 beat' is %s", clip->startTimeOffset().getTicks(),
			up->isEnabled() ? "enabled" : "disabled");
		up->trigger();
		QCOMPARE(clip->startTimeOffset().getTicks(), highest);
		qInfo("after triggering it: offset %d", clip->startTimeOffset().getTicks());

		// The last offset a beat still fits onto keeps its item: the guard rejects only what cannot fit.
		clip->setStartTimeOffset(TimePos(highest - beat));
		QVERIFY(slipItem(menu, clip, QStringLiteral("Slip content +1 beat"))->isEnabled());
		captureMenu(menu, QStringLiteral("clip-slip-menu-last-fit"));
		qInfo("offset %d: 'Slip content +1 beat' is enabled", clip->startTimeOffset().getTicks());

		// The bottom edge, the other direction.
		clip->setStartTimeOffset(TimePos(lowest));
		QAction* down = slipItem(menu, clip, QStringLiteral("Slip content -1 beat"));
		QVERIFY(down != nullptr && !down->isEnabled());
		down->trigger();
		QCOMPARE(clip->startTimeOffset().getTicks(), lowest);

		// An ordinary offset keeps both items and still slips.
		clip->setStartTimeOffset(TimePos(0));
		QVERIFY(slipItem(menu, clip, QStringLiteral("Slip content -1 beat"))->isEnabled());
		item(&menu, QStringLiteral("Slip content -1 beat"))->trigger();
		QCOMPARE(clip->startTimeOffset().getTicks(), -beat);
	}

	/*! BUG 10 (cluster new-p9-8): the Trim / Slip items stay offered on a locked clip (or a clip of a
	 *  locked track), although the arranger's delete/cut and the registry's clip.trim / clip.slip
	 *  refusal both hold the lock. The items are disabled while locked, a stale menu built unlocked
	 *  writes nothing once the clip is locked, the commands themselves refuse, and unlocking offers
	 *  and runs them again. */
	void lockedClipTrimAndSlipAreNotOffered()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->setAutoResize(false);
		clip->changeLength(TimePos(4 * DefaultTicksPerBar));
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("transport.seek"),
			{{QStringLiteral("ticks"), DefaultTicksPerBar}}).ok);

		EditLocks::instance().setClipLocked(clip->id(), true);
		QMenu menu;
		addClipTrimActions(&menu, clip);
		captureMenu(menu, QStringLiteral("clip-trim-slip-locked"));
		qInfo("locked clip: trim start %s, slip +1 beat %s",
			item(&menu, QStringLiteral("Trim start to playhead"))->isEnabled() ? "enabled" : "disabled",
			item(&menu, QStringLiteral("Slip content +1 beat"))->isEnabled() ? "enabled" : "disabled");
		QVERIFY(!item(&menu, QStringLiteral("Trim start to playhead"))->isEnabled());
		QVERIFY(!item(&menu, QStringLiteral("Trim end to playhead"))->isEnabled());
		QVERIFY(!item(&menu, QStringLiteral("Slip content -1 beat"))->isEnabled());
		QVERIFY(!item(&menu, QStringLiteral("Slip content +1 beat"))->isEnabled());
		item(&menu, QStringLiteral("Trim start to playhead"))->trigger();
		item(&menu, QStringLiteral("Slip content +1 beat"))->trigger();
		QCOMPARE(clip->startPosition().getTicks(), 0);
		QCOMPARE(clip->startTimeOffset().getTicks(), 0);
		QVERIFY(!ControlRegistry::instance()->invoke(QStringLiteral("clip.trim"),
			{{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("start"), DefaultTicksPerBar}}).ok);
		QVERIFY(!ControlRegistry::instance()->invoke(QStringLiteral("clip.slip"),
			{{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("offset"), DefaultTicksPerBar / 4}}).ok);
		QCOMPARE(clip->startPosition().getTicks(), 0);
		QCOMPARE(clip->startTimeOffset().getTicks(), 0);

		EditLocks::instance().setClipLocked(clip->id(), false);
		QMenu stale;
		addClipTrimActions(&stale, clip);
		EditLocks::instance().setClipLocked(clip->id(), true);
		item(&stale, QStringLiteral("Trim start to playhead"))->trigger();
		item(&stale, QStringLiteral("Slip content +1 beat"))->trigger();
		QCOMPARE(clip->startPosition().getTicks(), 0);
		QCOMPARE(clip->startTimeOffset().getTicks(), 0);
		EditLocks::instance().setClipLocked(clip->id(), false);

		EditLocks::instance().setTrackLocked(track->id(), true);
		QMenu trackLocked;
		addClipTrimActions(&trackLocked, clip);
		QVERIFY(!item(&trackLocked, QStringLiteral("Trim end to playhead"))->isEnabled());
		QVERIFY(!item(&trackLocked, QStringLiteral("Slip content -1 beat"))->isEnabled());
		EditLocks::instance().setTrackLocked(track->id(), false);

		QMenu again;
		addClipTrimActions(&again, clip);
		QVERIFY(item(&again, QStringLiteral("Slip content +1 beat"))->isEnabled());
		item(&again, QStringLiteral("Slip content +1 beat"))->trigger();
		QCOMPARE(clip->startTimeOffset().getTicks(), DefaultTicksPerBar / 4);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("transport.seek"),
			{{QStringLiteral("ticks"), 0}}).ok);
	}

	void noClipNoMenu()
	{
		QMenu menu;
		addClipEditsMenu(&menu, nullptr);
		QVERIFY(menu.actions().isEmpty());
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(ClipEditsMenuTest)
#include "ClipEditsMenuTest.moc"
