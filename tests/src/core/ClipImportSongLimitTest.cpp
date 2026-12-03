/*
 * ClipImportSongLimitTest.cpp - clip.import_file's end-of-song check, its own regression file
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
/*! Cluster new-p14-10: clip.import_file must refuse a clip that would end past the song, and a created
 *  SampleClip is never shorter than one tick (`SampleClip::changeLength` raises a shorter length to it), so
 *  audio shorter than a tick still ends one tick after its position. The command's own test file
 *  (ClipImportFileTest.cpp) is at the 500-code-line cap every test file is held to, which is why this slot is
 *  its own executable - the same shape SmfNoteReadTest.cpp documents for the same reason. */

#include <QtTest>

#include <algorithm>
#include <memory>
#include <vector>

#include <QJsonObject>
#include <QTemporaryDir>

#include "BrowserTestSupport.h"
#include "Clip.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleFrame.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! Everything a refused import must leave alone: tracks with each one's clips, and the undo and redo stacks.
QString stateOf()
{
	QString state;
	for (Track* track : Engine::getSong()->tracks())
	{
		state += QStringLiteral("%1:%2:").arg(track->id()).arg(track->numOfClips());
		for (int i = 0; i < track->numOfClips(); ++i)
		{
			Clip* clip = track->getClip(i);
			state += QStringLiteral("[%1+%2]").arg(clip->startPosition().getTicks()).arg(clip->length().getTicks());
		}
		state += QLatin1Char(';');
	}
	return state + QStringLiteral("undo%1/redo%2").arg(Engine::projectJournal()->undoDepth()).arg(Engine::projectJournal()->redoDepth());
}

//! The length a real SampleClip of \a frames at \a rate makes once \a sourceTempo is its leader tempo (0: none).
int clipLengthOf(int frames, int rate, float sourceTempo)
{
	Track* track = Track::create(Track::Type::Sample, Engine::getSong());
	auto* clip = track != nullptr ? dynamic_cast<SampleClip*>(track->createClip(TimePos(0))) : nullptr;
	if (clip == nullptr) { return -1; }
	const std::vector<SampleFrame> data(static_cast<std::size_t>(frames), SampleFrame(0.5f, 0.5f));
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(data.data(), data.size(), rate));
	if (sourceTempo > 0.0f)
	{
		clip->setSourceTempo(sourceTempo);
		clip->setWarpTempoMode(WarpTempoMode::SourceTempo);
		clip->updateLength();
	}
	return clip->length().getTicks();
}

} // namespace

class ClipImportSongLimitTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY(m_dir.isValid());
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init() { Engine::getSong()->clearProject(); }

	//! Cluster new-p14-10: the preflight used to predict the truncated fraction of a tick - zero - for audio
	//! shorter than a tick, and let the import through at the song's very end, where the clip it then made
	//! (raised to the one tick a SampleClip keeps) ended past the limit.
	void anAudioFileShorterThanATickAtTheSongEndIsRefused()
	{
		const QString file = m_dir.filePath(QStringLiteral("sub-tick.wav"));
		const browserfixture::WaveSpec spec{1000, 1, 2};  // 2 frames are 0.22 of a tick at 140 bpm
		QVERIFY(browserfixture::writeWave(file, spec));
		QVERIFY(Engine::framesPerTick(spec.sampleRate) > spec.frames);  // the fixture must be under one tick
		const QString before = stateOf();
		const ControlResult refused = run(QStringLiteral("clip.import_file"), {{QStringLiteral("path"), file},
			{QStringLiteral("position"), static_cast<int>(MaxSongLength)}});
		if (refused.ok)
		{
			qWarning("the import made a clip at %d of length %d", refused.result.value(QStringLiteral("position")).toInt(),
				refused.result.value(QStringLiteral("length")).toInt());
		}
		QVERIFY2(!refused.ok, "a clip that ends past the song was imported");
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(stateOf(), before);  // no clip, no track, no undo step
		// One tick earlier the clip's one tick ends exactly at the song's limit: the same file imports, at the
		// length the preflight now predicts, so the refusal rejects only what really overflows.
		const ControlResult made = run(QStringLiteral("clip.import_file"), {{QStringLiteral("path"), file},
			{QStringLiteral("position"), static_cast<int>(MaxSongLength) - 1}});
		QVERIFY2(made.ok, qPrintable(made.errorMessage));
		QCOMPARE(made.result.value(QStringLiteral("length")).toInt(), 1);
	}

	//! Float division rounds these frames up to 14 ticks; double division truncates to 13.
	void floatRoundingAtTheSongEndIsRefused()
	{
		const QString file = m_dir.filePath(QStringLiteral("rounding.wav"));
		const browserfixture::WaveSpec spec{1000, 1, 125};
		QVERIFY(browserfixture::writeWave(file, spec));
		const QString before = stateOf();
		const ControlResult refused = run(QStringLiteral("clip.import_file"), {{QStringLiteral("path"), file},
			{QStringLiteral("position"), static_cast<int>(MaxSongLength) - 13},
			{QStringLiteral("loop_mode"), QStringLiteral("keep_unstretched")}});
		QVERIFY2(!refused.ok, "a rounded clip that ends past the song was imported");
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(stateOf(), before);
		const ControlResult made = run(QStringLiteral("clip.import_file"), {{QStringLiteral("path"), file},
			{QStringLiteral("position"), static_cast<int>(MaxSongLength) - 14},
			{QStringLiteral("loop_mode"), QStringLiteral("keep_unstretched")}});
		QVERIFY2(made.ok, qPrintable(made.errorMessage));
		QCOMPARE(made.result.value(QStringLiteral("length")).toInt(), 14);
	}

	//! Cluster new-p14-10 (round 2): the prediction must BE the clip's length, not a formula that looks like it.
	//! The preflight divided in double while SampleClip divides in float, and 125 frames at 1 kHz make 14 ticks
	//! that way but 13 the other, so an import one tick past the song was accepted. Every cell here checks the
	//! length a real SampleClip of that buffer takes, that the model answers the same, and - where the command can
	//! take that tempo - that the last overflowing tick is refused and the exact fit imports at that length.
	void thePreflightPredictsTheLengthTheClipMakes()
	{
		const int rate = 1000;
		const float projectTempo = static_cast<float>(Engine::getSong()->getTempo());
		QCOMPARE(projectTempo, static_cast<float>(DefaultTempo));  // the cells below are worked out at 140 bpm
		struct Cell { int frames; float sourceTempo; int ticks; };
		// sourceTempo 0 is a project-following clip; 100 is a leader at 100 bpm in a 140 bpm project. 125 and 1000
		// frames are the cells where double division truncates a tick lower than the float division the clip makes.
		const Cell cells[] = {{2, 0.0f, 1}, {124, 0.0f, 13}, {125, 0.0f, 14}, {1000, 0.0f, 112},
			{124, 100.0f, 9}, {125, 100.0f, 10}, {1000, 100.0f, 80}};
		bool doubleWouldDiffer = false;
		for (const Cell& cell : cells)
		{
			const float framesPerTick = SampleClip::framesPerTickFor(rate, cell.sourceTempo, projectTempo);
			QVERIFY(framesPerTick > 0.0f);
			const int predicted = std::max(1, SampleClip::ticksForWindow(cell.frames, framesPerTick));
			QCOMPARE(predicted, cell.ticks);
			QCOMPARE(clipLengthOf(cell.frames, rate, cell.sourceTempo), cell.ticks);
			doubleWouldDiffer = doubleWouldDiffer
				|| static_cast<int>(static_cast<double>(cell.frames) / framesPerTick) != predicted;
			// The detector reports no tempo for this fixture, so the command can only be driven at the project's.
			if (cell.sourceTempo > 0.0f) { continue; }
			const QString file = m_dir.filePath(QStringLiteral("drift-%1.wav").arg(cell.frames));
			QVERIFY(browserfixture::writeWave(file, {rate, 1, cell.frames}));
			const int lastThatFits = static_cast<int>(MaxSongLength) - cell.ticks;
			const QString before = stateOf();
			const ControlResult refused = run(QStringLiteral("clip.import_file"), {{QStringLiteral("path"), file},
				{QStringLiteral("position"), lastThatFits + 1}, {QStringLiteral("loop_mode"), QStringLiteral("keep_unstretched")}});
			QVERIFY2(!refused.ok, "a clip one tick past the song's limit was imported");
			QCOMPARE(stateOf(), before);
			const ControlResult made = run(QStringLiteral("clip.import_file"), {{QStringLiteral("path"), file},
				{QStringLiteral("position"), lastThatFits}, {QStringLiteral("loop_mode"), QStringLiteral("keep_unstretched")}});
			QVERIFY2(made.ok, qPrintable(made.errorMessage));
			QCOMPARE(made.result.value(QStringLiteral("length")).toInt(), cell.ticks);
		}
		QVERIFY2(doubleWouldDiffer, "the matrix must hold a cell where double truncation answers a tick short");
	}

private:
	QTemporaryDir m_dir;
};

QTEST_MAIN(ClipImportSongLimitTest)
#include "ClipImportSongLimitTest.moc"
