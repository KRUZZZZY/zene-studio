/*
 * ProjectMarkersTest.cpp - the project's markers: commands, undo, jump, save and load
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

/*! ED-048 (0.5.0 L04): markers through marker.* - add, edit, remove, each one undo step; a bad
 *  colour and an unknown marker refused, typed; jump to the next marker; and the project file:
 *  <markers> round-trips, is written only when there is a marker, and a project without it loads
 *  with none (the reset-on-absence rule the ProjectSection registry gives every section). */

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectMarkers.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QString fileText(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

//! The wire id "mk-<n>" back to the number ProjectMarkers knows a marker by.
int idMarker(const QString& id)
{
	bool ok = false;
	const int number = id.mid(3).toInt(&ok);
	return ok ? number : -1;
}

//! The journal's step count, as control.undo_depth reports it.
int undoDepth()
{
	return run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt();
}

//! A clean project: setModified(bool) is private, noteProjectSaved() is the
//! product's own "this file holds everything" path (a save).
void markProjectClean()
{
	Song* song = Engine::getSong();
	song->noteProjectSaved(song->projectFileName());
}

//! How many transactions the registry has recorded so far: the record a caller
//! reads as "this call left an undo step".
int transactionCount()
{
	return run(QStringLiteral("control.transactions")).result.value(QStringLiteral("count")).toInt();
}

//! Every qWarning the loader emits while a message handler is installed, so a
//! truncation can be asserted on the WORD it used rather than on the absence
//! of one (QTest::ignoreMessage proves nothing, see
//! DataFileSaveIntegrityTest's own note).
QStringList& capturedWarnings()
{
	static QStringList warnings;
	return warnings;
}

void captureWarning(QtMsgType, const QMessageLogContext&, const QString& message)
{
	capturedWarnings().append(message);
}

//! Install the recorder for the length of one load, then take it back out.
class WarningCapture
{
public:
	WarningCapture() { m_previous = qInstallMessageHandler(&captureWarning); capturedWarnings().clear(); }
	~WarningCapture() { qInstallMessageHandler(m_previous); }

private:
	QtMessageHandler m_previous = nullptr;
};

} // namespace

class ProjectMarkersTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void markersEditThroughTheCommandsOneUndoEach()
	{
		Engine::getSong()->clearProject();
		const ControlResult added = run(QStringLiteral("marker.add"),
			{{QStringLiteral("tick"), 192}, {QStringLiteral("name"), QStringLiteral("Verse")}, {QStringLiteral("color"), QStringLiteral("#ff0000")}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		const QString id = added.result.value(QStringLiteral("marker")).toString();
		QCOMPARE(ProjectMarkers::instance().markers().size(), 1);
		QVERIFY(run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), id}, {QStringLiteral("name"), QStringLiteral("Chorus")}}).ok);
		QCOMPARE(ProjectMarkers::instance().markers().first().name, QStringLiteral("Chorus"));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(ProjectMarkers::instance().markers().first().name, QStringLiteral("Verse"));
		QVERIFY(run(QStringLiteral("marker.remove"), {{QStringLiteral("marker"), id}}).ok);
		QVERIFY(ProjectMarkers::instance().markers().isEmpty());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(ProjectMarkers::instance().markers().size(), 1);

		QCOMPARE(run(QStringLiteral("marker.add"), {{QStringLiteral("color"), QStringLiteral("nope")}}).errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), QStringLiteral("mk-999")}}).errorKind, ControlErrorKind::NotFound);
	}

	//! new-p23-3: marker.set that names the values the marker already has edits
	//! nothing, so it must leave no undo step and must not dirty the project. A
	//! step recorded for it would sit on top of the last real edit, and the next
	//! control.undo would spend itself on the no-op - the same rule
	//! device.mpe_set and plugin.paths_set follow for a value they already hold.
	void settingTheValuesAMarkerAlreadyHasTakesNoUndoStep()
	{
		Engine::getSong()->clearProject();
		const ControlResult added = run(QStringLiteral("marker.add"),
			{{QStringLiteral("tick"), 192}, {QStringLiteral("name"), QStringLiteral("Verse")},
				{QStringLiteral("color"), QStringLiteral("#ff0000")}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		const QString id = added.result.value(QStringLiteral("marker")).toString();
		const int afterAdd = undoDepth();

		// Same tick, name and colour: nothing on the marker changes.
		markProjectClean();
		const int records = transactionCount();
		const ControlResult same = run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), id},
			{QStringLiteral("tick"), 192}, {QStringLiteral("name"), QStringLiteral("Verse")},
			{QStringLiteral("color"), QStringLiteral("#ff0000")}});
		QVERIFY2(same.ok, qPrintable(same.errorMessage));
		QCOMPARE(undoDepth(), afterAdd);
		QCOMPARE(transactionCount(), records);
		QVERIFY2(!Engine::getSong()->isModified(),
			"an unchanged marker.set left an undo step and marked the project modified");
		// The reply still names the marker it was asked about, and the list.
		QCOMPARE(same.result.value(QStringLiteral("marker")).toString(), id);
		QCOMPARE(same.result.value(QStringLiteral("markers")).toArray().size(), 1);

		// The same action with the same arguments is the same case.
		QVERIFY(run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), id},
			{QStringLiteral("action"), QStringLiteral("transport.set_tempo")},
			{QStringLiteral("args"), QJsonObject{{QStringLiteral("bpm"), 120}}}}).ok);
		const int withAction = undoDepth();
		QCOMPARE(withAction, afterAdd + 1);
		markProjectClean();
		const ControlResult actionSame = run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), id},
			{QStringLiteral("action"), QStringLiteral("transport.set_tempo")},
			{QStringLiteral("args"), QJsonObject{{QStringLiteral("bpm"), 120}}}});
		QVERIFY2(actionSame.ok, qPrintable(actionSame.errorMessage));
		QCOMPARE(undoDepth(), withAction);
		QVERIFY2(!Engine::getSong()->isModified(),
			"an unchanged marker.set with the same action and args marked the project modified");

		// Positive control: a real change is still ONE step, and the no-ops did
		// not shadow it - one undo puts the name back and leaves the action.
		QVERIFY(run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), id},
			{QStringLiteral("name"), QStringLiteral("Chorus")}}).ok);
		QCOMPARE(undoDepth(), withAction + 1);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		const Marker* restored = ProjectMarkers::instance().find(idMarker(id));
		QVERIFY(restored != nullptr);
		QCOMPARE(restored->name, QStringLiteral("Verse"));
		QCOMPARE(restored->action, QStringLiteral("transport.set_tempo"));
		QCOMPARE(restored->args, QStringLiteral("{\"bpm\":120}"));
	}

	//! WF-073: an action carries ITS OWN arguments. Pointing a marker at a
	//! different command without saying what to pass it must not leave the
	//! previous command's arguments behind - they would be handed to a command
	//! that never asked for them.
	void changingAnActionDoesNotKeepThePreviousArguments()
	{
		Engine::getSong()->clearProject();
		const ControlResult added = run(QStringLiteral("marker.add"), {{QStringLiteral("tick"), 192}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		const QString id = added.result.value(QStringLiteral("marker")).toString();
		QVERIFY(run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), id},
			{QStringLiteral("action"), QStringLiteral("transport.set_tempo")},
			{QStringLiteral("args"), QJsonObject{{QStringLiteral("bpm"), 120}}}}).ok);
		QCOMPARE(ProjectMarkers::instance().find(idMarker(id))->args, QStringLiteral("{\"bpm\":120}"));

		// A different action and no arguments of its own: the old ones go.
		QVERIFY(run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), id},
			{QStringLiteral("action"), QStringLiteral("transport.play")}}).ok);
		const Marker* changed = ProjectMarkers::instance().find(idMarker(id));
		QVERIFY(changed != nullptr);
		QCOMPARE(changed->action, QStringLiteral("transport.play"));
		QVERIFY2(changed->args.isEmpty(),
			qPrintable(QStringLiteral("the marker kept %1 for an action that never asked for it")
				.arg(changed->args)));

		// Naming the SAME action again is not a change, so its arguments stay.
		QVERIFY(run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), id},
			{QStringLiteral("action"), QStringLiteral("transport.set_tempo")},
			{QStringLiteral("args"), QJsonObject{{QStringLiteral("bpm"), 120}}}}).ok);
		QVERIFY(run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), id},
			{QStringLiteral("tick"), 384}}).ok);
		QCOMPARE(ProjectMarkers::instance().find(idMarker(id))->args, QStringLiteral("{\"bpm\":120}"));

		// One undo step per edit, as everywhere else on this surface: four
		// edits went in, so four undos come back out to the marker as it was.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(ProjectMarkers::instance().find(idMarker(id))->tick, 192);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(ProjectMarkers::instance().find(idMarker(id))->action, QStringLiteral("transport.play"));
		QVERIFY(ProjectMarkers::instance().find(idMarker(id))->args.isEmpty());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(ProjectMarkers::instance().find(idMarker(id))->action, QStringLiteral("transport.set_tempo"));
		QCOMPARE(ProjectMarkers::instance().find(idMarker(id))->args, QStringLiteral("{\"bpm\":120}"));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY2(ProjectMarkers::instance().find(idMarker(id))->action.isEmpty(),
			"four undos did not take the marker back to no action at all");
	}

	//! A <markers> element holding \a markers, each one "id|tick|name", handed to
	//! the loader directly. Driven through load() rather than a saved project
	//! file so the assertion can only be about what the loader did with the
	//! element it was given - a file load that refused would otherwise leave the
	//! previous markers in place and pass the assertions by accident.
	QDomElement markersElement(const QStringList& markers)
	{
		QDomDocument doc;
		QDomElement list = doc.createElement(QStringLiteral("markers"));
		for (const QString& spec : markers)
		{
			const QStringList parts = spec.split(QLatin1Char('|'));
			QDomElement marker = doc.createElement(QStringLiteral("marker"));
			marker.setAttribute(QStringLiteral("id"), parts.at(0));
			marker.setAttribute(QStringLiteral("tick"), parts.at(1));
			marker.setAttribute(QStringLiteral("name"), parts.at(2));
			list.appendChild(marker);
		}
		doc.appendChild(list);
		return list;
	}

	//! Luna 5237: two markers whose ids are BOTH one below INT_MAX are the one
	//! case makeIdsUnique cannot repair by handing out a higher id - there is
	//! no higher id to hand out. It has to find a free one BELOW instead, or
	//! find() addresses one marker while remove() deletes both.
	void duplicateIdsAtTheTopOfTheRangeAreStillMadeUnique()
	{
		ProjectMarkers& markers = ProjectMarkers::instance();
		markers.clear();
		markers.load(markersElement({QStringLiteral("2147483646|96|Intro"),
			QStringLiteral("2147483646|384|Drop")}));

		const QVector<Marker>& loaded = markers.markers();
		QCOMPARE(loaded.size(), 2);
		QVERIFY2(loaded.at(0).id != loaded.at(1).id,
			"two markers loaded under one id, so an address names both of them");
		// Each id addresses exactly the marker that carries it.
		QCOMPARE(markers.find(loaded.at(0).id)->name, QStringLiteral("Intro"));
		QCOMPARE(markers.find(loaded.at(1).id)->name, QStringLiteral("Drop"));
		// And removing one leaves the other standing.
		QVERIFY(markers.remove(loaded.at(0).id));
		QCOMPARE(markers.markers().size(), 1);
		QCOMPARE(markers.markers().at(0).name, QStringLiteral("Drop"));
	}

	//! Luna 5238: restore() leaves m_nextId at INT_MAX for a marker one below
	//! it, and the next add() increments that straight into signed overflow.
	void addingAfterTheHighestLoadedIdStillGetsAFreshId()
	{
		ProjectMarkers& markers = ProjectMarkers::instance();
		markers.clear();
		markers.load(markersElement({QStringLiteral("2147483646|96|Intro")}));
		QCOMPARE(markers.markers().size(), 1);

		// No id is left above the loaded one, so the counter has to wrap to a
		// free id rather than overflow: every marker added still gets one that is
		// a real number and is its own.
		QVector<int> added;
		for (int i = 0; i < 2; ++i)
		{
			added.append(markers.add(192 + 192 * i, QStringLiteral("New %1").arg(i), QString()));
		}
		QVERIFY2(added.at(0) >= 0, qPrintable(QStringLiteral("the first new id was %1")
			.arg(added.at(0))));
		QVERIFY2(added.at(1) >= 0, qPrintable(QStringLiteral("the second new id was %1")
			.arg(added.at(1))));
		QVERIFY(added.at(0) != added.at(1));
		QCOMPARE(markers.markers().size(), 3);
		QVERIFY(markers.find(added.at(1)) != nullptr);
	}

	//! Luna 634/635: a hand-edited file is repaired on the way IN - a negative
	//! tick clamped exactly as add() and replace() clamp it, and a missing,
	//! malformed or duplicated id given one that addresses exactly its marker.
	void aHandEditedFileIsRepairedOnTheWayIn()
	{
		ProjectMarkers& markers = ProjectMarkers::instance();
		markers.clear();
		markers.load(markersElement({QStringLiteral("1|-192|Drop"),
			QStringLiteral("oops|96|Intro"), QStringLiteral("|192|Bridge")}));

		const QVector<Marker>& loaded = markers.markers();
		QCOMPARE(loaded.size(), 3);
		for (const Marker& marker : loaded)
		{
			QVERIFY2(marker.tick >= 0,
				qPrintable(QStringLiteral("a marker loaded at tick %1").arg(marker.tick)));
			QVERIFY2(marker.id >= 0,
				qPrintable(QStringLiteral("a malformed id loaded as %1").arg(marker.id)));
		}
		// Three markers, three ids: no address names two of them.
		QSet<int> ids;
		for (const Marker& marker : loaded) { ids.insert(marker.id); }
		QCOMPARE(ids.size(), 3);
		QCOMPARE(markers.find(loaded.at(0).id)->tick, 0);   // -192 clamped as add() clamps
	}

	//! A malformed tick must be reported and dropped, while a valid negative
	//! tick keeps the existing clamp-to-zero behavior.
	void malformedTicksAreRejectedInsteadOfBecomingZero()
	{
		ProjectMarkers& markers = ProjectMarkers::instance();
		markers.clear();
		WarningCapture capture;
		markers.load(markersElement({QStringLiteral("1|96|Keep"), QStringLiteral("2|oops|Bad"),
			QStringLiteral("3|999999999999999999999999999|Too big"), QStringLiteral("4|-192|Negative")}));

		QCOMPARE(markers.markers().size(), 2);
		QCOMPARE(markers.find(1)->tick, 96);
		QCOMPARE(markers.find(4)->tick, 0);
		QVERIFY(markers.find(2) == nullptr);
		QVERIFY(markers.find(3) == nullptr);

		int malformedWarnings = 0;
		for (const QString& warning : capturedWarnings())
		{
			if (warning.contains(QStringLiteral("invalid marker tick"))) { ++malformedWarnings; }
		}
		QCOMPARE(malformedWarnings, 2);
	}

	//! Luna 3364: a file with more markers than ProjectMarkers can hold is
	//! still a file that can be loaded - but the ones that do not fit are gone
	//! from the next save, so the loader has to say so rather than let a project
	//! quietly come back smaller than it was written.
	void aMarkerListOverTheCapIsReportedNotSilentlyTruncated()
	{
		ProjectMarkers& markers = ProjectMarkers::instance();
		markers.clear();

		QStringList specs;
		for (int i = 0; i < ProjectMarkers::MaxMarkers + 1; ++i)
		{
			specs.append(QStringLiteral("%1|%2|M%1").arg(i).arg(i * 192));
		}
		QVERIFY(specs.size() > ProjectMarkers::MaxMarkers);

		WarningCapture capture;
		markers.load(markersElement(specs));

		// The cap still holds - 513 markers is a file to repair, not to refuse.
		QCOMPARE(markers.markers().size(), ProjectMarkers::MaxMarkers);

		// And the one that did not make it is named as a warning, so the loss
		// is visible instead of showing up as a smaller saved project.
		QStringList said;
		for (const QString& warning : capturedWarnings())
		{
			if (warning.contains(QStringLiteral("marker"), Qt::CaseInsensitive))
			{ said.append(warning); }
		}
		QVERIFY2(!said.isEmpty(),
			"a marker past the cap was dropped with nothing said about it");
		QVERIFY2(said.first().contains(QString::number(ProjectMarkers::MaxMarkers)),
			qPrintable(QStringLiteral("the warning does not name the cap: %1").arg(said.first())));
	}

	//! Cluster review-b17c98e11-port: the warning-only fix left the loss
	//! invisible to the user - a qWarning goes to stderr, so the project came
	//! back smaller with nothing in the load-errors dialog. The drop has to be
	//! reported through Song::collectError, naming what was found and the cap.
	void aMarkerListOverTheCapIsReportedToTheUser()
	{
		ProjectMarkers& markers = ProjectMarkers::instance();
		markers.clear();
		Engine::getSong()->clearErrors();

		QStringList specs;
		for (int i = 0; i < ProjectMarkers::MaxMarkers + 1; ++i)
		{
			specs.append(QStringLiteral("%1|%2|M%1").arg(i).arg(i * 192));
		}

		WarningCapture capture;
		markers.load(markersElement(specs));

		QCOMPARE(markers.markers().size(), ProjectMarkers::MaxMarkers);
		QVERIFY2(Engine::getSong()->hasErrors(),
			"a marker past the cap was dropped without a word in the load-errors report");

		const QString summary = Engine::getSong()->errorSummary();
		QVERIFY2(summary.contains(QString::number(ProjectMarkers::MaxMarkers + 1)),
			qPrintable(QStringLiteral("the report does not name the number found: %1").arg(summary)));
		QVERIFY2(summary.contains(QString::number(ProjectMarkers::MaxMarkers)),
			qPrintable(QStringLiteral("the report does not name the cap: %1").arg(summary)));

		Engine::getSong()->clearErrors();
	}

	//! A list that exactly fills the cap lost nothing, so it reports nothing.
	void aMarkerListAtTheCapReportsNothing()
	{
		ProjectMarkers& markers = ProjectMarkers::instance();
		markers.clear();
		Engine::getSong()->clearErrors();

		QStringList specs;
		for (int i = 0; i < ProjectMarkers::MaxMarkers; ++i)
		{
			specs.append(QStringLiteral("%1|%2|M%1").arg(i).arg(i * 192));
		}

		WarningCapture capture;
		markers.load(markersElement(specs));

		QCOMPARE(markers.markers().size(), ProjectMarkers::MaxMarkers);
		QVERIFY(!Engine::getSong()->hasErrors());

		Engine::getSong()->clearErrors();
	}

	//! A marker action is stored so that the CROSSING can run it, so its
	//! arguments have to satisfy the command it names - refused here, where the
	//! mistake is, rather than on every crossing of the marker in playback.
	void aMarkerActionCannotCarryArgumentsItsCommandWouldRefuse()
	{
		Engine::getSong()->clearProject();
		const ControlResult added = run(QStringLiteral("marker.add"), {{QStringLiteral("tick"), 192}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		const QString id = added.result.value(QStringLiteral("marker")).toString();

		// transport.set_tempo needs a bpm: without one, and with one outside
		// its own range, the stored pair is one the crossing would refuse.
		QCOMPARE(run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), id},
			{QStringLiteral("action"), QStringLiteral("transport.set_tempo")}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), id},
			{QStringLiteral("action"), QStringLiteral("transport.set_tempo")},
			{QStringLiteral("args"), QJsonObject{{QStringLiteral("bpm"), 5000}}}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QVERIFY2(ProjectMarkers::instance().find(idMarker(id))->action.isEmpty(),
			"a refused action was written to the marker anyway");

		// A command the arguments DO satisfy is stored, and so is a command
		// that takes no arguments at all.
		QVERIFY(run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), id},
			{QStringLiteral("action"), QStringLiteral("transport.set_tempo")},
			{QStringLiteral("args"), QJsonObject{{QStringLiteral("bpm"), 120}}}}).ok);
		QCOMPARE(run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), id},
			{QStringLiteral("action"), QStringLiteral("transport.play")},
			{QStringLiteral("args"), QJsonObject{{QStringLiteral("bpm"), 120}}}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QVERIFY(run(QStringLiteral("marker.set"), {{QStringLiteral("marker"), id},
			{QStringLiteral("action"), QStringLiteral("transport.play")}}).ok);
		QCOMPARE(ProjectMarkers::instance().find(idMarker(id))->action, QStringLiteral("transport.play"));
	}

	//! A <markers> element with \a spec per marker ("id|tick|name|action|args"),
	//! action and args omitted when the spec stops short of them.
	QDomElement markersWithActions(const QStringList& specs)
	{
		QDomDocument doc;
		QDomElement list = doc.createElement(QStringLiteral("markers"));
		for (const QString& spec : specs)
		{
			const QStringList parts = spec.split(QLatin1Char('|'));
			QDomElement marker = doc.createElement(QStringLiteral("marker"));
			marker.setAttribute(QStringLiteral("id"), parts.at(0));
			marker.setAttribute(QStringLiteral("tick"), parts.at(1));
			marker.setAttribute(QStringLiteral("name"), parts.at(2));
			if (parts.size() > 3) { marker.setAttribute(QStringLiteral("action"), parts.at(3)); }
			if (parts.size() > 4) { marker.setAttribute(QStringLiteral("args"), parts.at(4)); }
			list.appendChild(marker);
		}
		doc.appendChild(list);
		return list;
	}

	//! The load side of aMarkerActionCannotCarryArgumentsItsCommandWouldRefuse:
	//! a hand-edited (or older) file's marker action must satisfy the same
	//! validation marker.set applies, or the pair loads into a state the
	//! crossing can only refuse. The marker itself loads (its position and
	//! name are the user's), its action is dropped, and the loss is reported
	//! on the load-error channel - never silently, and never by refusing a
	//! project that only a newer build can read.
	void aLoadedMarkerActionThatWouldNotValidateIsDroppedAndReported()
	{
		ProjectMarkers& markers = ProjectMarkers::instance();
		markers.clear();
		Engine::getSong()->clearErrors();

		markers.load(markersWithActions({
			QStringLiteral("1|96|Plain"),
			QStringLiteral("2|192|Tempo|transport.set_tempo|{\"bpm\":120}"),
			QStringLiteral("3|288|MissingBpm|transport.set_tempo|{}"),
			QStringLiteral("4|384|OutOfRange|transport.set_tempo|{\"bpm\":5000}"),
			QStringLiteral("5|480|Unknown|no.such_command|{}"),
			QStringLiteral("6|576|SelfRef|marker.jump|{}"),
			QStringLiteral("7|672|ExtraArg|transport.play|{\"bpm\":120}"),
			QStringLiteral("8|768|BadJson|transport.set_tempo|{"),
		}));

		QCOMPARE(markers.markers().size(), 8);
		QVERIFY(markers.find(1)->action.isEmpty());
		QCOMPARE(markers.find(2)->action, QStringLiteral("transport.set_tempo"));
		QCOMPARE(markers.find(2)->args, QStringLiteral("{\"bpm\":120}"));

		for (const int dropped : {3, 4, 5, 6, 7, 8})
		{
			const Marker* marker = markers.find(dropped);
			QVERIFY2(marker != nullptr, qPrintable(QStringLiteral("marker %1 did not load").arg(dropped)));
			QVERIFY2(marker->action.isEmpty() && marker->args.isEmpty(),
				qPrintable(QStringLiteral("marker %1 kept action '%2' args '%3'")
					.arg(dropped).arg(marker->action, marker->args)));
		}

		QVERIFY2(Engine::getSong()->hasErrors(),
			"a marker action dropped on load was silent in the load-errors report");
		const QString summary = Engine::getSong()->errorSummary();
		for (const QString& named : {QStringLiteral("transport.set_tempo"),
				QStringLiteral("no.such_command"), QStringLiteral("marker.jump"),
				QStringLiteral("transport.play")})
		{
			QVERIFY2(summary.contains(named),
				qPrintable(QStringLiteral("the report does not name '%1': %2").arg(named, summary)));
		}
		Engine::getSong()->clearErrors();
		markers.clear();
	}

	//! The boundary: a file whose actions all validate loads whole and
	//! reports nothing - and keeps its actions verbatim, so a project saved
	//! by every build stores exactly what it stored before.
	void aLoadedMarkerElementWithOnlyValidActionsReportsNothing()
	{
		ProjectMarkers& markers = ProjectMarkers::instance();
		markers.clear();
		Engine::getSong()->clearErrors();

		markers.load(markersWithActions({
			QStringLiteral("1|96|Plain"),
			QStringLiteral("2|192|Tempo|transport.set_tempo|{\"bpm\":120}"),
			QStringLiteral("3|288|Play|transport.play|{}"),
		}));

		QCOMPARE(markers.markers().size(), 3);
		QCOMPARE(markers.find(2)->action, QStringLiteral("transport.set_tempo"));
		QCOMPARE(markers.find(2)->args, QStringLiteral("{\"bpm\":120}"));
		QVERIFY(!Engine::getSong()->hasErrors());
		markers.clear();
	}

	void jumpGoesToTheNextMarker()
	{
		Song* song = Engine::getSong();
		// Own marker, not the one an earlier case left behind: the loader
		// cases above clear the list, so this case sets up what it jumps to.
		song->clearProject();
		QVERIFY(run(QStringLiteral("marker.add"), {{QStringLiteral("tick"), 192}}).ok);
		QVERIFY(run(QStringLiteral("transport.seek"), {{QStringLiteral("ticks"), 0}}).ok);
		const ControlResult jumped = run(QStringLiteral("marker.jump"), {{QStringLiteral("direction"), QStringLiteral("next")}});
		QVERIFY2(jumped.ok, qPrintable(jumped.errorMessage));
		QCOMPARE(song->getPlayPos().getTicks(), 192);
		QCOMPARE(run(QStringLiteral("marker.jump"), {{QStringLiteral("direction"), QStringLiteral("next")}}).errorKind, ControlErrorKind::NotFound);
	}

	//! find/next/previous hand out a pointer INTO the marker list, and the jump
	//! runs a seek before it serializes it: seeking emits positionJumped
	//! synchronously, and a listener may edit the list (the same hazard
	//! MarkerActions guards against by copying before it runs a marker action).
	//! The reply must describe the marker the jump CHOSE, and the listener's
	//! edit must stand afterwards.
	void jumpReportsTheMarkerItChoseWhenSeekingEditsTheList()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		// Added directly, not through marker.add: that command's undo step keeps
		// copies of the list alive, so the edit below would detach the vector and
		// leave the pointer reading the old storage - a use-after-free that only a
		// sanitizer sees. Unshared, the edit happens in place and the aliasing is
		// visible in the reply.
		const int number = ProjectMarkers::instance().add(192, QStringLiteral("Chosen"), QString());
		QVERIFY(number >= 0);
		const QString id = QStringLiteral("mk-%1").arg(number);

		bool edited = false;
		const auto editDuringSeek = [&] {
			if (edited) { return; }
			const Marker* found = ProjectMarkers::instance().find(number);
			if (found == nullptr) { return; }
			Marker changed = *found;
			changed.name = QStringLiteral("Edited");
			ProjectMarkers::instance().replace(number, changed);
			edited = true;
		};
		// transport.seek moves the active timeline and, when the transport is
		// stopped, the Song timeline too: listen to both.
		const auto noneConnection = QObject::connect(&song->getTimeline(Song::PlayMode::None),
			&Timeline::positionJumped, editDuringSeek);
		const auto songConnection = QObject::connect(&song->getTimeline(Song::PlayMode::Song),
			&Timeline::positionJumped, editDuringSeek);

		const ControlResult jumped = run(QStringLiteral("marker.jump"), {{QStringLiteral("marker"), id}});
		QObject::disconnect(noneConnection);
		QObject::disconnect(songConnection);

		QVERIFY2(jumped.ok, qPrintable(jumped.errorMessage));
		QVERIFY2(edited, "the seek never reached the marker edit, so this test proves nothing");
		QCOMPARE(jumped.result.value(QStringLiteral("name")).toString(), QStringLiteral("Chosen"));
		QCOMPARE(ProjectMarkers::instance().find(number)->name, QStringLiteral("Edited"));
	}

	void markersRoundTripThroughTheProjectFile()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		Song* song = Engine::getSong();
		const QString bare = dir.filePath(QStringLiteral("bare.mmp"));
		song->clearProject();
		QVERIFY(song->saveProjectFile(bare));
		QVERIFY2(!fileText(bare).contains(QStringLiteral("<markers")), "a project with no marker wrote a <markers> element");

		QVERIFY(run(QStringLiteral("marker.add"), {{QStringLiteral("tick"), 384}, {QStringLiteral("name"), QStringLiteral("Drop")}}).ok);
		QVERIFY(run(QStringLiteral("marker.add"), {{QStringLiteral("tick"), 96}, {QStringLiteral("name"), QStringLiteral("Intro")},
			{QStringLiteral("color"), QStringLiteral("#00ff00")}}).ok);
		const QString marked = dir.filePath(QStringLiteral("marked.mmp"));
		QVERIFY(song->saveProjectFile(marked));

		song->loadProject(bare);
		QVERIFY2(ProjectMarkers::instance().markers().isEmpty(), "loading a project without markers kept the previous ones");
		song->loadProject(marked);
		const QVector<Marker>& loaded = ProjectMarkers::instance().markers();
		QCOMPARE(loaded.size(), 2);
		QCOMPARE(loaded.at(0).name, QStringLiteral("Intro"));
		QCOMPARE(loaded.at(0).tick, 96);
		QCOMPARE(loaded.at(0).color, QStringLiteral("#00ff00"));
		QCOMPARE(loaded.at(1).name, QStringLiteral("Drop"));
	}
};

QTEST_MAIN(ProjectMarkersTest)
#include "ProjectMarkersTest.moc"
