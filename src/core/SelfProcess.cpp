/*
 * SelfProcess.cpp - starting this binary as a child of itself, with the instance's --config (see SelfProcess.h).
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


#include "SelfProcess.h"

#include <QCoreApplication>
#include <QProcess>
#include <QProcessEnvironment>

#include "ControlExportPresetSupport.h"

namespace lmms
{

namespace
{

bool namesConfig(const QStringList& arguments)
{
	return arguments.contains(QStringLiteral("-c")) || arguments.contains(QStringLiteral("--config"));
}

QString shellQuoted(const QString& word)
{
	QString quoted = word;
	quoted.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
	return QLatin1Char('\'') + quoted + QLatin1Char('\'');
}

} // namespace

QStringList selfChildArguments(QStringList arguments)
{
	if (!namesConfig(arguments)) { arguments += controlInheritedConfigArguments(QCoreApplication::arguments()); }
	return arguments;
}

const char* selfChildEnvironmentName() { return "ZENE_SELF_CHILD"; }

bool isSelfChild() { return qgetenv(selfChildEnvironmentName()) == "1"; }

void startSelfChild(QProcess& process, const QStringList& arguments)
{
	// The caller's environment if it set one, this process's otherwise - plus the mark.
	QProcessEnvironment environment = process.processEnvironment();
	if (environment.isEmpty()) { environment = QProcessEnvironment::systemEnvironment(); }
	environment.insert(QString::fromLatin1(selfChildEnvironmentName()), QStringLiteral("1"));
	process.setProcessEnvironment(environment);
	process.start(QCoreApplication::applicationFilePath(), selfChildArguments(arguments));
}

QString selfChildConfigShellArguments()
{
	QStringList words;
	for (const QString& word : controlInheritedConfigArguments(QCoreApplication::arguments())) { words << shellQuoted(word); }
	return words.join(QLatin1Char(' '));
}

} // namespace lmms
