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

#include <QJsonObject>
#include <QTemporaryDir>

#include "BrowserTestSupport.h"
#include "Clip.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectJournal.h"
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

private:
	QTemporaryDir m_dir;
};

QTEST_MAIN(ClipImportSongLimitTest)
#include "ClipImportSongLimitTest.moc"
