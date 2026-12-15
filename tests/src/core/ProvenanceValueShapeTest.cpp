/*
 * ProvenanceValueShapeTest.cpp - ARCH-4 slice S6 (SPEC-ARCH-4 1.9
 *                                Requirement 8), cluster new-p20-102: the
 *                                <z:provenance> loader's required-VALUE check.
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

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>
#include <QFile>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "Engine.h"
#include "ProvenanceSection.h"
#include "Song.h"

using namespace lmms;

namespace
{

QString readFile(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return QString(); }
	return QString::fromUtf8(file.readAll());
}

QDomDocument parseFile(const QString& path)
{
	QDomDocument document;
	QFile file(path);
	if (file.open(QIODevice::ReadOnly)) { document.setContent(&file); }
	return document;
}

QDomElement provenanceElement(const QDomDocument& document)
{
	const QDomElement song = document.documentElement().firstChildElement(QStringLiteral("song"));
	return song.firstChildElement(QStringLiteral("z:provenance"));
}

QList<QDomElement> changeElements(const QDomElement& provenance)
{
	QList<QDomElement> changes;
	for (QDomNode node = provenance.firstChild(); !node.isNull(); node = node.nextSibling())
	{
		if (node.isElement() && node.nodeName() == QLatin1String("z:change"))
		{
			changes << node.toElement();
		}
	}
	return changes;
}

//! One <z:change> in the shape writeTo emits, its four required values spelled
//! by the caller - a case that EMPTIES one of them is the shape the writer
//! cannot produce, because recordChange fills all four with a value.
QString requiredValueEntry(const QString& at, const QString& actor, const QString& instance,
	const QString& command)
{
	return QStringLiteral("<z:change seq=\"1\" at=\"%1\" actor=\"%2\" instance=\"%3\" command=\"%4\"/>")
		.arg(at, actor, instance, command);
}

//! A whole section around \a entry: v="1", seq="1" and the entry as its only child.
QString sectionAround(const QString& entry)
{
	return QStringLiteral("<z:provenance v=\"1\" seq=\"1\">%1</z:provenance>").arg(entry);
}

} // namespace

/*! THE LOADER'S REQUIRED VALUES (cluster new-p20-102, BUG 3). writeTo puts
 *  `at`, `actor`, `instance` and `command` on every <z:change>, but it is
 *  recordChange that fills them, always with a value: a Qt ISO instant,
 *  "human" or "agent", ProjectIds::writerInstance() and a registered command
 *  id. An entry carrying one of them EMPTY is therefore not a shape this
 *  writer can produce, and claiming it reports an empty command as recorded
 *  history that the next save re-emits as a change a session made. The check
 *  is presence AND value; a refused section claims nothing, so Song's
 *  unclaimed path keeps the element instead of rewriting it.
 */
class ProvenanceValueShapeTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_dir;
	QString m_pristine;

	//! Loads \a path and requires the load was not refused. loadProject
	//! constructs its OWN DataFile from the file's bytes - the "fresh
	//! DataFile instance" the S6 proof calls the restart.
	void loadProject(const QString& path)
	{
		Song* song = Engine::getSong();
		song->loadProject(path);
		QVERIFY2(song->loadRefusal().isEmpty(), qPrintable(song->loadRefusal()));
	}

	QList<provenance::Change> heldChanges()
	{
		QList<provenance::Change> changes;
		provenance::Section& section = provenance::Section::instance();
		for (int i = 0; i < section.size(); ++i) { changes << section.at(i); }
		return changes;
	}

private slots:
	void initTestCase()
	{
		QVERIFY2(m_dir.isValid(), "no temporary directory for the round-trip files");
		Engine::init(true);
		ControlRegistry::setReady(true);
		// A file no change was ever recorded into: the fixture the resave slot
		// below inserts the foreign section into.
		m_pristine = m_dir.filePath(QStringLiteral("pristine.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(m_pristine, false));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Each of the four required attributes, emptied in turn, must be refused:
	//! Section::load claims NOTHING - the held size and last seq are unchanged
	//! - which is what leaves the caller's preserve-verbatim path holding the
	//! element as it was read.
	void anEntryWithAnEmptyRequiredValueIsRefused()
	{
		const QString spelled[] = {QStringLiteral("2026-01-01T00:00:00Z"),
			QStringLiteral("human"), QStringLiteral("0123abcd-456"), QStringLiteral("track.add")};
		const char* const required[] = {"at", "actor", "instance", "command"};
		for (int emptied = 0; emptied < 4; ++emptied)
		{
			QString values[] = {spelled[0], spelled[1], spelled[2], spelled[3]};
			values[emptied].clear();
			QDomDocument document;
			document.setContent(sectionAround(requiredValueEntry(values[0], values[1], values[2],
				values[3])));
			// The fixture must CARRY the attribute with an empty value: a
			// MISSING one is refused already, and would prove nothing here.
			QVERIFY2(document.documentElement().firstChildElement().hasAttribute(
					QLatin1String(required[emptied])),
				"the fixture must spell the emptied attribute, or it tests absence, not emptiness");
			const int heldBefore = heldChanges().size();
			const quint64 lastBefore = provenance::Section::instance().lastSeq();
			QVERIFY2(!provenance::Section::instance().load(document.documentElement()),
				qPrintable(QStringLiteral("an entry whose %1 is EMPTY must be refused, not claimed "
					"as recorded history").arg(QLatin1String(required[emptied]))));
			QCOMPARE(heldChanges().size(), heldBefore);
			QCOMPARE(provenance::Section::instance().lastSeq(), lastBefore);
		}
	}

	//! The very same entry with every required value spelled IS adopted, so the
	//! check is about the value and does not reject a legitimate history.
	void anEntryWithEveryRequiredValueSpelledIsAdopted()
	{
		QDomDocument document;
		document.setContent(sectionAround(requiredValueEntry(QStringLiteral("2026-01-01T00:00:00Z"),
			QStringLiteral("agent"), QStringLiteral("0123abcd-456"), QStringLiteral("track.add"))));
		QVERIFY2(provenance::Section::instance().load(document.documentElement()),
			"an entry with every required value spelled must be adopted");
		const QList<provenance::Change> held = heldChanges();
		QCOMPARE(held.size(), 1);
		QCOMPARE(held.at(0).seq, quint64(1));
		QCOMPARE(held.at(0).at, QStringLiteral("2026-01-01T00:00:00Z"));
		QCOMPARE(held.at(0).actor, QStringLiteral("agent"));
		QCOMPARE(held.at(0).instance, QStringLiteral("0123abcd-456"));
		QCOMPARE(held.at(0).command, QStringLiteral("track.add"));
		// the section is process-wide: leave nothing behind for other slots
		provenance::Section::instance().clear();
	}

	//! The same contract at file level, the way the finding describes it: a
	//! project carrying `command=""` loads with NO claimed history, and the
	//! element survives the resave rather than being rewritten from memory.
	void aSectionWithAnEmptyRequiredValueIsPreservedWhenTheProjectIsResaved()
	{
		QString xml = readFile(m_pristine);
		const int closingSong = xml.lastIndexOf(QStringLiteral("</song>"));
		QVERIFY(closingSong >= 0);
		xml.insert(closingSong, QStringLiteral(
			"<z:provenance v=\"1\" seq=\"2\">"
			"<z:change seq=\"1\" at=\"2026-01-01T00:00:00Z\" actor=\"human\""
			" instance=\"0123abcd-456\" command=\"\"/>"
			"<z:change seq=\"2\" at=\"2026-01-01T00:00:01Z\" actor=\"human\""
			" instance=\"0123abcd-456\" command=\"clip.add\"/>"
			"</z:provenance>"));

		const QString input = m_dir.filePath(QStringLiteral("empty-command.mmp"));
		QFile file(input);
		QVERIFY(file.open(QIODevice::WriteOnly));
		const QByteArray inputBytes = xml.toUtf8();
		QCOMPARE(file.write(inputBytes), qint64(inputBytes.size()));
		file.close();

		loadProject(input);
		QVERIFY2(heldChanges().isEmpty(),
			"a section carrying an empty command must not be claimed as recorded history");

		const QString output = m_dir.filePath(QStringLiteral("empty-command-resaved.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(output, false));
		const QDomElement saved = provenanceElement(parseFile(output));
		QVERIFY2(!saved.isNull(), "the unclaimed section must survive the resave");
		const QList<QDomElement> changes = changeElements(saved);
		QCOMPARE(changes.size(), 2);
		QVERIFY2(changes.at(0).hasAttribute(QStringLiteral("command"))
			&& changes.at(0).attribute(QStringLiteral("command")).isEmpty(),
			"the empty command must be preserved as it was read, not dropped or normalized");
		QCOMPARE(changes.at(1).attribute(QStringLiteral("command")), QStringLiteral("clip.add"));
	}
};

QTEST_GUILESS_MAIN(ProvenanceValueShapeTest)
#include "ProvenanceValueShapeTest.moc"
