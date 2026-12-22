/*
 * ControlCommandsExport.cpp - the export.* (render settings) command group
 *                              (SPEC A11-A16).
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

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include "ControlExportPresetSupport.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ControlVocabulary.h"
#include "ExportDither.h"
#include "ExportDitherMode.h"
#include "ExportRenderSettings.h"
#include "SrcQuality.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

//! The four quality names, in the order the enum declares them, as the result
//! of export.get_settings reports them. Built from srcQualityName() so the
//! choice list and the parser cannot drift apart.
QJsonArray srcQualityChoices()
{
	QJsonArray choices;
	for (int i = 0; i <= static_cast<int>(SrcQuality::SincBest); ++i)
	{
		choices.append(QString::fromLatin1(srcQualityName(static_cast<SrcQuality>(i))));
	}
	return choices;
}

QString qualityWireName(SrcQuality quality)
{
	return QString::fromLatin1(srcQualityName(quality));
}

//! Parses a wire quality name. On failure @a message names the accepted names, taken from the
//! enum's own table so the refusal has no second list to drift against.
bool parseSrcQualityArg(const QString& requested, SrcQuality* parsed, QString* message)
{
	if (srcQualityFromName(requested.toLatin1().constData(), parsed)) { return true; }
	QStringList names;
	for (int i = 0; i <= static_cast<int>(SrcQuality::SincBest); ++i)
	{
		names << QString::fromLatin1(srcQualityName(static_cast<SrcQuality>(i)));
	}
	*message = QStringLiteral("unknown src_quality '%1'; expected one of %2").arg(requested, names.join(QStringLiteral(", ")));
	return false;
}

//! export.get_settings' payload, also used as the result half of the two
//! setters so a caller sees the new state without a second round trip.
QJsonObject exportSettingsJson()
{
	QJsonObject result;
	result.insert(QStringLiteral("dither"), ExportRenderSettings::dither());
	// The mode behind the switch (include/ExportDitherMode.h): noise shaping applies to
	// 16-bit renders; a 24-bit render of a noise-shaped request uses plain TPDF.
	result.insert(QStringLiteral("dither_mode"), ditherModeName(ExportRenderSettings::ditherMode()));
	result.insert(QStringLiteral("dither_mode_choices"), QJsonArray::fromStringList(ditherModeNames()));
	result.insert(QStringLiteral("src_quality"), qualityWireName(ExportRenderSettings::srcQuality()));
	result.insert(QStringLiteral("src_quality_choices"), srcQualityChoices());
	// The remembered Resampling choice (cluster gui-1211), which is NOT the quality the
	// converter pool is built for: the export dialog opens on it and hands it to its render.
	result.insert(QStringLiteral("src_quality_staged"), qualityWireName(ExportRenderSettings::stagedSrcQuality()));
	// Feature row 24: the render path's EBU R128 loudness report, which used to
	// be reachable only from the export dialog's checkbox and the CLI's
	// `--loudness-report` flag - the second half of the audit's complaint about
	// this feature. Read from the same process-wide holder the other two are.
	result.insert(QStringLiteral("loudness_report"), ExportRenderSettings::loudnessReport());
	// What the next mp3 / ogg / flac render is encoded with unless it names its own: the applied preset's, or the defaults.
	const ControlRenderOptions options = ControlExportPresetSettings::effective().options;
	result.insert(QStringLiteral("bit_rate"), options.bitRate != 0 ? options.bitRate : ControlRenderOptions::DefaultBitRate);
	result.insert(QStringLiteral("compression_level"),
		options.compressionLevel >= 0 ? options.compressionLevel : ControlRenderOptions::DefaultCompression);
	QJsonObject encoder;
	controlAddEncoderProperties(&encoder);
	result.insert(QStringLiteral("bit_rate_choices"), encoder.value(QStringLiteral("bit_rate")).toObject().value(QStringLiteral("enum")));
	result.insert(QStringLiteral("compression_level_max"), ControlRenderOptions::MaxCompression);
	return result;
}

//! exportSettingsJson()'s declaration, for every command that answers it: a setter adds its own `previous`.
QJsonObject exportSettingsProperties()
{
	return QJsonObject{
		{QStringLiteral("dither"), booleanProperty()},
		{QStringLiteral("dither_mode"), stringProperty()},
		{QStringLiteral("dither_mode_choices"), arrayProperty()},
		{QStringLiteral("src_quality"), stringProperty()},
		{QStringLiteral("src_quality_choices"), arrayProperty()},
		{QStringLiteral("src_quality_staged"), stringProperty()},
		{QStringLiteral("loudness_report"), booleanProperty()},
		{QStringLiteral("bit_rate"), integerProperty()},
		{QStringLiteral("bit_rate_choices"), arrayProperty()},
		{QStringLiteral("compression_level"), integerProperty()},
		{QStringLiteral("compression_level_max"), integerProperty()},
	};
}

/*! The A16 record of a REAL change to one of the three setters below, attached
 *  to its reply under the private __transaction key. A request that changed
 *  nothing attaches none, and that key is exactly what ControlRegistry's
 *  changedNothing() reads to decide the call recorded no transaction at all
 *  (cluster new-p9-36): recording one for a value the caller already had would
 *  advance the undo stack for nothing and, because
 *  ProjectJournal::addJournalAction clears the redo stack on every step it
 *  pushes, throw away a redo nobody used.
 */
void attachDitherTransaction(QJsonObject* result, bool changes, DitherMode previous)
{
	if (!changes) { return; }
	QJsonObject transaction;
	transaction.insert(QStringLiteral("before"),
		QJsonObject{{QStringLiteral("dither_mode"), ditherModeName(previous)}});
	transaction.insert(QStringLiteral("inverse"),
		QJsonObject{{QStringLiteral("op"), QStringLiteral("export.set_dither")},
			{QStringLiteral("args"),
				QJsonObject{{QStringLiteral("mode"), ditherModeName(previous)}}}});
	transaction.insert(QStringLiteral("reversible"), true);
	transaction.insert(QStringLiteral("mechanism"),
		QStringLiteral("action checkpoint: the recorded undo step restores the previous "
			"value, exactly as this command sets the new one"));
	result->insert(QStringLiteral("__transaction"), transaction);
}

void attachSrcQualityTransaction(QJsonObject* result, bool changes, SrcQuality previous)
{
	if (!changes) { return; }
	QJsonObject transaction;
	transaction.insert(QStringLiteral("before"),
		QJsonObject{{QStringLiteral("src_quality"), qualityWireName(previous)}});
	transaction.insert(QStringLiteral("inverse"),
		QJsonObject{{QStringLiteral("op"), QStringLiteral("export.set_src_quality")},
			{QStringLiteral("args"),
				QJsonObject{{QStringLiteral("src_quality"), qualityWireName(previous)}}}});
	transaction.insert(QStringLiteral("reversible"), true);
	transaction.insert(QStringLiteral("mechanism"),
		QStringLiteral("action checkpoint: the recorded undo step restores the previous "
			"converter selection, exactly as this command sets the new one"));
	result->insert(QStringLiteral("__transaction"), transaction);
}

void attachLoudnessTransaction(QJsonObject* result, bool changes, bool previous)
{
	if (!changes) { return; }
	QJsonObject transaction;
	transaction.insert(QStringLiteral("before"),
		QJsonObject{{QStringLiteral("loudness_report"), previous}});
	transaction.insert(QStringLiteral("inverse"),
		QJsonObject{{QStringLiteral("op"), QStringLiteral("export.set_loudness_report")},
			{QStringLiteral("args"),
				QJsonObject{{QStringLiteral("enabled"), previous}}}});
	transaction.insert(QStringLiteral("reversible"), true);
	transaction.insert(QStringLiteral("mechanism"),
		QStringLiteral("action checkpoint: the recorded undo step restores the previous "
			"selection, exactly as this command sets the new one"));
	result->insert(QStringLiteral("__transaction"), transaction);
}

void registerExportGetSettings(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("export.get_settings");
	cmd.group = QStringLiteral("export");
	cmd.verb = QStringLiteral("get_settings");
	cmd.description = QStringLiteral("Read the render settings that outlive one OutputSettings: whether "
		"the next export dithers, which sample-rate-conversion quality it resamples with, and "
		"whether it writes an EBU R128 loudness report beside its output. All three are "
		"OFF/DEFAULT unless something asked for otherwise - dither is off by default because "
		"this release's render-reproducibility claim depends on it, 'linear' is the converter "
		"every render the engine has produced so far used, and the loudness report is opt-in "
		"because it is a measurement, not a render choice. Read-only: no transaction is "
		"recorded. There is no interface for the first two; drive them through export.set_* "
		"(docs/KNOWN-LIMITATIONS.md). The loudness report has an interface - the export dialog's "
		"checkbox - and export.set_loudness_report drives the same value from here. `bit_rate` and `compression_level` are "
		"what the next mp3 or ogg, and flac, render is encoded with unless the render names its own: the applied preset's, or "
		"the defaults; `bit_rate_choices` and `compression_level_max` are what a render accepts.");
	cmd.argsSchema = objectSchema({});
	cmd.resultSchema = objectSchema(exportSettingsProperties());
	// A read of a process-wide value: it answers before an engine exists, which
	// is when an agent most needs to know what the next render will do.
	cmd.mutating = false;
	cmd.requiresEngine = false;
	cmd.handler = [](const QJsonObject&) {
		return ControlResult::success(exportSettingsJson());
	};
	registry.registerCommand(cmd);
}

void registerExportSetDither(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("export.set_dither");
	cmd.group = QStringLiteral("export");
	cmd.verb = QStringLiteral("set_dither");
	cmd.description = QStringLiteral("Choose the dither the integer export formats get. Pass `mode` - "
		"'off', 'tpdf' or 'noise_shaped' - or the original boolean `dither` (true = 'tpdf', false = "
		"'off'); one of the two is required, and a contradictory pair is refused. TPDF is applied by "
		"the WAV encoder immediately before quantisation, at the depth actually written (16- and "
		"24-bit; 32-bit float has no quantisation step and is left alone). 'noise_shaped' adds "
		"error-feedback noise shaping, which moves the requantisation noise out of the band hearing "
		"is most sensitive to; it applies to 16-bit renders, and a 24-bit render of it uses plain "
		"TPDF (libsndfile quantises 24-bit, so the error cannot be fed back). Every mode is "
		"DETERMINISTIC - seeded from a constant - so a dithered render is still reproducible. Off by "
		"default; choosing a dither changes the bytes of every subsequent render, which is the point. "
		"No RPDF: include/ExportDither.h says why.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("dither"), booleanProperty()},
		{QStringLiteral("mode"), enumProperty(ditherModeNames())},
	});
	QJsonObject reply = exportSettingsProperties();
	reply.insert(QStringLiteral("previous"), booleanProperty());
	reply.insert(QStringLiteral("previous_mode"), stringProperty());
	cmd.resultSchema = objectSchema(reply);
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		const DitherMode previous = ExportRenderSettings::ditherMode();
		const bool hasBool = args.contains(QStringLiteral("dither"));
		const bool hasMode = args.contains(QStringLiteral("mode"));
		if (!hasBool && !hasMode)
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("give 'mode' (off, tpdf, noise_shaped) or the boolean 'dither'"));
		}
		DitherMode requested = args.value(QStringLiteral("dither")).toBool() ? DitherMode::Tpdf : DitherMode::Off;
		if (hasMode) { ditherModeFromName(args.value(QStringLiteral("mode")).toString(), &requested); }
		if (hasBool && hasMode && args.value(QStringLiteral("dither")).toBool() != (requested != DitherMode::Off))
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("'dither' is %1 but 'mode' is '%2' - they contradict each other")
					.arg(args.value(QStringLiteral("dither")).toBool() ? QStringLiteral("true") : QStringLiteral("false"),
						ditherModeName(requested)));
		}

		// SPEC A16: the selection is a bounded scalar owned by a subsystem the
		// engine does not journal, so the inverse is a recorded undo STEP on the
		// engine's own stack - exactly the mechanism settings.set uses, and the
		// reason the class below is true_inverse rather than "not reversible".
		// A request for the mode already in force is a TRUE no-op: nothing
		// changed, so nothing is recorded, exactly as meter.arm answers a
		// repeated arm. Recording it anyway would advance the stack for nothing
		// and - because ProjectJournal::addJournalAction clears the redo stack on
		// every step it pushes - throw away a redo the caller had not used yet
		// (cluster new-p9-36).
		const bool changes = requested != previous;
		if (changes)
		{
			control::addUndoStep(
				[previous]() { ExportRenderSettings::setDitherMode(previous); },
				[requested]() { ExportRenderSettings::setDitherMode(requested); });
			ExportRenderSettings::setDitherMode(requested);
		}

		QJsonObject result = exportSettingsJson();
		result.insert(QStringLiteral("previous"), previous != DitherMode::Off);
		result.insert(QStringLiteral("previous_mode"), ditherModeName(previous));
		attachDitherTransaction(&result, changes, previous);
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerExportSetSrcQuality(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("export.set_src_quality");
	cmd.group = QStringLiteral("export");
	cmd.verb = QStringLiteral("set_src_quality");
	cmd.description = QStringLiteral("Choose the sample-rate-conversion converter the render resampler "
		"uses: 'linear' (the default, and the converter this engine has always used), "
		"'sinc_fastest', 'sinc_medium' or 'sinc_best' (libsamplerate's sinc converters, in "
		"increasing quality and cost). The choice reaches the resampler through "
		"Sample::play, so it governs every mismatch-rate source in the render, not just the "
		"export file. It takes effect at the next render; a render already in flight keeps "
		"the converter it started with.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("src_quality"), stringProperty()},
	}, {QStringLiteral("src_quality")});
	QJsonObject reply = exportSettingsProperties();
	reply.insert(QStringLiteral("previous"), stringProperty());
	cmd.resultSchema = objectSchema(reply);
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		const QString requested = args.value(QStringLiteral("src_quality")).toString();
		SrcQuality parsed = SrcQuality::Linear;
		QString message;
		if (!parseSrcQualityArg(requested, &parsed, &message))
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs, message);
		}

		const SrcQuality previous = ExportRenderSettings::srcQuality();
		// The same true no-op rule as export.set_dither beside it: a request for
		// the converter already selected changes nothing, so it records no undo
		// step and reports no transaction (cluster new-p9-36).
		const bool changes = parsed != previous;
		if (changes && !ExportRenderSettings::setSrcQuality(parsed))
		{
			return ControlResult::failure(ControlErrorKind::Busy,
				QStringLiteral("the requested SRC converter could not be created; the selection is still '%1'")
					.arg(qualityWireName(previous)));
		}
		if (changes)
		{
			control::addUndoStep(
				[previous]() { ExportRenderSettings::setSrcQuality(previous); },
				[parsed]() { ExportRenderSettings::setSrcQuality(parsed); });
		}

		QJsonObject result = exportSettingsJson();
		result.insert(QStringLiteral("previous"), qualityWireName(previous));
		attachSrcQualityTransaction(&result, changes, previous);
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerExportStageSrcQuality(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("export.stage_src_quality");
	cmd.group = QStringLiteral("export");
	cmd.verb = QStringLiteral("stage_src_quality");
	cmd.description = QStringLiteral("Remember the Resampling choice for the next export WITHOUT applying "
		"it: 'linear', 'sinc_fastest', 'sinc_medium' or 'sinc_best'. This is what the export dialog's "
		"Resampling combo runs. Unlike export.set_src_quality it does not reconfigure the engine's "
		"retained sample-rate converters (the whole realtime voice pool); it only stores the choice, "
		"reported as `src_quality_staged` by export.get_settings. The dialog hands the staged value "
		"to its render, which applies it for the render's lifetime and puts the previous converter "
		"selection back when it ends, so a Sinc-best choice is not left resident after the export.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("src_quality"), stringProperty()},
	}, {QStringLiteral("src_quality")});
	QJsonObject reply = exportSettingsProperties();
	reply.insert(QStringLiteral("previous"), stringProperty());
	cmd.resultSchema = objectSchema(reply);
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		SrcQuality requested = SrcQuality::Linear;
		QString message;
		if (!parseSrcQualityArg(args.value(QStringLiteral("src_quality")).toString(), &requested, &message))
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs, message);
		}
		const SrcQuality previous = ExportRenderSettings::stagedSrcQuality();
		control::addUndoStep(
			[previous]() { ExportRenderSettings::setStagedSrcQuality(previous); },
			[requested]() { ExportRenderSettings::setStagedSrcQuality(requested); });
		ExportRenderSettings::setStagedSrcQuality(requested);

		QJsonObject result = exportSettingsJson();
		result.insert(QStringLiteral("previous"), qualityWireName(previous));

		QJsonObject transaction;
		transaction.insert(QStringLiteral("before"),
			QJsonObject{{QStringLiteral("src_quality_staged"), qualityWireName(previous)}});
		transaction.insert(QStringLiteral("inverse"),
			QJsonObject{{QStringLiteral("op"), QStringLiteral("export.stage_src_quality")},
				{QStringLiteral("args"),
					QJsonObject{{QStringLiteral("src_quality"), qualityWireName(previous)}}}});
		transaction.insert(QStringLiteral("reversible"), true);
		transaction.insert(QStringLiteral("mechanism"),
			QStringLiteral("action checkpoint: the recorded undo step restores the previous staged "
				"selection, exactly as this command sets the new one"));
		result.insert(QStringLiteral("__transaction"), transaction);
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerExportSetLoudnessReport(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("export.set_loudness_report");
	cmd.group = QStringLiteral("export");
	cmd.verb = QStringLiteral("set_loudness_report");
	cmd.description = QStringLiteral("Turn the render path's EBU R128 loudness report on or off for "
		"the NEXT render (feature row 24 of docs/FEATURE-LIST-0.3.0.md, \"LUFS / loudness "
		"metering\"). With it on, the render measures every block it writes with the engine's "
		"BS.1770-4 meter (the same LufsMeter `meter.get_state` and `meter.measure_file` report "
		"through) and writes the report beside the output as <output>.loudness.txt - integrated "
		"LUFS, the loudest 3 s window, true peak in dBTP and the EBU R128 verdict against -23.0 "
		"LUFS-I +/- 0.5 LU and -1.0 dBTP. MEASURE-ONLY: the rendered audio is byte-identical "
		"whether the report is on or off (the tap reads the frames immediately before the file "
		"device writes them), which is why the default is off rather than on. The same value is "
		"the export dialog's \"Loudness report (EBU R128)\" checkbox and the CLI's "
		"--loudness-report flag; this verb is how an agent sets it. Reversible: control.undo "
		"restores the previous selection.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("enabled"), booleanProperty()},
	}, {QStringLiteral("enabled")});
	QJsonObject reply = exportSettingsProperties();
	reply.insert(QStringLiteral("previous"), booleanProperty());
	cmd.resultSchema = objectSchema(reply);
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		const bool previous = ExportRenderSettings::loudnessReport();
		const bool requested = args.value(QStringLiteral("enabled")).toBool();

		// SPEC A16: one bounded scalar owned by a subsystem the engine does not
		// journal, so the inverse is a recorded undo STEP on the engine's own
		// stack - the mechanism export.set_dither and export.set_src_quality use
		// beside it. A request holding the flag already in force changes nothing,
		// so it records nothing (cluster new-p9-36).
		const bool changes = requested != previous;
		if (changes)
		{
			control::addUndoStep(
				[previous]() { ExportRenderSettings::setLoudnessReport(previous); },
				[requested]() { ExportRenderSettings::setLoudnessReport(requested); });
			ExportRenderSettings::setLoudnessReport(requested);
		}

		QJsonObject result = exportSettingsJson();
		result.insert(QStringLiteral("previous"), previous);
		attachLoudnessTransaction(&result, changes, previous);
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

} // namespace

void registerExportCommands(ControlRegistry& registry)
{
	registerExportGetSettings(registry);
	registerExportSetDither(registry);
	registerExportSetSrcQuality(registry);
	registerExportStageSrcQuality(registry);
	// Feature row 24: the render-path loudness report, so the half of the
	// feature that only the export dialog's checkbox could reach is drivable
	// from the socket too.
	registerExportSetLoudnessReport(registry);
}

} // namespace lmms
