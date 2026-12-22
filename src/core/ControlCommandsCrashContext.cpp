/*
 * ControlCommandsCrashContext.cpp - the crash context crash.list_reports adds to a report entry
 *
 * Q050-224.4. The handler writes the thread id, the fault address, the frame
 * addresses and the module rows into the report file; crash.list_reports hands the
 * same facts to an agent through the registered, read-only command (the GUI's
 * Help > Crash reports reads that command too). Parsing is
 * crashreporter::parseReportContext (include/CrashReporterContext.h), the one
 * reader of the format, so this file only chooses the wire shape.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio (an LMMS-derived product); it is derived
 * from LMMS - https://lmms.io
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

#include "ControlCommandsCrashContext.h"

#include <QByteArray>
#include <QFile>
#include <QJsonArray>
#include <QString>

#include "CrashReporterModules.h"

namespace lmms
{

namespace
{

//! Room for a full report plus the three lines the resolution pass appends.
constexpr qint64 kReadLimit = qint64(crashreporter::kMaxResolvableReportBytes) + 512;

QString text(const std::string& value) { return QString::fromStdString(value); }

QString hex(unsigned long long value)
{
	return QStringLiteral("0x%1").arg(value, 0, 16);
}

//! A thread or process id is a small integer in practice; one past 2^53 would
//! not survive a JSON number, so it is carried as decimal text instead.
QJsonValue idValue(unsigned long long value)
{
	constexpr unsigned long long exact = 1ULL << 53;
	if (value <= exact) { return QJsonValue(qint64(value)); }
	return QJsonValue(QString::number(value));
}

QJsonObject frameJson(const crashreporter::ReportFrame& frame)
{
	QJsonObject out;
	out.insert(QStringLiteral("index"), frame.index);
	out.insert(QStringLiteral("address"), hex(frame.address));
	out.insert(QStringLiteral("attributed"), frame.attributed);
	out.insert(QStringLiteral("module"), text(frame.module));
	out.insert(QStringLiteral("module_path"), text(frame.modulePath));
	out.insert(QStringLiteral("offset"), frame.attributed ? hex(frame.offset) : QString());
	return out;
}

QJsonObject moduleJson(const crashreporter::ReportModule& module)
{
	QJsonObject out;
	out.insert(QStringLiteral("start"), hex(module.start));
	out.insert(QStringLiteral("end"), hex(module.end));
	out.insert(QStringLiteral("bias"), hex(module.bias));
	out.insert(QStringLiteral("path"), text(module.path));
	return out;
}

} // namespace

QJsonObject crashContextJson(const crashreporter::ReportContext& context)
{
	QJsonArray frames;
	for (const crashreporter::ReportFrame& frame : context.frames) { frames.append(frameJson(frame)); }
	QJsonArray modules;
	for (const crashreporter::ReportModule& module : context.modules) { modules.append(moduleJson(module)); }

	QJsonObject out;
	out.insert(QStringLiteral("context_parsed"), context.parsed);
	out.insert(QStringLiteral("signal"), context.signal);
	out.insert(QStringLiteral("signal_name"), text(context.signalName));
	out.insert(QStringLiteral("fault_address"), hex(context.faultAddress));
	out.insert(QStringLiteral("program_counter"), hex(context.programCounter));
	out.insert(QStringLiteral("thread_id"), idValue(context.threadId));
	out.insert(QStringLiteral("process_id"), idValue(context.processId));
	out.insert(QStringLiteral("time_unix"), idValue(context.unixTime));
	out.insert(QStringLiteral("version"), text(context.version));
	out.insert(QStringLiteral("platform"), text(context.platform));
	out.insert(QStringLiteral("compiler"), text(context.compiler));
	out.insert(QStringLiteral("project"), text(context.project));
	out.insert(QStringLiteral("frames"), frames);
	out.insert(QStringLiteral("frame_count"), frames.size());
	out.insert(QStringLiteral("modules"), modules);
	out.insert(QStringLiteral("module_count"), modules.size());
	out.insert(QStringLiteral("resolved"), context.resolved);
	return out;
}

QJsonObject crashContextJsonForFile(const std::string& path)
{
	QFile file(text(path));
	QByteArray head;
	if (file.open(QIODevice::ReadOnly)) { head = file.read(kReadLimit); }
	return crashContextJson(crashreporter::parseReportContext(head.toStdString()));
}

} // namespace lmms
