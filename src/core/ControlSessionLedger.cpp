/*
 * ControlSessionLedger.cpp - which session state a file revision restore puts back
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

#include "ControlSessionLedger.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>

#include "Engine.h"
#include "ProjectRevisions.h"
#include "Song.h"

namespace lmms::control
{

namespace
{

QMutex& ledgerMutex()
{
	static QMutex mutex;
	return mutex;
}

QHash<QString, SessionSwitch>& ledger()
{
	static QHash<QString, SessionSwitch> entries;
	return entries;
}

QString keyOf(const QString& path) { return QFileInfo(path).absoluteFilePath(); }

//! The sha256 of the file at @a path, empty when it cannot be read.
QString sha256OfFile(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return QString(); }
	QCryptographicHash hash(QCryptographicHash::Algorithm::Sha256);
	if (!hash.addData(&file)) { return QString(); }
	return QString::fromLatin1(hash.result().toHex());
}

//! The sha256 of revision 0 of @a projectPath in the retained set, empty when none is held.
QString revisionZeroSha(const QString& projectPath)
{
	for (const QJsonValue& value : projectRevisionState(projectPath).value(QStringLiteral("revisions")).toArray())
	{
		const QJsonObject entry = value.toObject();
		if (entry.value(QStringLiteral("revision")).toInt(-1) == 0) { return entry.value(QStringLiteral("sha256")).toString(); }
	}
	return QString();
}

//! What restoring revision 0 of @a path would undo, or nullopt: the ledger holds nothing for the live bytes and
//! revision-0 bytes now on disk, or the session has left the file name the entry started from.
std::optional<SessionSwitch> sessionSwitchFor(const QString& path, const SessionState& now)
{
	const QString liveSha = sha256OfFile(path);
	const QString rev0Sha = revisionZeroSha(path);
	const QMutexLocker lock(&ledgerMutex());
	const auto found = ledger().constFind(keyOf(path));
	if (found == ledger().constEnd() || liveSha.isEmpty() || rev0Sha.isEmpty()) { return std::nullopt; }
	const bool matches = found->liveSha == liveSha && found->rev0Sha == rev0Sha && found->from.file == now.file;
	if (!matches) { return std::nullopt; }
	return *found;
}

//! The state the session ends in when @a target is applied over @a now: the modified flag is the union.
SessionState appliedOver(const SessionState& target, const SessionState& now)
{
	SessionState result = target;
	result.modified = target.modified || now.modified;
	return result;
}

} // namespace

SessionState currentSessionState(const Song* song)
{
	if (song == nullptr) { return {}; }
	return {song->projectFileName(), song->isModified(), song->isContainerV2Project()};
}

void applySessionState(Song* song, const SessionState& state)
{
	if (song == nullptr) { return; }
	const bool dirty = state.modified || song->isModified();
	song->noteProjectSaved(state.file);  // sets the file name and clears the flag ...
	if (dirty) { song->setModified(); }  // ... so the flag goes back on when it was on, before or now
	song->setContainerV2Project(state.containerV2);
}

void noteSessionSwitch(const QString& path, const SessionSwitch& entry)
{
	const QMutexLocker lock(&ledgerMutex());
	ledger().insert(keyOf(path), entry);
}

void forgetSessionSwitch(const QString& path)
{
	const QMutexLocker lock(&ledgerMutex());
	ledger().remove(keyOf(path));
}

void noteSaveForRestore(const QString& target, bool inverseAvailable, const SessionState& before,
	const SessionState& after)
{
	if (!inverseAvailable) { forgetSessionSwitch(target); return; }
	noteSessionSwitch(target, SessionSwitch{sha256OfFile(target), revisionZeroSha(target), after, before});
}

std::optional<SessionRestore> planSessionRestore(const QString& path, int revision, const SessionState& now)
{
	if (revision != 0) { return std::nullopt; }
	const std::optional<SessionSwitch> forward = sessionSwitchFor(path, now);
	if (!forward) { return std::nullopt; }
	// The restore rotates the live file in as the new revision 0 and puts revision 0 live: the two hashes swap, and
	// the session moves from what the forward entry made of it to what it was found as.
	SessionSwitch backward;
	backward.liveSha = forward->rev0Sha;
	backward.rev0Sha = forward->liveSha;
	backward.from = appliedOver(forward->to, now);
	backward.to = now;
	return SessionRestore{*forward, backward};
}

void enterRestoredSession(const QString& path, const std::optional<SessionRestore>& restore)
{
	if (!restore) { return; }
	applySessionState(Engine::getSong(), restore->forward.to);
	noteSessionSwitch(path, restore->backward);
}

void leaveRestoredSession(const QString& path, const std::optional<SessionRestore>& restore)
{
	if (!restore) { return; }
	applySessionState(Engine::getSong(), restore->backward.to);
	noteSessionSwitch(path, restore->forward);
}

} // namespace lmms::control
