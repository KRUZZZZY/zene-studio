/*
 * ControlRenderOptions.cpp - the options of one render its export preset need not state (see the header)
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio, derived from LMMS (https://lmms.io)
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

#include "ControlRenderOptions.h"

#include <algorithm>

#include <QJsonArray>

#include "AudioEngine.h"
#include "ControlVocabulary.h"
#include "OutputSettings.h"

namespace lmms
{

using namespace control;

namespace
{

bool takesBitRate(const QString& format) { return format == QLatin1String("mp3") || format == QLatin1String("ogg"); }
bool takesCompression(const QString& format) { return format == QLatin1String("flac"); }

bool offeredBitRate(int rate)
{
	return std::find(SUPPORTED_BITRATES.begin(), SUPPORTED_BITRATES.end(), rate) != SUPPORTED_BITRATES.end();
}

QString offeredBitRates()
{
	QStringList names;
	for (const int rate : SUPPORTED_BITRATES) { names << QString::number(rate); }
	return names.join(QStringLiteral(", "));
}

//! A flag's whole number within [low, high], or false.
bool numberOf(const char* text, int low, int high, int* value)
{
	bool ok = false;
	*value = QString::fromLocal8Bit(text).toInt(&ok);
	return ok && *value >= low && *value <= high;
}

} // namespace

QString controlEncoderRefusal(const ControlRenderOptions& options, const QString& format)
{
	if (options.bitRate != 0)
	{
		if (!format.isEmpty() && !takesBitRate(format))
		{
			return QStringLiteral("bit_rate is for mp3 and ogg: a %1 file has none").arg(format);
		}
		if (!offeredBitRate(options.bitRate))
		{
			return QStringLiteral("bit_rate %1 is not one of %2").arg(options.bitRate).arg(offeredBitRates());
		}
	}
	if (options.compressionLevel == -1) { return QString(); }
	if (!format.isEmpty() && !takesCompression(format))
	{
		return QStringLiteral("compression_level is for flac: a %1 file has none").arg(format);
	}
	if (options.compressionLevel < 0 || options.compressionLevel > ControlRenderOptions::MaxCompression)
	{
		return QStringLiteral("compression_level %1 is outside 0 to %2").arg(options.compressionLevel)
			.arg(ControlRenderOptions::MaxCompression);
	}
	return QString();
}

QString controlReadRenderOptions(const QJsonObject& args, const QString& format, ControlRenderOptions* options)
{
	if (!takesBitRate(format)) { options->bitRate = 0; }
	if (!takesCompression(format)) { options->compressionLevel = -1; }
	const auto read = [&args](const char* key, int otherwise) { return args.value(QLatin1String(key)).toInt(otherwise); };
	options->bitRate = read("bit_rate", options->bitRate);
	options->compressionLevel = read("compression_level", options->compressionLevel);
	options->loopRepeats = read("loop_repeats", options->loopRepeats);
	options->asLoop = args.value(QStringLiteral("as_loop")).toBool(options->asLoop);
	if (options->loopRepeats < 1 || options->loopRepeats > ControlRenderOptions::MaxLoopRepeats)
	{
		return QStringLiteral("loop_repeats %1 is outside 1 to %2").arg(options->loopRepeats).arg(ControlRenderOptions::MaxLoopRepeats);
	}
	return controlEncoderRefusal(*options, format);
}

QStringList controlRenderOptionArguments(const ControlRenderOptions& options)
{
	QStringList arguments;
	if (options.bitRate != 0) { arguments << QStringLiteral("-b") << QString::number(options.bitRate); }
	if (options.compressionLevel >= 0) { arguments << QStringLiteral("--compression") << QString::number(options.compressionLevel); }
	if (options.loopRepeats > 1) { arguments << QStringLiteral("--loop-repeats") << QString::number(options.loopRepeats); }
	if (options.asLoop) { arguments << QStringLiteral("--loop"); }
	return arguments;
}

void controlAddEncoderProperties(QJsonObject* properties)
{
	QJsonArray rates;
	for (const int rate : SUPPORTED_BITRATES) { rates.append(rate); }
	properties->insert(QStringLiteral("bit_rate"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")},
		{QStringLiteral("enum"), rates}});
	properties->insert(QStringLiteral("compression_level"), integerProperty(0, ControlRenderOptions::MaxCompression));
}

QJsonObject controlLoopRepeatsProperty() { return integerProperty(1, ControlRenderOptions::MaxLoopRepeats); }

void controlInsertEncoderJson(QJsonObject* result, const ControlRenderOptions& options, const QString& format)
{
	const int rate = options.bitRate != 0 ? options.bitRate : ControlRenderOptions::DefaultBitRate;
	const int level = options.compressionLevel >= 0 ? options.compressionLevel : ControlRenderOptions::DefaultCompression;
	result->insert(QStringLiteral("bit_rate"), takesBitRate(format) ? QJsonValue(rate) : QJsonValue());
	result->insert(QStringLiteral("compression_level"), takesCompression(format) ? QJsonValue(level) : QJsonValue());
}

bool readRenderOptionFlag(int argc, char** argv, int* i, OutputSettings* settings, int* loopRepeats, QString* error)
{
	const QLatin1String flag(argv[*i]);
	const bool compression = flag == QLatin1String("--compression");
	if (!compression && flag != QLatin1String("--loop-repeats")) { return false; }
	++*i;
	int value = 0;
	const bool usable = *i < argc && (compression ? numberOf(argv[*i], 0, ControlRenderOptions::MaxCompression, &value)
		: numberOf(argv[*i], 1, ControlRenderOptions::MaxLoopRepeats, &value));
	if (!usable)
	{
		*error = compression ? QStringLiteral("--compression takes a FLAC level from 0 to %1").arg(ControlRenderOptions::MaxCompression)
			: QStringLiteral("--loop-repeats takes a count from 1 to %1").arg(ControlRenderOptions::MaxLoopRepeats);
	}
	else if (compression) { settings->setCompressionLevel(static_cast<double>(value) / ControlRenderOptions::MaxCompression); }
	else { *loopRepeats = value; }
	return true;
}

} // namespace lmms
