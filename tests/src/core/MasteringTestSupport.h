/*
 * MasteringTestSupport.h - a real project fixture, waveform helpers and a
 * runner for the shipped CLI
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

#ifndef LMMS_MASTERING_TEST_SUPPORT_H
#define LMMS_MASTERING_TEST_SUPPORT_H

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QPair>
#include <QProcess>
#include <QProcessEnvironment>
#include <QString>
#include <QTextStream>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include <sndfile.h>

#include "LmmsTypes.h"
#include "MasteringJob.h"
#include "OutputSettings.h"
#include "ProjectRenderer.h"
#include "SampleFrame.h"
#include "Song.h"

namespace lmms
{
namespace masteringtest
{

//! How long one fixture track's clip is: 2 bars at 120 bpm in 4/4 (192 ticks
//! a bar), i.e. 4 s. The render adds the renderer's own one-bar tail.
constexpr int ClipTicks = 384;
constexpr double ClipSeconds = 4.0;

//! A decaying burst every this many seconds in the transient tracks. Real
//! programme has transient crest factor; a fixture of steady sines does not,
//! and a chain that never has to limit cannot be shown to respect a ceiling.
constexpr double BurstPeriodSeconds = 0.5;
constexpr double BurstDecaySeconds = 0.03;

/**
 * The fixture signal for one track. \p bursts off is a steady tone; on is the
 * same tone chopped into decaying bursts, which is what gives the fixture a
 * crest factor the limiter has to act on.
 */
inline std::vector<SampleFrame> probeSignal(sample_rate_t sampleRate, double seconds, double toneHz,
	double amplitude, bool bursts)
{
	const auto frames = static_cast<std::size_t>(seconds * sampleRate);
	std::vector<SampleFrame> signal(frames);
	const double twoPi = 6.283185307179586;
	for (std::size_t i = 0; i < frames; ++i)
	{
		const double t = static_cast<double>(i) / sampleRate;
		double envelope = 1.0;
		if (bursts)
		{
			const double sinceBurst = std::fmod(t, BurstPeriodSeconds);
			envelope = std::exp(-sinceBurst / BurstDecaySeconds);
		}
		const auto value = static_cast<sample_t>(amplitude * envelope
			* std::sin(twoPi * toneHz * t));
		signal[i].setLeft(value);
		signal[i].setRight(value);
	}
	return signal;
}

//! Writes a 16-bit PCM stereo WAV - the same shape the engine renders to.
inline bool writeWav(const QString& path, const std::vector<SampleFrame>& frames,
	sample_rate_t sampleRate)
{
	SF_INFO info{};
	info.samplerate = static_cast<int>(sampleRate);
	info.channels = 2;
	info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;

	SNDFILE* file = sf_open(QFile::encodeName(path).constData(), SFM_WRITE, &info);
	if (file == nullptr)
	{
		return false;
	}
	std::vector<float> interleaved(frames.size() * 2);
	for (std::size_t i = 0; i < frames.size(); ++i)
	{
		interleaved[i * 2] = frames[i].left();
		interleaved[i * 2 + 1] = frames[i].right();
	}
	const sf_count_t written = sf_writef_float(file, interleaved.data(),
		static_cast<sf_count_t>(frames.size()));
	sf_close(file);
	return written == static_cast<sf_count_t>(frames.size());
}

//! Reads any PCM/float stereo WAV back into frames.
inline bool readWav(const QString& path, std::vector<SampleFrame>& frames, sample_rate_t& sampleRate,
	QString* error)
{
	SF_INFO info{};
	SNDFILE* file = sf_open(QFile::encodeName(path).constData(), SFM_READ, &info);
	if (file == nullptr)
	{
		if (error != nullptr)
		{
			*error = QString::fromUtf8(sf_strerror(nullptr));
		}
		return false;
	}
	const auto count = static_cast<std::size_t>(std::max<sf_count_t>(0, info.frames));
	std::vector<float> interleaved(count * static_cast<std::size_t>(info.channels));
	const sf_count_t read = sf_readf_float(file, interleaved.data(), info.frames);
	sf_close(file);
	if (read < 0 || info.channels != 2)
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("unreadable channel layout");
		}
		return false;
	}

	sampleRate = static_cast<sample_rate_t>(info.samplerate);
	frames.resize(static_cast<std::size_t>(read));
	for (std::size_t i = 0; i < frames.size(); ++i)
	{
		frames[i].setLeft(interleaved[i * 2]);
		frames[i].setRight(interleaved[i * 2 + 1]);
	}
	return true;
}

//! Largest per-sample difference of two signals, in 16-bit LSB.
inline std::uint32_t maxAbsDeltaLsb(const std::vector<SampleFrame>& a,
	const std::vector<SampleFrame>& b)
{
	std::uint32_t worst = 0;
	const std::size_t common = std::min(a.size(), b.size());
	for (std::size_t i = 0; i < common; ++i)
	{
		const double dl = std::fabs(static_cast<double>(a[i].left()) - b[i].left());
		const double dr = std::fabs(static_cast<double>(a[i].right()) - b[i].right());
		worst = std::max(worst, static_cast<std::uint32_t>(std::max(dl, dr) * 32768.0 + 0.5));
	}
	return worst;
}

//! Signal RMS in dBFS; -inf for an empty signal.
inline double rmsDbfs(const std::vector<SampleFrame>& frames)
{
	if (frames.empty())
	{
		return -std::numeric_limits<double>::infinity();
	}
	double sum = 0.0;
	for (const auto& frame : frames)
	{
		sum += static_cast<double>(frame.left()) * frame.left()
			+ static_cast<double>(frame.right()) * frame.right();
	}
	const double mean = sum / (2.0 * static_cast<double>(frames.size()));
	return mean > 0.0 ? 10.0 * std::log10(mean) : -std::numeric_limits<double>::infinity();
}

/**
 * Writes a .mmp whose sample tracks play the fixture WAVs. The XML is the
 * shape data/projects uses (see plugins/RnnoiseDenoiser/testdata); the audio
 * files are absolute paths into the caller's temporary directory, so the
 * project is self-describing and loads through the normal path.
 */
inline bool writeProject(const QString& path, const QString& directory,
	const QVector<QPair<QString, QString>>& trackNamesAndFiles)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
	{
		return false;
	}
	QTextStream out(&file);
	out << "<?xml version=\"1.0\"?>\n<!DOCTYPE multimedia-project>\n";
	out << "<multimedia-project version=\"1.0\" creator=\"LMMS\" creatorversion=\"1.3.0\" "
		"type=\"song\">\n";
	out << "  <head timesig_numerator=\"4\" mastervol=\"100\" timesig_denominator=\"4\" "
		"bpm=\"120\" masterpitch=\"0\" />\n";
	out << "  <song>\n";
	out << "    <trackcontainer width=\"600\" x=\"5\" y=\"5\" maximized=\"0\" height=\"300\" "
		"visible=\"1\" type=\"song\" minimized=\"0\">\n";
	for (const auto& track : trackNamesAndFiles)
	{
		const QString source = QDir(directory).filePath(track.second);
		out << "      <track muted=\"0\" type=\"2\" name=\"" << track.first << "\">\n";
		out << "        <sampletrack vol=\"100\" pan=\"0\" mixch=\"0\">\n";
		out << "          <fxchain numofeffects=\"0\" enabled=\"0\"/>\n";
		out << "        </sampletrack>\n";
		out << "        <sampleclip pos=\"0\" len=\"" << ClipTicks << "\" muted=\"0\" src=\""
			<< source << "\" off=\"0\" autoresize=\"0\" sample_rate=\"44100\"/>\n";
		out << "      </track>\n";
	}
	out << "    </trackcontainer>\n";
	out << "    <mixer width=\"865\" x=\"5\" y=\"310\" maximized=\"0\" height=\"278\" visible=\"1\" "
		"minimized=\"0\">\n";
	out << "      <mixerchannel num=\"0\" muted=\"0\" volume=\"1\" name=\"Master\">\n";
	out << "        <fxchain numofeffects=\"0\" enabled=\"0\"/>\n";
	out << "      </mixerchannel>\n";
	out << "    </mixer>\n";
	out << "    <controllerrackview width=\"258\" x=\"880\" y=\"310\" maximized=\"0\" height=\"278\" "
		"visible=\"1\" minimized=\"0\"/>\n";
	out << "    <timeline lp1pos=\"192\" lp0pos=\"0\" lpstate=\"0\"/>\n";
	out << "    <controllers/>\n";
	out << "  </song>\n";
	out << "</multimedia-project>\n";
	file.close();
	return true;
}

/**
 * Writes the whole fixture - three transient tracks of the same two bars at
 * different levels and tones - and returns the project path. The tracks differ
 * in level so the mix has the short-term variation a loudness measure needs to
 * say anything at all.
 */
inline bool writeFixture(const QString& directory, QString& projectPath)
{
	const auto bass = probeSignal(44100, ClipSeconds, 55.0, 0.12, false);
	const auto pad = probeSignal(44100, ClipSeconds, 220.0, 0.12, true);
	const auto lead = probeSignal(44100, ClipSeconds, 1000.0, 0.25, true);
	if (!writeWav(QDir(directory).filePath(QStringLiteral("bass.wav")), bass, 44100)
		|| !writeWav(QDir(directory).filePath(QStringLiteral("pad.wav")), pad, 44100)
		|| !writeWav(QDir(directory).filePath(QStringLiteral("lead.wav")), lead, 44100))
	{
		return false;
	}

	QVector<QPair<QString, QString>> tracks;
	tracks.append({QStringLiteral("Bass"), QStringLiteral("bass.wav")});
	tracks.append({QStringLiteral("Pad"), QStringLiteral("pad.wav")});
	tracks.append({QStringLiteral("Lead"), QStringLiteral("lead.wav")});

	projectPath = QDir(directory).filePath(QStringLiteral("fixture.mmp"));
	return writeProject(projectPath, directory, tracks);
}

/**
 * What one run of the shipped CLI did: how it ended, and what it said.
 */
struct CliRun
{
	QProcess::ExitStatus status = QProcess::CrashExit;
	int exitCode = -1;
	QByteArray output;
};

/**
 * The application binary of this build. Its path is compiled in by
 * tests/CMakeLists.txt, so the CLI under test is the one this build produced -
 * never a missing or a stale binary.
 */
inline QString zeneBinary()
{
#ifdef ZENE_APP_BINARY
	return QStringLiteral(ZENE_APP_BINARY);
#else
	QString path = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(
		QStringLiteral("../zene"));
#ifdef Q_OS_WIN
	path += QStringLiteral(".exe");
#endif
	return path;
#endif
}

/**
 * Runs the shipped CLI with the given arguments, in an environment of its own
 * (its own HOME, so it cannot touch the session's), and returns what it did.
 * The real command line is the thing under test: the option is parsed in
 * main(), and a refusal has to happen on the path a user takes.
 */
inline CliRun runCli(const QString& workDirectory, const QStringList& arguments)
{
	QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
	environment.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
	environment.insert(QStringLiteral("HOME"), workDirectory);
	environment.insert(QStringLiteral("XDG_CONFIG_HOME"),
		QDir(workDirectory).filePath(QStringLiteral("config")));
	environment.insert(QStringLiteral("XDG_DATA_HOME"),
		QDir(workDirectory).filePath(QStringLiteral("data")));

	QProcess process;
	process.setProcessEnvironment(environment);
	process.start(zeneBinary(), arguments);
	if (!process.waitForStarted(30000) || !process.waitForFinished(120000))
	{
		CliRun failed;
		failed.output = process.errorString().toUtf8();
		return failed;
	}
	CliRun run;
	run.status = process.exitStatus();
	run.exitCode = process.exitCode();
	run.output = process.readAllStandardOutput() + process.readAllStandardError();
	return run;
}

//! True when one row of the report document carries the report's own identity,
//! target and verdicts. Compared field by field rather than by whole object, so
//! a failure names the field that moved.
inline bool rowFieldsMatch(const QJsonObject& row, const MasteringCandidateReport& report)
{
	if (row.value(QStringLiteral("name")).toString() != report.name) { return false; }
	if (row.value(QStringLiteral("file")).toString() != report.outputFile) { return false; }
	if (row.value(QStringLiteral("target")).toObject().value(QStringLiteral("name")).toString()
			!= report.targetName)
	{
		return false;
	}
	if (row.value(QStringLiteral("loudness_pass")).toBool() != report.lufsPass) { return false; }
	if (row.value(QStringLiteral("true_peak_pass")).toBool() != report.truePeakPass) { return false; }
	return row.value(QStringLiteral("short_term_flag")).toBool() == report.shortTermWarn;
}

//! True when the row's four readings are the report's four readings.
inline bool rowReadingsMatch(const QJsonObject& row, const MasteringCandidateReport& report)
{
	const QJsonObject metrics = row.value(QStringLiteral("metrics")).toObject();
	const auto near = [](double written, float measured) {
		return std::fabs(written - static_cast<double>(measured)) <= 1e-4;
	};
	return near(metrics.value(QStringLiteral("lufs_i")).toDouble(), report.metrics.integratedLufs)
		&& near(metrics.value(QStringLiteral("true_peak_dbtp")).toDouble(),
			report.metrics.truePeakDbtp)
		&& near(metrics.value(QStringLiteral("short_term_max_lufs")).toDouble(),
			report.metrics.shortTermMaxLufs)
		&& near(metrics.value(QStringLiteral("crest_factor_db")).toDouble(),
			report.metrics.crestFactorDb);
}

//! True when one document row is the run's own row, in every field.
inline bool reportRowMatches(const QJsonObject& row, const MasteringCandidateReport& report)
{
	return rowFieldsMatch(row, report) && rowReadingsMatch(row, report);
}

/**
 * Runs a foreign ProjectRenderer to completion from a one-shot
 * Song::exportPreparing handler, and stores it in \a foreign.
 *
 * The seam is that signal's documented timing: ProjectRenderer::
 * startProcessing() emits it on the main thread BEFORE the render thread
 * is started (src/core/ProjectRenderer.cpp:270-275), so the handler runs
 * the foreign render - thread started and joined with wait() - entirely
 * before the caller's render thread exists. There is no overlap and no
 * concurrent access to the shared Song/AudioEngine render state, and no
 * sleep or wall-clock timing: the ordering is by construction. The
 * foreign increment still lands inside the caller's measurement window
 * (after the caller's render has been set up, before its own render
 * runs), which is the interference under test. The renderer is started
 * directly on its thread, bypassing the audio-device swap a second
 * RenderManager's startProcessing() would perform. The caller owns the
 * returned connection and must disconnect it once its render has run
 * (the handler captures the caller's \a foreign by reference).
 */
inline QMetaObject::Connection runForeignRenderOnExportPreparing(Song* song,
	const OutputSettings& settings, const QString& path,
	std::unique_ptr<ProjectRenderer>& foreign)
{
	return QObject::connect(song, &Song::exportPreparing,
		[&foreign, &settings, path]() {
			if (foreign != nullptr) { return; }
			foreign = std::make_unique<ProjectRenderer>(settings,
				ProjectRenderer::ExportFileFormat::Wave, path);
			foreign->start();
			foreign->wait();
		});
}

} // namespace masteringtest
} // namespace lmms

#endif // LMMS_MASTERING_TEST_SUPPORT_H
