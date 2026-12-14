/*
 * ProjectRecovery.h - decide whether an autosave recovery file may be offered
 *                     as the recovery of the project the user is opening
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

#ifndef LMMS_PROJECT_RECOVERY_H
#define LMMS_PROJECT_RECOVERY_H

#include <QDateTime>
#include <QString>

namespace lmms
{

/**
 * The autosave recovery API. A nested namespace, not a class: there is no state
 * to own, only one decision function and the small file helpers around it.
 */
namespace ProjectRecovery
{

/**
 * The autosave recovery file (`recover.mmp` in ConfigManager's working dir)
 * plus the identity sidecar this fork writes beside it.
 *
 * Upstream writes the recovery project file and offers it on the next launch
 * with no way to tell WHICH project it belongs to or whether it is newer than
 * the project on disk. A stale `recover.mmp` from an unrelated project is then
 * offered forever (it also suppresses "open last project" until discarded), and
 * launching with an explicit project on the command line can be hijacked by a
 * recovery of something else.
 *
 * The sidecar, `<recoveryFile>.info`, records the project the autosave came
 * from and when. It is a SIDE file: it never touches the project format a user
 * opens and its absence is not an error (an upstream-written recovery file has
 * none, and is still offered - see decideRecovery()).
 */
struct RecoveryInfo
{
	//! The recovery project file itself.
	bool fileExists = false;
	qint64 fileSize = 0;
	//! UTC; invalid when the file does not exist.
	QDateTime fileModified;

	//! A readable identity sidecar named the project the autosave came from.
	bool hasIdentity = false;
	//! Path recorded by the sidecar; empty when that project had no filename yet.
	QString sourceProject;
	//! Whether the file named by the sidecar still exists, and its UTC mtime.
	bool sourceProjectExists = false;
	QDateTime sourceProjectModified;
};

//! Why a recovery file is, or is not, offered.
enum class RecoveryVerdict
{
	//! No recovery file at all.
	NotPresent,
	//! Present but zero bytes - a truncated write holds nothing to recover.
	Empty,
	//! The project it came from is strictly older than the saved project:
	//! recovering would go backwards. Equal modification times are NOT stale -
	//! they cannot order the two writes (see decideRecovery()).
	Stale,
	//! It belongs to a project other than the one this launch is opening.
	OtherProject,
	//! Offer it.
	Offer,
};

struct RecoveryDecision
{
	RecoveryVerdict verdict = RecoveryVerdict::NotPresent;
	//! Basename of the project the recovery belongs to; empty when unknown.
	QString projectLabel;
	//! One-line reason, for the startup log and bug reports.
	QString detail;

	bool offered() const { return verdict == RecoveryVerdict::Offer; }
};

//! Sidecar path for a recovery file: `<recoveryFile>.info`.
QString recoveryInfoPath(const QString& recoveryFile);

//! Name of a verdict, for logs and test failures.
const char* recoveryVerdictName(RecoveryVerdict verdict);

//! Serialize/parse the identity sidecar (plain text, one `key=value` per line).
QString formatRecoveryIdentity(const QString& sourceProject, const QDateTime& savedAtUtc);
bool parseRecoveryIdentity(const QString& text, QString& sourceProject, QDateTime& savedAtUtc);

//! Largest identity sidecar that is read at all. A real sidecar is a few hundred
//! bytes plus the project path; a larger one is malformed, so it is treated as
//! absent and a stray or hostile `.info` costs at most this much to look at.
constexpr qint64 MaxRecoveryIdentityBytes = 128 * 1024;

//! Read the identity sidecar at \a sidecarPath, bounded to MaxRecoveryIdentityBytes.
//! False when it is absent, unreadable or over the bound - each of which means the
//! same as no sidecar at all.
bool readRecoveryIdentityText(const QString& sidecarPath, QString& text);

//! Read the recovery file and its sidecar from disk. Never throws, never logs.
RecoveryInfo readRecoveryInfo(const QString& recoveryFile);

//! Write the identity sidecar (atomically). Returns false if it could not be written.
bool writeRecoveryIdentity(const QString& recoveryFile, const QString& sourceProject,
						const QDateTime& savedAtUtc);

//! Remove the recovery file and its sidecar. Returns true when the recovery file is gone.
bool removeRecovery(const QString& recoveryFile);

/**
 * Whether two paths name files that exist and, once symlinks are resolved, ONE
 * file. False when either path has no canonical form (a missing file, or one
 * whose parent is not there), so a caller's text comparison stays the answer for
 * a path that cannot be resolved.
 *
 * This is the FILE half of "same project": `~/link.mmp` and
 * `~/Music/song.mmp` are two spellings of one file, and refusing the recovery of
 * one because the launch named the other would throw the crashed session's
 * unsaved work away. The file system's case rule (platformPathCase()) decides
 * the resolved spellings, exactly as it does for the text comparison.
 */
bool pathsResolveToTheSameFile(const QString& a, const QString& b);

/**
 * How a file system compares two paths that differ only in case: the rule that
 * decides whether two spellings name the same project.
 */
enum class PathCase
{
	//! `Song.mmp` and `song.mmp` are two directory entries (POSIX file systems).
	Sensitive,
	//! `Song.mmp` and `song.mmp` are one file (Windows file systems).
	Insensitive,
};

/**
 * The case rule this file system compares paths with.
 *
 * It is a property of the MOUNT, not of the platform, and Qt has no API that
 * answers it: Windows file systems compare names case-insensitively, POSIX ones
 * case-sensitively, macOS volumes are usually - not always - case-insensitive,
 * and a POSIX host can mount a FAT or CIFS share either way.
 * `ZENE_PATH_CASE=sensitive|insensitive` names the rule for such a volume; any
 * other value is ignored. It is read per decision, so a caller can name the rule
 * for one case and let the platform rule stand again afterwards.
 */
PathCase platformPathCase();

/**
 * Whether two paths name the same project under \a rule: both are made absolute
 * the way decideRecovery() compares them and compared under the file system's
 * case rule. False when either path is empty - a project with no filename has
 * no identity to compare.
 *
 * This is the TEXT half of the rule and reads nothing. Two spellings that reach
 * the same file through a symlink are not equal as text, so they are not this
 * function's business: pathsResolveToTheSameFile() answers that half, and the
 * two together are the identity every caller applies.
 */
bool sameProjectPath(const QString& left, const QString& right, PathCase rule);

/**
 * The whole recovery decision, as a function of its inputs: no GUI, and one
 * file system question - when the project being opened and the recovered
 * project differ as text, pathsResolveToTheSameFile() asks whether they are the
 * same file reached through a symlink. Exercised headless in
 * tests/src/core/ProjectRecoveryTest.cpp.
 *
 * \param projectBeingOpened the project this launch asked to open, or "" when it
 *        named none (then the recovery file IS the session to offer).
 *
 * A recovery file is offered only when it is this session's:
 * a recovery naming a DIFFERENT project is never offered as the recovery of the
 * project being opened - and the SAME file reached through a symlink IS that one
 * project (pathsResolveToTheSameFile()), as are two spellings of one path on a
 * file system that compares names case-insensitively (platformPathCase()) - and
 * one STRICTLY OLDER than the project file it came from is stale (the saved
 * project already holds more). Equal modification times do not establish which
 * write came later - a file system whose stamps are coarser than the writes gives
 * a save and the autosave after it the same instant - so equality is treated as
 * uncertain and the recovery is offered.
 */
RecoveryDecision decideRecovery(const RecoveryInfo& recovery, const QString& projectBeingOpened);

/**
 * The paragraph the recovery dialog shows under its question, naming the project
 * the recovery belongs to, as the rich text that dialog uses:
 * `<p style="margin-left:6">…</p>`.
 *
 * A pure string function, so the paragraph the user reads is exercised headless
 * in tests/src/core/ProjectRecoveryTest.cpp instead of only in a modal dialog.
 *
 * \param projectLabel the decision's projectLabel: a FILE NAME, which can hold
 *        any character a file name can (`Rock & Roll <live>.mmp`). It is
 *        HTML-escaped here, because the dialog's text is rich text and a name is
 *        not markup.
 * \param belongsToFormat the translated "Project it belongs to: %1".
 * \param unsavedText the translated sentence shown when the project has no name.
 *
 * The two sentences are parameters because they are translated by the GUI; this
 * function translates nothing.
 */
QString recoveryProjectParagraph(const QString& projectLabel,
		const QString& belongsToFormat, const QString& unsavedText);

} // namespace ProjectRecovery

} // namespace lmms

#endif // LMMS_PROJECT_RECOVERY_H
