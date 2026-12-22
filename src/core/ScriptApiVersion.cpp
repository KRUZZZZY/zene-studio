/*
 * ScriptApiVersion.cpp - build-time version of the LMMS/Zene Lua scripting API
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

#include "ScriptApiVersion.h"

// The class whose members are defined below, and the string/QRegularExpression
// pieces parseVersionHeader() reads the header with.
#include "ScriptEngine.h"

#include <QRegularExpression>
#include <QStringList>

namespace lmms
{
namespace ScriptApi
{

QString version()
{
	return QString::fromLatin1(ZENE_LUA_API_MAJOR_MINOR_STRING);
}

QString fullVersion()
{
	return QString::fromLatin1(ZENE_LUA_API_VERSION_STRING);
}

int major()
{
	return ZENE_LUA_API_VERSION_MAJOR;
}

int minor()
{
	return ZENE_LUA_API_VERSION_MINOR;
}

QString stability()
{
	// The promise (or lack of one) for this API generation. See
	// docs/LUA-COMPATIBILITY-POLICY.md: v0 carries no stability promise, and a
	// script that wants to depend on more must wait for v1.
	return QStringLiteral("v0-unstable");
}

} // namespace ScriptApi

/*! \brief The `--! zene-api <major>.<minor>` header's parser and
 *  compatibility check.
 *
 * These two are ScriptEngine members, and they live here because this is
 * the Lua API VERSION's translation unit: the number they compare against
 * is this file's own. Moved verbatim out of ScriptEngine.cpp, whose size
 * the 500-line ratchet grandfathers at 880 lines - the file may not grow
 * for code that belongs to the version it is compared against
 * (tests/file-length-gate.sh).
 */
namespace
{

// cluster new-p12-230 helpers (each CCN-checked): mark which positions of
// \a head lie inside a Lua string literal, so a `--!` line that is string
// CONTENT is never read as a declaration. Comments are skipped whole;
// quoted strings honour backslash escapes; [=*[ strings are levelled.

int levelledBracket(const QString& head, int open)
{
	if (open >= head.size() || head.at(open) != QLatin1Char('[')) { return -1; }
	int j = open + 1;
	int lvl = 0;
	while (j < head.size() && head.at(j) == QLatin1Char('='))
	{
		++lvl;
		++j;
	}
	return (j < head.size() && head.at(j) == QLatin1Char('[')) ? lvl : -1;
}

int levelledEnd(const QString& head, int content, int level)
{
	const QString closer = QStringLiteral("]") + QString(level, QLatin1Char('=')) + QLatin1Char(']');
	const int closeAt = head.indexOf(closer, content);
	return closeAt >= 0 ? closeAt + closer.size() : head.size();
}

int skipComment(const QString& head, int at)
{
	const int level = levelledBracket(head, at + 2);
	if (level >= 0)
	{
		const int content = at + 2 + level + 2;
		return levelledEnd(head, content, level);
	}
	const int nl = head.indexOf(QLatin1Char('\n'), at + 2);
	const int cr = head.indexOf(QLatin1Char('\r'), at + 2);
	if (cr >= 0 && (nl < 0 || cr < nl)) { return cr + 1; }
	return nl >= 0 ? nl + 1 : head.size();
}

int skipQuoted(const QString& head, int at, QVector<bool>& inString)
{
	const QChar quote = head.at(at);
	int j = at + 1;
	while (j < head.size())
	{
		inString[j] = true;
		if (head.at(j) == QLatin1Char('\\'))
		{
			if (j + 1 < head.size())
			{
				inString[j + 1] = true;
			}
			j += 2;
			continue;
		}
		if (head.at(j) == quote)
		{
			return j + 1;
		}
		++j;
	}
	return j;
}

int skipLongString(const QString& head, int at, QVector<bool>& inString)
{
	const int level = levelledBracket(head, at);
	if (level < 0)
	{
		return at + 1;
	}
	const int end = levelledEnd(head, at + level + 2, level);
	for (int k = at; k < end; ++k)
	{
		inString[k] = true;
	}
	return end;
}

QVector<bool> stringLiteralMask(const QString& head)
{
	QVector<bool> inString(head.size(), false);
	int i = 0;
	while (i < head.size())
	{
		const QChar c = head.at(i);
		if (c == QLatin1Char('-') && i + 1 < head.size() && head.at(i + 1) == QLatin1Char('-'))
		{
			i = skipComment(head, i);
		}
		else if (c == QLatin1Char('"') || c == QLatin1Char('\''))
		{
			i = skipQuoted(head, i, inString);
		}
		else if (c == QLatin1Char('['))
		{
			i = skipLongString(head, i, inString);
		}
		else
		{
			++i;
		}
	}
	return inString;
}

} // namespace

QString ScriptEngine::parseVersionHeader(const QString& source)
{
	// cluster new-p12-230: the header is a comment, not string contents.
	// Only a match outside any string literal is honoured; the 4 KB
	// window and placement outside strings are unchanged.
	static const QRegularExpression header(
		QStringLiteral("^--!\\s*(?:zene|lmms)-api\\s+(\\d+\\.\\d+)\\s*$"),
		QRegularExpression::MultilineOption);
	const QString head = source.left(4096);
	const QVector<bool> inString = stringLiteralMask(head);
	auto matches = header.globalMatch(head);
	while (matches.hasNext())
	{
		const auto match = matches.next();
		if (!inString[match.capturedStart(0)]) { return match.captured(1); }
	}
	return QString();
}


bool ScriptEngine::isCompatibleVersion(const QString& version, QString* reason)
{
	const QStringList parts = version.split(QLatin1Char('.'));
	if (parts.size() != 2)
	{
		if (reason != nullptr)
		{
			*reason = QStringLiteral("malformed version '%1'").arg(version);
		}
		return false;
	}
	bool okMajor = false;
	bool okMinor = false;
	const int major = parts[0].toInt(&okMajor);
	const int minor = parts[1].toInt(&okMinor);
	if (!okMajor || !okMinor)
	{
		if (reason != nullptr)
		{
			*reason = QStringLiteral("malformed version '%1'").arg(version);
		}
		return false;
	}
	if (major != ScriptApi::major())
	{
		if (reason != nullptr)
		{
			*reason = QStringLiteral("API major version %1 is not supported by this build"
					" (implements %2)").arg(major).arg(ScriptApi::version());
		}
		return false;
	}
	if (minor > ScriptApi::minor())
	{
		if (reason != nullptr)
		{
			*reason = QStringLiteral("API version %1.%2 is newer than this build supports"
					" (%3)").arg(major).arg(minor).arg(ScriptApi::version());
		}
		return false;
	}
	return true;
}

} // namespace lmms
