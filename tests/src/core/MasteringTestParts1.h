/*
 * MasteringTestParts1.h - the candidate-measurement slots of MasteringTest, out of line.
 *
 * These are the definitions of slots DECLARED in MasteringTest.cpp. The header is
 * included once, in the same translation unit, after the fixture class - so the
 * slots keep their declaration order (QTest runs them in that order), their names,
 * and access to the fixture and the file-scope helpers. Nothing about what they
 * assert changes; the move exists so the fixture stays under the 500-code-line
 * ratchet (tests/file-length-gate.sh) with room for a later case.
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

void MasteringTest::oneRenderFeedsEveryCandidate()
{
	ProjectRenderer::resetRenderCount();
	MasteringJob job(m_outputSettings, ProjectRenderer::ExportFileFormat::Wave,
		m_dir.filePath(QStringLiteral("candidates")), MasteringJob::defaultCandidates());
	QString error;
	QVERIFY2(job.run(&error), qPrintable(error));

	const QVector<MasteringCandidate> requested = MasteringJob::defaultCandidates();
	QCOMPARE(job.renderCount(), 1);
	QCOMPARE(ProjectRenderer::renderCount(), 1);
	QCOMPARE(job.reports().size(), requested.size());
	QVERIFY(QFile::exists(job.sourceRenderFile()));

	std::printf("MASTERING_EVIDENCE candidates=%d project_renders=%d counted_renders=%d\n",
		static_cast<int>(job.reports().size()), job.renderCount(),
		ProjectRenderer::renderCount());
	printRow("source (one render)", job.sourceMetrics());

	for (const auto& report : job.reports())
	{
		QVERIFY2(QFile::exists(report.outputFile), qPrintable(report.outputFile));
		std::vector<SampleFrame> written;
		sample_rate_t rate = 0;
		QString readError;
		QVERIFY2(readWav(report.outputFile, written, rate, &readError), qPrintable(readError));
		QCOMPARE(rate, job.sampleRate());
		QVERIFY2(rmsDbfs(written) < -10.0, "a candidate file is silent");
		// Measured in memory by the job and re-measured here from the file:
		// the two readings must agree, which is what says the metrics belong
		// to the bytes on disk.
		const MasteringMetrics fromFile = MasteringChain::measure(written, rate);
		printRow(report.name.toUtf8().constData(), report.metrics);
		QVERIFY2(std::fabs(fromFile.integratedLufs - report.metrics.integratedLufs) <= 0.05f,
			"the file's loudness differs from the reported loudness");
		QVERIFY2(std::fabs(fromFile.truePeakDbtp - report.metrics.truePeakDbtp) <= 0.05f,
			"the file's true peak differs from the reported true peak");
	}

	m_candidateReport = job.reports();
	m_sourceMetrics = job.sourceMetrics();
}

void MasteringTest::reportsMeasureTheEncodedFile()
{
	QCOMPARE(m_outputSettings.getBitDepth(), OutputSettings::BitDepth::Depth16Bit);
	MasteringJob job(m_outputSettings, ProjectRenderer::ExportFileFormat::Wave,
		m_dir.filePath(QStringLiteral("encoded")), MasteringJob::defaultCandidates());
	QString error;
	QVERIFY2(job.run(&error), qPrintable(error));
	QVERIFY(!job.reports().isEmpty());
	for (const auto& report : job.reports())
	{
		std::vector<SampleFrame> written;
		sample_rate_t rate = 0;
		QVERIFY2(readWav(report.outputFile, written, rate, &error), qPrintable(error));
		const MasteringMetrics file = MasteringChain::measure(written, rate);
		const MasteringMetrics& said = report.metrics;
		QVERIFY2(said.truePeakDbtp == file.truePeakDbtp && said.integratedLufs == file.integratedLufs
			&& said.shortTermMaxLufs == file.shortTermMaxLufs && said.crestFactorDb == file.crestFactorDb,
			qPrintable(QStringLiteral("%1 reports %2 dBTP, %3 LUFS-I; its file measures %4, %5")
				.arg(report.name).arg(said.truePeakDbtp, 0, 'f', 9).arg(said.integratedLufs, 0, 'f', 9)
				.arg(file.truePeakDbtp, 0, 'f', 9).arg(file.integratedLufs, 0, 'f', 9)));
	}
}

void MasteringTest::reusingJobReportsOnlyTheCurrentRunRenderCount()
{
	ProjectRenderer::resetRenderCount();
	MasteringJob job(m_outputSettings, ProjectRenderer::ExportFileFormat::Wave, m_dir.path(),
		twinCandidates());
	QVERIFY2(job.run() && job.run(), "both mastering runs must succeed");
	QCOMPARE(job.renderCount(), 1);
	QCOMPARE(ProjectRenderer::renderCount(), 2);
}

void MasteringTest::candidatesWithDifferentSettingsMeasureDifferently()
{
	QVERIFY(!m_candidateReport.isEmpty());
	const QVector<MasteringCandidate> candidates = MasteringJob::defaultCandidates();
	QCOMPARE(candidates.size(), m_candidateReport.size());

	for (int i = 0; i < m_candidateReport.size(); ++i)
	{
		for (int j = i + 1; j < m_candidateReport.size(); ++j)
		{
			const auto& a = m_candidateReport.at(i);
			const auto& b = m_candidateReport.at(j);
			const double loudness = std::fabs(a.metrics.integratedLufs - b.metrics.integratedLufs);
			const double shortTerm = std::fabs(a.metrics.shortTermMaxLufs - b.metrics.shortTermMaxLufs);
			const double peak = std::fabs(a.metrics.truePeakDbtp - b.metrics.truePeakDbtp);
			const double best = std::max(loudness, std::max(shortTerm, peak));
			std::printf("MASTERING_EVIDENCE pair %s vs %s: dLUFS-I %.2f dST %.2f dBTP %.2f\n",
				a.name.toUtf8().constData(), b.name.toUtf8().constData(),
				loudness, shortTerm, peak);
			QVERIFY2(best >= 0.25, qPrintable(QStringLiteral(
				"candidates %1 and %2 have different settings but measure the same")
				.arg(a.name, b.name)));
		}
	}
	std::fflush(stdout);
}

void MasteringTest::candidatesWithIdenticalSettingsMeasureIdentically()
{
	MasteringJob job(m_outputSettings, ProjectRenderer::ExportFileFormat::Wave,
		m_dir.filePath(QStringLiteral("twins")), twinCandidates());
	QString error;
	QVERIFY2(job.run(&error), qPrintable(error));
	QCOMPARE(job.renderCount(), 1);
	QCOMPARE(job.reports().size(), 2);

	std::vector<SampleFrame> first;
	std::vector<SampleFrame> second;
	sample_rate_t rate = 0;
	QString readError;
	QVERIFY(readWav(job.reports().at(0).outputFile, first, rate, &readError));
	QVERIFY(readWav(job.reports().at(1).outputFile, second, rate, &readError));
	QCOMPARE(first.size(), second.size());

	const std::uint32_t delta = maxAbsDeltaLsb(first, second);
	const auto& a = job.reports().at(0).metrics;
	const auto& b = job.reports().at(1).metrics;
	std::printf("MASTERING_EVIDENCE twin control: max|delta| %u LSB, dLUFS-I %.3f, dBTP %.3f\n",
		delta, std::fabs(a.integratedLufs - b.integratedLufs),
		std::fabs(a.truePeakDbtp - b.truePeakDbtp));
	std::fflush(stdout);

	QVERIFY2(delta == 0u, "identical settings produced different samples");
	QVERIFY(std::fabs(a.integratedLufs - b.integratedLufs) <= 0.01f);
	QVERIFY(std::fabs(a.truePeakDbtp - b.truePeakDbtp) <= 0.01f);
}

void MasteringTest::verdictsFollowTheTargets()
{
	QVERIFY(!m_candidateReport.isEmpty());
	for (const auto& report : m_candidateReport)
	{
		std::printf("MASTERING_EVIDENCE verdict %-26s target %.1f +/-%.1f  LUFS-I %.2f  "
			"dBTP %.2f (ceiling %.1f)  lufs %s  peak %s  st-flag %s\n",
			report.name.toUtf8().constData(), report.targetLufs, report.toleranceLu,
			report.metrics.integratedLufs, report.metrics.truePeakDbtp, report.ceilingDbtp,
			report.lufsPass ? "pass" : "warn", report.truePeakPass ? "pass" : "warn",
			report.shortTermWarn ? "set" : "clear");
		// The chain's own contract, on every candidate: the ceiling holds.
		QVERIFY2(report.metrics.truePeakDbtp <= report.ceilingDbtp + 0.05f,
			"a candidate's true peak is above its ceiling");
	}
	std::fflush(stdout);

	const auto& ebu = m_candidateReport.at(4);
	QCOMPARE(ebu.name, QStringLiteral("ebu-r128"));
	QVERIFY2(ebu.lufsPass, "the EBU R 128 candidate missed -23 LUFS +/- 0.5 LU");
	QVERIFY(std::fabs(ebu.lufsResidual) <= 0.5f);

	// A target that cannot be reached at -1 dBTP must come back as a warn.
	MasteringJob probe(m_outputSettings, ProjectRenderer::ExportFileFormat::Wave,
		m_dir.filePath(QStringLiteral("probe")), {unreachableLoudnessProbe()});
	QString error;
	QVERIFY2(probe.run(&error), qPrintable(error));
	QCOMPARE(probe.reports().size(), 1);
	const auto& report = probe.reports().first();
	std::printf("MASTERING_EVIDENCE unreachable probe: target %.1f, LUFS-I %.2f, "
		"residual %.2f, lufs %s\n", report.targetLufs, report.metrics.integratedLufs,
		report.lufsResidual, report.lufsPass ? "pass" : "warn");
	std::fflush(stdout);
	QVERIFY2(!report.lufsPass, "-6 LUFS at -20 dBTP was reported as reached");
	QVERIFY(report.lufsResidual < -1.0f);
}

