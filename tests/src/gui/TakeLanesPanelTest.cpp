/*
 * TakeLanesPanelTest.cpp - M3 item 6: the take lanes panel, driven like a person drives it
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

/*! Two takes on a sample track, then only the panel's own buttons: add two lanes, comp one
 *  half from each lane, audition a lane, and consolidate - each checked against the
 *  socket-visible state (comp.get_state, the track's clips), which is the panel's contract.
 *  Theme 7: the comp bounds hold ticks but read (and are typed) in bars and beats.
 */

#include <QtTest>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QImage>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QGuiApplication>
#include <QMdiArea>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStringList>
#include <QTableView>
#include <QToolButton>

#include <cmath>
#include <memory>
#include <vector>

#include "AudioEngine.h"
#include "CompSwipeStrip.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "ItemList.h"
#include "MusicalTime.h"
#include "RecordOptions.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "SubWindow.h"
#include "TakeLanesPanel.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

SampleClip* addTake(Track* track, float level)
{
	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
	const int rate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
	std::vector<SampleFrame> data(static_cast<std::size_t>(rate / 2), SampleFrame(level, level));
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(data.data(), data.size(), rate));
	return clip;
}

//! 0.5.0 L03 (Q050-123): a take with visible peaks at a known place and length.
SampleClip* addWaveTake(Track* track, tick_t start, tick_t length)
{
	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(start)));
	const int rate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
	std::vector<SampleFrame> data(static_cast<std::size_t>(std::max(1, rate / 4)));
	for (std::size_t i = 0; i < data.size(); ++i)
	{
		// A steady tone draws one horizontal line: the waveform is then a few pixels in a column
		// that would otherwise be the take's fill, which is what the ink check reads.
		data[i] = SampleFrame(0.6f, -0.6f);
	}
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(data.data(), data.size(), rate));
	clip->changeLength(TimePos(length));
	clip->movePosition(TimePos(start));
	return clip;
}

//! True when the middle column of @a rect holds a pixel other than its most common one.
bool hasWaveformInk(const QImage& image, const QRect& rect)
{
	const QRect visible = rect.intersected(image.rect()).adjusted(0, 3, 0, -3);
	if (visible.isEmpty()) { return false; }
	const int x = visible.center().x();
	QHash<QRgb, int> counts;
	int total = 0;
	for (int y = visible.top(); y <= visible.bottom(); ++y)
	{
		++counts[image.pixel(x, y)];
		++total;
	}
	int mostCommon = 0;
	for (auto it = counts.cbegin(); it != counts.cend(); ++it) { mostCommon = std::max(mostCommon, it.value()); }
	return total - mostCommon > 0;
}

//! Qt 5.15's touch sequence commit() returns void; Qt 6 returns whether delivery accepted it.
bool commitTouchSequence(QTest::QTouchEventSequence& sequence)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
	return sequence.commit();
#else
	sequence.commit();
	return true;
#endif
}

//! What a musician never reads in the panel: a raw object id ("clip-12", "trk-3"), a command key
//! ("clip.split"), snake_case, or a UUID (the T04 shapes of the GUI sweep).
QStringList internalIdentifiersIn(const QString& text)
{
	const std::vector<QRegularExpression> patterns{
		QRegularExpression(QStringLiteral("\\b(?:clip|trk|fx|ch)-\\d+\\b")),
		QRegularExpression(QStringLiteral("\\b[a-z][a-z0-9_]*\\.[a-z][a-z0-9_.]*\\b")),
		QRegularExpression(QStringLiteral("\\b[a-z][a-z0-9]*_[a-z][a-z0-9]*\\b")),
		QRegularExpression(QStringLiteral("\\b[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}\\b")),
	};
	QStringList found;
	for (const QRegularExpression& pattern : patterns)
	{
		for (auto it = pattern.globalMatch(text); it.hasNext();) { found << it.next().captured(); }
	}
	return found;
}

//! Evidence, not an assertion: with ZENE_GUI_SHOT_DIR set, keep a picture of the panel exactly as
//! the driven click left it. Unset (every ordinary run) it does nothing.
void keepPanelShot(TakeLanesPanel& panel, const QString& name)
{
	const QString dir = qEnvironmentVariable("ZENE_GUI_SHOT_DIR");
	if (dir.isEmpty()) { return; }
	panel.resize(640, 460);
	panel.show();
	QCoreApplication::processEvents();
	panel.grab().save(QDir(dir).filePath(name + QStringLiteral(".png")));
}



//! Three loop passes as the recording path delivers them: a loop wrap ends each of the first two
//! (the clip stays armed), and the third ends the recording.
void recordLoopPasses(SampleClip* clip)
{
	const int rate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
	clip->setRecord(true);
	for (int pass = 0; pass < 3; ++pass)
	{
		const float level = 0.2f * static_cast<float>(pass + 1);
		std::vector<SampleFrame> frames(64, SampleFrame(level, level));
		clip->acceptRecordedTake(std::make_shared<SampleBuffer>(frames.data(), frames.size(), rate), 0,
			pass < 2, clip->armGeneration());
	}
}

//! The composite's segments as comp.get_state reports them: what the panel's Consolidate
//! button is gated on.
QJsonArray compSegmentsOf(const QString& trackId)
{
	return run(QStringLiteral("comp.get_state"), {{QStringLiteral("track"), trackId}})
		.result.value(QStringLiteral("composite")).toObject().value(QStringLiteral("segments")).toArray();
}

//! The single-window shell floats every sub-window, and a floated window closes by its own rule
//! (SubWindow::eventFilter reads the flag at close time), so the flag stays set for the whole test.
struct FloatOutsideWorkspace
{
	FloatOutsideWorkspace() : before(SubWindow::floatsOutsideWorkspace()) { SubWindow::setFloatOutsideWorkspace(true); }
	~FloatOutsideWorkspace() { SubWindow::setFloatOutsideWorkspace(before); }
	bool before;
};

} // namespace

class TakeLanesPanelTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void thePanelCompsAuditionsAndConsolidatesThroughTheRegistry()
	{
		const QString id = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}})
			.result.value(QStringLiteral("track")).toString();
		ControlResult error;
		Track* track = control::resolveTrack(id, &error);
		QVERIFY(track != nullptr);
		SampleClip* first = addTake(track, 0.5f);
		SampleClip* second = addTake(track, 0.25f);
		const int length = first->length().getTicks();

		TakeLanesPanel panel(id);
		QTest::mouseClick(panel.addLaneButton(), Qt::LeftButton);
		QTest::mouseClick(panel.addLaneButton(), Qt::LeftButton);
		panel.refresh();
		QVERIFY(panel.auditionButton(0) != nullptr && panel.auditionButton(1) != nullptr);
		QCOMPARE(panel.laneBox()->count(), 2);
		QVERIFY(run(QStringLiteral("comp.assign"), {{QStringLiteral("clip"), control::clipIdOf(first)},
			{QStringLiteral("lane"), 0}}).ok);
		QVERIFY(run(QStringLiteral("comp.assign"), {{QStringLiteral("clip"), control::clipIdOf(second)},
			{QStringLiteral("lane"), 1}}).ok);
		const int groupId = first->id();
		first->setTakeGroupId(groupId);
		second->setTakeGroupId(groupId);
		QVERIFY(track->takeLanes().recordTake(groupId, 0, track->getClips()));
		QVERIFY(track->takeLanes().recordTake(groupId, 1, track->getClips()));
		panel.refresh();
		QCOMPARE(panel.takeGroupBox()->count(), 1);
		QCOMPARE(panel.takeChoiceBox()->count(), 2);
		QCOMPARE(panel.takeChoiceBox()->currentData(Qt::UserRole + 1).toInt(), 1);
		panel.takeChoiceBox()->setCurrentIndex(0);
		QTest::mouseClick(panel.useTakeButton(), Qt::LeftButton);
		QCOMPARE(track->takeLanes().activeTakeLane(groupId), 0);
		QVERIFY(track->takeLanes().userChoseTake(groupId));
		QTest::mouseClick(panel.playAllTakesBox(), Qt::LeftButton);
		QVERIFY(track->takeLanes().playAllTakes());
		QVERIFY(panel.playAllTakesBox()->property("controlCommand").toString()
			== QStringLiteral("comp.play_all_takes"));

		// Comp the first half from lane 0 and the second from lane 1 - through the panel.
		for (const auto& [from, to, lane] : {std::tuple{0, length / 2, 0}, std::tuple{length / 2, length, 1}})
		{
			panel.beginBox()->setValue(from);
			panel.endBox()->setValue(to);
			QCOMPARE(panel.beginBox()->text(), musicaltime::positionText(from));  // "1.1.1" for tick 0
			panel.laneBox()->setCurrentIndex(lane);
			QTest::mouseClick(panel.compButton(), Qt::LeftButton);
		}
		const QJsonArray segments = run(QStringLiteral("comp.get_state"), {{QStringLiteral("track"), id}})
			.result.value(QStringLiteral("composite")).toObject().value(QStringLiteral("segments")).toArray();
		QCOMPARE(segments.size(), 2);
		QVERIFY2(panel.compositeText().contains(QStringLiteral("lane 1")), qPrintable(panel.compositeText()));
		QVERIFY2(panel.compositeText().contains(QStringLiteral("1.1.1 to ")), qPrintable(panel.compositeText()));

		QTest::mouseClick(panel.auditionButton(1), Qt::LeftButton);
		QCOMPARE(track->takeLanes().auditionLane(), 1);
		QVERIFY(panel.auditionButton(1)->isChecked());
		QTest::mouseClick(panel.auditionButton(1), Qt::LeftButton);  // again: back to the comp
		QCOMPARE(track->takeLanes().auditionLane(), -1);

		QTest::mouseClick(panel.consolidateButton(), Qt::LeftButton);
		QVERIFY2(panel.statusText().contains(QStringLiteral("done")), qPrintable(panel.statusText()));
		QCOMPARE(static_cast<int>(track->getClips().size()), 1);
		for (QToolButton* button : panel.findChildren<QToolButton*>())
		{
			QVERIFY2(!button->property("controlCommand").toString().isEmpty(),
				qPrintable(QStringLiteral("an undeclared button: ") + button->text()));
		}
	}

	//! gui-1129 (GUI sweep T04): the status line speaks to the musician. A refused consolidation
	//! names the clip by its place in the bar and says what to do - not the engine's clip id
	//! ("clip-12") and not the command behind the button ("clip.split"); the line a consolidation
	//! that worked leaves names the action, not the command key ("clip.consolidate: done").
	void theConsolidateStatusShowsNoClipIdOrCommandKey()
	{
		const QString id = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}})
			.result.value(QStringLiteral("track")).toString();
		ControlResult error;
		Track* track = control::resolveTrack(id, &error);
		QVERIFY(track != nullptr);
		SampleClip* take = addTake(track, 0.5f);
		const int length = take->length().getTicks();
		QVERIFY(length > 1);
		TakeLanesPanel panel(id);
		QTest::mouseClick(panel.addLaneButton(), Qt::LeftButton);
		QVERIFY(run(QStringLiteral("comp.assign"), {{QStringLiteral("clip"), control::clipIdOf(take)},
			{QStringLiteral("lane"), 0}}).ok);
		// The comp covers the first half only, so the take crosses its edge and the button refuses.
		QVERIFY(run(QStringLiteral("comp.select"), {{QStringLiteral("track"), id}, {QStringLiteral("begin"), 0},
			{QStringLiteral("end"), length / 2}, {QStringLiteral("lane"), 0}}).ok);
		panel.refresh();
		QTest::mouseClick(panel.consolidateButton(), Qt::LeftButton);
		const QString refused = panel.statusText();
		const QStringList leaked = internalIdentifiersIn(refused);
		QVERIFY2(leaked.isEmpty(), qPrintable(QStringLiteral("the refusal shows %1: \"%2\"")
			.arg(leaked.join(QStringLiteral(", ")), refused)));
		QVERIFY2(!refused.contains(control::clipIdOf(take)), qPrintable(refused));
		QVERIFY2(refused.contains(QStringLiteral("split")),  // and it still says the way forward
			qPrintable(QStringLiteral("the refusal gives no way forward: \"") + refused + QStringLiteral("\"")));
		keepPanelShot(panel, QStringLiteral("take-lanes-consolidate-refused"));

		// The whole take comped: the same button does the work and says so in words.
		QVERIFY(run(QStringLiteral("comp.select"), {{QStringLiteral("track"), id}, {QStringLiteral("begin"), 0},
			{QStringLiteral("end"), length}, {QStringLiteral("lane"), 0}}).ok);
		panel.refresh();
		QTest::mouseClick(panel.consolidateButton(), Qt::LeftButton);
		const QString done = panel.statusText();
		const QStringList doneLeak = internalIdentifiersIn(done);
		QVERIFY2(doneLeak.isEmpty(), qPrintable(QStringLiteral("the done line shows %1: \"%2\"")
			.arg(doneLeak.join(QStringLiteral(", ")), done)));
		QVERIFY2(done.contains(QStringLiteral("done")), qPrintable(done));
		keepPanelShot(panel, QStringLiteral("take-lanes-consolidate-done"));
		QCOMPARE(static_cast<int>(track->getClips().size()), 1);
	}

	//! new-p17-184-port: "Consolidate the comp" is offered only when there is a comp to consolidate.
	//! With lanes but no comp it used to be enabled, and a click ran clip.consolidate with no
	//! start or end - which consolidates EVERY unmuted clip of the track (clip.consolidate's
	//! "neither means every unmuted clip"), not the comp the button names, right under the line
	//! that says "No comp yet".
	void consolidateIsOfferedOnlyWhenTheCompHasSegments()
	{
		const QString id = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}})
			.result.value(QStringLiteral("track")).toString();
		ControlResult error;
		Track* track = control::resolveTrack(id, &error);
		QVERIFY(track != nullptr);
		SampleClip* first = addTake(track, 0.5f);
		addTake(track, 0.25f);
		const int length = first->length().getTicks();
		QVERIFY(length > 1);

		TakeLanesPanel panel(id);
		QVERIFY2(!panel.consolidateButton()->isEnabled(), "no lanes and no comp, yet Consolidate is offered");
		QTest::mouseClick(panel.addLaneButton(), Qt::LeftButton);
		panel.refresh();
		QCOMPARE(compSegmentsOf(id).size(), 0);
		QVERIFY2(!panel.consolidateButton()->isEnabled(), "a lane but no comp, yet Consolidate is offered");
		keepPanelShot(panel, QStringLiteral("take-lanes-consolidate-off"));

		// Off means off: the click sends nothing, so the track keeps both takes and the status
		// line still says what the last thing that ran said.
		const QString before = panel.statusText();
		QTest::mouseClick(panel.consolidateButton(), Qt::LeftButton);
		QCOMPARE(panel.statusText(), before);
		QVERIFY2(!before.contains(QStringLiteral("Consolidate")), qPrintable(before));
		QCOMPARE(static_cast<int>(track->getClips().size()), 2);

		// The comp is what turns the button on ...
		panel.beginBox()->setValue(0);
		panel.endBox()->setValue(length / 2);
		panel.laneBox()->setCurrentIndex(0);
		QTest::mouseClick(panel.compButton(), Qt::LeftButton);
		QCOMPARE(compSegmentsOf(id).size(), 1);
		QVERIFY2(panel.consolidateButton()->isEnabled(), "the comp is there, yet Consolidate is off");
		keepPanelShot(panel, QStringLiteral("take-lanes-consolidate-on"));

		// ... and undoing the comp turns it off again.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		panel.refresh();
		QCOMPARE(compSegmentsOf(id).size(), 0);
		QVERIFY2(!panel.consolidateButton()->isEnabled(), "the comp was undone, yet Consolidate is offered");
	}

	void deletingSeveralCompRowsKeepsTheirOriginalRanges()
	{
		const QString id = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}})
			.result.value(QStringLiteral("track")).toString();
		ControlResult error;
		Track* track = control::resolveTrack(id, &error);
		QVERIFY(track != nullptr);
		SampleClip* first = addTake(track, 0.5f);
		SampleClip* second = addTake(track, 0.25f);
		SampleClip* third = addTake(track, 0.75f);
		const int length = first->length().getTicks();

		TakeLanesPanel takePanel(id);
		for (int i = 0; i < 3; ++i) { QTest::mouseClick(takePanel.addLaneButton(), Qt::LeftButton); }
		for (const auto& [clip, lane] : {std::pair{first, 0}, std::pair{second, 1}, std::pair{third, 2}})
		{
			QVERIFY(run(QStringLiteral("comp.assign"), {{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("lane"), lane}}).ok);
		}
		const int oneThird = length / 3;
		const int twoThirds = 2 * length / 3;
		for (const auto& [begin, end, lane] : {std::tuple{0, oneThird, 0}, std::tuple{oneThird, twoThirds, 1},
			 std::tuple{twoThirds, length, 2}})
		{
			QVERIFY(run(QStringLiteral("comp.select"), {{QStringLiteral("track"), id}, {QStringLiteral("begin"), begin},
				{QStringLiteral("end"), end}, {QStringLiteral("lane"), lane}}).ok);
		}
		takePanel.refresh();
		CompSwipeStrip* strip = takePanel.findChild<CompSwipeStrip*>();
		QVERIFY(strip != nullptr);
		ItemListPanel list(itemlists::compSegments(strip, nullptr), &takePanel, QStringLiteral("comp-segments"));
		list.show();
		QCOMPARE(list.table()->model()->rowCount(), 3);
		list.table()->setSelectionMode(QAbstractItemView::ExtendedSelection);
		list.table()->selectRow(0);
		list.table()->selectionModel()->select(list.table()->model()->index(2, 0),
			QItemSelectionModel::Select | QItemSelectionModel::Rows);
		QCOMPARE(list.table()->selectionModel()->selectedRows().size(), 2);

		QTest::keyClick(list.table(), Qt::Key_Delete);

		const ControlResult state = run(QStringLiteral("comp.get_state"), {{QStringLiteral("track"), id}});
		QVERIFY(state.ok);
		const QJsonArray segments = state.result.value(QStringLiteral("composite")).toObject().value(QStringLiteral("segments")).toArray();
		QCOMPARE(segments.size(), 1);
		const QJsonObject segment = segments.first().toObject();
		QCOMPARE(segment.value(QStringLiteral("begin")).toInt(), 0);
		QCOMPARE(segment.value(QStringLiteral("end")).toInt(), length);
		QCOMPARE(segment.value(QStringLiteral("lane")).toInt(), 1);
	}

	//! 0.5.0 L03 (Q050-123): the strip draws every take's waveform at its own place on the strip's
	//! span, the active comp segment is highlighted over it, and the panel's existing controls stay.
	void theStripShowsTakeWaveformsAndTheCompHighlight()
	{
		const QString id = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}})
			.result.value(QStringLiteral("track")).toString();
		ControlResult error;
		Track* track = control::resolveTrack(id, &error);
		QVERIFY(track != nullptr);
		SampleClip* first = addWaveTake(track, 0, TimePos::ticksPerBar());
		SampleClip* second = addWaveTake(track, TimePos::ticksPerBar(), TimePos::ticksPerBar());
		TakeLanesPanel panel(id);
		QTest::mouseClick(panel.addLaneButton(), Qt::LeftButton);
		QTest::mouseClick(panel.addLaneButton(), Qt::LeftButton);
		QVERIFY(run(QStringLiteral("comp.assign"), {{QStringLiteral("clip"), control::clipIdOf(first)},
			{QStringLiteral("lane"), 0}}).ok);
		QVERIFY(run(QStringLiteral("comp.assign"), {{QStringLiteral("clip"), control::clipIdOf(second)},
			{QStringLiteral("lane"), 1}}).ok);
		QVERIFY(run(QStringLiteral("comp.select"), {{QStringLiteral("track"), id}, {QStringLiteral("begin"), 0},
			{QStringLiteral("end"), TimePos::ticksPerBar() / 2}, {QStringLiteral("lane"), 0}}).ok);
		panel.resize(640, 420);
		panel.show();
		QCoreApplication::processEvents();
		panel.refresh();

		CompSwipeStrip* strip = panel.strip();
		QVERIFY(strip != nullptr);
		QCOMPARE(strip->takeBands().size(), std::size_t{2});
		for (const CompSwipeStrip::TakeBand& band : strip->takeBands())
		{
			QCOMPARE(band.rect.left(), strip->tickToX(band.begin));
			QCOMPARE(band.rect.right() + 1, strip->tickToX(band.end));
		}

		const QImage drawn = strip->grab().toImage();
		QVERIFY2(hasWaveformInk(drawn, strip->takeBands()[0].rect), "lane 0's take has no waveform");
		QVERIFY2(hasWaveformInk(drawn, strip->takeBands()[1].rect), "lane 1's take has no waveform");

		// The active segment tints its half of lane 0; the rest of the row is not tinted.
		const QRect row = strip->takeBands()[0].rect;
		const int highlighted = drawn.pixel(strip->tickToX(TimePos::ticksPerBar() / 4), row.top() + 2);
		const int plain = drawn.pixel(strip->tickToX(3 * TimePos::ticksPerBar() / 2), row.top() + 2);
		QVERIFY2(highlighted != plain, "the active comp segment is not highlighted on lane 0");

		// The existing panel is still the way a take is auditioned and comped.
		QVERIFY(panel.compButton() != nullptr);
		QVERIFY(panel.auditionButton(0) != nullptr);
		QVERIFY(panel.auditionButton(1) != nullptr);
		QVERIFY(panel.laneBox()->count() >= 2);
	}

	//! 0.5.0 L03 (Q050-274): a one-finger horizontal swipe comps the lane it starts on, in either
	//! direction, through comp.select - and a mouse drag over the same pixels selects the same
	//! range, so touch is a second way to make the existing gesture, not a second model.
	void aTouchSwipeCompsTheSameRangeAsAMouse()
	{
		const QString id = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}})
			.result.value(QStringLiteral("track")).toString();
		ControlResult error;
		Track* track = control::resolveTrack(id, &error);
		QVERIFY(track != nullptr);
		SampleClip* first = addWaveTake(track, 0, TimePos::ticksPerBar());
		SampleClip* second = addWaveTake(track, 0, TimePos::ticksPerBar());
		TakeLanesPanel panel(id);
		QTest::mouseClick(panel.addLaneButton(), Qt::LeftButton);
		QTest::mouseClick(panel.addLaneButton(), Qt::LeftButton);
		QVERIFY(run(QStringLiteral("comp.assign"), {{QStringLiteral("clip"), control::clipIdOf(first)},
			{QStringLiteral("lane"), 0}}).ok);
		QVERIFY(run(QStringLiteral("comp.assign"), {{QStringLiteral("clip"), control::clipIdOf(second)},
			{QStringLiteral("lane"), 1}}).ok);
		panel.resize(640, 420);
		panel.show();
		QCoreApplication::processEvents();
		CompSwipeStrip* strip = panel.strip();
		QVERIFY(strip != nullptr);
		QVERIFY(strip->width() > 100);
		panel.refresh();
		const auto segmentsOf = [&id] {
			return run(QStringLiteral("comp.get_state"), {{QStringLiteral("track"), id}})
				.result.value(QStringLiteral("composite")).toObject().value(QStringLiteral("segments")).toArray();
		};
		QCOMPARE(segmentsOf().size(), 0);

		const int rowY = 22 + 10;  // CompSwipeStrip::RowHeight is 22: the second lane
		const int fromX = strip->width() / 4;
		const int toX = 3 * strip->width() / 4;
		const int expectedBegin = strip->tickAt(std::min(fromX, toX));
		const int expectedEnd = strip->tickAt(std::max(fromX, toX));

		// A tap leaves the comp alone.
		{
			auto sequence = QTest::touchEvent(strip, QTest::createTouchDevice(), false);
			sequence.press(0, QPoint(fromX, rowY), strip);
			QVERIFY(commitTouchSequence(sequence));
			sequence.release(0, QPoint(fromX, rowY), strip);
			QVERIFY(commitTouchSequence(sequence));
		}
		QCOMPARE(segmentsOf().size(), 0);

		auto swipe = [strip, rowY](int from, int to) {
			auto sequence = QTest::touchEvent(strip, QTest::createTouchDevice(), false);
			sequence.press(0, QPoint(from, rowY), strip);
			const bool pressed = commitTouchSequence(sequence);
			sequence.move(0, QPoint((from + to) / 2, rowY), strip);
			const bool moved = commitTouchSequence(sequence);
			sequence.move(0, QPoint(to, rowY), strip);
			const bool movedAgain = commitTouchSequence(sequence);
			sequence.release(0, QPoint(to, rowY), strip);
			const bool released = commitTouchSequence(sequence);
			return pressed && moved && movedAgain && released;
		};
		QVERIFY2(swipe(fromX, toX), "the touch swipe was not delivered");
		QJsonArray segments = segmentsOf();
		QCOMPARE(segments.size(), 1);
		QCOMPARE(segments.first().toObject().value(QStringLiteral("lane")).toInt(), 1);
		QCOMPARE(segments.first().toObject().value(QStringLiteral("begin")).toInt(), expectedBegin);
		QCOMPARE(segments.first().toObject().value(QStringLiteral("end")).toInt(), expectedEnd);

		// The same drag with a mouse selects the same lane and range.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(segmentsOf().size(), 0);
		QTest::mousePress(strip, Qt::LeftButton, Qt::NoModifier, QPoint(fromX, rowY));
		QTest::mouseMove(strip, QPoint(toX, rowY));
		QTest::mouseRelease(strip, Qt::LeftButton, Qt::NoModifier, QPoint(toX, rowY));
		segments = segmentsOf();
		QCOMPARE(segments.size(), 1);
		QCOMPARE(segments.first().toObject().value(QStringLiteral("lane")).toInt(), 1);
		QCOMPARE(segments.first().toObject().value(QStringLiteral("begin")).toInt(), expectedBegin);
		QCOMPARE(segments.first().toObject().value(QStringLiteral("end")).toInt(), expectedEnd);

		// A swipe the other way is the same half-open range.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY2(swipe(toX, fromX), "the reverse touch swipe was not delivered");
		segments = segmentsOf();
		QCOMPARE(segments.size(), 1);
		QCOMPARE(segments.first().toObject().value(QStringLiteral("lane")).toInt(), 1);
		QCOMPARE(segments.first().toObject().value(QStringLiteral("begin")).toInt(), expectedBegin);
		QCOMPARE(segments.first().toObject().value(QStringLiteral("end")).toInt(), expectedEnd);
	}

	//! Loop passes recorded in Overdub or Replace: each take's item says whether it is heard, and
	//! Play all takes follows that state. In Replace the checkbox turns every take on, through
	//! comp.play_all_takes, and the take list shows it.
	void loopTakesSayWhichAreHeardAndPlayAllTakesFollowsThem()
	{
		for (const recordoptions::Mode mode : {recordoptions::Mode::Overdub, recordoptions::Mode::Replace})
		{
			recordoptions::setOptions({0, 0, mode});
			const QString id = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}})
				.result.value(QStringLiteral("track")).toString();
			ControlResult error;
			Track* track = control::resolveTrack(id, &error);
			QVERIFY(track != nullptr);
			auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
			QVERIFY(clip != nullptr);
			clip->changeLength(TimePos(TimePos::ticksPerBar()));
			clip->setAutoResize(false);
			recordLoopPasses(clip);
			QCOMPARE(track->takeLanes().laneCount(), 3);

			TakeLanesPanel panel(id);
			panel.refresh();
			QComboBox* choices = panel.takeChoiceBox();
			QCOMPARE(choices->count(), 3);
			int heard = 0;
			int heardLane = -1;
			for (int i = 0; i < choices->count(); ++i)
			{
				const QString text = choices->itemText(i);
				QVERIFY2(text.endsWith(QStringLiteral(" - audible")) || text.endsWith(QStringLiteral(" - muted")),
					qPrintable(text));
				if (text.endsWith(QStringLiteral(" - audible")))
				{
					++heard;
					heardLane = choices->itemData(i, Qt::UserRole + 1).toInt();
				}
			}

			if (mode == recordoptions::Mode::Overdub)
			{
				QCOMPARE(heard, 3);
				QVERIFY(panel.playAllTakesBox()->isChecked());
				continue;
			}

			// Replace: only the newest pass is heard, and Play all takes is off.
			QCOMPARE(heard, 1);
			QCOMPARE(heardLane, track->takeLanes().activeTakeLane(clip->id()));
			QVERIFY(!panel.playAllTakesBox()->isChecked());

			const ControlResult before = run(QStringLiteral("control.undo_depth"));
			QVERIFY(before.ok);
			QTest::mouseClick(panel.playAllTakesBox(), Qt::LeftButton);
			QVERIFY(track->takeLanes().playAllTakes());
			const ControlResult after = run(QStringLiteral("control.undo_depth"));
			QVERIFY(after.ok);
			QCOMPARE(after.result.value(QStringLiteral("depth")).toInt(),
				before.result.value(QStringLiteral("depth")).toInt() + 1);
			panel.refresh();
			QVERIFY(panel.playAllTakesBox()->isChecked());
			QCOMPARE(panel.takeChoiceBox()->count(), 3);
			for (int i = 0; i < panel.takeChoiceBox()->count(); ++i)
			{
				QVERIFY2(panel.takeChoiceBox()->itemText(i).endsWith(QStringLiteral(" - audible")),
					qPrintable(panel.takeChoiceBox()->itemText(i)));
			}
			const ControlResult undone = run(QStringLiteral("control.undo"));
			QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
			QCOMPARE(undone.result.value(QStringLiteral("undone_command")).toString(),
				QStringLiteral("comp.play_all_takes"));
			QCOMPARE(undone.result.value(QStringLiteral("undone_commands")).toInt(), 1);
			QVERIFY(!track->takeLanes().playAllTakes());
			panel.refresh();
			QCOMPARE(panel.takeChoiceBox()->count(), 3);
			for (int i = 0; i < panel.takeChoiceBox()->count(); ++i)
			{
				const bool newest = panel.takeChoiceBox()->itemData(i, Qt::UserRole + 1).toInt() == heardLane;
				const QString expected = newest ? QStringLiteral(" - audible") : QStringLiteral(" - muted");
				QVERIFY(panel.takeChoiceBox()->itemText(i).endsWith(expected));
			}
		}
		recordoptions::setOptions({});
	}

	//! A comp selects which take is heard even when it is not the active take; both the command state and panel say so.
	void compedLoopTakesReportTheAudibleLane()
	{
		recordoptions::setOptions({0, 0, recordoptions::Mode::Replace});
		const QString id = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}})
			.result.value(QStringLiteral("track")).toString();
		ControlResult error;
		Track* track = control::resolveTrack(id, &error);
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->changeLength(TimePos(TimePos::ticksPerBar()));
		clip->setAutoResize(false);
		recordLoopPasses(clip);
		QCOMPARE(track->takeLanes().activeTakeLane(clip->id()), 2);
		QVERIFY(track->takeLanes().selectSegment(0, TimePos::ticksPerBar(), 0));

		const ControlResult state = run(QStringLiteral("comp.get_state"),
			{{QStringLiteral("track"), control::trackIdOf(track)}});
		QVERIFY(state.ok);
		const QJsonArray groups = state.result.value(QStringLiteral("take_groups")).toArray();
		QCOMPARE(groups.size(), 1);
		const QJsonArray takes = groups.first().toObject().value(QStringLiteral("takes")).toArray();
		QCOMPARE(takes.size(), 3);
		for (const QJsonValue& value : takes)
		{
			const QJsonObject take = value.toObject();
			QCOMPARE(take.value(QStringLiteral("audible")).toBool(), take.value(QStringLiteral("lane")).toInt() == 0);
		}

		TakeLanesPanel panel(id);
		panel.refresh();
		QCOMPARE(panel.takeChoiceBox()->count(), 3);
		for (int i = 0; i < panel.takeChoiceBox()->count(); ++i)
		{
			const bool compLane = panel.takeChoiceBox()->itemData(i, Qt::UserRole + 1).toInt() == 0;
			const QString expected = compLane ? QStringLiteral(" - audible") : QStringLiteral(" - muted");
			QVERIFY(panel.takeChoiceBox()->itemText(i).endsWith(expected));
		}
		recordoptions::setOptions({});
	}

	//! gui-1204 B08: the panel opened from a track's "Take lanes..." menu floats as its own window (the
	//! single-window shell hides the SubWindow frame), and that window had no close button and ignored
	//! Escape. Opened the menu's way (a SubWindow around the panel, shown), it must show its own Close
	//! button, and that button closes the window.
	void aFloatedPanelShowsACloseButtonThatClosesIt()
	{
		const FloatOutsideWorkspace floating;
		QMdiArea area;
		const QPointer<TakeLanesPanel> panel = openFloatedPanel(area);
		QVERIFY(panel->isWindow());
		auto* close = panel->findChild<QPushButton*>(QStringLiteral("takeLanesClose"));
		QVERIFY(close != nullptr);
		QVERIFY(close->isVisible());
		QCoreApplication::processEvents();  // the layout makes room for the button the show revealed
		keepScreenShot(QStringLiteral("take-lanes-close-1-open"));
		QTest::mouseClick(close, Qt::LeftButton);
		QVERIFY(!panel->isVisible());
		keepScreenShot(QStringLiteral("take-lanes-close-2-closed"));
	}

	//! Escape closes the floated panel, whichever of its controls holds the keyboard.
	void escapeClosesAFloatedPanel()
	{
		const FloatOutsideWorkspace floating;
		QMdiArea area;
		const QPointer<TakeLanesPanel> panel = openFloatedPanel(area);
		QVERIFY(panel->isWindow());
		QCoreApplication::processEvents();
		keepScreenShot(QStringLiteral("take-lanes-escape-1-open"));
		QTest::keyClick(panel->addLaneButton(), Qt::Key_Escape);
		QVERIFY(!panel->isVisible());
		keepScreenShot(QStringLiteral("take-lanes-escape-2-closed"));
	}

	//! Docked in the Inspector (not a window) the panel shows no Close button and Escape leaves it open.
	void aDockedPanelHasNoCloseButtonAndIgnoresEscape()
	{
		QWidget host;
		auto* panel = new TakeLanesPanel(addSampleTrackId(), &host);
		host.show();
		QVERIFY(!panel->isWindow());
		auto* close = panel->findChild<QPushButton*>(QStringLiteral("takeLanesClose"));
		QVERIFY(close != nullptr);
		QVERIFY(!close->isVisible());
		QTest::keyClick(panel->addLaneButton(), Qt::Key_Escape);
		QVERIFY(panel->isVisible());
	}

private:
	static QString addSampleTrackId()
	{
		return run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}})
			.result.value(QStringLiteral("track")).toString();
	}

	//! Evidence, not an assertion: with ZENE_GUI_SHOT_DIR set, keep a picture of the whole screen, so the
	//! floated window shows while it is open and is gone once it is closed.
	static void keepScreenShot(const QString& name)
	{
		const QString dir = qEnvironmentVariable("ZENE_GUI_SHOT_DIR");
		if (dir.isEmpty()) { return; }
		QGuiApplication::primaryScreen()->grabWindow(0).save(QDir(dir).filePath(name + QStringLiteral(".png")));
	}

	//! The panel as the track menu opens it: a SubWindow around it, shown while the shell floats windows.
	static TakeLanesPanel* openFloatedPanel(QMdiArea& area)
	{
		area.resize(800, 600);
		area.show();
		auto* panel = new TakeLanesPanel(addSampleTrackId());
		auto* window = new SubWindow(area.viewport());
		window->setWidget(panel);
		area.addSubWindow(window);
		window->show();
		return panel;
	}
};

QTEST_MAIN(TakeLanesPanelTest)
#include "TakeLanesPanelTest.moc"
