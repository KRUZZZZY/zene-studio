/*
 * ArrangerTimelineTest.cpp - the arranger's ruler lanes, anchored zoom, drag preview and lock badges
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

// Complete fixture method definitions; included once after the fixture declaration.

void ArrangerTimelineTest::aReversedTrimmedClipDrawsTheTransientsOfTheAudioItPlays() {
	constexpr int BurstTicks[] = {10, 58, 106, 154};
	const auto data = test::burstAudio(200, {BurstTicks[0], BurstTicks[1], BurstTicks[2], BurstTicks[3]});
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	QVERIFY(track != nullptr);
	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
	QVERIFY(clip != nullptr);
	const int rate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(data.data(), data.size(), rate));
	// the window covers the first half of the source only
	const auto framesPerTick = static_cast<f_cnt_t>(Engine::framesPerTick(rate));
	clip->setSamplePlayLength(100 * framesPerTick);
	QCoreApplication::processEvents();

	SampleClipView* view = nullptr;
	for (SampleClipView* candidate : m_editor->findChildren<SampleClipView*>())
	{
		if (candidate->getClip() == clip) { view = candidate; }
	}
	QVERIFY2(view != nullptr, "no clip view for the sample clip");

	// the overlay analyses the range the clip plays: the window, the first half
	const std::vector<int> forward = view->transientTicks();
	QCOMPARE(forward.size(), std::size_t{2});
	QVERIFY2(std::abs(forward[0] - BurstTicks[0]) <= 2, qPrintable(QStringLiteral("the first transient sits at %1").arg(forward[0])));
	QVERIFY2(std::abs(forward[1] - BurstTicks[1]) <= 2, qPrintable(QStringLiteral("the second transient sits at %1").arg(forward[1])));

	// the user's own reverse: the clip now plays the MIRROR of its window
	view->reverseSample();
	QCoreApplication::processEvents();
	QVERIFY(clip->sample().reversed());

	// ... so the overlay has to show the transients of the second half, heard backwards: the
	// burst at 154 ticks is played at 199 - 154, the one at 106 ticks at 199 - 106. The ticks
	// come in the order the frames were found (the overlay draws one mark per tick, so the
	// order does not matter - the set does).
	const std::vector<int> reversed = view->transientTicks();
	QCOMPARE(reversed.size(), std::size_t{2});
	const int expected[] = {199 - BurstTicks[3], 199 - BurstTicks[2]};
	const bool first = std::abs(reversed[0] - expected[0]) <= 2 && std::abs(reversed[1] - expected[1]) <= 2;
	const bool swapped = std::abs(reversed[0] - expected[1]) <= 2 && std::abs(reversed[1] - expected[0]) <= 2;
	QVERIFY2(first || swapped, qPrintable(QStringLiteral("the transients sit at %1 and %2, expected %3 and %4")
		.arg(reversed[0]).arg(reversed[1]).arg(expected[0]).arg(expected[1])));
}
bool ArrangerTimelineTest::triggerReverseSampleMenu(SampleClipView* view) {
	bool triggered = false;
	QTimer::singleShot(0, view, [view, &triggered] {
		QMenu* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
		if (menu == nullptr)
		{
			for (QWidget* top : QApplication::topLevelWidgets())
			{
				if (auto* candidate = qobject_cast<QMenu*>(top); candidate != nullptr && candidate->isVisible())
				{ menu = candidate; }
			}
		}
		if (menu == nullptr) { return; }
		for (QAction* entry : menu->actions())
		{
			if (entry->text() == QStringLiteral("Reverse sample"))
			{
				triggered = true;
				entry->trigger();
				break;
			}
		}
		menu->close();
	});
	const QPoint at(std::max(1, view->width() / 2), std::max(1, view->height() / 2));
	QContextMenuEvent context(QContextMenuEvent::Mouse, at, view->mapToGlobal(at), Qt::NoModifier);
	QCoreApplication::sendEvent(view, &context);
	QCoreApplication::processEvents();
	return triggered;
}

bool ArrangerTimelineTest::saveClipGrab(SampleClipView* view, const QString& path) {
	return view->grab().save(path, "PNG");
}

bool ArrangerTimelineTest::composeReverseSequence(const QString& dir, const QString& path) {
	const QImage beforeImg(dir + QStringLiteral("/1652-1-before.png"));
	const QImage reversedImg(dir + QStringLiteral("/1652-2-reversed.png"));
	const QImage undoneImg(dir + QStringLiteral("/1652-3-undone.png"));
	if (beforeImg.isNull() || reversedImg.isNull() || undoneImg.isNull()) { return false; }
	const int gap = 8;
	const int totalW = beforeImg.width() + reversedImg.width() + undoneImg.width() + 2 * gap;
	const int totalH = std::max({beforeImg.height(), reversedImg.height(), undoneImg.height()});
	QImage composed(totalW, totalH, QImage::Format_ARGB32_Premultiplied);
	composed.fill(Qt::transparent);
	QPainter painter(&composed);
	painter.drawImage(0, 0, beforeImg);
	painter.drawImage(beforeImg.width() + gap, 0, reversedImg);
	painter.drawImage(beforeImg.width() + reversedImg.width() + 2 * gap, 0, undoneImg);
	painter.end();
	return composed.save(path, "PNG");
}

void ArrangerTimelineTest::reversingASampleIsOneUndoStep() {
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	QVERIFY(track != nullptr);
	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
	QVERIFY(clip != nullptr);
	const int rate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
	// A rising ramp, so the reversed waveform visibly slopes the other way in the capture; the
	// clip is twice the sample's length, so the mirrored offset lands inside the clip.
	const std::size_t frameCount = static_cast<std::size_t>(100) * Engine::framesPerTick(rate);
	std::vector<SampleFrame> data(frameCount);
	for (std::size_t i = 0; i < data.size(); ++i)
	{
		const float v = 0.9f * static_cast<float>(i) / static_cast<float>(data.size());
		data[i] = SampleFrame(v, v);
	}
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(data.data(), data.size(), rate));
	clip->setAutoResize(false);
	clip->changeLength(TimePos(200));
	QVERIFY(run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("pixels_per_bar"), 320},
		{QStringLiteral("anchor"), QStringLiteral("start")}}).ok);
	QVERIFY(run(QStringLiteral("arrangement.scroll"), {{QStringLiteral("position"), 0}}).ok);
	QCoreApplication::processEvents();

	SampleClipView* view = nullptr;
	for (SampleClipView* candidate : m_editor->findChildren<SampleClipView*>())
	{
		if (candidate->getClip() == clip) { view = candidate; }
	}
	QVERIFY2(view != nullptr, "no clip view for the sample clip");

	ProjectJournal* journal = Engine::projectJournal();
	QVERIFY(journal != nullptr);
	journal->clearJournal();
	QCOMPARE(journal->undoDepth(), 0);
	QVERIFY(!clip->sample().reversed());

	const int lengthTicks = clip->length().getTicks();
	const int sampleTicks = clip->sampleLength().getTicks();
	const int reversedOffset = lengthTicks - sampleTicks;
	QCOMPARE(clip->startTimeOffset().getTicks(), 0);

	// Cluster 1652 round 2: drive the REAL context menu a musician right-clicks, not the
	// slot directly (helper triggerReverseSampleMenu above).
	const auto grabClip = [this, view](const QString& path) {
		QVERIFY2(saveClipGrab(view, path), "the clip-view grab did not save");
	};
	const QString dir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
	const bool capture = !dir.isEmpty();
	if (capture) { QVERIFY(QDir().mkpath(dir)); }

	// 1. Before: forward play, offset 0.
	if (capture) { grabClip(dir + QStringLiteral("/1652-1-before.png")); }

	QVERIFY2(triggerReverseSampleMenu(view), "the clip's context menu offered no 'Reverse sample' entry");

	QVERIFY(clip->sample().reversed());
	QCOMPARE(clip->startTimeOffset().getTicks(), reversedOffset);
	QCOMPARE(journal->undoDepth(), 1);

	// 2. After reversal (menu-driven): flag set, offset mirrored into the second half.
	if (capture) { grabClip(dir + QStringLiteral("/1652-2-reversed.png")); }

	// One Ctrl+Z (the GUI undo key) takes the WHOLE reversal back, flag and offset together.
	// Offscreen has no focus window until one is shown and activated (the NewProjectPromptTest
	// seam); activate the main window, then send the key to it.
	QWidget* mainWindow = getGUI()->mainWindow();
	QVERIFY(mainWindow != nullptr);
	mainWindow->show();
	mainWindow->activateWindow();
	QVERIFY(QTest::qWaitForWindowActive(mainWindow));
	QTest::keyClick(mainWindow, Qt::Key_Z, Qt::ControlModifier);
	QCoreApplication::processEvents();
	QVERIFY(!clip->sample().reversed());
	QCOMPARE(clip->startTimeOffset().getTicks(), 0);
	QCOMPARE(journal->undoDepth(), 0);
	QVERIFY(journal->canRedo());

	// 3. After one undo: forward again, offset 0.
	if (capture) { grabClip(dir + QStringLiteral("/1652-3-undone.png")); }

	// And the redo puts the same whole reversal back.
	journal->redo();
	QCoreApplication::processEvents();
	QVERIFY(clip->sample().reversed());
	QCOMPARE(clip->startTimeOffset().getTicks(), reversedOffset);
	QCOMPARE(journal->undoDepth(), 1);

	// 4. After redo: composed side by side (before | reversed | undone) with the product's
	// own window.screenshot of the main window, so a reviewer reads the whole sequence.
	if (capture)
	{
		grabClip(dir + QStringLiteral("/1652-4-redone.png"));
		const QString shot = dir + QStringLiteral("/1652-main.png");
		const ControlResult taken = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), shot}, {QStringLiteral("window"), QStringLiteral("main")}});
		QVERIFY2(taken.ok, qPrintable(taken.errorMessage));
		QVERIFY2(QFileInfo::exists(shot), "window.screenshot wrote no file");

		QVERIFY2(composeReverseSequence(dir, dir + QStringLiteral("/1652-sequence.png")),
			"the composed sequence did not save");
		for (const QString& stage : {QStringLiteral("/1652-1-before.png"), QStringLiteral("/1652-2-reversed.png"),
				QStringLiteral("/1652-3-undone.png"), QStringLiteral("/1652-4-redone.png")})
		{
			QVERIFY2(QFileInfo::exists(dir + stage), qPrintable(QStringLiteral("missing stage ") + stage));
		}
	}
}
void ArrangerTimelineTest::dragChorus(int bars, Qt::KeyboardModifiers mods) {
	auto* lanes = m_editor->findChild<ArrangerRulerLanes*>();
	const int y = lanes->laneRect(ArrangerRulerLanes::Lane::Sections).center().y();
	const QPoint from(m_editor->timeLine()->markerX(TimePos(5 * Bar)), y);
	const QPoint to(m_editor->timeLine()->markerX(TimePos((5 + bars) * Bar)), y);
	QTest::mousePress(lanes, Qt::LeftButton, Qt::NoModifier, from);
	QMouseEvent held(QEvent::MouseMove, to, lanes->mapToGlobal(to), Qt::NoButton, Qt::LeftButton, mods);
	QApplication::sendEvent(lanes, &held);
	QCOMPARE(lanes->cursor().shape(), Qt::ClosedHandCursor);
	QTest::mouseRelease(lanes, Qt::LeftButton, mods, to);
}
