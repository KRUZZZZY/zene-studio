/*
 * ControlSubprojectSaveTest.h - the save-time self-link regressions, split out of ControlBounceRenderTest.cpp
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

// Definitions split from ControlBounceRenderTest.cpp to keep that file inside the 500-line ratchet
// (tests/file-length-gate.sh). The slots are declared in its class; their bodies and the two helpers are here,
// and the file is included at the END of ControlBounceRenderTest.cpp, after the class and before its .moc.
// Assertions and the fixtures they drive are the ones that file would hold, unchanged.

namespace
{

//! The bytes of @a path, empty when it cannot be read.
QByteArray fileBytes(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

//! Give @a project (a project this build wrote) a <subprojects> entry that names the file itself - the shape a
//! build without the save-time refusal could write (new-p17-36), which the session must still be able to re-save.
bool writeSelfLink(const QString& project)
{
	QFile file(project);
	QDomDocument document;
	if (!file.open(QIODevice::ReadOnly) || !document.setContent(&file)) { return false; }
	file.close();
	QDomElement song = document.documentElement().firstChildElement(QStringLiteral("song"));
	if (song.isNull()) { return false; }
	QDomElement list = document.createElement(QStringLiteral("subprojects"));
	QDomElement link = document.createElement(QStringLiteral("subproject"));
	link.setAttribute(QStringLiteral("track"), 0);
	link.setAttribute(QStringLiteral("path"), project);
	list.appendChild(link);
	song.appendChild(list);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
	const QByteArray bytes = document.toByteArray();
	return file.write(bytes) == bytes.size();
}

} // namespace

/*! new-p17-36: an UNSAVED session that is saved over its own subproject would write a document that links to
 *  itself. project.subproject_add's cycle check cannot see that coming - with no session file there is nothing
 *  to compare the link against (containsThisProject) - so the save is where the link has to be refused. The
 *  subproject's file keeps every byte it had, and the link stays in the session. */
void ControlBounceRenderTest::savingAnUnsavedSessionOverItsSubprojectIsRefused()
{
	Song* song = Engine::getSong();
	trackWithClip(QStringLiteral("Inner"));
	const QString inner = out(QStringLiteral("over-inner.mmp"));
	QVERIFY(song->saveProjectFile(inner));
	song->clearProject();
	song->noteProjectSaved(QString());  // an untitled session: no file name to compare a link against
	QVERIFY(song->projectFileName().isEmpty());
	const ControlResult added = run(QStringLiteral("project.subproject_add"), {{QStringLiteral("path"), inner}});
	QVERIFY2(added.ok, qPrintable(added.errorMessage));
	const QByteArray before = fileBytes(inner);
	QVERIFY(before.size() > 0);

	const ControlResult saved = run(QStringLiteral("project.save"), {{QStringLiteral("path"), inner}});
	QCOMPARE(saved.errorKind, ControlErrorKind::Refused);
	QVERIFY2(saved.errorMessage.contains(QStringLiteral("link to itself")), qPrintable(saved.errorMessage));
	QCOMPARE(fileBytes(inner), before);  // not one byte written over the subproject
	QVERIFY(song->projectFileName().isEmpty());
	QCOMPARE(run(QStringLiteral("project.subprojects")).result.value(QStringLiteral("count")).toInt(), 1);
}

/*! The other path into the same save: a session that already HAS a file, saved as (project.save with a path)
 *  over its subproject - the same self-link, refused the same way, while its own file still saves without a
 *  word. This is the sibling of the untitled case above, and the shape "save as" takes from the menu. */
void ControlBounceRenderTest::savingANamedSessionOverItsSubprojectIsRefused()
{
	Song* song = Engine::getSong();
	trackWithClip(QStringLiteral("Inner"));
	const QString inner = out(QStringLiteral("named-inner.mmp"));
	QVERIFY(song->saveProjectFile(inner));
	song->clearProject();
	const QString own = out(QStringLiteral("named-main.mmp"));
	QVERIFY(song->guiSaveProjectAs(own));
	QVERIFY2(run(QStringLiteral("project.subproject_add"), {{QStringLiteral("path"), inner}}).ok, "the link was added");
	const QByteArray before = fileBytes(inner);
	QVERIFY(before.size() > 0);

	QCOMPARE(run(QStringLiteral("project.save"), {{QStringLiteral("path"), inner}}).errorKind, ControlErrorKind::Refused);
	QCOMPARE(fileBytes(inner), before);
	QVERIFY2(run(QStringLiteral("project.save")).ok, qPrintable(song->saveRefusal()));
}

//! The refusal is for the subproject's own file only: the same session still saves under another name, and the
//! link it carries travels with it and still renders again from there.
void ControlBounceRenderTest::aSubprojectLinkedSessionStillSavesUnderAnotherName()
{
	Song* song = Engine::getSong();
	trackWithClip(QStringLiteral("Inner"));
	const QString inner = out(QStringLiteral("elsewhere-inner.mmp"));
	QVERIFY(song->saveProjectFile(inner));
	song->clearProject();
	QVERIFY2(run(QStringLiteral("project.subproject_add"), {{QStringLiteral("path"), inner}}).ok, "the link was added");
	const QString main = out(QStringLiteral("elsewhere-main.mmp"));
	QVERIFY2(run(QStringLiteral("project.save"), {{QStringLiteral("path"), main}}).ok, qPrintable(song->saveRefusal()));
	QVERIFY(fileBytes(main).contains("<subprojects>"));

	// The link in the saved document is usable: opened again, the refresh renders the subproject once more.
	QVERIFY(run(QStringLiteral("project.open"), {{QStringLiteral("path"), main}}).ok);
	const QJsonObject entry = run(QStringLiteral("project.subprojects")).result.value(QStringLiteral("subprojects"))
		.toArray().first().toObject();
	QCOMPARE(entry.value(QStringLiteral("path")).toString(), inner);
	const ControlResult refreshed = run(QStringLiteral("project.subproject_refresh"),
		{{QStringLiteral("track"), entry.value(QStringLiteral("track")).toString()}});
	QVERIFY2(refreshed.ok, qPrintable(refreshed.errorMessage));
}

/*! A file an older build already wrote with a self-link stays saveable. The refusal is for a save to a NEW
 *  path; re-saving the file the session came from writes nothing that was not in it already, and a project
 *  must not become impossible to save because of a shape the current build no longer writes. */
void ControlBounceRenderTest::aProjectAnOlderBuildSavedWithASelfLinkIsStillSaveable()
{
	Song* song = Engine::getSong();
	trackWithClip(QStringLiteral("Inner"));
	const QString own = out(QStringLiteral("legacy-self.mmp"));
	QVERIFY(song->guiSaveProjectAs(own));
	QVERIFY(writeSelfLink(own));
	QVERIFY(run(QStringLiteral("project.open"), {{QStringLiteral("path"), own}}).ok);
	QCOMPARE(run(QStringLiteral("project.subprojects")).result.value(QStringLiteral("count")).toInt(), 1);

	const ControlResult saved = run(QStringLiteral("project.save"));
	QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
	QCOMPARE(saved.result.value(QStringLiteral("file")).toString(), own);
	QVERIFY(fileBytes(own).contains("<subprojects>"));
}
