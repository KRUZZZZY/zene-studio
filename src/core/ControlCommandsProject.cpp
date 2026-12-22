/*
 * ControlCommandsProject.cpp - the project.* and render.render commands.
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
 */

#include <QByteArray>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryFile>
#include <QtEndian>

#include "ConfigManager.h"
#include "ControlExportPresetSupport.h"
#include "ControlHardwareIoSupport.h"
#include "ControlRenderJob.h"
#include "ControlRenderStaging.h"
#include "ControlRegistry.h"

#include "ControlReversibility.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "ExportRenderSettings.h"
#include "OutputSettings.h"
#include "ProjectRevisions.h"
#include "ProjectRenderer.h"
#include "Song.h"
#include "SurroundExport.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

bool formatFromName(const QString& name, ProjectRenderer::ExportFileFormat* format)
{
	if (name == QLatin1String("wav")) { *format = ProjectRenderer::ExportFileFormat::Wave; return true; }
	if (name == QLatin1String("flac")) { *format = ProjectRenderer::ExportFileFormat::Flac; return true; }
	if (name == QLatin1String("ogg")) { *format = ProjectRenderer::ExportFileFormat::Ogg; return true; }
	if (name == QLatin1String("mp3")) { *format = ProjectRenderer::ExportFileFormat::MP3; return true; }
	return false;
}

//! The encoder a format needs, named so a refusal can say WHICH one is missing.
QString encoderNameFor(ProjectRenderer::ExportFileFormat format)
{
	switch (format)
	{
	case ProjectRenderer::ExportFileFormat::Ogg: return QStringLiteral("libvorbis");
	case ProjectRenderer::ExportFileFormat::MP3: return QStringLiteral("LAME");
	default: return QStringLiteral("this build's own encoder");
	}
}

/*! The formats THIS build can actually write, as the render command's own
 *  schema lists them.
 *
 *  The authority is the same `isAvailable()` filter the export dialog applies to
 *  `ProjectRenderer::fileEncodeDevices` (ExportProjectDialog.cpp:84): a device
 *  whose instantiation function is null (no LAME / no libvorbis in this
 *  configuration) is not offered. Advertising mp3 on such a build accepted the
 *  request and then failed it with a generic "the render failed (exit 1);
 *  the session is unchanged" - a capability the API promised and the encoder
 *  could not deliver (BUG-RENDER-MP3). The names are the devices' own
 *  extensions without the dot, which is exactly what the render child's `-f`
 *  argument and formatFromName above take.
 */
QJsonArray renderableFormatNames()
{
	QJsonArray names;
	for (const ProjectRenderer::FileEncodeDevice& device : ProjectRenderer::fileEncodeDevices)
	{
		if (!device.isAvailable()) { continue; }
		names.append(QString::fromLatin1(device.m_extension).mid(1));
	}
	return names;
}


//! What a RIFF/WAVE header tells us. `-1`/`0` mean "not present".
struct WavInfo
{
	qint64 dataOffset = -1;      //!< file offset where the sample data starts
	qint64 declaredDataSize = -1;
	qint64 bytesPerFrame = 0;
};

void readFmtChunk(const QByteArray& fmt, WavInfo* info)
{
	if (fmt.size() < 16) { return; }
	const int channels = qFromLittleEndian<quint16>(fmt.constData() + 2);
	const int bits = qFromLittleEndian<quint16>(fmt.constData() + 14);
	info->bytesPerFrame = static_cast<qint64>(channels) * (bits / 8);
}

//! Reads one RIFF chunk header; false at end of file.
bool readChunkHeader(QFile& file, QByteArray* id, quint32* size)
{
	const QByteArray header = file.read(8);
	if (header.size() < 8) { return false; }
	*id = header.left(4);
	*size = qFromLittleEndian<quint32>(header.constData() + 4);
	return true;
}

//! Seeks past the payload of an unknown chunk (RIFF pads odd sizes).
bool skipChunk(QFile& file, qint64 chunkStart, quint32 size)
{
	return file.seek(chunkStart + 8 + size + (size % 2));
}

//! True when the file starts with a RIFF/WAVE header.
bool hasRiffHeader(QFile& file)
{
	const QByteArray header = file.read(12);
	return header.size() >= 12 && header.startsWith("RIFF") && header.mid(8, 4) == "WAVE";
}

//! Consumes a fmt chunk payload and any padding byte.
void consumeFmtChunk(QFile& file, quint32 size, WavInfo* info)
{
	readFmtChunk(file.read(size), info);
	if (size % 2 == 1) { file.seek(file.pos() + 1); }
}

WavInfo readWavInfo(const QString& path)
{
	WavInfo info;
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return info; }
	if (!hasRiffHeader(file)) { return info; }

	while (true)
	{
		const qint64 chunkStart = file.pos();
		QByteArray id;
		quint32 size = 0;
		if (!readChunkHeader(file, &id, &size)) { break; }
		if (id == "data")
		{
			info.dataOffset = file.pos();
			info.declaredDataSize = static_cast<qint64>(size);
			break;
		}
		if (id == "fmt ")
		{
			consumeFmtChunk(file, size, &info);
			continue;
		}
		if (!skipChunk(file, chunkStart, size)) { break; }
	}
	return info;
}

//! Frames in a WAV file: the audio the `data` chunk declares, bounded by what the
//! file actually holds (a writer may still be finalising the header, and a header
//! must never promise more frames than were written).
qint64 wavFrameCount(const QString& path)
{
	const WavInfo info = readWavInfo(path);
	if (info.dataOffset < 0) { return -1; }
	QFileInfo fileInfo(path);
	const qint64 available = qMax<qint64>(0, fileInfo.size() - info.dataOffset);
	// Everything after the data chunk - a LIST/INFO tag, the RIFF pad byte - is not
	// audio, so the declared size is the count; the file bounds a stale header.
	const qint64 audioBytes = info.declaredDataSize >= 0 ? qMin(info.declaredDataSize, available) : available;
	const qint64 stride = info.bytesPerFrame > 0 ? info.bytesPerFrame : 4;
	return audioBytes > 0 ? audioBytes / stride : 0;
}

QString sha256OfFile(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return QString(); }
	QCryptographicHash hash(QCryptographicHash::Sha256);
	if (!hash.addData(&file)) { return QString(); }
	return QString::fromLatin1(hash.result().toHex());
}

} // namespace

namespace
{

// ---------------------------------------------------------------------------
// project.save
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// project.get_state
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// render.render
// ---------------------------------------------------------------------------

/*! 0.5.0 F7 (MX-060): `channels` - "stereo" (absent: the render this command has always made) or
 *  "surround", one file channel per speaker of the surround master. What the master, the format and the
 *  loudness report allow is checked HERE, in this process, where the session's master is known, so a
 *  surround render they cannot carry is refused before the session is serialised or a child spawned. */
QString parseRenderChannels(const QJsonObject& args, ProjectRenderer::ExportFileFormat format,
	OutputSettings::ChannelMode* channels)
{
	const QString name = args.value(QStringLiteral("channels")).toString(QStringLiteral("stereo"));
	if (!surroundexport::channelModeFromName(name, channels))
	{
		return QStringLiteral("unsupported channels '%1' (expected stereo or surround)").arg(name);
	}
	// The probe reads the process-wide loudness choice, as the render child's own settings will.
	OutputSettings probe(44100, 160, OutputSettings::BitDepth::Depth16Bit);
	probe.setChannelMode(*channels);
	return surroundexport::refusal(probe, format == ProjectRenderer::ExportFileFormat::Wave);
}

//! The reply's `channels` (how many the file has) and `channel_layout` ("stereo", "5.1", ...).
void insertRenderChannels(QJsonObject& result, OutputSettings::ChannelMode channels)
{
	const bool surround = channels == OutputSettings::ChannelMode::Surround;
	const surround::Format layout = surround ? surroundexport::masterFormat() : surround::Format::Stereo;
	result.insert(QStringLiteral("channels"), surround::channelCount(layout));
	result.insert(QStringLiteral("channel_layout"), surround::formatName(layout));
}

//! Validates the render args; empty string means they are usable.
QString parseRenderArgs(const QJsonObject& args, QString* out, QString* formatName,
	ProjectRenderer::ExportFileFormat* format, ControlExportPreset* settings,
	OutputSettings::ChannelMode* channels)
{
	*out = args.value(QStringLiteral("out")).toString();
	if (!QFileInfo(*out).isAbsolute())
	{
		return QStringLiteral("'out' must be an absolute path");
	}
	*formatName = args.value(QStringLiteral("format")).toString(QStringLiteral("wav"));
	if (!formatFromName(*formatName, format))
	{
		return QStringLiteral("unsupported format '%1'").arg(*formatName);
	}
	// A format THIS build has no encoder for is refused here, before the session
	// is serialised or a child is spawned, naming the missing encoder. The
	// schema's enum already lists only the compiled-in formats, so this is the
	// second half of one rule rather than a second rule: `format` is a name
	// here, and a name whose device is unavailable cannot be rendered
	// (BUG-RENDER-MP3).
	if (!ProjectRenderer::fileEncodeDevices[static_cast<std::size_t>(*format)].isAvailable())
	{
		return QStringLiteral("this build has no %1 encoder, so '%2' cannot be rendered; the "
			"format list reports the formats this build can produce")
				.arg(encoderNameFor(*format), *formatName);
	}
	// The settings this render is started with: the preset that was applied
	// through export.preset_apply, or the render path's own defaults (44100 Hz,
	// 16-bit, joint stereo) when none was. Read HERE and passed to the child as
	// its own command line, so an apply changes the render's OPTIONS rather than
	// its renderer.
	*settings = ControlExportPresetSettings::effective();
	const QString refusedOption = controlReadRenderOptions(args, *formatName, &settings->options);
	if (!refusedOption.isEmpty()) { return refusedOption; }
	return parseRenderChannels(args, *format, channels);
}

/*! The render RANGE (feature row 71): both ends in ticks, or neither.
 *
 *  There is deliberately no "half a range" form: one end alone is a span with a
 *  missing side, and a caller that gets it wrong is told which end it is missing
 *  rather than being handed a render of something it did not select. The refusal
 *  is typed and happens before the session is serialised, so a bad range writes
 *  no temp project, spawns no child and leaves no file behind.
 */
QString parseRenderRange(const QJsonObject& args, int* begin, int* end)
{
	const bool hasBegin = args.contains(QStringLiteral("start_ticks"));
	const bool hasEnd = args.contains(QStringLiteral("end_ticks"));
	if (!hasBegin && !hasEnd)
	{
		*begin = -1;
		*end = -1;
		return QString();
	}
	if (hasBegin != hasEnd)
	{
		return QStringLiteral("a render range needs BOTH start_ticks and end_ticks ('%1' was "
			"given alone); a selection render is a span, not a start")
			.arg(hasBegin ? QStringLiteral("start_ticks") : QStringLiteral("end_ticks"));
	}
	*begin = args.value(QStringLiteral("start_ticks")).toInt();
	*end = args.value(QStringLiteral("end_ticks")).toInt();
	if (*begin < 0 || *end < 0)
	{
		return QStringLiteral("start_ticks and end_ticks are positions in the song, so they "
			"cannot be negative (got %1 and %2)").arg(*begin).arg(*end);
	}
	if (*end <= *begin)
	{
		return QStringLiteral("empty render range: start_ticks %1 is not before end_ticks %2")
			.arg(*begin).arg(*end);
	}
	return QString();
}

//! Runs the shipped CLI render path as a child process. The loudness report
//! (feature row 24) travels with it when the process-wide selection asks for
//! one: the child is a fresh process whose own ExportRenderSettings start at
//! the defaults, so a report that was turned on through
//! export.set_loudness_report would otherwise be silently absent from the file
//! the agent just rendered. Measure-only: the flag changes the report and the
//! sidecar, never the audio. The applied preset (feature row 70) and the render
//! range (row 71) travel the same way, as command-line arguments: the preset
//! through controlExportPresetRenderArgs (which carries the `-s <rate>` this
//! call used to pass as a literal), the range through --range-start/--range-end.
/*! Why a render failed, in the words the caller can act on.
 *
 *  The exit code says THAT it failed; the child's own closing words say WHY, and
 *  one of the two alone is not enough. The child's line is quoted when there is
 *  one and omitted when there is not - a child killed on timeout rarely gets to
 *  explain itself.
 */
QString renderFailureMessage(int exitCode, const QString& diagnostics)
{
	if (diagnostics.isEmpty())
	{
		return QStringLiteral("the render failed (exit %1); the session is unchanged").arg(exitCode);
	}
	return QStringLiteral("the render failed (exit %1): %2").arg(exitCode).arg(diagnostics);
}

//! The request for one render of \a projectPath into \a out (ControlRenderJob.h): the child writes a file
//! of this render's own (stagedRenderPath) beside the file `out` resolves to, and the finished one is
//! published there, so a render that does not finish normally leaves the caller's file exactly as it
//! was (cluster 5735). False, with the reason, when `out` cannot be resolved.
bool prepareCliRender(const QString& projectPath, const QString& out, const QString& formatName,
	const ControlExportPreset& settings, int rangeBegin, int rangeEnd, OutputSettings::ChannelMode channels,
	control::CliRenderRequest* request, QString* diagnostics)
{
	if (!resolveRenderTarget(out, &request->target))
	{
		*diagnostics = QStringLiteral("%1 is a chain of more than %2 symbolic links")
			.arg(out).arg(MaxRenderSymlinkHops);
		return false;
	}
	request->out = out;
	request->staged = stagedRenderPath(request->target, formatName);
	request->title = QObject::tr("Render %1").arg(QFileInfo(out).fileName());
	request->arguments = controlRenderCliArguments(projectPath, request->staged, formatName, settings, rangeBegin, rangeEnd);
	// 0.5.0 F7: only a surround render passes --channels, so a stereo child's command line is unchanged.
	if (channels == OutputSettings::ChannelMode::Surround)
	{
		request->arguments << QStringLiteral("--channels") << surroundexport::channelModeName(channels);
	}
	return true;
}

//! The blocking render every caller but render.render itself uses: the job, waited for here.
bool runCliRender(const QString& projectPath, const QString& out, const QString& formatName,
	const ControlExportPreset& settings, int rangeBegin, int rangeEnd, int* exitCode,
	QString* diagnostics, OutputSettings::ChannelMode channels = OutputSettings::ChannelMode::Stereo)
{
	control::CliRenderRequest request;
	*exitCode = -1;
	if (!prepareCliRender(projectPath, out, formatName, settings, rangeBegin, rangeEnd, channels, &request, diagnostics))
	{
		return false;
	}
	control::CliRenderOutcome seen;
	control::startCliRender(request, [&seen](const control::CliRenderOutcome& outcome) {
		seen = outcome;
		return ControlResult::success();
	})->wait();
	*exitCode = seen.exitCode;
	*diagnostics = seen.diagnostics;
	return seen.finished;
}

//! What render.render's reply is built from once its child has ended.
struct RenderReply
{
	QString out;
	QString formatName;
	ProjectRenderer::ExportFileFormat format;
	ControlExportPreset settings;
	OutputSettings::ChannelMode channels;
	int rangeBegin;
	int rangeEnd;
};

ControlResult renderSessionResult(const RenderReply& reply, const control::CliRenderOutcome& outcome);

ControlResult renderSession(const QJsonObject& args)
{
	QString out;
	QString formatName;
	ProjectRenderer::ExportFileFormat format = ProjectRenderer::ExportFileFormat::Wave;
	ControlExportPreset settings;
	OutputSettings::ChannelMode channels = OutputSettings::ChannelMode::Stereo;
	const QString invalid = parseRenderArgs(args, &out, &formatName, &format, &settings, &channels);
	if (!invalid.isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, invalid);
	}
	int rangeBegin = -1;
	int rangeEnd = -1;
	const QString badRange = parseRenderRange(args, &rangeBegin, &rangeEnd);
	if (!badRange.isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, badRange);
	}
	if (Engine::getSong()->isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("the session is empty: there is nothing to render"));
	}

	// Render through the same CLI path the product already ships
	// (`lmms render <file> -o <out>`), in a child process. Rendering in-process
	// would drive this instance's audio engine (ProjectRenderer calls
	// audioEngine()->startProcessing() / stopProcessing(), which owns the device
	// thread) and that leaves the running instance's event loop unable to quit
	// cleanly. The session is serialised first, so the render is the audio truth
	// of exactly the state an agent has built.
	const QString tempProject = renderTempProjectPath(QCoreApplication::applicationPid(),
		QDateTime::currentMSecsSinceEpoch());
	if (!Engine::getSong()->saveProjectFile(tempProject))
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("could not serialise the session for rendering"));
	}

	// Q050-518: the child is started here and waited for elsewhere (ControlRenderJob.h). Over the
	// socket the reply below is sent when the child ends and other connections are served meanwhile;
	// an in-process caller blocks for it as before. Either way it is the same reply.
	RenderReply reply{out, formatName, format, settings, channels, rangeBegin, rangeEnd};
	control::CliRenderRequest request;
	QString unresolved;
	if (!prepareCliRender(tempProject, out, formatName, settings, rangeBegin, rangeEnd, channels, &request, &unresolved))
	{
		QFile::remove(tempProject);
		return ControlResult::failure(ControlErrorKind::Refused, renderFailureMessage(-1, unresolved));
	}
	return control::deferReply(control::startCliRender(request,
		[reply, tempProject](const control::CliRenderOutcome& outcome) {
			QFile::remove(tempProject);
			return renderSessionResult(reply, outcome);
		}));
}

ControlResult renderSessionResult(const RenderReply& reply, const control::CliRenderOutcome& outcome)
{
	const QString& out = reply.out;
	const QString& formatName = reply.formatName;
	const ProjectRenderer::ExportFileFormat format = reply.format;
	const ControlExportPreset& settings = reply.settings;
	const OutputSettings::ChannelMode channels = reply.channels;
	const int rangeBegin = reply.rangeBegin;
	const int rangeEnd = reply.rangeEnd;

	QFileInfo info(out);
	if (!outcome.finished || outcome.exitCode != 0 || !info.exists() || info.size() == 0)
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			renderFailureMessage(outcome.exitCode, outcome.diagnostics));
	}

	QJsonObject result;
	result.insert(QStringLiteral("path"), out);
	result.insert(QStringLiteral("format"), formatName);
	result.insert(QStringLiteral("sample_rate"), static_cast<int>(settings.sampleRate));
	result.insert(QStringLiteral("bit_depth"),
		QString::fromLatin1(controlExportPresetBitDepthName(settings.bitDepth)));
	result.insert(QStringLiteral("stereo_mode"),
		QString::fromLatin1(controlExportPresetStereoModeName(settings.stereoMode)));
	result.insert(QStringLiteral("applied_preset"),
		ControlExportPresetSettings::activeName());
	controlInsertEncoderJson(&result, settings.options, formatName);
	result.insert(QStringLiteral("loop_repeats"), settings.options.loopRepeats);
	result.insert(QStringLiteral("as_loop"), settings.options.asLoop);
	result.insert(QStringLiteral("bytes"), static_cast<qint64>(info.size()));
	insertRenderChannels(result, channels);
	const bool wave = format == ProjectRenderer::ExportFileFormat::Wave;
	result.insert(QStringLiteral("frames"), wave ? wavFrameCount(out) : -1);
	// The range is reported back as it was applied, so a caller compares the
	// frames it got against the span it asked for without a second round trip.
	// `range` is null for a whole-project render, which is the render this
	// command has always been.
	if (rangeBegin >= 0)
	{
		QJsonObject range;
		range.insert(QStringLiteral("start_ticks"), rangeBegin);
		range.insert(QStringLiteral("end_ticks"), rangeEnd);
		range.insert(QStringLiteral("ticks"), rangeEnd - rangeBegin);
		result.insert(QStringLiteral("range"), range);
	}
	else
	{
		result.insert(QStringLiteral("range"), QJsonValue());
	}
	result.insert(QStringLiteral("sha256"), sha256OfFile(out));
	// Q050-089.2: the child renders offline, with no device - the hardware inserts that are on were bypassed.
	result.insert(QStringLiteral("hardware_inserts"), offlineHardwareInsertsJson());
	return ControlResult::success(result);
}

void registerRenderRender(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("render.render");
	cmd.group = QStringLiteral("render");
	cmd.verb = QStringLiteral("render");
	cmd.description = QStringLiteral("Render the current session to a file and return its hash "
		"(headless). Whole project by default; pass start_ticks and end_ticks TOGETHER to render "
		"only that span of the song (a selection), in which case the span is rendered exactly - "
		"no tail bar, and once unless `loop_repeats` says otherwise - and the reply reports the range and the frame "
		"count. The render is started with the export settings in force: the preset applied "
		"through export.preset_apply (sample rate, bit depth, stereo mode), or the render path's "
		"own defaults when none is applied. `bit_rate` (kbit/s, mp3 and ogg), `compression_level` (flac, 0 fastest to 8 smallest) "
		"set the encoder for this render, over the preset's; one the format has no use for is refused. `loop_repeats` plays "
		"the song's loop section, or the range given, that many times; `as_loop` leaves out the bar after the end that a "
		"whole-song render keeps for the tail. `channels`: 'stereo' (the default; a surround master is "
		"folded with the ITU-R BS.775 downmix) or 'surround' - one WAV channel per speaker of the "
		"surround master (6 for 5.1, 8 for 7.1, WAVE_FORMAT_EXTENSIBLE with its channel mask), refused "
		"on a stereo master, for a format other than wav, and with the loudness report on; the reply's "
		"`channels` and `channel_layout` say what the file holds. The render is OFFLINE (no audio device), so hardware "
		"inserts are bypassed and the dry signal is rendered: the reply's `hardware_inserts` says so (hardware "
		"'unavailable', `bypassed`, the inserts that are on); render.realtime plays the song through them. "
		"Runs in a CHILD process. The reply is sent when the child ends; OTHER connections are "
		"answered while it runs (the connection that sent it gets nothing else first), and the render is "
		"listed, with a cancel, in task.list and app.tasks (docs/RENDER-CHILD-WAIT.md).");
	QJsonObject properties{{QStringLiteral("out"), stringProperty()},
			{QStringLiteral("loop_repeats"), controlLoopRepeatsProperty()},
			{QStringLiteral("as_loop"), booleanProperty()},
			{QStringLiteral("format"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
				// BUILT-CAPABILITY list, not the format vocabulary: a build
				// without LAME/libvorbis must not advertise mp3/ogg
				// (BUG-RENDER-MP3).
				{QStringLiteral("enum"), renderableFormatNames()}}},
			{QStringLiteral("start_ticks"), tickProperty()},
			{QStringLiteral("end_ticks"), tickProperty()},
			{QStringLiteral("channels"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
				{QStringLiteral("enum"), QJsonArray::fromStringList(surroundexport::channelModeNames())}}}};
	controlAddEncoderProperties(&properties);
	cmd.argsSchema = objectSchema(properties, {QStringLiteral("out")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("path"), stringProperty()},
		{QStringLiteral("frames"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
		{QStringLiteral("sha256"), stringProperty()},
		{QStringLiteral("sample_rate"), integerProperty()},
		{QStringLiteral("bit_depth"), stringProperty()},
		{QStringLiteral("stereo_mode"), stringProperty()},
		{QStringLiteral("applied_preset"), stringProperty()},
		{QStringLiteral("bit_rate"), nullable(integerProperty())},
		{QStringLiteral("compression_level"), nullable(integerProperty())},
		{QStringLiteral("loop_repeats"), integerProperty()},
		{QStringLiteral("as_loop"), booleanProperty()},
		{QStringLiteral("range"), nullable(objectProperty())},
		{QStringLiteral("bytes"), numberProperty()},
		{QStringLiteral("format"), stringProperty()},
		{QStringLiteral("channels"), integerProperty()},
		{QStringLiteral("channel_layout"), stringProperty()},
		{QStringLiteral("hardware_inserts"), objectProperty()},
	});
	cmd.handler = [](const QJsonObject& args) { return renderSession(args); };
	registry.registerCommand(cmd);
}

} // namespace

QStringList controlRenderChildConfigArgs()
{
	const QString& file = ConfigManager::inst()->configFile();
	if (file.isEmpty()) { return {}; }
	return {QStringLiteral("-c"), file};
}

QStringList controlRenderCliArguments(const QString& project, const QString& out, const QString& format,
	const ControlExportPreset& settings, int rangeBegin, int rangeEnd)
{
	QStringList arguments{QStringLiteral("render"), project, QStringLiteral("-o"), out, QStringLiteral("-f"), format};
	arguments += controlExportPresetRenderArgs(settings);
	if (rangeBegin >= 0)
	{
		arguments << QStringLiteral("--range-start") << QString::number(rangeBegin)
			<< QStringLiteral("--range-end") << QString::number(rangeEnd);
	}
	if (ExportRenderSettings::loudnessReport())
	{
		arguments << QStringLiteral("--loudness-report");
	}
	// The child renders with this instance's settings, and keeps its files where this instance keeps them.
	arguments += controlRenderChildConfigArgs();
	return arguments;
}

QStringList controlInheritedConfigArguments(const QStringList& own)
{
	for (int i = 0; i + 1 < own.size(); ++i)
	{
		if (own.at(i) == QLatin1String("--config") || own.at(i) == QLatin1String("-c"))
		{
			return {QStringLiteral("-c"), own.at(i + 1)};
		}
	}
	return QStringList();
}

bool controlRenderProjectFile(const QString& project, const QString& out, int* exitCode)
{
	QString unused;
	const bool finished = runCliRender(project, out, QStringLiteral("wav"), ControlExportPresetSettings::effective(), -1, -1, exitCode, &unused);
	return finished && *exitCode == 0 && QFileInfo(out).size() > 0;
}

QStringList controlRenderableFormats()
{
	QStringList names;
	for (const QJsonValue& name : renderableFormatNames()) { names << name.toString(); }
	return names;
}

void registerProjectCommands(ControlRegistry& registry)
{
	registerRenderRender(registry);
	registerRenderRealtimeCommand(registry);  // Q050-089.2
	registerProjectFilesCommands(registry);
}

} // namespace lmms
