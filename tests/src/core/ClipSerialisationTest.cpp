/*
 * ClipSerialisationTest.cpp - Slice 1 of the clip-and-capture wave (task #611):
 *                             the clip's authored source window survives a save.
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

// A window that does not survive a save is worthless (docs/CLIP-CAPTURE-DESIGN.md
// §§2.6, 4.1). Slice 1 therefore adds two additive attributes to <sampleclip> -
// `srcin`/`srcout`, in source frames - plus the `autoresize="0"` dependency §2.6
// names, and this file holds the round trip.
//
// I9 (additive serialisation) is the other half: a clip with no trim writes
// exactly the attribute set it wrote before this slice. That is asserted at the
// element level and at the project level.
//
// Note on byte comparison: a Clip serialises a <journallingObject id="..."/>
// child, and that id is per object, so two distinct clips can never be compared
// byte for byte (which is why the SlideNotesTest pattern, where a Note has no
// such child, cannot be copied verbatim). The comparisons below neutralise that
// CHILD's id - and nothing else - and then compare byte for byte; the clip
// element's own `id` stays in the compared text, because it is the stable clip
// id a restore must hand back (cluster 2721).

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>
#include <QDomNode>
#include <QFile>
#include <QMap>
#include <QRegularExpression>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>

#include <cmath>

#include "AudioEngine.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "LmmsTypes.h"
#include "MidiClip.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

using namespace lmms;

namespace
{

constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 44100;
constexpr int kSeconds = 4;

//! The frames an embedded (base64) sample carries in the regressions below.
constexpr int kEmbeddedFrames = 4;

//! The attribute set SampleClip::saveSettings wrote before this slice, sorted the
//! way attributeNames() sorts. `srcin`/`srcout` are deliberately absent.
QStringList upstreamAttributeNames()
{
	return QStringList{ "autoresize", "len", "muted", "off", "pos", "sample_rate", "src" };
}

/*! The set this build writes: the upstream set PLUS the clip's stable id.
 *
 *  Clip::saveState() sets `id` on the clip's own element whenever that element
 *  is a DOCUMENT element (src/core/Clip.cpp, `ProjectIds::isDocumentElement` -
 *  SPEC-stable-ids.md R2, slice 2: "the id is written into the project file as
 *  an `id` attribute on the object's own element"), and a save into a track
 *  element is one. So `id` is part of the clip's on-disk shape now, which is
 *  what the size-8-vs-7 failure at the I9 assertion below measured - the
 *  additive-only guard is unchanged: this list is still exact, so any OTHER
 *  attribute the engine grows still fails the test.
 */
QStringList engineAttributeNames()
{
	QStringList names = upstreamAttributeNames();
	names << QStringLiteral("id");
	names.sort();
	return names;
}

QStringList attributeNames(const QDomElement& element)
{
	QStringList names;
	const QDomNamedNodeMap attributes = element.attributes();
	for (int i = 0; i < attributes.length(); ++i)
	{
		names << attributes.item(i).nodeName();
	}
	names.sort();
	return names;
}

QString nodeToString(const QDomNode& node)
{
	QString out;
	QTextStream stream(&out);
	node.save(stream, 2);
	stream.flush();
	return out;
}

/*! A serialised node with only the per-object JOURNALLING id neutralised.
 *
 *  A clip appends a `<journallingObject id="..."/>` child, and that id is per
 *  object, so two distinct clips can never be compared byte for byte. That
 *  child's id is the only thing this helper rewrites.
 *
 *  The clip element's own `id` attribute is NOT rewritten: it is the clip's
 *  STABLE id (SPEC-stable-ids.md R2/R6), authored state that a restore hands
 *  back, and neutralising it is what let a `restoreState()` that dropped the id
 *  keep this file's round-trip comparisons green (cluster 2721). The id is
 *  compared as part of these strings and asserted on its own, by value, in
 *  `aClipsStableIdSurvivesASaveAndAReopen` and in both comparison slots.
 */
QString withoutJournallingIds(const QString& text)
{
	static const QRegularExpression journalIdPattern("<journallingObject id=\"[0-9]+\"");
	QString out = text;
	out.replace(journalIdPattern, "<journallingObject id=\"N\"");
	return out;
}

//! The attributes of the first element with `name`, as a string map.
QMap<QString, QString> attributesOf(const QString& xml, const QString& name)
{
	QDomDocument doc;
	if (!doc.setContent(xml.toUtf8())) { return {}; }
	const QDomNodeList elements = doc.elementsByTagName(name);
	if (elements.length() == 0) { return {}; }
	const QDomNamedNodeMap attributes = elements.item(0).toElement().attributes();
	QMap<QString, QString> out;
	for (int i = 0; i < attributes.length(); ++i)
	{
		out.insert(attributes.item(i).nodeName(), attributes.item(i).nodeValue());
	}
	return out;
}

QString readWholeFile(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return {}; }
	return QString::fromUtf8(file.readAll());
}

/*! A real 16-bit mono WAV on disk.
 *
 *  SampleClip::loadSettings() only accepts a `src` whose file exists, so a round
 *  trip through the serialiser needs one.
 */
QString writeToneWav(const QString& path)
{
	const auto frames = static_cast<int>(kRate) * kSeconds;
	QByteArray pcm;
	pcm.reserve(frames * 2);
	for (int i = 0; i < frames; ++i)
	{
		const auto value = static_cast<qint16>(0.5 * 32767.0 * std::sin(2.0 * kPi * 440.0 * i / kRate));
		pcm.append(static_cast<char>(value & 0xff));
		pcm.append(static_cast<char>((value >> 8) & 0xff));
	}

	QByteArray out;
	const auto put32 = [&out](quint32 v) {
		out.append(static_cast<char>(v & 0xff));
		out.append(static_cast<char>((v >> 8) & 0xff));
		out.append(static_cast<char>((v >> 16) & 0xff));
		out.append(static_cast<char>((v >> 24) & 0xff));
	};
	const auto put16 = [&out](quint16 v) {
		out.append(static_cast<char>(v & 0xff));
		out.append(static_cast<char>((v >> 8) & 0xff));
	};

	out.append("RIFF");
	put32(36 + pcm.size());
	out.append("WAVEfmt ");
	put32(16);
	put16(1);                       // PCM
	put16(1);                       // mono
	put32(kRate);
	put32(kRate * 2);               // byte rate
	put16(2);                       // block align
	put16(16);                      // bits
	out.append("data");
	put32(pcm.size());
	out.append(pcm);

	QFile file(path);
	if (!file.open(QIODevice::WriteOnly)) { return {}; }
	file.write(out);
	file.close();
	return path;
}

//! A sample clip on `track` whose source is the WAV at `wavPath`.
SampleClip* makeFileClip(SampleTrack& track, const QString& wavPath)
{
	auto* clip = dynamic_cast<SampleClip*>(track.createClip(TimePos(0)));
	Q_ASSERT(clip != nullptr);
	clip->setSampleFile(wavPath);
	return clip;
}

} // namespace


class ClipSerialisationTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(m_dir.isValid());
		m_wav = writeToneWav(m_dir.filePath("tone.wav"));
		m_project = m_dir.filePath("roundtrip.mmp");
		m_projectAgain = m_dir.filePath("roundtrip-again.mmp");
		m_namedProject = m_dir.filePath("named-clip.mmp");
		m_stableIdProject = m_dir.filePath("stable-id.mmp");
		QVERIFY(QFile::exists(m_wav));
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! Cluster 2721: the normaliser's own rule - the defect this cluster found.
	//! `withoutJournallingIds()` may rewrite the JOURNALLING child's id (it is per
	//! object, so no two clips can share one) and must leave the clip element's own
	//! `id` alone: that is the clip's STABLE id, an `id` attribute on the object's
	//! own element (docs/specs/SPEC-stable-ids.md R2, and R6 - "the journal id is
	//! not the stable id"). A regex that rewrites every numeric `id` makes the
	//! round-trip comparisons in this file blind to a dropped stable id, which is
	//! how they used to hide one.
	//!
	//! Two slots, not one, so that each half is observed on its own: a broad regex
	//! fails `...OnALiteral` first, which would hide whether the serialised-bytes
	//! half still discriminates.
	void normalisationPreservesStableIdOnALiteral()
	{
		const QString xml = QStringLiteral("<sampleclip id=\"42\"><journallingObject id=\"123\"/></sampleclip>");
		const QString expected = QStringLiteral("<sampleclip id=\"42\"><journallingObject id=\"N\"/></sampleclip>");
		QCOMPARE(withoutJournallingIds(xml), expected);
	}

	//! Cluster 2721, the other half: the same rule on the bytes `Clip::saveState()`
	//! really writes. Two elements that differ only in the clip element's id must
	//! not compare equal after normalisation, while two that differ only in the
	//! journalling child's id must.
	void normalisationPreservesStableIdOnSerialisedBytes()
	{
		SampleTrack track(Engine::getSong());
		auto* clip = makeFileClip(track, m_wav);
		QDomDocument doc;
		QDomElement parent = doc.createElement("track");
		const QDomElement element = clip->saveState(doc, parent);

		QDomElement otherStableId = element.cloneNode(true).toElement();
		otherStableId.setAttribute("id", clip->id() + 1);
		QVERIFY2(withoutJournallingIds(nodeToString(otherStableId)) != withoutJournallingIds(nodeToString(element)),
			"the normaliser rewrote the clip element's own id, which is the clip's stable id");

		QDomElement otherJournalId = element.cloneNode(true).toElement();
		QDomElement journal = otherJournalId.firstChildElement("journallingObject");
		QVERIFY(!journal.isNull());
		journal.setAttribute("id", journal.attribute("id").toInt() + 1);
		QCOMPARE(withoutJournallingIds(nodeToString(otherJournalId)), withoutJournallingIds(nodeToString(element)));
	}

	//! I9: an untrimmed clip writes exactly the attributes it wrote before this
	//! slice, and its state round-trips through the serialiser unchanged.
	void untrimmedClipSerialisesExactlyAsBefore()
	{
		SampleTrack track(Engine::getSong());
		auto* clip = makeFileClip(track, m_wav);
		QCOMPARE(static_cast<int>(clip->sample().buffer()->size()), kRate * kSeconds);

		QDomDocument doc;
		QDomElement parent = doc.createElement("track");
		const QDomElement element = clip->saveState(doc, parent);
		QCOMPARE(element.nodeName(), QString("sampleclip"));
		QCOMPARE(attributeNames(element), engineAttributeNames());
		QVERIFY(!element.hasAttribute("srcin"));
		QVERIFY(!element.hasAttribute("srcout"));
		QCOMPARE(element.attribute("autoresize"), QString("1"));

		// load and re-save: the same authored state, attribute for attribute
		SampleTrack reloadedTrack(Engine::getSong());
		auto* reloaded = makeFileClip(reloadedTrack, m_wav);
		reloaded->restoreState(element);

		QDomDocument doc2;
		QDomElement parent2 = doc2.createElement("track");
		const QDomElement element2 = reloaded->saveState(doc2, parent2);
		QCOMPARE(attributeNames(element2), engineAttributeNames());
		// the stable id is authored state: asserted by value, not normalised away
		QCOMPARE(element.attribute("id").toInt(), clip->id());
		QCOMPARE(element2.attribute("id").toInt(), clip->id());
		QCOMPARE(withoutJournallingIds(nodeToString(element2)), withoutJournallingIds(nodeToString(element)));
	}

	//! Slice 1: the window is persisted, and it comes back identical.
	void trimmedWindowRoundTrips()
	{
		const f_cnt_t in = 2 * kRate;
		const f_cnt_t out = 3 * kRate;

		SampleTrack track(Engine::getSong());
		auto* clip = makeFileClip(track, m_wav);
		clip->setSampleStartFrame(in);
		clip->setSamplePlayLength(out);
		const auto authoredLength = static_cast<f_cnt_t>(clip->length());

		QDomDocument doc;
		QDomElement parent = doc.createElement("track");
		const QDomElement element = clip->saveState(doc, parent);
		QCOMPARE(element.attribute("srcin").toULongLong(), static_cast<qulonglong>(in));
		QCOMPARE(element.attribute("srcout").toULongLong(), static_cast<qulonglong>(out));
		// §2.6: a trim is a manual edit, and the file must say so
		QCOMPARE(element.attribute("autoresize"), QString("0"));

		SampleTrack reloadedTrack(Engine::getSong());
		auto* reloaded = makeFileClip(reloadedTrack, m_wav);
		reloaded->restoreState(element);

		QCOMPARE(reloaded->sampleWindow(), SampleWindow(in, out));
		QCOMPARE(static_cast<f_cnt_t>(reloaded->sample().startFrame()), in);
		QCOMPARE(static_cast<f_cnt_t>(reloaded->sample().endFrame()), out);
		QCOMPARE(reloaded->getAutoResize(), false);
		// §2.6: `len` stays authoritative, so the clip's length is what was saved
		QCOMPARE(static_cast<f_cnt_t>(reloaded->length()), authoredLength);

		// and the reloaded clip re-saves the same window (no drift)
		QDomDocument doc2;
		QDomElement parent2 = doc2.createElement("track");
		const QDomElement element2 = reloaded->saveState(doc2, parent2);
		// the stable id survives a restore of the trimmed element too
		QCOMPARE(element2.attribute("id").toInt(), clip->id());
		QCOMPARE(withoutJournallingIds(nodeToString(element2)), withoutJournallingIds(nodeToString(element)));
	}

	//! Cluster 2721, the element boundary: the clip's STABLE id is authored state
	//! (SPEC-stable-ids.md R2 - an `id` attribute on the object's own element, R6
	//! - not the journalling id). `Clip::restoreState()` hands the file's id back
	//! and the next save writes it again, so a clip that was reloaded is the SAME
	//! `clip-<n>`.
	//!
	//! This is the assertion the round-trip comparisons in this file could not
	//! make: they normalised every numeric `id` in the element, so a restore that
	//! dropped the clip's own id still compared equal against the original.
	void aRestoredClipsStableIdIsWrittenBackOnTheNextSave()
	{
		SampleTrack track(Engine::getSong());
		auto* clip = makeFileClip(track, m_wav);
		const int clipId = clip->id();
		QVERIFY(clipId >= 0);

		QDomDocument doc;
		QDomElement parent = doc.createElement("track");
		const QDomElement authored = clip->saveState(doc, parent);
		QCOMPARE(authored.attribute("id").toInt(), clipId);

		// a clip built from scratch wears a different id, and the element hands
		// the authored one back
		SampleTrack restoredTrack(Engine::getSong());
		auto* restored = makeFileClip(restoredTrack, m_wav);
		QVERIFY(restored->id() != clipId);
		restored->restoreState(authored);
		QCOMPARE(restored->id(), clipId);

		QDomDocument doc2;
		QDomElement parent2 = doc2.createElement("track");
		const QDomElement again = restored->saveState(doc2, parent2);
		QCOMPARE(again.attribute("id").toInt(), clipId);
		QCOMPARE(withoutJournallingIds(nodeToString(again)), withoutJournallingIds(nodeToString(authored)));
	}

	//! The whole-project round trip: a window set, the project saved, reloaded, and
	//! the window identical - the acceptance criterion for this slice.
	void wholeProjectWithAWindowRoundTrips()
	{
		const f_cnt_t in = kRate;
		const f_cnt_t out = 3 * kRate;

		{
			SampleTrack track(Engine::getSong());
			auto* clip = makeFileClip(track, m_wav);
			clip->setSampleStartFrame(in);
			clip->setSamplePlayLength(out);
			QVERIFY(Engine::getSong()->saveProjectFile(m_project));
		}

		QVERIFY(QFile::exists(m_project));
		const auto saved = readWholeFile(m_project);
		QVERIFY(saved.contains(QString("srcin=\"%1\"").arg(in)));
		QVERIFY(saved.contains(QString("srcout=\"%1\"").arg(out)));
		QVERIFY(saved.contains("autoresize=\"0\""));

		Engine::getSong()->loadProject(m_project);

		auto* reloaded = firstSampleClip();
		QVERIFY(reloaded != nullptr);
		QCOMPARE(reloaded->sampleWindow(), SampleWindow(in, out));
		QCOMPARE(static_cast<f_cnt_t>(reloaded->sample().startFrame()), in);
		QCOMPARE(static_cast<f_cnt_t>(reloaded->sample().endFrame()), out);

		// a second save of the loaded project carries the same window: the round
		// trip is stable, not merely lossless once
		QVERIFY(Engine::getSong()->saveProjectFile(m_projectAgain));
		const auto again = readWholeFile(m_projectAgain);
		QVERIFY(!again.isEmpty());
		const auto windowBefore = attributesOf(saved, "sampleclip");
		const auto windowAfter = attributesOf(again, "sampleclip");
		QVERIFY(!windowBefore.isEmpty());
		QCOMPARE(windowAfter.value("srcin"), windowBefore.value("srcin"));
		QCOMPARE(windowAfter.value("srcout"), windowBefore.value("srcout"));
		QCOMPARE(windowAfter.value("autoresize"), windowBefore.value("autoresize"));
		QCOMPARE(windowAfter.value("len"), windowBefore.value("len"));
	}

	//! BUG-CLIPREV: `reversed` is reset on absence by a restore. The writer emits the
	//! attribute only for a reversed source, so absence means "not reversed" - not
	//! "no change". Reading it as "no change" left the LIVE flag alone, so a restore
	//! over a clip the GUI had since reversed (SampleClipView's toggle writes no
	//! journal step of its own) left the clip reversed.
	//!
	//! The element here has no `src`, which isolates the loader's own rule: the
	//! loader's setSampleFile() path REPLACES the Sample outright (a separate
	//! mechanism, and the one docs/KNOWN-LIMITATIONS.md documents for the window),
	//! so a source-carrying element would clear the flag for a reason that is not
	//! this rule. Both paths must end un-reversed; only this one measures the rule.
	void reversedIsResetOnAbsenceAndAppliedWhenPresent()
	{
		SampleTrack track(Engine::getSong());
		auto* clip = makeFileClip(track, m_wav);
		QSignalSpy reversedSpy(clip, &SampleClip::wasReversed);
		QVERIFY(reversedSpy.isValid());

		// the write rule: a clip that is not reversed writes no attribute
		QDomDocument doc;
		QDomElement parent = doc.createElement("track");
		const QDomElement checkpoint = clip->saveState(doc, parent);
		QVERIFY(!checkpoint.hasAttribute("reversed"));
		QCOMPARE(clip->sample().reversed(), false);

		// the loader's rule for an ABSENT attribute, over a live reversal: not
		// reversed, and the view told so it repaints
		QDomElement withoutSource = checkpoint.cloneNode(true).toElement();
		withoutSource.removeAttribute("src");
		clip->sample().setReversed(true);
		reversedSpy.clear();
		clip->restoreState(withoutSource);
		QCOMPARE(clip->sample().reversed(), false);
		QCOMPARE(reversedSpy.count(), 1);

		// and the same for the real checkpoint, which does carry `src`
		clip->sample().setReversed(true);
		clip->restoreState(checkpoint);
		QCOMPARE(clip->sample().reversed(), false);

		// positive control: with the attribute present it still applies, and the
		// round trip through the serialiser is unchanged for a reversed clip
		clip->sample().setReversed(true);
		QDomDocument doc2;
		QDomElement parent2 = doc2.createElement("track");
		const QDomElement reversed = clip->saveState(doc2, parent2);
		QCOMPARE(reversed.attribute("reversed"), QString("true"));

		clip->sample().setReversed(false);
		reversedSpy.clear();
		clip->restoreState(reversed);
		QCOMPARE(clip->sample().reversed(), true);
		QCOMPARE(reversedSpy.count(), 1);
	}

	//! gui-1129: the clip's NAME is authored state. The Inspector's Name row
	//! (`src/gui/shell/InspectorPanel.cpp:385`), the arranger's accessible
	//! description and `clip.list`'s filter all read `Clip::name()`, and
	//! `clip.import_file` names a dropped sample after its source file
	//! (`src/core/ControlCommandsClipImportFile.cpp:426`), so the session that
	//! dropped kick.wav had a clip called "kick". `SampleClip::saveSettings`
	//! wrote every placement attribute and no name, so the reopened project
	//! showed "(untitled)" where the session had "kick".
	//!
	//! This slot is the QA's repro at the project boundary: name the clip, save
	//! the project, load it back, read the name of the clip that returns.
	void aNamedSampleClipKeepsItsNameThroughASaveAndReopen()
	{
		Engine::getSong()->clearProject();
		{
			SampleTrack track(Engine::getSong());
			auto* clip = makeFileClip(track, m_wav);
			clip->setName(QStringLiteral("kick"));
			QVERIFY(Engine::getSong()->saveProjectFile(m_namedProject));
		}

		const auto saved = readWholeFile(m_namedProject);
		QVERIFY(!saved.isEmpty());
		QCOMPARE(attributesOf(saved, QStringLiteral("sampleclip")).value(QStringLiteral("name")),
				 QStringLiteral("kick"));

		Engine::getSong()->loadProject(m_namedProject);
		auto* reloaded = firstSampleClip();
		QVERIFY(reloaded != nullptr);
		QCOMPARE(reloaded->name(), QStringLiteral("kick"));
	}

	//! gui-1129, the element rules the project round trip rests on: a named clip
	//! writes `name`; a restore takes it back; an element written BEFORE the name
	//! (an older project, or the journal checkpoint taken before a rename) loads
	//! unnamed, so the rename's checkpoint is a true inverse; and a clip nobody
	//! named writes nothing at all, which is what keeps every project saved before
	//! this attribute byte for byte as it was (the I9 slot above pins that set).
	void aSampleClipNameIsWrittenRestoredAndResetOnAbsence()
	{
		SampleTrack track(Engine::getSong());
		auto* clip = makeFileClip(track, m_wav);

		QDomDocument doc;
		QDomElement parent = doc.createElement(QStringLiteral("track"));
		const QDomElement unnamed = clip->saveState(doc, parent);
		QVERIFY2(!unnamed.hasAttribute(QStringLiteral("name")),
				 "an unnamed clip grew a name attribute");

		// Quotes and a non-ASCII character survive the XML escaping unchanged.
		const QString authored = QStringLiteral("kick \"low\" 鼓");
		clip->setName(authored);
		QDomDocument doc2;
		QDomElement parent2 = doc2.createElement(QStringLiteral("track"));
		const QDomElement named = clip->saveState(doc2, parent2);
		QCOMPARE(named.attribute(QStringLiteral("name")), authored);

		SampleTrack otherTrack(Engine::getSong());
		auto* reloaded = makeFileClip(otherTrack, m_wav);
		reloaded->restoreState(named);
		QCOMPARE(reloaded->name(), authored);

		// A checkpoint from before the rename restores "unnamed", not the live name.
		reloaded->restoreState(unnamed);
		QVERIFY2(reloaded->name().isEmpty(), "a pre-rename checkpoint left the new name in place");
	}

	//! Luna cluster 3261: `MidiClip::loadSettings()` reset `m_steps` only when it
	//! was exactly 0, so a project carrying a negative or astronomically large
	//! `steps` loaded it verbatim. `MidiClipView`'s beat step-menu then evaluates
	//! `(at.x() - BORDER_WIDTH) * m_steps` and `m_steps - 1` in `int`, which
	//! overflows for exactly those values.
	//!
	//! `m_steps` is private (only `gui::MidiClipView` is a friend), so the value
	//! is observed the way the project file states it: `saveState()` writes the
	//! `steps` attribute, and a load of a malformed one must not survive it.
	void aMalformedStepCountDoesNotSurviveALoad()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);

		QDomDocument doc;
		QDomElement parent = doc.createElement("track");
		const QDomElement authored = clip->saveState(doc, parent);
		const int sane = authored.attribute("steps").toInt();
		QVERIFY(sane > 0);

		// the loader's own reset rule still holds for 0 (unchanged behaviour)
		for (const QString& malformed : {QStringLiteral("-2147483648"), QStringLiteral("2147483647"),
										  QStringLiteral("-1"), QStringLiteral("0")})
		{
			QDomElement broken = authored.cloneNode(true).toElement();
			broken.setAttribute("steps", malformed);
			clip->restoreState(broken);

			QDomDocument doc2;
			QDomElement parent2 = doc2.createElement("track");
			const int loaded = clip->saveState(doc2, parent2).attribute("steps").toInt();
			QVERIFY2(loaded > 0, qPrintable(QStringLiteral("steps=\"%1\" loaded as %2")
										   .arg(malformed).arg(loaded)));
			QVERIFY2(loaded <= sane * 64,
					 qPrintable(QStringLiteral("steps=\"%1\" loaded as %2, wildly out of range")
								.arg(malformed).arg(loaded)));
		}
	}

	//! The other side of the same load: a pattern longer than one bar is legitimate (addSteps and
	//! cloneSteps grow it), and a multi-bar step count must come back from a save and load unchanged.
	void aMultiBarStepCountSurvivesALoad()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);

		QDomDocument doc;
		QDomElement parent = doc.createElement("track");
		const QDomElement authored = clip->saveState(doc, parent);
		for (const QString& steps : {QStringLiteral("256"), QStringLiteral("1024")})
		{
			QDomElement wide = authored.cloneNode(true).toElement();
			wide.setAttribute("steps", steps);
			clip->restoreState(wide);

			QDomDocument doc2;
			QDomElement parent2 = doc2.createElement("track");
			const int loaded = clip->saveState(doc2, parent2).attribute("steps").toInt();
			QCOMPARE(loaded, steps.toInt());
		}
	}

	//! Clone Steps (the beat clip's duplicate-the-pattern action) must clone the whole step
	//! note, chance included: a 50% step cloned at 100% plays every pass instead of every
	//! other, which is a different pattern wearing the same pitches. The velocity jitter
	//! and the ratchet (conditions.repeats) are the same class of per-step setting and are
	//! pinned here beside the chance, so the clone cannot quietly go back to cherry-picking
	//! the fields that happened to exist when it was written.
	void cloningStepsPreservesChanceAndTheOtherStepSettings()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		const int stepsPerBar = TimePos::stepsPerBar();
		QVERIFY(stepsPerBar > 5);

		Note* source = clip->addStepNote(2);
		QVERIFY(source != nullptr);
		source->setKey(65);
		source->setLength(TimePos(36));
		source->setVolume(static_cast<volume_t>(140));
		source->setPanning(static_cast<panning_t>(25));
		source->setProbability(0.5f);
		source->setVelocityJitter(0.25f);
		NoteConditions conditions;
		conditions.repeats = 2;
		source->setConditions(conditions);
		source->setMuted(true);
		source->setSlide(true);
		source->rememberTiming();
		source->setSelected(true);
		source->setIsPlaying(true);

		// An untouched step beside it: the default chance must stay the default.
		QVERIFY(clip->addStepNote(5) != nullptr);

		clip->cloneSteps();

		const Note* original = clip->noteAtStep(2);
		const Note* cloned = clip->noteAtStep(2 + stepsPerBar);
		QVERIFY(original != nullptr);
		QVERIFY(cloned != nullptr);
		QVERIFY(cloned->pos() == TimePos::stepPosition(2 + stepsPerBar));
		QCOMPARE(cloned->key(), 65);
		QVERIFY(cloned->length() == TimePos(36));
		QCOMPARE(cloned->getVolume(), static_cast<volume_t>(140));
		QCOMPARE(cloned->getPanning(), static_cast<panning_t>(25));
		QCOMPARE(cloned->probability(), 0.5f);
		QCOMPARE(cloned->velocityJitter(), 0.25f);
		QCOMPARE(cloned->conditions().repeats, 2);
		QCOMPARE(cloned->muted(), true);
		QCOMPARE(cloned->slide(), true);
		QCOMPARE(cloned->type(), Note::Type::Step);
		QVERIFY(cloned->id() != original->id());
		// Transient edit/playback state is not a setting: a fresh clone is not
		// selected or playing just because its source was, and the source's
		// pre-quantise timing (kept for the source's position) must not travel
		// to the clone's new position.
		QCOMPARE(cloned->selected(), false);
		QCOMPARE(cloned->isPlaying(), false);
		QCOMPARE(cloned->hasUnquantisedTiming(), false);

		const Note* defaultClone = clip->noteAtStep(5 + stepsPerBar);
		QVERIFY(defaultClone != nullptr);
		QCOMPARE(defaultClone->probability(), 1.f);
		QCOMPARE(defaultClone->velocityJitter(), 0.f);

		// The source is untouched by being cloned, and no extra notes appear.
		QCOMPARE(original->probability(), 0.5f);
		QCOMPARE(clip->notes().size(), std::size_t{4});

		// Cloning the doubled pattern again carries the chance into the next copy too.
		clip->cloneSteps();
		const Note* twiceCloned = clip->noteAtStep(2 + 2 * stepsPerBar);
		QVERIFY(twiceCloned != nullptr);
		QCOMPARE(twiceCloned->probability(), 0.5f);
		QCOMPARE(twiceCloned->velocityJitter(), 0.25f);
		QCOMPARE(twiceCloned->conditions().repeats, 2);
	}

	//! Cluster new-p10-342: an embedded sample whose stated rate is not positive.
	//!
	//! The loader used to hand the parsed `sample_rate` straight to
	//! SampleBuffer::fromBase64(), which built a buffer without checking the
	//! rate - and the clip's mapping divides by it (Engine::framesPerTick), so
	//! a zero-rate buffer produced the invalid frame counts the finding names.
	//!
	//! The DECIDED rule on this line (cluster new-p12-204, which the train kept
	//! when it reverted this cluster): a rate that is not positive loads the way
	//! an absent one loads - the engine's own output rate - so the user's
	//! embedded frames SURVIVE the load instead of being discarded. This pins
	//! that rule at the project boundary: the rate the buffer ends up with is
	//! the engine's, the frames are still there, and the mapping that divides
	//! by the rate is finite and positive.
	void embeddedSampleWithAnUnusableRateLoadsAtTheOutputRate()
	{
		const auto outputRate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
		QVERIFY(outputRate > 0);

		// "0", a negative one, and text QString::toInt() reads back as 0
		for (const QString& statedRate :
			 {QStringLiteral("0"), QStringLiteral("-44100"), QStringLiteral("not a rate")})
		{
			SampleTrack track(Engine::getSong());
			auto* clip = dynamic_cast<SampleClip*>(track.createClip(TimePos(0)));
			QVERIFY(clip != nullptr);
			clip->setSampleBuffer(std::make_shared<SampleBuffer>(
				std::vector<SampleFrame>(kEmbeddedFrames, SampleFrame{0.25f, -0.25f}), kRate));

			QDomDocument doc;
			QDomElement parent = doc.createElement("track");
			QDomElement saved = clip->saveState(doc, parent);
			QVERIFY(saved.hasAttribute("data"));
			QVERIFY(saved.hasAttribute("sample_rate"));
			saved.setAttribute("sample_rate", statedRate);

			SampleTrack loadedTrack(Engine::getSong());
			auto* loaded = dynamic_cast<SampleClip*>(loadedTrack.createClip(TimePos(0)));
			QVERIFY(loaded != nullptr);
			loaded->restoreState(saved);

			// the buffer carries the engine's rate, never the stated one
			QCOMPARE(static_cast<int>(loaded->sample().sampleRate()), outputRate);
			// the frames survive the load - the rate was replaced, not the audio
			QCOMPARE(static_cast<int>(loaded->sample().buffer()->size()), kEmbeddedFrames);
			// and the mapping that divides by that rate is finite and positive
			QVERIFY(std::isfinite(loaded->clipFramesPerTick()));
			QVERIFY(loaded->clipFramesPerTick() > 0.0f);
		}
	}

	//! The factory the finding names: SampleBuffer::fromBase64() must not build
	//! a buffer whose rate is not positive, whatever a caller hands it - the
	//! clip mapping divides by that rate. The rule is the one the project
	//! loader applies (an unusable rate is the engine's own output rate), so
	//! the frames are kept and the rate is positive.
	void base64FactoryNeverBuildsANonPositiveRate()
	{
		const auto outputRate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
		QVERIFY(outputRate > 0);

		const SampleBuffer source(
			std::vector<SampleFrame>(kEmbeddedFrames, SampleFrame{0.25f, -0.25f}), kRate);
		const auto data = source.toBase64();
		QVERIFY(!data.isEmpty());

		for (const int rate : {0, -1, -44100})
		{
			auto buffer = SampleBuffer::fromBase64(data, rate);
			QVERIFY(buffer != nullptr);
			QVERIFY2(buffer->sampleRate() > 0,
				qPrintable(QStringLiteral("rate %1 reached the buffer").arg(rate)));
			QCOMPARE(static_cast<int>(buffer->sampleRate()), outputRate);
			QCOMPARE(static_cast<int>(buffer->size()), kEmbeddedFrames);
		}
	}

	//! Cluster 2721, the project boundary: the id in the file is the one the clip
	//! answers with after the project is opened again - the `clip-<n>` a client
	//! cached before the save still names this clip after it.
	//!
	//! The authored id is one the loader cannot arrive at on its own: a load
	//! resets the counter and allocates in document order (Song::loadProject ->
	//! ProjectIds::reset + beginLoad), so a one-clip document re-derives a small
	//! number and only the FILE's `id` attribute can produce this one.
	//!
	//! Last in the class on purpose: it leaves its own project loaded, and a later
	//! slot's `firstSampleClip()` would find this slot's clip first.
	void aClipsStableIdSurvivesAProjectSaveAndReopen()
	{
		constexpr int kAuthoredId = 1000;
		Engine::getSong()->clearProject();
		{
			SampleTrack track(Engine::getSong());
			auto* clip = makeFileClip(track, m_wav);
			clip->setId(kAuthoredId);
			QVERIFY(Engine::getSong()->saveProjectFile(m_stableIdProject));
		}

		const auto saved = readWholeFile(m_stableIdProject);
		QVERIFY(!saved.isEmpty());
		QCOMPARE(attributesOf(saved, QStringLiteral("sampleclip")).value(QStringLiteral("id")),
				 QString::number(kAuthoredId));

		Engine::getSong()->loadProject(m_stableIdProject);
		auto* reloaded = firstSampleClip();
		QVERIFY(reloaded != nullptr);
		QCOMPARE(reloaded->id(), kAuthoredId);
	}

private:
	//! The files a round trip needs; `m_dir` outlives every test slot.
	QString m_wav;
	QString m_project;
	QString m_projectAgain;
	//! gui-1129: the named-clip round trip's own file, so it never reuses a project
	//! another slot wrote.
	QString m_namedProject;
	//! Cluster 2721: the stable-id project round trip's own file, for the same reason.
	QString m_stableIdProject;
	QTemporaryDir m_dir;

	//! The first SampleClip in the song, in track then clip order.
	static SampleClip* firstSampleClip()
	{
		for (auto* track : Engine::getSong()->tracks())
		{
			if (auto* sampleTrack = dynamic_cast<SampleTrack*>(track))
			{
				for (int i = 0; i < sampleTrack->numOfClips(); ++i)
				{
					if (auto* clip = dynamic_cast<SampleClip*>(sampleTrack->getClip(i)))
					{
						return clip;
					}
				}
			}
		}
		return nullptr;
	}
};

QTEST_GUILESS_MAIN(ClipSerialisationTest)
#include "ClipSerialisationTest.moc"
