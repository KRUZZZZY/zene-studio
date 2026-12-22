/*
 * ProvenanceSectionTest.cpp - ARCH-4 slice S6 (SPEC-ARCH-4 1.9 Requirement 8):
 *                             the append-only <z:provenance> section, read
 *                             back from the FILE after a fresh load.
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDomDocument>
#include <QDomElement>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DocumentIndex.h"
#include "Engine.h"
#include "ProjectIds.h"
#include "ProjectJournal.h"
#include "ProvenanceSection.h"
#include "Song.h"
#include "Track.h"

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

//! The section's CHILD bytes - from the end of the open tag to the closing
//! tag - as they sit in the file. Append-only is a byte claim, so it is
//! checked on bytes: the first save's children must be a PREFIX of the
//! second's, not merely equal entry-for-entry after a re-serialisation.
QByteArray childrenSlice(const QByteArray& raw)
{
	const int open = raw.indexOf("<z:provenance");
	if (open < 0) { return QByteArray(); }
	const int gt = raw.indexOf('>', open);
	const int close = raw.indexOf("</z:provenance>");
	if (gt < 0 || close < 0 || close < gt) { return QByteArray(); }
	return raw.mid(gt + 1, close - gt - 1);
}

//! The journal block as the FILE carries it, removed with its own line: the
//! leading indentation goes with it, because stripping the tags alone leaves a
//! whitespace-only line - a normaliser artefact, not a file difference (the D4b
//! captures show it as a stray `+    ` hunk).
QString withoutJournal(const QString& raw)
{
	static const QRegularExpression block(
		QStringLiteral("^[ \\t]*<z:provenance\\b[^>]*>.*?</z:provenance>[ \\t]*\\r?\\n"),
		QRegularExpression::MultilineOption
			| QRegularExpression::DotMatchesEverythingOption);
	QString out = raw;
	out.remove(block);
	return out;
}

//! The digest rule, written independently of the implementation and applied
//! to what control.transactions reports: if the file's `before` does not
//! equal THIS, the provenance is not quoting the recorded before-state.
QString digestOf(const QJsonObject& object)
{
	const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
	return QStringLiteral("sha256:")
		+ QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

provenance::Change changeFromElement(const QDomElement& element)
{
	provenance::Change change;
	change.seq = element.attribute(QStringLiteral("seq")).toULongLong();
	change.at = element.attribute(QStringLiteral("at"));
	change.actor = element.attribute(QStringLiteral("actor"));
	change.instance = element.attribute(QStringLiteral("instance"));
	change.command = element.attribute(QStringLiteral("command"));
	change.target = element.attribute(QStringLiteral("target"));
	change.before = element.attribute(QStringLiteral("before"));
	change.after = element.attribute(QStringLiteral("after"));
	return change;
}

QList<provenance::Change> changesFrom(const QDomElement& provenance)
{
	QList<provenance::Change> changes;
	for (const QDomElement& element : changeElements(provenance)) { changes << changeFromElement(element); }
	return changes;
}

} // namespace


class ProvenanceSectionTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_dir;
	QString m_pristine;
	QString m_file1;
	QString m_file2;
	QString m_trackAddr;
	QString m_clipAddr;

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
		// Every command its own record: the drag-coalescing window would
		// merge back-to-back calls into one record, and the counts below are
		// per-record counts (one record = one <z:change> = one undo step).
		ControlRegistry::instance()->setCoalesceWindowMs(0);
		m_pristine = m_dir.filePath(QStringLiteral("pristine.mmp"));
		// Saved BEFORE any command has run: the additive-rule fixture, a file
		// no change was ever recorded into.
		QVERIFY(Engine::getSong()->saveProjectFile(m_pristine, false));
		QVERIFY(!readFile(m_pristine).contains(QStringLiteral("z:provenance")));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! THE S6 PROOF: a scripted session's changes are READ BACK from the file
	//! after a restart - seq chain, actor, instance, command, target and both
	//! digests intact - and the digests are re-derived here from what
	//! control.transactions recorded, so they are quotes of the recorded
	//! before-state rather than strings the writer invented.
	void scriptedSessionChangesAreReadBackFromTheFileAfterAFreshLoad()
	{
		loadProject(m_pristine);

		{
			// Driven AS an agent session: the socket's own scope (the same
			// object ControlServer::dispatchLine constructs).
			provenance::AgentScope agent;
			const ControlResult addedTrack = ControlRegistry::instance()->invoke(
				QStringLiteral("track.add"),
				QJsonObject{{QStringLiteral("type"), QStringLiteral("instrument")}});
			QVERIFY2(addedTrack.ok, qPrintable(addedTrack.errorMessage));
			m_trackAddr = addedTrack.result.value(QStringLiteral("track")).toString();
			QVERIFY2(!m_trackAddr.isEmpty(), "track.add must report its stable trk-<n> id");

			const ControlResult addedClip = ControlRegistry::instance()->invoke(
				QStringLiteral("clip.add"),
				QJsonObject{{QStringLiteral("track"), m_trackAddr},
					{QStringLiteral("position"), 0}, {QStringLiteral("length"), 192}});
			QVERIFY2(addedClip.ok, qPrintable(addedClip.errorMessage));
			m_clipAddr = addedClip.result.value(QStringLiteral("clip")).toString();
			QVERIFY2(!m_clipAddr.isEmpty(), "clip.add must report its stable clip-<n> id");

			QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("clip.move"),
				QJsonObject{{QStringLiteral("clip"), m_clipAddr},
					{QStringLiteral("position"), 512}}).ok);
			QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("transport.punch_set"),
				QJsonObject{{QStringLiteral("start"), 0}, {QStringLiteral("end"), 4}}).ok);
		}

		// What the session holds NOW, before anything touches a file: one
		// entry per mutating command driven above (coalescing is off).
		const QList<provenance::Change> expected = heldChanges();
		QCOMPARE(expected.size(), 4);
		for (int i = 0; i < expected.size(); ++i)
		{
			QCOMPARE(expected.at(i).seq, quint64(i + 1)); // a fresh chain: 1,2,3,4
			QCOMPARE(expected.at(i).actor, QStringLiteral("agent"));
			QCOMPARE(expected.at(i).instance, ProjectIds::writerInstance());
			// The command id is the registry's OWN vocabulary (1.9): no new
			// naming layer, so every recorded id must resolve in the registry.
			QVERIFY2(ControlRegistry::instance()->hasCommand(expected.at(i).command),
				qPrintable(QStringLiteral("not a registry id: %1").arg(expected.at(i).command)));
			QVERIFY(!expected.at(i).at.isEmpty());
			QVERIFY(QDateTime::fromString(expected.at(i).at, Qt::ISODate).isValid());
			QVERIFY(expected.at(i).before.startsWith(QStringLiteral("sha256:")));
			QVERIFY(expected.at(i).after.startsWith(QStringLiteral("sha256:")));
		}
		// The target is the object the recorded before-state names: the two
		// address-carrying commands get one; track.add records an AGGREGATE
		// ({track_count, tracks[]}) and the transport's range is no object at
		// all, so both write the attribute not at all (1.9's target is an
		// object id, never a placeholder).
		QVERIFY(expected.at(0).target.isEmpty());      // track.add: an aggregate
		QCOMPARE(expected.at(1).target, m_trackAddr);  // clip.add's before names the track
		QCOMPARE(expected.at(2).target, m_clipAddr);   // clip.move's before names the clip
		QVERIFY(expected.at(3).target.isEmpty());      // punch: tick range, no object

		// The `before` digests QUOTE control.transactions: re-derive them
		// here, from the transaction record, with the test's own hashing.
		const QJsonArray transactions = ControlRegistry::instance()->transactions();
		QVERIFY(transactions.size() >= 4);
		bool sawMove = false;
		for (const QJsonValue& value : transactions)
		{
			const QJsonObject entry = value.toObject();
			if (entry.value(QStringLiteral("command")).toString() != QLatin1String("clip.move"))
			{
				continue;
			}
			sawMove = true;
			QCOMPARE(digestOf(entry.value(QStringLiteral("before")).toObject()), expected.at(2).before);
		}
		QVERIFY2(sawMove, "the transaction record must carry clip.move");

		// SAVE.
		m_file1 = m_dir.filePath(QStringLiteral("session-1.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(m_file1, false));
		const QByteArray raw1 = readFile(m_file1).toUtf8();
		QVERIFY(raw1.contains("<z:provenance"));

		// Read the SECTION out of the file's own bytes (not from memory).
		const QDomDocument document1 = parseFile(m_file1);
		const QDomElement provenance1 = provenanceElement(document1);
		QVERIFY(!provenance1.isNull());
		QCOMPARE(provenance1.attribute(QStringLiteral("seq")), QStringLiteral("4"));
		QCOMPARE(provenance1.attribute(QStringLiteral("v")), QStringLiteral("1"));
		// The `z` binding is declared on the SECTION, not on the root
		// (DEFECT-D4b): a root-level declaration appeared and disappeared with
		// the journal's own presence, so two saves of one unchanged session
		// differed in a root attribute that no journal strip can remove. The
		// URI is still the one spelling the <z:index> writer binds, and the
		// prefixed name is still bound - a document whose only z-prefixed
		// content is the journal stays a legal document.
		QCOMPARE(provenance1.attribute(documentIndexNamespaceAttribute()),
			documentIndexNamespaceUri());
		QVERIFY2(!document1.documentElement().hasAttribute(
				documentIndexNamespaceAttribute()),
			"a journal-only document gained a ROOT-level z binding: it would appear and "
			"disappear with the journal's presence across two saves");
		QList<provenance::Change> inFile = changesFrom(provenance1);
		QCOMPARE(inFile, expected);

		// THE RESTART: a fresh load (loadProject builds a new DataFile from
		// the bytes), then read back.
		loadProject(m_file1);
		const QList<provenance::Change> reloaded = heldChanges();
		QCOMPARE(reloaded.size(), 4);
		for (int i = 0; i < reloaded.size(); ++i)
		{
			// every field verbatim - the digests and the chain survive the
			// restart because they are the file's own strings, not re-derived.
			QCOMPARE(reloaded.at(i).seq, inFile.at(i).seq);
			QCOMPARE(reloaded.at(i).at, inFile.at(i).at);
			QCOMPARE(reloaded.at(i).actor, inFile.at(i).actor);
			QCOMPARE(reloaded.at(i).instance, inFile.at(i).instance);
			QCOMPARE(reloaded.at(i).command, inFile.at(i).command);
			QCOMPARE(reloaded.at(i).target, inFile.at(i).target);
			QCOMPARE(reloaded.at(i).before, inFile.at(i).before);
			QCOMPARE(reloaded.at(i).after, inFile.at(i).after);
		}
		QVERIFY(reloaded.at(0).before.startsWith(QStringLiteral("sha256:")));
		QVERIFY(reloaded.at(0).after.startsWith(QStringLiteral("sha256:")));
	}

	//! APPEND-ONLY: changes after the restart, a SECOND save, and the claim is
	//! checked on bytes - the first save's <z:change> children are a prefix of
	//! the second's - and on the chain, which continues across the reload
	//! instead of restarting.
	void aSecondSaveAppendsAndNeverRewrites()
	{
		loadProject(m_file1);
		QCOMPARE(heldChanges().size(), 4);

		{
			provenance::AgentScope agent;
			QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("clip.move"),
				QJsonObject{{QStringLiteral("clip"), m_clipAddr},
					{QStringLiteral("position"), 1024}}).ok);
			QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("transport.punch_set"),
				QJsonObject{{QStringLiteral("start"), 8}, {QStringLiteral("end"), 16}}).ok);
		}
		const QList<provenance::Change> afterAppend = heldChanges();
		QCOMPARE(afterAppend.size(), 6);
		QCOMPARE(afterAppend.at(4).seq, quint64(5)); // the chain CONTINUES: 5, 6
		QCOMPARE(afterAppend.at(5).seq, quint64(6));

		m_file2 = m_dir.filePath(QStringLiteral("session-2.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(m_file2, false));
		const QByteArray raw1 = readFile(m_file1).toUtf8();
		const QByteArray raw2 = readFile(m_file2).toUtf8();
		const QByteArray slice1 = childrenSlice(raw1);
		const QByteArray slice2 = childrenSlice(raw2);
		QVERIFY2(!slice1.isEmpty(), "the first save must carry the section's children");
		QVERIFY2(slice2.startsWith(slice1),
			"the second save must APPEND: the first file's entries are a byte prefix");

		// ...and a restart reads back the whole chain, old and new alike.
		loadProject(m_file2);
		const QList<provenance::Change> reloaded = heldChanges();
		QCOMPARE(reloaded.size(), 6);
		QCOMPARE(reloaded, afterAppend);
		const QDomElement provenance2 = provenanceElement(parseFile(m_file2));
		QCOMPARE(provenance2.attribute(QStringLiteral("seq")), QStringLiteral("6"));
		QCOMPARE(changesFrom(provenance2), afterAppend);
	}

	//! THE ADDITIVE RULE, both halves: a session with no recorded change
	//! writes no section (and a pristine project still round-trips byte for
	//! byte), while a file that carries sections re-saves byte-identically
	//! when this session records nothing new - re-emitted, not rebuilt.
	void noRecordedChangeMeansNoSectionAndAnUnchangedResaveIsByteIdentical()
	{
		loadProject(m_pristine);
		const QString first = m_dir.filePath(QStringLiteral("additive-1.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(first, false));
		QVERIFY(!readFile(first).contains(QStringLiteral("z:provenance")));
		loadProject(first);
		const QString second = m_dir.filePath(QStringLiteral("additive-2.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(second, false));
		QCOMPARE(readFile(second), readFile(first));

		// A file carrying provenance, loaded and saved with NOTHING recorded
		// in between, is byte-identical: the section was adopted and
		// re-emitted verbatim.
		loadProject(m_file2);
		const QString unchanged = m_dir.filePath(QStringLiteral("unchanged.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(unchanged, false));
		QCOMPARE(readFile(unchanged), readFile(m_file2));
	}

	//! DEFECT-D4b, the writer half: two consecutive saves of ONE UNCHANGED
	//! session to the SAME path differ only inside the append-only journal
	//! block - INCLUDING the block's own `xmlns:z` declaration, which used to
	//! be written on the document ROOT and only when the journal was non-empty.
	//! This is the failing window of the D4b sweep (seeds 5403/5412 checkpoint
	//! 20): a session whose journal is empty at the first write, so the second
	//! save is the first file that carries a block. The contract, and the one
	//! declared exception, are docs/SAVE-CANONICAL-STABILITY.md.
	void twoConsecutiveSavesDifferOnlyByTheDocumentedJournal()
	{
		loadProject(m_pristine);
		QVERIFY2(heldChanges().isEmpty(), "the fixture must start with an empty journal");

		const QString path = m_dir.filePath(QStringLiteral("save-twice.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(path, false));
		const QString first = readFile(path);
		QVERIFY2(!first.contains(QStringLiteral("z:provenance")),
			"the first save of an empty journal must write no section (the additive rule)");

		// A save's own change: the control path records `project.save` through
		// the registry AFTER the write, which is how the window arises - the
		// journal is empty at the first write and non-empty at the second.
		provenance::recordChange(QStringLiteral("project.save"), QJsonObject(),
			QJsonObject{{QStringLiteral("path"), path}});

		QVERIFY(Engine::getSong()->saveProjectFile(path, false));
		const QString second = readFile(path);
		QVERIFY2(second.contains(QStringLiteral("z:provenance")),
			"the second save must carry the entry recorded since the first");
		QVERIFY2(first != second, "the two saves are identical, so this slot proves nothing");

		// THE CONTRACT: everything outside the journal block is byte-identical.
		// A root attribute appearing between the two saves fails HERE, with the
		// two documents quoted side by side.
		QCOMPARE(withoutJournal(second), withoutJournal(first));
	}

	//! THE BOUND: bounded exactly as the in-memory journal is (1.9 cites
	//! ProjectJournal.h) - same count cap, same FIFO rule: the oldest entries
	//! go, the newest is never the one dropped, and the file carries what the
	//! bound retains.
	void theSectionIsBoundedExactlyAsTheJournalIs()
	{
		loadProject(m_pristine);
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		QVERIFY(journal->setMaxUndoStates(3));
		{
			provenance::AgentScope agent;
			for (int i = 0; i < 5; ++i)
			{
				QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("transport.punch_set"),
					QJsonObject{{QStringLiteral("start"), i * 16},
						{QStringLiteral("end"), i * 16 + 8}}).ok);
			}
		}
		QCOMPARE(heldChanges().size(), 3);
		// the three NEWEST (seqs 3,4,5); evictions counted by absence, oldest
		// first - the journal's own rule.
		QCOMPARE(provenance::Section::instance().lastSeq(), quint64(5));
		QCOMPARE(heldChanges().first().seq, quint64(3));

		const QString bounded = m_dir.filePath(QStringLiteral("bounded.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(bounded, false));
		const QDomElement provenance = provenanceElement(parseFile(bounded));
		QVERIFY(!provenance.isNull());
		const QList<provenance::Change> inFile = changesFrom(provenance);
		QCOMPARE(inFile.size(), 3);
		QCOMPARE(inFile.at(0).seq, quint64(3));
		QCOMPARE(provenance.attribute(QStringLiteral("seq")), QStringLiteral("5"));

		QVERIFY(journal->setMaxUndoStates(ProjectJournal::MAX_UNDO_STATES));
	}

	//! THE BYTE MEASUREMENT: what the byte bound counts IS the serialised
	//! entry - names, quoting and markup included, in UTF-8 bytes, exactly as
	//! control::serialisedRecordBytes measures the transaction journal. A
	//! Change::bytes that omits the attribute names and the <z:change/> markup
	//! UNDERCOUNTS what the file carries, so the byte cap does not bound the
	//! section it claims to bound (ProvenanceSection.h: "serialised size, the
	//! quantity the byte bound counts"). Measured here against the file: the
	//! saved element's own byte length, per entry.
	void theCountedBytesAreTheSerialisedBytesOfTheSavedEntry()
	{
		loadProject(m_pristine);
		{
			provenance::AgentScope agent;
			QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("track.add"),
				QJsonObject{{QStringLiteral("type"), QStringLiteral("instrument")}}).ok);
			QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("clip.add"),
				QJsonObject{{QStringLiteral("track"), m_trackAddr},
					{QStringLiteral("position"), 0}, {QStringLiteral("length"), 192}}).ok);
		}

		const QString path = m_dir.filePath(QStringLiteral("measured.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(path, false));

		// The serialised form of each entry, as the FILE carries it - no
		// re-serialisation from a DOM, which would measure the test's own
		// writer instead of the bytes that were written.
		static const QRegularExpression entry(
			QStringLiteral("<z:change\\b[^>]*/>"));
		const QString raw = readFile(path);
		QStringList serialised;
		auto it = entry.globalMatch(raw);
		while (it.hasNext()) { serialised << it.next().captured(); }

		const QList<provenance::Change> held = heldChanges();
		QVERIFY(!held.isEmpty());
		QCOMPARE(serialised.size(), held.size());
		for (int i = 0; i < held.size(); ++i)
		{
			QCOMPARE(held.at(i).bytes, serialised.at(i).toUtf8().size());
		}
	}

	//! SUPPLEMENTARY CHARACTERS: a loaded attribute may carry a character
	//! outside the BMP (here U+1F600, a UTF-16 surrogate pair). Its UTF-8
	//! form is ONE 4-byte sequence, so the counted bytes must match the
	//! saved element exactly. Counting each UTF-16 code unit separately
	//! measures the two lone halves instead (QString(loneHalf).toUtf8() is
	//! empty), undercounting Change::bytes so the byte cap is exceeded.
	//! The same value carries every character QDom's attribute writer
	//! treats specially - & < > " ' and a tab, plus a "]]>" sequence -
	//! so the escaping adjustment the counter adds on top of the raw
	//! UTF-8 width is pinned against the writer's real entities
	//! (&amp; &lt; &quot; &gt; &#x9;): counted bytes must equal the
	//! serialised entry, whatever the value contains.
	void countedBytesMeasureSupplementaryCharactersAsOneUtf8Sequence()
	{
		const QString emoji = QString::fromUtf8("\xF0\x9F\x98\x80");
		QCOMPARE(emoji.size(), 2); // one character, two UTF-16 code units
		const QString command = QStringLiteral("track.add") + emoji + emoji + QStringLiteral("&<>\"'") + QStringLiteral("]]>") + QLatin1Char('\t') + QStringLiteral("x");
		const QString commandXml = QStringLiteral("track.add") + emoji + emoji + QStringLiteral("&amp;&lt;&gt;&quot;&apos;]]&gt;&#x9;x");

		QString xml = readFile(m_pristine);
		const int closingSong = xml.lastIndexOf(QStringLiteral("</song>"));
		QVERIFY(closingSong >= 0);
		xml.insert(closingSong, QStringLiteral("<z:provenance v=\"1\" seq=\"1\"><z:change seq=\"1\" at=\"2026-01-01T00:00:00Z\" actor=\"human\" instance=\"0123abcd-456\" command=\"%1\"/></z:provenance>").arg(commandXml));

		const QString input = m_dir.filePath(QStringLiteral("supplementary.mmp"));
		QFile file(input);
		QVERIFY(file.open(QIODevice::WriteOnly));
		const QByteArray inputBytes = xml.toUtf8();
		QCOMPARE(file.write(inputBytes), qint64(inputBytes.size()));
		file.close();

		loadProject(input);
		const QList<provenance::Change> held = heldChanges();
		QCOMPARE(held.size(), 1);
		QCOMPARE(held.at(0).command, command);

		const QString output = m_dir.filePath(QStringLiteral("supplementary-resaved.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(output, false));

		// Slice to the entry's own "/>" (a [^>]* regex cannot cross the
		// raw '>' this value makes the writer emit).
		const QString raw = readFile(output);
		const int entryStart = raw.indexOf(QStringLiteral("<z:change"));
		QVERIFY(entryStart >= 0);
		const int entryEnd = raw.indexOf(QStringLiteral("/>"), entryStart);
		QVERIFY(entryEnd >= entryStart);
		const QString serialisedEntry = raw.mid(entryStart, entryEnd + 2 - entryStart);
		QCOMPARE(held.at(0).bytes, serialisedEntry.toUtf8().size());
	}

	//! THE SEQUENCE: a loaded section whose highest seq is exhausted must
	//! NOT wrap the next assignment to zero - `m_nextSeq = highest + 1`
	//! overflowed, so the next append wrote seq="0", which this same loader
	//! rejects as malformed (a seq of zero is refused at load). The section
	//! was claimed and then made unwritable. An exhausted sequence is
	//! refused instead, claiming nothing.
	void anExhaustedSequenceIsRefusedRatherThanWrappedToZero()
	{
		QDomDocument document;
		document.setContent(QStringLiteral(
			"<z:provenance v=\"1\" seq=\"18446744073709551615\">"
			"<z:change seq=\"18446744073709551614\" at=\"2026-01-01T00:00:00Z\""
			" actor=\"human\" instance=\"0123abcd-456\" command=\"track.add\"/>"
			"<z:change seq=\"18446744073709551615\" at=\"2026-01-01T00:00:01Z\""
			" actor=\"human\" instance=\"0123abcd-456\" command=\"clip.add\"/>"
			"</z:provenance>"));
		const QDomElement section = document.documentElement();

		// Nothing was claimed: the section in memory is untouched, so the
		// caller's preserve-verbatim path keeps the original bytes.
		const int heldBefore = heldChanges().size();
		const quint64 lastBefore = provenance::Section::instance().lastSeq();
		QVERIFY2(!provenance::Section::instance().load(section),
			"a section whose sequence space is exhausted must be refused, not adopted");
		QCOMPARE(heldChanges().size(), heldBefore);
		QCOMPARE(provenance::Section::instance().lastSeq(), lastBefore);
	}

	//! THE SEQUENCE SPELLING: writeTo uses QString::number, so a leading zero
	//! is not a spelling this writer could have emitted. Refuse it instead of
	//! claiming it and normalising it on the next save.
	void aNoncanonicalSequenceSpellingIsRefusedRatherThanNormalised()
	{
		QDomDocument document;
		document.setContent(QStringLiteral(
			"<z:provenance v=\"1\" seq=\"1\">"
			"<z:change seq=\"01\" at=\"2026-01-01T00:00:00Z\""
			" actor=\"human\" instance=\"0123abcd-456\" command=\"track.add\"/>"
			"</z:provenance>"));
		const int heldBefore = heldChanges().size();
		const quint64 lastBefore = provenance::Section::instance().lastSeq();
		QVERIFY2(!provenance::Section::instance().load(document.documentElement()),
			"a sequence spelling the writer never emits must be refused, not normalized");
		QCOMPARE(heldChanges().size(), heldBefore);
		QCOMPARE(provenance::Section::instance().lastSeq(), lastBefore);
	}

	//! THE ORDER: entries this writer produced are strictly ascending in seq
	//! (it assigns m_nextSeq++ and appends), and the section's own `seq` is
	//! the highest of them (writeTo sets it to lastSeq()). A section whose
	//! entries descend - 3, 1 - was never written by this writer; claiming it
	//! would append a further entry after the descent, leaving a file its own
	//! loader refuses. Such a section is preserved verbatim, not claimed.
	void anOutOfOrderSectionIsRefusedRatherThanAdopted()
	{
		QDomDocument document;
		document.setContent(QStringLiteral(
			"<z:provenance v=\"1\" seq=\"3\">"
			"<z:change seq=\"3\" at=\"2026-01-01T00:00:00Z\" actor=\"human\""
			" instance=\"0123abcd-456\" command=\"track.add\"/>"
			"<z:change seq=\"1\" at=\"2026-01-01T00:00:01Z\" actor=\"human\""
			" instance=\"0123abcd-456\" command=\"clip.add\"/>"
			"</z:provenance>"));
		const QDomElement section = document.documentElement();

		const int heldBefore = heldChanges().size();
		const quint64 lastBefore = provenance::Section::instance().lastSeq();
		QVERIFY2(!provenance::Section::instance().load(section),
			"entries that do not ascend in seq must be refused, not adopted");
		QCOMPARE(heldChanges().size(), heldBefore);
		QCOMPARE(provenance::Section::instance().lastSeq(), lastBefore);
	}

	//! THE ENTRY SCHEMA: the writer emits exactly seq, at, actor, instance,
	//! command and the three optional digests/target - nothing else, and the
	//! first five always. An entry carrying an unknown attribute, or missing
	//! one of the four the writer always writes, is a shape this writer never
	//! produced: claiming it and rewriting it on the next save would DROP
	//! that attribute - the rewrite the append-only rule forbids. Such a
	//! section is preserved verbatim, not claimed.
	void anEntryWithAnUnknownAttributeOrAMissingFieldIsRefused()
	{
		const QString shape = QStringLiteral(
			"<z:change %1 at=\"2026-01-01T00:00:00Z\" actor=\"human\""
			" instance=\"0123abcd-456\" command=\"track.add\" target=\"trk-1\"/>");
		const QString sectionAround = QStringLiteral(
			"<z:provenance v=\"1\" seq=\"1\">%1</z:provenance>");

		auto refuses = [this, &sectionAround](const QString& entry, const char* why) {
			QDomDocument document;
			document.setContent(sectionAround.arg(entry));
			const int heldBefore = heldChanges().size();
			const quint64 lastBefore = provenance::Section::instance().lastSeq();
			QVERIFY2(!provenance::Section::instance().load(document.documentElement()), why);
			QCOMPARE(heldChanges().size(), heldBefore);
			QCOMPARE(provenance::Section::instance().lastSeq(), lastBefore);
		};

		refuses(shape.arg(QStringLiteral("seq=\"1\" extra=\"data\"")),
			"an entry with an unrecognized attribute must be refused, not rewritten without it");
		refuses(shape.arg(QString()), "an entry with no seq is already refused");
		// A missing required field, spelled by hand since the shape above
		// always carries all four.
		refuses(QStringLiteral("<z:change seq=\"1\" at=\"2026-01-01T00:00:00Z\""
				" actor=\"human\" instance=\"0123abcd-456\"/>"),
			"an entry with no command must be refused, not rewritten with an empty one");
	}

	//! An entry with future content is not a shape this writer can reproduce.
	//! Refuse the entire section so the unclaimed path preserves both elements
	//! and text rather than rebuilding each <z:change> as an empty element.
	void aChangeWithChildContentIsPreservedWhenTheProjectIsResaved()
	{
		QString xml = readFile(m_pristine);
		const int closingSong = xml.lastIndexOf(QStringLiteral("</song>"));
		QVERIFY(closingSong >= 0);
		xml.insert(closingSong, QStringLiteral(
			"<z:provenance v=\"1\" seq=\"2\">"
			"<z:change seq=\"1\" at=\"2026-01-01T00:00:00Z\" actor=\"human\""
			" instance=\"0123abcd-456\" command=\"track.add\"><z:future/></z:change>"
			"<z:change seq=\"2\" at=\"2026-01-01T00:00:01Z\" actor=\"human\""
			" instance=\"0123abcd-456\" command=\"clip.add\">future text</z:change>"
			"</z:provenance>"));

		const QString input = m_dir.filePath(QStringLiteral("future-content.mmp"));
		QFile file(input);
		QVERIFY(file.open(QIODevice::WriteOnly));
		const QByteArray inputBytes = xml.toUtf8();
		QCOMPARE(file.write(inputBytes), qint64(inputBytes.size()));
		file.close();

		loadProject(input);
		const QString output = m_dir.filePath(QStringLiteral("future-content-resaved.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(output, false));
		const QString saved = readFile(output);
		QVERIFY2(saved.contains(QStringLiteral("<z:future"))
			&& saved.contains(QStringLiteral("future text")),
			"provenance change content must survive a load and save");
		QVERIFY(heldChanges().isEmpty());
	}

	//! THE ACTOR: a session KIND, never a person (1.9: "not a credential, not
	//! a user identity - the file must be shareable"). Outside a socket scope
	//! the attribution is "human"; the instance is the same non-identifying
	//! per-process token <head writer> wears - a random UUID fragment, no name,
	//! no path, no address.
	void theActorIsASessionKindNeverAPerson()
	{
		loadProject(m_pristine);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("transport.punch_set"),
			QJsonObject{{QStringLiteral("start"), 0}, {QStringLiteral("end"), 8}}).ok);

		const QList<provenance::Change> changes = heldChanges();
		QCOMPARE(changes.size(), 1);
		QCOMPARE(changes.at(0).actor, QStringLiteral("human"));
		// MEASURED shape of ProjectIds::writerInstance():
		// QUuid::createUuid().toString(WithoutBraces).left(12) - a random UUID
		// fragment, eight hex digits then the group dash then three more.
		// Nothing identifying: no name, no path, no address.
		QVERIFY2(QRegularExpression(QStringLiteral("^[0-9a-f]{8}-[0-9a-f]{3}$"))
			.match(changes.at(0).instance).hasMatch(),
			"the instance must be the bare UUID fragment, not anything identifying");
		QVERIFY(ControlRegistry::instance()->hasCommand(changes.at(0).command));
	}

	// Cluster new-p10-324: the <z:change> target must come from an ADDRESS field,
	// never from a track name that merely spells one. Defined in the companion
	// header below (Gate 7: this file is already at its measured length).
	void aTrackNameThatLooksLikeAnAddressIsNotRecordedAsTheTarget();
	void aStateWithNoAddressFieldRecordsNoTarget();
	void theFirstAddressFieldInKeyOrderIsStillTheTarget();
	void aRenamedTrackKeepsItsAddressAsTheTarget();
};

#include "ProvenanceTargetTest.h"

QTEST_GUILESS_MAIN(ProvenanceSectionTest)
#include "ProvenanceSectionTest.moc"
