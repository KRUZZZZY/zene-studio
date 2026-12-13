/*
 * ScriptPackage.cpp - script package layout for the LMMS/Zene Lua API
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

#include "ScriptPackage.h"

#ifdef _WIN32
#include "ScriptImportWindows.h"
#endif

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>
#include <atomic>

namespace lmms
{
namespace ScriptPackages
{

namespace
{

//! `--! lmms-package <name> [<version>]` within the first 4 KB, outside
//! any string literal (cluster new-p12-230).
const QRegularExpression& manifestExpression()
{
	static const QRegularExpression expression(
		QStringLiteral("^--!\\s*lmms-package\\s+(\\S+)(?:\\s+(\\S+))?\\s*$"),
		QRegularExpression::MultilineOption);
	return expression;
}

//! The manifest window: the first 4 KB of the entry script. Counted in BYTES,
//! because 4 KB is a size of the file, not a number of characters: a manifest
//! that starts past byte 4096 is outside the window however few characters it
//! takes to get there.
constexpr int ManifestScanBytes = 4096;

/*! The window of \a bytes the manifest may live in.
 *
 *  \a sourceContinues says whether the source has more bytes behind \a bytes.
 *  When it does, the window is cut back to the last COMPLETE line: a line the
 *  window cuts through is not a declaration, and matching half of one would
 *  report a truncated name or version.
 */
QByteArray manifestWindow(QByteArray bytes, bool sourceContinues)
{
	if (bytes.size() > ManifestScanBytes)
	{
		bytes.truncate(ManifestScanBytes);
		sourceContinues = true;
	}
	if (!sourceContinues)
	{
		return bytes;
	}
	const int lastNewline = bytes.lastIndexOf('\n');
	return bytes.left(lastNewline + 1);
}

/*! Is the canonical path \a canonicalPath inside the scripts root?
 *
 *  \a canonicalRoot is the canonical path of the scripts root. A package must
 *  not escape the root through a symlink: a package directory outside the root
 *  would make the package's imports load from outside it. A path that could
 *  not be canonicalised (it does not exist) is not inside the root.
 */
bool isInsideRoot(const QString& canonicalPath, const QString& canonicalRoot)
{
	if (canonicalPath.isEmpty() || canonicalRoot.isEmpty())
	{
		return false;
	}
	if (canonicalPath == canonicalRoot)
	{
		return true;
	}
	QString prefix = canonicalRoot;
	if (!prefix.endsWith(QLatin1Char('/')))
	{
		prefix += QLatin1Char('/');
	}
	return canonicalPath.startsWith(prefix);
}

bool packageDirectoryIsInsideRoot(const QString& directory, const QString& rootPath,
								const QString& canonicalRoot)
{
#ifdef _WIN32
	return isInsideRoot(QFileInfo(directory).canonicalFilePath(), canonicalRoot)
			&& scriptimportwindows::directoryIsUnderRoot(directory, rootPath);
#else
	Q_UNUSED(rootPath);
	return isInsideRoot(QFileInfo(directory).canonicalFilePath(), canonicalRoot);
#endif
}

//! Bytes read from package entry scripts. A test seam (see
//! entryScriptBytesReadForTesting()), not part of the package format.
std::atomic<qint64> s_entryScriptBytesRead{0};

// cluster new-p12-230 helpers (each CCN-checked): mark positions inside a
// Lua string literal, so a `--!` line that is string CONTENT is never read
// as a declaration. Same lexer as ScriptApiVersion.cpp's header parser.
int levelledBracketLevel(const QString& head, int open)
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

int levelledEndAt(const QString& head, int content, int level)
{
	const QString closer = QStringLiteral("]") + QString(level, QLatin1Char('=')) + QLatin1Char(']');
	const int closeAt = head.indexOf(closer, content);
	return closeAt >= 0 ? closeAt + closer.size() : head.size();
}

int skipLuaComment(const QString& head, int at)
{
	const int level = levelledBracketLevel(head, at + 2);
	if (level >= 0)
	{
		return levelledEndAt(head, at + 2 + level + 2, level);
	}
	const int nl = head.indexOf(QLatin1Char('\n'), at + 2);
	const int cr = head.indexOf(QLatin1Char('\r'), at + 2);
	if (cr >= 0 && (nl < 0 || cr < nl)) { return cr + 1; }
	return nl >= 0 ? nl + 1 : head.size();
}

int skipQuotedString(const QString& head, int at, QVector<bool>& inString)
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

int skipLongBracket(const QString& head, int at, QVector<bool>& inString)
{
	const int level = levelledBracketLevel(head, at);
	if (level < 0)
	{
		return at + 1;
	}
	const int end = levelledEndAt(head, at + level + 2, level);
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
			i = skipLuaComment(head, i);
		}
		else if (c == QLatin1Char('"') || c == QLatin1Char('\''))
		{
			i = skipQuotedString(head, i, inString);
		}
		else if (c == QLatin1Char('['))
		{
			i = skipLongBracket(head, i, inString);
		}
		else
		{
			++i;
		}
	}
	return inString;
}

/*! \brief Parse a manifest out of the raw bytes of an entry script.
 *
 *  \a sourceContinues says whether more of the file follows \a bytes; the
 *  window is then cut back to the last complete line.
 */
ScriptPackage parseManifestBytes(const QByteArray& bytes, bool sourceContinues)
{
	ScriptPackage package;
	// cluster new-p12-230: the manifest is a comment, not string contents -
	// the sibling of the API-header fix in ScriptApiVersion.cpp. Only a
	// match outside any string literal is honoured; the 4 KB byte window,
	// its complete-line cut, placement, and name validation are unchanged.
	const QString head = QString::fromUtf8(manifestWindow(bytes, sourceContinues));
	const QVector<bool> inString = stringLiteralMask(head);
	auto matches = manifestExpression().globalMatch(head);
	QRegularExpressionMatch match;
	while (matches.hasNext())
	{
		match = matches.next();
		if (!inString[match.capturedStart(0)]) { break; }
		match = QRegularExpressionMatch();
	}
	if (!match.hasMatch())
	{
		return package;
	}
	const QString declaredName = match.captured(1);
	if (!isValidName(declaredName))
	{
		return package;
	}
	package.name = declaredName;
	package.version = match.captured(2);
	return package;
}

} // namespace

bool isValidName(const QString& name)
{
	if (name.isEmpty() || name.size() > 64)
	{
		return false;
	}
	// Lowercase letter first, then lowercase letters, digits, '_' or '-'.
	static const QRegularExpression expression(QStringLiteral("^[a-z][a-z0-9_-]*$"));
	return expression.match(name).hasMatch();
}

ScriptPackage parseManifest(const QString& source)
{
	// The limit is a limit on the BYTES of the source, so it is enforced on
	// the encoded bytes, before the text is decoded.
	const QByteArray bytes = source.toUtf8();
	return parseManifestBytes(bytes, bytes.size() > ManifestScanBytes);
}

QVector<ScriptPackage> scan(const QString& scriptsRoot)
{
	QVector<ScriptPackage> packages;
	if (scriptsRoot.isEmpty())
	{
		return packages;
	}

	const QDir root(scriptsRoot);
	// The root is canonicalised once, and every candidate is compared against
	// the real root: a package directory or entry script that is a symlink
	// out of the root is not a package of this root.
	const QString canonicalRoot = QFileInfo(root.absolutePath()).canonicalFilePath();
	const QStringList entries = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
	for (const QString& entry : entries)
	{
		if (!isValidName(entry))
		{
			continue;
		}
		const QString directory = root.absoluteFilePath(entry);
		if (!packageDirectoryIsInsideRoot(directory, root.absolutePath(), canonicalRoot))
		{
			continue;
		}
		const QString entryPath = QDir(directory).absoluteFilePath(
				QString::fromLatin1(EntryFileName));
		const QFileInfo entryInfo(entryPath);
		if (!entryInfo.isFile())
		{
			continue;
		}
		if (!isInsideRoot(entryInfo.canonicalFilePath(), canonicalRoot))
		{
			continue;
		}

		ScriptPackage package;
		package.name = entry;
		package.packageDir = directory;
		package.entryPath = entryPath;

		// The manifest is optional and may live in the entry script; a declared
		// name that disagrees with the directory is ignored rather than
		// trusted, because the directory is what a host lists and runs.
		QFile file(entryPath);
		if (file.open(QIODevice::ReadOnly))
		{
			// Only the manifest window is read: the manifest lives in the first
			// 4 KB, and an entry script may be arbitrarily large, so reading it
			// whole would make listing cost memory proportional to the file.
			const QByteArray head = file.read(ManifestScanBytes);
			s_entryScriptBytesRead.fetch_add(head.size(), std::memory_order_relaxed);
			const bool continues = file.size() > head.size();
			file.close();
			const ScriptPackage declared = parseManifestBytes(head, continues);
			if (declared.name == package.name)
			{
				package.version = declared.version;
			}
		}

		packages.append(package);
	}

	std::sort(packages.begin(), packages.end(),
			[](const ScriptPackage& a, const ScriptPackage& b) { return a.name < b.name; });
	return packages;
}

qint64 entryScriptBytesReadForTesting()
{
	return s_entryScriptBytesRead.load(std::memory_order_relaxed);
}

} // namespace ScriptPackages
} // namespace lmms
