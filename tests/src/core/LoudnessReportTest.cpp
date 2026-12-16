/*
 * LoudnessReportTest.cpp - the render-path loudness report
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

//! The loudness report the render path carries (LoudnessReport). The
//! measurement itself is LufsMeterTest's subject; what is tested here is the
//! layer the renderer uses:
//!
//!  - the report is off unless the render asked for it (OutputSettings),
//!  - it is fed block by block exactly as ProjectRenderer::run() feeds it,
//!  - the EBU Tech 3341 case-1 and case-2 signals come out at their own levels
//!    and 10 LU apart, which is what says the tap is live and scaled,
//!  - digital silence reports the meter's sentinel and *no* plausible number,
//!  - the verdict grades loudness against -23 LUFS and true peak against -1 dBTP,
//!  - the tap leaves every byte of the block it measures untouched,
//!  - the sidecar lands beside the render and holds the same text,
//!  - and the per-block path allocates nothing (AllocationProbe).

#include "LoudnessReport.h"

#include <QtTest>

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTextStream>

#include <cmath>
#include <cstring>
#include <vector>

#include "AllocationProbe.h"
#include "LufsMeter.h"
#include "MasteringChain.h"
#include "OutputSettings.h"

using lmms::LoudnessReport;
using lmms::SampleFrame;
using lmms::sample_t;

namespace
{

constexpr int SampleRate = 48000;
constexpr double Pi = 3.14159265358979323846;
//! Block size the render loop hands to the report; 512 is the mixer's period.
constexpr lmms::f_cnt_t BlockFrames = 512;

//! EBU Tech 3341 test signals: a 1 kHz sine, in phase in both channels, with
//! each channel's peak at the stated number of dB below full scale.
std::vector<SampleFrame> makeSine(double peakDbfs, double seconds, double frequencyHz = 1000.0)
{
	const double amplitude = std::pow(10.0, peakDbfs / 20.0);
	const auto frames = static_cast<std::size_t>(seconds * SampleRate);
	std::vector<SampleFrame> buffer(frames);
	for (std::size_t i = 0; i < frames; ++i)
	{
		const auto value = static_cast<sample_t>(
			amplitude * std::sin(2.0 * Pi * frequencyHz * static_cast<double>(i) / SampleRate));
		buffer[i] = SampleFrame(value, value);
	}
	return buffer;
}

std::vector<SampleFrame> makeSilence(double seconds)
{
	return std::vector<SampleFrame>(static_cast<std::size_t>(seconds * SampleRate), SampleFrame(0.0f, 0.0f));
}

//! Frames of one period of a 12 kHz sine shifted 45 degrees off the sample
//! instants (values s, s, -s, -s with s = sqrt(1/2)), repeated as needed.
std::vector<SampleFrame> finalPatternFrames(std::size_t count)
{
	const sample_t s = static_cast<sample_t>(std::sqrt(0.5));
	const sample_t pattern[4] = { s, s, -s, -s };
	std::vector<SampleFrame> frames;
	frames.reserve(count);
	for (std::size_t i = 0; i < count; ++i)
	{
		const sample_t value = pattern[i % 4];
		frames.emplace_back(value, value);
	}
	return frames;
}

//! 100 ms of digital silence then \p count frames of the final pattern, so the
//! pattern's inter-sample overshoot exists only in the stream's final samples.
std::vector<SampleFrame> silenceThenFinalPattern(std::size_t count)
{
	auto buffer = makeSilence(0.1);
	const auto tail = finalPatternFrames(count);
	buffer.insert(buffer.end(), tail.begin(), tail.end());
	return buffer;
}

//! Feeds a whole signal in BlockFrames-sized blocks, the way ProjectRenderer
//! walks the rendered periods.
void feedInBlocks(LoudnessReport& report, const std::vector<SampleFrame>& buffer)
{
	std::size_t offset = 0;
	while (offset < buffer.size())
	{
		const auto remaining = buffer.size() - offset;
		const auto frames = static_cast<lmms::f_cnt_t>(std::min<std::size_t>(remaining, BlockFrames));
		report.addBlock(buffer.data() + offset, frames);
		offset += frames;
	}
}

float measuredLufs(double peakDbfs, double seconds)
{
	LoudnessReport report(SampleRate, lmms::DEFAULT_CHANNELS);
	feedInBlocks(report, makeSine(peakDbfs, seconds));
	return report.integratedLufs();
}

//! The value of a "key = value" line of the report text.
QString reportField(const QString& report, const QString& key)
{
	const QRegularExpression pattern(
		QStringLiteral("^%1\\s+= (.*)$").arg(QRegularExpression::escape(key)),
		QRegularExpression::MultilineOption);
	const auto match = pattern.match(report);
	return match.hasMatch() ? match.captured(1).trimmed() : QString();
}

} // namespace

class LoudnessReportTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();

	//! A render that did not ask for a report must not acquire one.
	void theReportIsOffUnlessTheRenderAsksForIt();

	//! EBU Tech 3341 case 1: -23 dBFS reads its own level.
	void aKnownLevelToneReportsThatLevel();

	//! Case 2 is 10 LU quieter and must read 10 LU quieter.
	void tenLuLouderReadsTenLuLouder();

	//! Silence: the sentinel, no verdict, and no plausible number anywhere.
	void silenceReportsTheSentinelAndNoVerdict();

	//! The verdict grades loudness (-23 LUFS +/- 0.5) and true peak (<= -1 dBTP).
	void theVerdictGradesLoudnessAndTruePeak();

	//! A finite render whose only inter-sample overshoot is in its final
	//! samples: the reported true peak must include it (cluster new-p8-145).
	void theFinalInterpolatedSamplesCountTowardsTruePeak();

	//! The same finite burst through the offline mastering measurement
	//! (MasteringChain::measure, the other LufsMeter consumer that reads a
	//! whole signal at once): its true peak must include the tail too.
	void theMasteringMeasurementCountsTheFinalInterpolatedPeak();

	//! Passivity: the measured block comes out bit-identical.
	void theTapLeavesTheBlockUntouched();

	//! The sidecar lands beside the render and carries the same text.
	void theSidecarLandsBesideTheRender();

	//! The render loop calls addBlock() per period: it must allocate nothing.
	void thePerBlockPathAllocatesNothing();

	//! A null block (no frames, the caller's "nothing to measure") is refused whole: no change, no crash.
	void aNullBlockIsIgnored();

	//! The paths the render-time tests do not reach: every verdict name, the summary's deviation
	//! clause, reset(), the planar tap (mono fed channel by channel) and a sidecar that cannot be
	//! written (gate 2, hosted run 36747963198: these lines entered uncovered).
	void theRestOfTheReportsSurface();

	//! A true peak below the -70 LUFS absolute gate is a level, not the sentinel: only
	//! digital silence may read "-inf" in the peak field, or on the summary line.
	void aQuietTruePeakReadsItsOwnLevel();

	void cleanupTestCase();
};

void LoudnessReportTest::initTestCase()
{
}

void LoudnessReportTest::cleanupTestCase()
{
}

void LoudnessReportTest::theReportIsOffUnlessTheRenderAsksForIt()
{
	lmms::OutputSettings settings(48000, 160, lmms::OutputSettings::BitDepth::Depth32Bit);
	QVERIFY(!settings.loudnessReport());
	settings.setLoudnessReport(true);
	QVERIFY(settings.loudnessReport());
}

void LoudnessReportTest::aKnownLevelToneReportsThatLevel()
{
	LoudnessReport report(SampleRate, lmms::DEFAULT_CHANNELS);
	feedInBlocks(report, makeSine(-23.0, 20.0));

	// Same signal as LufsMeterTest's EBU case 1 (-22.9933 there); the report
	// layer must not shift it.
	qInfo("case 1 (-23 dBFS): integrated %.4f, short-term max %.4f, true peak %.4f dBTP",
		static_cast<double>(report.integratedLufs()),
		static_cast<double>(report.shortTermMaxLufs()),
		static_cast<double>(report.truePeakDbtp()));

	QVERIFY(std::fabs(report.integratedLufs() - -23.0f) <= 0.1f);
	QVERIFY(std::fabs(report.shortTermMaxLufs() - -23.0f) <= 0.1f);
	QVERIFY(std::fabs(report.truePeakDbtp() - -23.0f) <= 0.2f);
}

void LoudnessReportTest::tenLuLouderReadsTenLuLouder()
{
	const float loud = measuredLufs(-23.0, 20.0);
	const float quiet = measuredLufs(-33.0, 20.0);
	const float delta = loud - quiet;

	qInfo("case 1 %.4f LUFS, case 2 %.4f LUFS, delta %.4f LU", static_cast<double>(loud),
		static_cast<double>(quiet), static_cast<double>(delta));

	QVERIFY(std::fabs(quiet - -33.0f) <= 0.1f);
	// The pair is what proves the tap is live: a report that always returned the
	// same value would fail on the two levels and on the 10 LU difference.
	QVERIFY(std::fabs(delta - 10.0f) <= 0.2f);
	QVERIFY(loud > quiet);
}

void LoudnessReportTest::silenceReportsTheSentinelAndNoVerdict()
{
	LoudnessReport report(SampleRate, lmms::DEFAULT_CHANNELS);
	feedInBlocks(report, makeSilence(5.0));

	const auto reading = report.reading();
	QVERIFY(!std::isfinite(reading.integratedLufs));
	QVERIFY(!std::isfinite(reading.truePeakDbtp));
	QVERIFY(!report.verdict().measured);
	QVERIFY(!report.verdict().pass());

	const QString text = report.reportText(QStringLiteral("/tmp/silent.wav"));
	qInfo("silent render report line: %s", reportField(text, "integrated_lufs").toUtf8().constData());

	// No plausible number: the field is the sentinel, and the deviation is not
	// computed against the target at all.
	QCOMPARE(reportField(text, "integrated_lufs"), QStringLiteral("-inf"));
	QCOMPARE(reportField(text, "true_peak_dbtp"), QStringLiteral("-inf"));
	QCOMPARE(reportField(text, "deviation_lu"), QStringLiteral("n/a"));
	QVERIFY(reportField(text, "verdict").startsWith(QStringLiteral("NOT MEASURED")));
	QVERIFY(report.summary().contains(QStringLiteral("NOT MEASURED")));
}

void LoudnessReportTest::theVerdictGradesLoudnessAndTruePeak()
{
	{
		LoudnessReport report(SampleRate, lmms::DEFAULT_CHANNELS);
		feedInBlocks(report, makeSine(-23.0, 20.0));
		const auto verdict = report.verdict();
		QVERIFY(verdict.measured);
		QVERIFY(verdict.loudnessOk);
		QVERIFY(verdict.truePeakOk);
		QVERIFY(verdict.pass());
		QVERIFY(std::fabs(verdict.deviationLu) <= 0.1f);
	}
	{
		// 10 LU too quiet: measured, graded, and not a pass.
		LoudnessReport report(SampleRate, lmms::DEFAULT_CHANNELS);
		feedInBlocks(report, makeSine(-33.0, 20.0));
		const auto verdict = report.verdict();
		QVERIFY(verdict.measured);
		QVERIFY(!verdict.loudnessOk);
		QVERIFY(!verdict.pass());
		QVERIFY(verdict.deviationLu < -9.0f);
	}
	{
		// At the loudness target but over the true-peak ceiling: a full-scale
		// sine reads ~0 LUFS-I and ~0 dBTP, both outside EBU R128's window.
		LoudnessReport report(SampleRate, lmms::DEFAULT_CHANNELS);
		feedInBlocks(report, makeSine(0.0, 20.0));
		const auto verdict = report.verdict();
		QVERIFY(verdict.measured);
		QVERIFY(!verdict.truePeakOk);
		QVERIFY(!verdict.loudnessOk);
		QVERIFY(!verdict.pass());
	}
}

void LoudnessReportTest::theFinalInterpolatedSamplesCountTowardsTruePeak()
{
	// Regression (cluster new-p8-145): the buffer is 100 ms of silence then a
	// single period [s, s, -s, -s] at the very end, s = sqrt(1/2). The sample
	// peak is -3.01 dBFS. The true-peak FIR is causal with its interpolated
	// phases centred several samples back, so without an end-of-stream flush
	// (zero padding past the last sample) the meter reports only the sample
	// peak; the zero-padded interpolation reaches 0.9501 linear = -0.44 dBTP.
	LoudnessReport report(SampleRate, lmms::DEFAULT_CHANNELS);
	feedInBlocks(report, silenceThenFinalPattern(4));
	const float peak = report.truePeakDbtp();
	QVERIFY2(std::fabs(peak - -0.44f) <= 0.1f,
		qPrintable(QStringLiteral("true peak %1 dBTP, expected about -0.44 (sample peak -3.01)").arg(peak)));
	QVERIFY2(peak > -1.0f, "the final interpolated peak must clear the -3.01 dB sample peak by over 2 dB");

	// The report text carries the same flushed value.
	const QString text = report.reportText(QStringLiteral("/tmp/final-peak.wav"));
	QVERIFY2(std::fabs(reportField(text, QStringLiteral("true_peak_dbtp")).toDouble() - -0.44) <= 0.05,
		qPrintable(QStringLiteral("report true_peak_dbtp %1, expected about -0.44")
			.arg(reportField(text, QStringLiteral("true_peak_dbtp")))));

	// The planar (mono) sibling path flushes identically.
	LoudnessReport mono(SampleRate, 1);
	const auto stereo = silenceThenFinalPattern(4);
	std::vector<sample_t> channel;
	channel.reserve(stereo.size());
	for (const auto& frame : stereo) { channel.push_back(frame[0]); }
	for (std::size_t offset = 0; offset < channel.size(); offset += BlockFrames)
	{
		const sample_t* block[] = { channel.data() + offset };
		mono.addPlanarBlock(block, 1,
			static_cast<lmms::f_cnt_t>(std::min<std::size_t>(BlockFrames, channel.size() - offset)));
	}
	QVERIFY2(std::fabs(mono.truePeakDbtp() - -0.44f) <= 0.1f,
		qPrintable(QStringLiteral("mono planar true peak %1 dBTP, expected about -0.44")
			.arg(mono.truePeakDbtp())));

	// Reading the flushed peak and then feeding more must not corrupt or lose
	// the measurement: 4 + 16 pattern frames measure as the one-shot 20.
	LoudnessReport continued(SampleRate, lmms::DEFAULT_CHANNELS);
	feedInBlocks(continued, silenceThenFinalPattern(4));
	(void) continued.truePeakDbtp();
	feedInBlocks(continued, finalPatternFrames(16));
	LoudnessReport oneShot(SampleRate, lmms::DEFAULT_CHANNELS);
	feedInBlocks(oneShot, silenceThenFinalPattern(20));
	QVERIFY2(std::fabs(continued.truePeakDbtp() - oneShot.truePeakDbtp()) <= 0.01f,
		qPrintable(QStringLiteral("continued %1 dBTP against one-shot %2 dBTP")
			.arg(continued.truePeakDbtp()).arg(oneShot.truePeakDbtp())));
}

void LoudnessReportTest::theMasteringMeasurementCountsTheFinalInterpolatedPeak()
{
	// Same burst as above (sample peak -3.01 dBFS, flushed true peak
	// -0.44 dBTP), measured through MasteringChain::measure - the mastering
	// chain's whole-signal measurement, whose true peak also drives its
	// limiter trim.
	const auto signal = silenceThenFinalPattern(4);
	const lmms::MasteringMetrics metrics = lmms::MasteringChain::measure(signal, SampleRate);
	QVERIFY2(std::fabs(metrics.truePeakDbtp - -0.44f) <= 0.1f,
		qPrintable(QStringLiteral("mastering true peak %1 dBTP, expected about -0.44 (sample peak -3.01)")
			.arg(metrics.truePeakDbtp)));
}

void LoudnessReportTest::theTapLeavesTheBlockUntouched()
{
	// The block is written by the renderer right after the meter sees it, so the
	// meter must not be able to change it: compare the raw bytes.
	auto signal = makeSine(-23.0, 2.0, 997.0);
	std::vector<std::byte> before(signal.size() * sizeof(SampleFrame));
	std::memcpy(before.data(), signal.data(), before.size());

	LoudnessReport report(SampleRate, lmms::DEFAULT_CHANNELS);
	feedInBlocks(report, signal);

	QCOMPARE(std::memcmp(before.data(), signal.data(), before.size()), 0);
	QVERIFY(std::isfinite(report.integratedLufs()));
}

void LoudnessReportTest::theSidecarLandsBesideTheRender()
{
	QTemporaryDir directory;
	QVERIFY(directory.isValid());
	const QString rendered = directory.filePath(QStringLiteral("song.wav"));

	LoudnessReport report(SampleRate, lmms::DEFAULT_CHANNELS);
	feedInBlocks(report, makeSine(-23.0, 20.0));

	QString error;
	QVERIFY2(report.writeSidecar(rendered, &error), qPrintable(error));

	const QString sidecar = rendered + QStringLiteral(".loudness.txt");
	QCOMPARE(report.sidecarPathFor(rendered), sidecar);
	QVERIFY(QFileInfo::exists(sidecar));

	QFile file(sidecar);
	QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
	const QString written = QString::fromUtf8(file.readAll());
	QCOMPARE(written, report.reportText(rendered));
	QVERIFY(written.contains(QStringLiteral("EBU R128")));
	QCOMPARE(reportField(written, "integrated_lufs"), QString::number(report.integratedLufs(), 'f', 2));
	QCOMPARE(reportField(written, "verdict"), QStringLiteral("PASS"));
}

void LoudnessReportTest::thePerBlockPathAllocatesNothing()
{
	auto buffer = makeSine(-23.0, 0.5);
	LoudnessReport report(SampleRate, lmms::DEFAULT_CHANNELS);

	lmms::test::tlCountAllocations = true;
	lmms::test::resetAllocationCount();
	for (int block = 0; block < 64; ++block)
	{
		report.addBlock(buffer.data(), static_cast<lmms::f_cnt_t>(buffer.size()));
		lmms::test::tlAllocationCount += 0; // keep the reads inside the probe
		(void) report.reading();
		(void) report.shortTermMaxLufs();
		(void) report.verdict();
	}
	lmms::test::tlCountAllocations = false;

	QCOMPARE(static_cast<qulonglong>(lmms::test::tlAllocationCount), static_cast<qulonglong>(0));
}

void LoudnessReportTest::aNullBlockIsIgnored()
{
	// No frames is the meter's refusal, passed through whole: the report must neither change nor crash.
	auto buffer = makeSine(-23.0, 0.5);
	LoudnessReport report(SampleRate, lmms::DEFAULT_CHANNELS);
	feedInBlocks(report, buffer);
	const float integrated = report.integratedLufs();
	const float shortTerm = report.shortTermMaxLufs();

	report.addBlock(nullptr, 0);
	report.addBlock(nullptr, BlockFrames);
	report.addPlanarBlock(nullptr, lmms::DEFAULT_CHANNELS, BlockFrames);

	QCOMPARE(report.integratedLufs(), integrated);
	QCOMPARE(report.shortTermMaxLufs(), shortTerm);
}

void LoudnessReportTest::theRestOfTheReportsSurface()
{
	LoudnessReport::Verdict verdict;
	QCOMPARE(LoudnessReport::verdictName(verdict), QStringLiteral("NOT MEASURED (no measurable signal)"));
	verdict.measured = true;
	QCOMPARE(LoudnessReport::verdictName(verdict), QStringLiteral("WARN (loudness and true peak)"));
	verdict.loudnessOk = true;
	QCOMPARE(LoudnessReport::verdictName(verdict), QStringLiteral("WARN (true peak)"));
	verdict.loudnessOk = false;
	verdict.truePeakOk = true;
	QCOMPARE(LoudnessReport::verdictName(verdict), QStringLiteral("WARN (loudness)"));
	verdict.loudnessOk = true;
	QCOMPARE(LoudnessReport::verdictName(verdict), QStringLiteral("PASS"));

	LoudnessReport stereo(SampleRate, lmms::DEFAULT_CHANNELS);
	feedInBlocks(stereo, makeSine(-23.0, 20.0));
	QVERIFY(stereo.summary().contains(QStringLiteral("[deviation ")));
	QVERIFY(stereo.summary().endsWith(QStringLiteral(" LU]")));
	stereo.reset();
	QVERIFY(!std::isfinite(stereo.integratedLufs()));
	QVERIFY(!std::isfinite(stereo.shortTermMaxLufs()));
	QVERIFY(!stereo.summary().contains(QStringLiteral("[deviation ")));

	// Mono through the planar path: one channel, fed in blocks, measures a finite level whose
	// short-term maximum is tracked the same way the interleaved tap tracks it.
	LoudnessReport mono(SampleRate, 1);
	const auto sine = makeSine(-20.0, 10.0);
	std::vector<sample_t> channel(sine.size());
	for (std::size_t i = 0; i < sine.size(); ++i) { channel[i] = sine[i][0]; }
	for (std::size_t offset = 0; offset < channel.size(); offset += BlockFrames)
	{
		const sample_t* block[] = {channel.data() + offset};
		mono.addPlanarBlock(block, 1, static_cast<lmms::f_cnt_t>(std::min<std::size_t>(BlockFrames, channel.size() - offset)));
	}
	QVERIFY(std::isfinite(mono.integratedLufs()));
	QVERIFY(std::isfinite(mono.shortTermMaxLufs()));
	QVERIFY(mono.shortTermMaxLufs() >= mono.integratedLufs() - 0.5f);

	QTemporaryDir directory;
	QVERIFY(directory.isValid());
	const QString unwritable = directory.filePath(QStringLiteral("no-such-directory/song.wav"));
	QString error;
	QVERIFY(!stereo.writeSidecar(unwritable, &error));
	QVERIFY(error.startsWith(QStringLiteral("cannot write ")));
	QVERIFY(!stereo.writeSidecar(unwritable, nullptr));
}

void LoudnessReportTest::aQuietTruePeakReadsItsOwnLevel()
{
	// -85 dBFS is quiet material, not silence: its true peak is a measured level
	// of about -85 dBTP, while its loudness sits below BS.1770's -70 LUFS
	// absolute gate, where no loudness measurement exists at all.
	LoudnessReport report(SampleRate, lmms::DEFAULT_CHANNELS);
	feedInBlocks(report, makeSine(-85.0, 5.0));

	const float peak = report.truePeakDbtp();
	qInfo("quiet render: true peak %.4f dBTP, integrated %.4f LUFS",
		static_cast<double>(peak), static_cast<double>(report.integratedLufs()));

	// The fixture is quiet enough to sit below the loudness gate, and it did
	// produce a measurable peak.
	QVERIFY(std::isfinite(peak));
	QVERIFY(peak <= -70.0f);
	QVERIFY(std::fabs(peak - -85.0f) <= 0.3f);

	// The peak field and the summary line both carry that number, exactly as the
	// meter measured it: the -70 LUFS gate is a loudness gate, not a peak floor.
	const QString expected = QString::number(static_cast<double>(peak), 'f', 2);
	const QString text = report.reportText(QStringLiteral("quiet.wav"));
	QCOMPARE(reportField(text, "true_peak_dbtp"), expected);
	QVERIFY(report.summary().contains(QStringLiteral("true peak ") + expected + QStringLiteral(" dBTP")));

	// The loudness fields keep the gate: unmeasurable loudness still reads the
	// sentinel, so the fix does not remove the floor it corrects.
	QCOMPARE(reportField(text, "integrated_lufs"), QStringLiteral("-inf"));
	QCOMPARE(reportField(text, "short_term_max_lufs"), QStringLiteral("-inf"));
}

QTEST_GUILESS_MAIN(LoudnessReportTest)

#include "LoudnessReportTest.moc"
