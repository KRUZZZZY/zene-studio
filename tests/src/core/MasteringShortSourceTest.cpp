/*
 * MasteringShortSourceTest.cpp - a valid render shorter than the meter's gating block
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

//! The 400 ms gating block is a meter property, not a validity rule: a render
//! shorter than it has a measurable true peak and no integrated loudness. The
//! chain leaves the gain alone in that case (MasteringChain::loudnessGainDb) and
//! the report format writes an unmeasurable reading as JSON null
//! (MasteringReport.h), so the job must deliver the candidate - not remove it
//! and abort the whole run. This file is separate from MasteringTest.cpp because
//! that file is at the 500-code-line ratchet exactly; the fixture and helpers it
//! shares are in MasteringTestSupport.h.

#include <QtTest>

#include <QFile>
#include <QJsonObject>
#include <QTemporaryDir>

#include <cmath>

#include "Engine.h"
#include "MasteringJob.h"
#include "MasteringReport.h"
#include "OutputSettings.h"
#include "ProjectRenderer.h"
#include "Song.h"

#include "MasteringTestSupport.h"

using namespace lmms;
using namespace lmms::masteringtest;

class MasteringShortSourceTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(m_dir.isValid());
		QString projectPath;
		QVERIFY2(writeFixture(m_dir.path(), projectPath), "fixture project could not be written");
		Engine::getSong()->loadProject(projectPath);
		QVERIFY(!Engine::getSong()->isEmpty());
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! A 250 ms render has no complete 400 ms gating block, so its integrated
	//! loudness is unavailable while its peak is measurable. Both candidates
	//! must be written, with the loudness reported as null and no loudness pass.
	void shortRenderIsWrittenWithUnavailableLoudness()
	{
		Song* const song = Engine::getSong();
		Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
		const TimePos savedBegin = timeline.loopBegin();
		const TimePos savedEnd = timeline.loopEnd();
		// 24 ticks at 120 bpm is 250 ms: less than one 400 ms gating block.
		timeline.setLoopPoints(TimePos(0), TimePos(24));
		song->setRenderBetweenMarkers(true);

		MasteringJob job(m_outputSettings, ProjectRenderer::ExportFileFormat::Wave,
			m_dir.filePath(QStringLiteral("short-render")), MasteringJob::defaultCandidates().mid(0, 2));
		QString error;
		const bool succeeded = job.run(&error);

		song->setRenderBetweenMarkers(false);
		timeline.setLoopPoints(savedBegin, savedEnd);

		QVERIFY2(succeeded, qPrintable(error));
		// Both candidates, not just the first: a short source must not stop the
		// candidate loop after one file.
		QCOMPARE(job.reports().size(), 2);
		for (const auto& report : job.reports())
		{
			QVERIFY2(QFile::exists(report.outputFile), qPrintable(report.outputFile));
			QVERIFY2(!std::isfinite(report.metrics.integratedLufs),
				"the short render was expected to have no gated loudness");
			QVERIFY2(std::isfinite(report.metrics.truePeakDbtp),
				"the short render has a measurable true peak");
			QVERIFY2(!report.lufsPass, "an unmeasurable loudness cannot pass");
			const QJsonObject row = masteringCandidateReportJson(report, {}, {});
			QVERIFY2(row.value(QStringLiteral("metrics")).toObject()
				.value(QStringLiteral("lufs_i")).isNull(),
				"the unavailable loudness was reported as a number");
			QVERIFY2(row.value(QStringLiteral("loudness_residual_lu")).isNull(),
				"the residual of an unavailable loudness was reported as a number");
		}
	}

private:
	QTemporaryDir m_dir;
	OutputSettings m_outputSettings{44100, 160, OutputSettings::BitDepth::Depth16Bit,
		OutputSettings::StereoMode::Stereo};
};

QTEST_GUILESS_MAIN(MasteringShortSourceTest)
#include "MasteringShortSourceTest.moc"
