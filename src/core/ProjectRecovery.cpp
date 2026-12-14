/*
 * ProjectRecovery.cpp - see ProjectRecovery.h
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

#include "ProjectRecovery.h"

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace lmms
{

namespace ProjectRecovery
{

namespace
{

//! Identity sidecar format version. A sidecar this build does not understand is
//! treated as absent (the recovery file is then offered as upstream would).
constexpr int IdentityVersion = 1;

const QString VersionKey = QStringLiteral("version");
const QString ProjectKey = QStringLiteral("project");
const QString SavedKey = QStringLiteral("savedUTC");
//! The project path, percent-encoded UTF-8, so a newline, a carriage return or edge
//! whitespace in a file name cannot be split or trimmed by the line parser. Older
//! builds wrote the raw path under ProjectKey; that is still read as before.
const QString ProjectEncodedKey = QStringLiteral("projectPct");

//! A path as it is compared for "same project": absolute, cleaned, with symlinks
//! NOT resolved (the file may not exist, and a recovery must never be refused
//! because of a link: pathsResolveToTheSameFile() answers the link question).
//! The case rule is applied on top of it, by sameUnderRule().
QString comparablePath(const QString& path)
{
	if (path.isEmpty()) { return QString(); }
	return QFileInfo(path).absoluteFilePath();
}

//! True when the two already-comparable paths name the same file under \a rule.
//! A file system that compares names case-insensitively has ONE file behind
//! `C:\Music\Song.mmp` and `c:\music\song.mmp`, so comparing the strings
//! case-sensitively invents two projects where the file system sees one.
bool sameUnderRule(const QString& left, const QString& right, PathCase rule)
{
	return rule == PathCase::Insensitive
			? QString::compare(left, right, Qt::CaseInsensitive) == 0
			: left == right;
}

//! One non-blank, non-comment `key=value` line of an identity sidecar.
struct IdentityField
{
	QString key;
	QString value;
	bool present = false;
};

//! Split a sidecar line. Only the FIRST '=' separates key from value, so a
//! Windows path or a filename containing '=' survives.
IdentityField splitIdentityField(const QString& rawLine)
{
	IdentityField field;

	const QString line = rawLine.trimmed();
	if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) { return field; }

	const int eq = line.indexOf(QLatin1Char('='));
	if (eq <= 0) { return field; }

	field.key = line.left(eq);
	field.value = line.mid(eq + 1);
	field.present = true;
	return field;
}

//! Fold one field into the parse in progress. False = malformed sidecar.
bool applyIdentityField(const IdentityField& field, int& version, bool& sawVersion,
					QString& project, bool& sawSaved, QDateTime& savedAtUtc)
{
	if (field.key == VersionKey)
	{
		bool ok = false;
		version = field.value.toInt(&ok);
		if (!ok) { return false; }
		sawVersion = true;
	}
	else if (field.key == ProjectKey) { project = field.value; }
	else if (field.key == ProjectEncodedKey)
	{
		project = QString::fromUtf8(QByteArray::fromPercentEncoding(field.value.toUtf8()));
	}
	else if (field.key == SavedKey)
	{
		const QDateTime parsed = QDateTime::fromString(field.value, Qt::ISODate);
		if (!parsed.isValid()) { return false; }
		savedAtUtc = parsed.toUTC();
		sawSaved = true;
	}
	return true;
}

//! True when the recovery names a project other than the one being opened,
//! compared under the file system's case rule. The same file reached through a
//! symlink IS that one project, not another: a link is not a copy, and refusing
//! its recovery hides the crashed session's unsaved work.
bool namesAnotherProject(const RecoveryInfo& recovery, const QString& projectBeingOpened,
						 PathCase rule)
{
	const QString wanted = comparablePath(projectBeingOpened);
	if (wanted.isEmpty()) { return false; }
	if (sameUnderRule(wanted, comparablePath(recovery.sourceProject), rule)) { return false; }
	return !pathsResolveToTheSameFile(projectBeingOpened, recovery.sourceProject);
}

//! True when both files carry a comparable modification time and the recovery
//! is STRICTLY older: the project on disk already holds more, so recovering
//! would go backwards.
bool recoveryIsOlderThanTheProject(const RecoveryInfo& recovery)
{
	return recovery.sourceProjectExists && recovery.fileModified.isValid()
			&& recovery.sourceProjectModified.isValid()
			&& recovery.fileModified < recovery.sourceProjectModified;
}

//! True when the two comparable modification times are EQUAL. Equality cannot
//! order the two writes: a file system whose timestamps are coarser than the
//! writes (whole seconds, or two) stamps a save and the autosave that followed
//! it with the same instant, so equality is uncertainty, not proof of staleness.
bool stampsCannotOrderTheWrites(const RecoveryInfo& recovery)
{
	return recovery.sourceProjectExists && recovery.fileModified.isValid()
			&& recovery.sourceProjectModified.isValid()
			&& recovery.fileModified == recovery.sourceProjectModified;
}

} // namespace

QString recoveryInfoPath(const QString& recoveryFile)
{
	return recoveryFile + QStringLiteral(".info");
}

bool readRecoveryIdentityText(const QString& sidecarPath, QString& text)
{
	QFile sidecar(sidecarPath);
	if (!sidecar.open(QIODevice::ReadOnly | QIODevice::Text)) { return false; }
	// One byte past the bound tells "at most the bound" from "over it" without
	// reading the rest of the file into memory.
	const QByteArray bytes = sidecar.read(MaxRecoveryIdentityBytes + 1);
	if (bytes.size() > MaxRecoveryIdentityBytes) { return false; }
	text = QString::fromUtf8(bytes);
	return true;
}

const char* recoveryVerdictName(RecoveryVerdict verdict)
{
	switch (verdict)
	{
		case RecoveryVerdict::NotPresent:   return "NotPresent";
		case RecoveryVerdict::Empty:        return "Empty";
		case RecoveryVerdict::Stale:        return "Stale";
		case RecoveryVerdict::OtherProject: return "OtherProject";
		case RecoveryVerdict::Offer:        return "Offer";
	}
	return "?";
}

QString formatRecoveryIdentity(const QString& sourceProject, const QDateTime& savedAtUtc)
{
	QString text;
	text += QStringLiteral("# zene-studio autosave identity - a side file, never part of a project\n");
	text += VersionKey + QStringLiteral("=") + QString::number(IdentityVersion) + QStringLiteral("\n");
	// Percent-encoded: a path may hold '=', a newline or edge whitespace, none of
	// which survive the line-based parse raw. '/' stays readable.
	const QByteArray encoded = sourceProject.toUtf8().toPercentEncoding("/");
	text += ProjectEncodedKey + QStringLiteral("=") + QString::fromLatin1(encoded)
			+ QStringLiteral("\n");
	text += SavedKey + QStringLiteral("=") + savedAtUtc.toUTC().toString(Qt::ISODate) + QStringLiteral("\n");
	return text;
}

bool parseRecoveryIdentity(const QString& text, QString& sourceProject, QDateTime& savedAtUtc)
{
	int version = 0;
	bool sawVersion = false;
	bool sawSaved = false;
	QString project;

	for (const QString& rawLine : text.split(QLatin1Char('\n')))
	{
		const IdentityField field = splitIdentityField(rawLine);
		if (!field.present) { continue; }
		if (!applyIdentityField(field, version, sawVersion, project, sawSaved, savedAtUtc))
		{
			return false;
		}
	}

	if (!sawVersion || version != IdentityVersion || !sawSaved) { return false; }

	sourceProject = project;
	return true;
}

RecoveryInfo readRecoveryInfo(const QString& recoveryFile)
{
	RecoveryInfo info;

	const QFileInfo recovery(recoveryFile);
	info.fileExists = recovery.exists() && recovery.isFile();
	if (!info.fileExists) { return info; }

	info.fileSize = recovery.size();
	info.fileModified = recovery.lastModified().toUTC();

	QString identityText;
	if (readRecoveryIdentityText(recoveryInfoPath(recoveryFile), identityText))
	{
		QString sourceProject;
		QDateTime savedAtUtc;
		if (parseRecoveryIdentity(identityText, sourceProject, savedAtUtc))
		{
			info.hasIdentity = true;
			info.sourceProject = sourceProject;

			if (!sourceProject.isEmpty())
			{
				const QFileInfo source(sourceProject);
				info.sourceProjectExists = source.exists() && source.isFile();
				if (info.sourceProjectExists)
				{
					info.sourceProjectModified = source.lastModified().toUTC();
				}
			}
		}
	}

	return info;
}

bool writeRecoveryIdentity(const QString& recoveryFile, const QString& sourceProject,
						const QDateTime& savedAtUtc)
{
	// QSaveFile: a crash mid-write leaves the previous sidecar (or none) rather
	// than a half-written one, and the recovery project file itself is untouched.
	QSaveFile sidecar(recoveryInfoPath(recoveryFile));
	if (!sidecar.open(QIODevice::WriteOnly | QIODevice::Text)) { return false; }

	const QByteArray payload =
		formatRecoveryIdentity(sourceProject, savedAtUtc).toUtf8();
	if (sidecar.write(payload) != payload.size())
	{
		sidecar.cancelWriting();
		return false;
	}

	return sidecar.commit();
}

bool removeRecovery(const QString& recoveryFile)
{
	QFile::remove(recoveryInfoPath(recoveryFile));
	QFile::remove(recoveryFile);
	return !QFileInfo::exists(recoveryFile);
}

PathCase platformPathCase()
{
	const QString overridden = qEnvironmentVariable("ZENE_PATH_CASE").trimmed();
	if (overridden.compare(QLatin1String("insensitive"), Qt::CaseInsensitive) == 0)
	{
		return PathCase::Insensitive;
	}
	if (overridden.compare(QLatin1String("sensitive"), Qt::CaseInsensitive) == 0)
	{
		return PathCase::Sensitive;
	}
#ifdef Q_OS_WIN
	// NTFS, FAT and exFAT compare names case-insensitively: `C:\Music\Song.mmp`
	// and `c:\music\song.mmp` are ONE file, so the recovery of one is the recovery
	// of the other.
	return PathCase::Insensitive;
#else
	// POSIX: `Song.mmp` and `song.mmp` are two directory entries. Folding case here
	// would offer ANOTHER project's unsaved work as this one's - the one thing the
	// identity check exists to prevent - so a case-insensitive volume (fat, cifs, a
	// macOS volume) names itself through ZENE_PATH_CASE instead.
	return PathCase::Sensitive;
#endif
}

bool sameProjectPath(const QString& left, const QString& right, PathCase rule)
{
	const QString leftPath = comparablePath(left);
	const QString rightPath = comparablePath(right);
	if (leftPath.isEmpty() || rightPath.isEmpty()) { return false; }
	return sameUnderRule(leftPath, rightPath, rule);
}

//! Both files exist and are ONE file once symlinks are resolved. A path that
//! does not exist has no canonical form, so it is the same file as nothing here
//! and the caller's text comparison stays the answer for it.
bool pathsResolveToTheSameFile(const QString& a, const QString& b)
{
	const QString canonicalA = QFileInfo(a).canonicalFilePath();
	if (canonicalA.isEmpty()) { return false; }
	const QString canonicalB = QFileInfo(b).canonicalFilePath();
	return !canonicalB.isEmpty() && sameUnderRule(canonicalA, canonicalB, platformPathCase());
}

RecoveryDecision decideRecovery(const RecoveryInfo& recovery, const QString& projectBeingOpened)
{
	RecoveryDecision decision;

	if (!recovery.fileExists)
	{
		decision.verdict = RecoveryVerdict::NotPresent;
		decision.detail = QStringLiteral("no recovery file");
		return decision;
	}

	if (recovery.fileSize <= 0)
	{
		decision.verdict = RecoveryVerdict::Empty;
		decision.detail = QStringLiteral("recovery file is empty (truncated write)");
		return decision;
	}

	if (recovery.hasIdentity && !recovery.sourceProject.isEmpty())
	{
		decision.projectLabel = QFileInfo(recovery.sourceProject).fileName();

		// 1. A recovery of a DIFFERENT project must never be offered as the
		//    recovery of the project this launch asked to open. The file system's
		//    case rule decides whether two spellings name that one file: on a
		//    case-insensitive file system they do, and refusing there throws the
		//    crashed session's unsaved work away for a spelling difference.
		if (namesAnotherProject(recovery, projectBeingOpened, platformPathCase()))
		{
			decision.verdict = RecoveryVerdict::OtherProject;
			decision.detail = QStringLiteral("recovery belongs to '%1', not to '%2'")
								.arg(decision.projectLabel,
									comparablePath(projectBeingOpened));
			return decision;
		}

		// 2. A recovery file OLDER than the project file it came from is stale:
		//    the project on disk already holds more, so recovering would go
		//    backwards.
		if (recoveryIsOlderThanTheProject(recovery))
		{
			decision.verdict = RecoveryVerdict::Stale;
			decision.detail = QStringLiteral("recovery of '%1' is older than the saved project "
										"(%2 < %3)")
										.arg(decision.projectLabel,
											recovery.fileModified.toString(Qt::ISODate),
											recovery.sourceProjectModified.toString(Qt::ISODate));
			return decision;
		}

		// 3. EQUAL stamps do not establish which write came later, so equality is
		//    uncertainty, not staleness: a save and the autosave that followed it
		//    land in the same timestamp interval whenever the clock the file system
		//    stamps with is coarser than the two writes. Discarding on equality
		//    would throw that newer unsaved work away, so the recovery is offered.
		//    The offer is non-destructive: it opens the recovery file, never the
		//    project file, and the user can still discard it.
		decision.verdict = RecoveryVerdict::Offer;
		decision.detail = stampsCannotOrderTheWrites(recovery)
				? QStringLiteral("recovering '%1', autosaved %2: equal to the saved project's "
								"time (%3), which cannot order the two writes")
						.arg(decision.projectLabel,
								recovery.fileModified.toString(Qt::ISODate),
								recovery.sourceProjectModified.toString(Qt::ISODate))
				: QStringLiteral("recovering '%1', autosaved %2")
						.arg(decision.projectLabel,
								recovery.fileModified.toString(Qt::ISODate));
		return decision;
	}

	// No identity (an upstream-written recovery file, a project with no filename
	// yet, or an unreadable sidecar): offer it exactly as upstream does. Not
	// knowing which project it is must not be a reason to throw a user's
	// unsaved session away.
	decision.verdict = RecoveryVerdict::Offer;
	decision.detail = QStringLiteral("recovery file with no project identity, autosaved %1")
						.arg(recovery.fileModified.toString(Qt::ISODate));
	return decision;
}

QString recoveryProjectParagraph(const QString& projectLabel,
		const QString& belongsToFormat, const QString& unsavedText)
{
	// The dialog's text is rich text and the label is a file name, where `<` and
	// `&` are ordinary characters: `Rock & Roll <live>.mmp` must read as that
	// name instead of being interpreted as markup.
	const QString text = projectLabel.isEmpty()
			? unsavedText
			: belongsToFormat.arg(projectLabel.toHtmlEscaped());
	return QStringLiteral("<p style=\"margin-left:6\">%1</p>").arg(text);
}

} // namespace ProjectRecovery

} // namespace lmms
