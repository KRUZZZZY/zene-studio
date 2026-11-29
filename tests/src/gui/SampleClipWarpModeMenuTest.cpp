/*
 * SampleClipWarpModeMenuTest.cpp - a sample clip's Warp mode menu drives warp.stretch (Q050-036)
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

/*! The context menu's "Warp mode" submenu offers the five spec modes and the
 *  WSOLA engine, checks the clip's current one, and drives the SAME
 *  registered command the agent surface takes (warp.stretch). The mode is the
 *  clip's own setting, so a freshly imported clip takes any of them before its
 *  warp exists: the clip renders linearly until a marker or a source tempo
 *  gives it a rate change, and the stored mode then renders that change. One
 *  gesture is one control.undo step. A MIDI clip gets no menu. */

#include <QtTest>

#include <QAction>
#include <QJsonObject>
#include <QMenu>
#include <QTemporaryDir>

#include "ClipEditsMenu.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "MidiClip.h"
#include "RubberBandStretch.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "WarpMarkers.h"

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

//! A fresh menu for @a clip, as the context menu builds one each time it opens.
QMenu* warpMenu(QMenu& parent, Clip* clip)
{
	parent.clear();
	addClipWarpModeMenu(&parent, clip);
	QAction* entry = item(&parent, QStringLiteral("Warp mode"));
	return entry != nullptr ? entry->menu() : nullptr;
}

//! One field of the clip's warp state as the registered read-back reports it -
//! the same values SamplePlayHandle reads when it decides how to render.
QJsonValue warpField(const Clip* clip, const QString& key)
{
	const auto reply = ControlRegistry::instance()->invoke(QStringLiteral("warp.list"),
		{{QStringLiteral("clip"), control::clipIdOf(clip)}});
	return reply.ok ? reply.result.value(key) : QJsonValue();
}

} // namespace


class SampleClipWarpModeMenuTest : public QObject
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

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theSpecifiedModesAreOfferedAndDriveWarpStretch()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		// The refusal rules need a rate change: two markers, a 2x warp.
		const std::array<WarpMarker, 2> markers{ WarpMarker{0, 0}, WarpMarker{88200, 96} };
		QVERIFY(clip->setWarpMarkers(std::span<const WarpMarker>(markers.data(), markers.size())));

		QMenu parent;
		QMenu* menu = warpMenu(parent, clip);
		QVERIFY(menu != nullptr);
		for (const QString& text : {QStringLiteral("Beats"), QStringLiteral("Tones"),
			QStringLiteral("Texture"), QStringLiteral("Re-Pitch"), QStringLiteral("Complex"),
			QStringLiteral("Pitch-preserving (WSOLA)")})
		{
			QAction* action = item(menu, text);
			QVERIFY2(action != nullptr, qPrintable(QStringLiteral("no '%1' item").arg(text)));
			QVERIFY2(action->isCheckable(), qPrintable(text));
			QCOMPARE(action->data().toString(), QStringLiteral("warp.stretch"));
		}
		// The default mode is Re-Pitch, and its item is the checked one.
		QCOMPARE(clip->warpStretchMode(), WarpStretchMode::Resample);
		QVERIFY(item(menu, QStringLiteral("Re-Pitch"))->isChecked());
		QVERIFY(!item(menu, QStringLiteral("Beats"))->isChecked());

		// Each specified mode is one menu gesture away, and the gesture lands
		// on the model through the registered command.
		const std::vector<std::pair<QString, WarpStretchMode>> gestures{
			{QStringLiteral("Beats"), WarpStretchMode::Beats},
			{QStringLiteral("Tones"), WarpStretchMode::Tones},
			{QStringLiteral("Texture"), WarpStretchMode::Texture},
			{QStringLiteral("Complex"), WarpStretchMode::Complex},
			{QStringLiteral("Pitch-preserving (WSOLA)"), WarpStretchMode::PreservePitch},
			{QStringLiteral("Re-Pitch"), WarpStretchMode::Resample}};
		// A build without Rubber Band (the hosted linux-arm64 job) refuses the two
		// Rubber Band-backed modes with the command's typed refusal: the gesture
		// then leaves the mode alone and the previous item stays checked.
		const bool haveRubberBand = RubberBandPool::available();
		WarpStretchMode current = clip->warpStretchMode();
		WarpStretchMode lastAccepted = current;
		WarpStretchMode beforeLastAccepted = current;
		for (const auto& [text, mode] : gestures)
		{
			QMenu again;
			menu = warpMenu(again, clip);
			item(menu, text)->trigger();
			if (warpModeUsesRubberBand(mode) && !haveRubberBand)
			{
				QCOMPARE(clip->warpStretchMode(), current);
				// (A checkable action flips itself on trigger, so the model's
				// answer is read from a freshly built menu.)
				QMenu reopened;
				QMenu* fresh = warpMenu(reopened, clip);
				QVERIFY2(!item(fresh, text)->isChecked(),
					qPrintable(QStringLiteral("'%1' is checked without Rubber Band").arg(text)));
				continue;
			}
			QCOMPARE(clip->warpStretchMode(), mode);
			// The clip's current mode is always the checked item.
			QVERIFY(item(menu, text)->isChecked());
			beforeLastAccepted = current;
			current = mode;
			lastAccepted = mode;
		}
		QCOMPARE(lastAccepted, WarpStretchMode::Resample);

		// One control.undo takes the last switch (to Re-Pitch) back.
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo"), QJsonObject{}).ok);
		QCOMPARE(clip->warpStretchMode(), beforeLastAccepted);
	}

	//! A freshly imported clip - no markers, no source tempo - takes every mode
	//! from the menu: the mode is the clip's own setting, it is stored with the
	//! gesture as ONE undo step, and it renders from the pass the clip has a
	//! rate change (warp.list reports the stretch and `renders_linearly`, which
	//! is what SamplePlayHandle reads to route the clip through the stretcher).
	void aLinearClipTakesEveryModeWithOneUndoStepPerGesture()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		QVERIFY2(clip->rendersLinearly(), "the fixture clip is not a linear clip");
		const bool haveRubberBand = RubberBandPool::available();

		const std::pair<QString, WarpStretchMode> gestures[] = {
			{QStringLiteral("Beats"), WarpStretchMode::Beats},
			{QStringLiteral("Tones"), WarpStretchMode::Tones},
			{QStringLiteral("Texture"), WarpStretchMode::Texture},
			{QStringLiteral("Complex"), WarpStretchMode::Complex},
			{QStringLiteral("Pitch-preserving (WSOLA)"), WarpStretchMode::PreservePitch},
			{QStringLiteral("Repeat transients"), WarpStretchMode::Repeat},
			{QStringLiteral("Gate transients"), WarpStretchMode::Gate},
			{QStringLiteral("Re-Pitch"), WarpStretchMode::Resample}};
		for (const auto& [text, mode] : gestures)
		{
			// The Rubber Band library stays optional: a build without it refuses
			// those two modes and the gesture leaves the clip and the check alone.
			const bool refused = warpModeUsesRubberBand(mode) && !haveRubberBand;
			QMenu parent;
			QMenu* menu = warpMenu(parent, clip);
			QVERIFY(menu != nullptr);
			item(menu, text)->trigger();
			if (refused)
			{
				QCOMPARE(clip->warpStretchMode(), WarpStretchMode::Resample);
				continue;
			}
			QCOMPARE(clip->warpStretchMode(), mode);
			// The clip stays linear, so nothing in the render changed yet - and
			// the stored mode is exactly the one the handle will route by.
			QCOMPARE(warpField(clip, QStringLiteral("stretch")), warpStretchModeName(mode));
			QVERIFY(warpField(clip, QStringLiteral("renders_linearly")).toBool());
			QMenu reopened;
			QMenu* fresh = warpMenu(reopened, clip);
			QVERIFY2(item(fresh, text)->isChecked(),
				qPrintable(QStringLiteral("'%1' is not the checked mode").arg(text)));
			// One gesture, one undo step.
			QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo"), QJsonObject{}).ok);
			QCOMPARE(clip->warpStretchMode(), WarpStretchMode::Resample);
		}
	}

	//! The mode a linear clip stored renders as soon as the clip has a rate
	//! change: the same clip, the same stored mode, `renders_linearly` false and
	//! the algorithm that will render it.
	void aStoredModeBecomesLiveOnceTheClipHasARateChange()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		QVERIFY(clip->rendersLinearly());
		QMenu parent;
		QMenu* menu = warpMenu(parent, clip);
		QVERIFY(menu != nullptr);
		item(menu, QStringLiteral("Tones"))->trigger();
		QCOMPARE(clip->warpStretchMode(), WarpStretchMode::Tones);
		QCOMPARE(warpField(clip, QStringLiteral("stretch_algorithm")).toString(),
			QStringLiteral("wsola"));
		QVERIFY(warpField(clip, QStringLiteral("renders_linearly")).toBool());

		const std::array<WarpMarker, 2> markers{ WarpMarker{0, 0}, WarpMarker{88200, 96} };
		QVERIFY(clip->setWarpMarkers(std::span<const WarpMarker>(markers.data(), markers.size())));
		QVERIFY2(!clip->rendersLinearly(), "the markers did not warp the clip");
		QCOMPARE(clip->warpStretchMode(), WarpStretchMode::Tones);
		QCOMPARE(warpField(clip, QStringLiteral("stretch")).toString(), QStringLiteral("tones"));
		QCOMPARE(warpField(clip, QStringLiteral("stretch_algorithm")).toString(),
			QStringLiteral("wsola"));
		QVERIFY(!warpField(clip, QStringLiteral("renders_linearly")).toBool());
	}

	//! Q050-162: the two transient modes and their rate, each one menu gesture
	//! away and each going through warp.stretch - the rate items keep the
	//! clip's mode, the checked rate is the clip's, and undo takes back one
	//! gesture at a time.
	void theTransientModesAndTheirRateDriveWarpStretch()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		const std::array<WarpMarker, 2> markers{ WarpMarker{0, 0}, WarpMarker{88200, 384} };
		QVERIFY(clip->setWarpMarkers(std::span<const WarpMarker>(markers.data(), markers.size())));

		QMenu parent;
		QMenu* menu = warpMenu(parent, clip);
		QVERIFY(menu != nullptr);
		QAction* rateEntry = item(menu, QStringLiteral("Repeat rate"));
		QVERIFY(rateEntry != nullptr && rateEntry->menu() != nullptr);
		// The default rate, a synced 1/16, is the checked one.
		QVERIFY(item(rateEntry->menu(), QStringLiteral("Synced 1/16"))->isChecked());
		for (const QString& text : {QStringLiteral("Synced 1/4"), QStringLiteral("Synced 1/8"),
			QStringLiteral("Synced 1/32"), QStringLiteral("Free 50 ms"), QStringLiteral("Free 100 ms"),
			QStringLiteral("Free 250 ms"), QStringLiteral("Free 500 ms")})
		{
			QAction* action = item(rateEntry->menu(), text);
			QVERIFY2(action != nullptr, qPrintable(text));
			QCOMPARE(action->data().toString(), QStringLiteral("warp.stretch"));
		}

		item(menu, QStringLiteral("Repeat transients"))->trigger();
		QCOMPARE(clip->warpStretchMode(), WarpStretchMode::Repeat);
		QMenu again;
		menu = warpMenu(again, clip);
		item(item(menu, QStringLiteral("Repeat rate"))->menu(), QStringLiteral("Synced 1/8"))->trigger();
		QCOMPARE(clip->warpStretchMode(), WarpStretchMode::Repeat);
		QCOMPARE(clip->transientRepeatRate(), TransientRepeatRate::syncedTo(8));
		QMenu third;
		menu = warpMenu(third, clip);
		QVERIFY(item(item(menu, QStringLiteral("Repeat rate"))->menu(), QStringLiteral("Synced 1/8"))->isChecked());
		item(item(menu, QStringLiteral("Repeat rate"))->menu(), QStringLiteral("Free 250 ms"))->trigger();
		QCOMPARE(clip->transientRepeatRate(), TransientRepeatRate::freeInterval(250.0));
		QMenu fourth;
		menu = warpMenu(fourth, clip);
		item(menu, QStringLiteral("Gate transients"))->trigger();
		QCOMPARE(clip->warpStretchMode(), WarpStretchMode::Gate);
		QCOMPARE(clip->transientRepeatRate(), TransientRepeatRate::freeInterval(250.0));

		// One undo per gesture: Gate, then the free rate, then the 1/8.
		const auto undo = [] { return ControlRegistry::instance()->invoke(QStringLiteral("control.undo"), QJsonObject{}).ok; };
		QVERIFY(undo());
		QCOMPARE(clip->warpStretchMode(), WarpStretchMode::Repeat);
		QVERIFY(undo());
		QCOMPARE(clip->transientRepeatRate(), TransientRepeatRate::syncedTo(8));
		QVERIFY(undo());
		QCOMPARE(clip->transientRepeatRate(), TransientRepeatRate{});
		QCOMPARE(clip->warpStretchMode(), WarpStretchMode::Repeat);
	}

	void aMidiClipGetsNoWarpModeMenu()
	{
		Track* instrument = Track::create(Track::Type::Instrument, Engine::getSong());
		Clip* notes = instrument->createClip(TimePos(0));
		QMenu menu;
		addClipWarpModeMenu(&menu, notes);
		QVERIFY(menu.actions().isEmpty());
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(SampleClipWarpModeMenuTest)
#include "SampleClipWarpModeMenuTest.moc"
