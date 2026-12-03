/*
 * MasteringChoicesGuiTest.cpp - the run choices a person makes are the ones the report shows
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
/*! Q050-188.1 (GUI readback): the genre and delivery target a person chooses are visible per candidate.
 *
 *  The claim: the Project Tools > Mastering Report... list is a CommandListDialog over mastering.get_state,
 *  the same command an agent reads, so its rows are last_run's own candidate rows and carry the run's
 *  `genre` and `delivery_target`. Auto-Master's form offers exactly the values mastering.list_candidates
 *  publishes, refuses a value off that list, and keeps both choices on screen when a run is refused.
 *
 *  The report test drives a COMPOSED last_run (control::setMasteringLastRun + setMasteringRunState), not a
 *  render: the list reads the same store a completed run writes, and a render with audio is the core test's
 *  job. Composing keeps the per-row choices exact and the test independent of rendering time. */

#include <QtTest>

#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <memory>
#include <vector>

#include "CommandForm.h"
#include "CommandListDialog.h"
#include "CommandLists.h"
#include "CommandMetadata.h"
#include "ControlMasteringSupport.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "ListTable.h"
#include "MainWindow.h"
#include "MenuTestSupport.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "ShellCommandMenus.h"
#include "Song.h"
#include "TextFloat.h"
#include "TimePos.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

template<class T>
T* visible()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		if (auto* found = qobject_cast<T*>(widget); found != nullptr && found->isVisible()) { return found; }
	}
	return nullptr;
}

void clickRun(CommandForm* form)
{
	for (QPushButton* button : form->findChildren<QPushButton*>())
	{
		if (button->text().remove(QLatin1Char('&')) == QStringLiteral("Run")) { QTest::mouseClick(button, Qt::LeftButton); }
	}
}

//! One candidate row as mastering.run's document carries it.
QJsonObject candidate(const QString& name, const QString& genre, const QString& target, const QString& file)
{
	QJsonObject row;
	row.insert(QStringLiteral("name"), name);
	row.insert(QStringLiteral("genre"), genre);
	row.insert(QStringLiteral("delivery_target"), target);
	row.insert(QStringLiteral("loudness_pass"), true);
	row.insert(QStringLiteral("true_peak_pass"), true);
	row.insert(QStringLiteral("file"), file);
	return row;
}

//! The value each item of @a box sends, in order (the display text is a label, not the value).
QStringList valuesOf(const QComboBox* box)
{
	QStringList values;
	for (int i = 0; i < box->count(); ++i) { values.append(box->itemData(i).value<QJsonValue>().toString()); }
	return values;
}

//! A string array from the registry's published value @a key.
QStringList publishedList(const QJsonObject& published, const char* key)
{
	QStringList out;
	for (const QJsonValue& value : published.value(QLatin1String(key)).toArray()) { out.append(value.toString()); }
	return out;
}

/*! The implementation and control-surface prose a form must not show (UX heuristics T03/T04): a C++
 *  scope or call, the C++ null words, and a raw "group.verb" command id. Each of them names the
 *  machinery or the wire where the person should be told what happens.
 */
QStringList implementationMarkers(const QString& text)
{
	static const QRegularExpression commandId(QStringLiteral("[a-z][a-z0-9_]+\\.[a-z][a-z0-9_]+"));
	QStringList found;
	for (const char* marker : {"::", "()", "nullptr", "undefined", "NaN", "MasteringJob", "defaultCandidates"})
	{
		if (text.contains(QLatin1String(marker))) { found.append(QLatin1String(marker)); }
	}
	if (const QRegularExpressionMatch id = commandId.match(text); id.hasMatch()) { found.append(id.captured(0)); }
	return found;
}

//! Every description the mastering family publishes, as the Auto-Master form and the help window read it.
QStringList masteringDescriptions()
{
	QStringList out;
	for (const char* id : {"mastering.run", "mastering.list_candidates", "mastering.get_state", "mastering.sequence_list"})
	{
		if (const ControlCommand* command = ControlRegistry::instance()->command(QLatin1String(id))) { out.append(command->description); }
	}
	return out;
}

//! The labels of the floating messages over @a window, one text per line: how the interface tells a person
//! what a command answered (announce floats a reply's summary over the window the entry was asked from).
QString messagesShown(QWidget* window)
{
	QString text;
	for (TextFloat* message : window->findChildren<TextFloat*>())
	{
		for (QLabel* label : message->findChildren<QLabel*>()) { text += label->text() + QLatin1Char('\n'); }
	}
	return text;
}

//! The notice @a action floats over @a window - the earlier ones cleared first, so only its own is read.
QString noticeOf(QWidget* window, QAction* action)
{
	qDeleteAll(window->findChildren<TextFloat*>());
	if (action == nullptr) { return QString(); }
	action->trigger();
	return messagesShown(window);
}

//! The floating message over @a window whose text contains @a text, or nullptr.
TextFloat* noticeShowing(QWidget* window, const QString& text)
{
	for (TextFloat* notice : window->findChildren<TextFloat*>())
	{
		for (QLabel* label : notice->findChildren<QLabel*>())
		{
			if (label->text().contains(text)) { return notice; }
		}
	}
	return nullptr;
}

//! The `Note:` line of @a notice - a reply's note as the message area shows it - or empty.
QString noteLine(const QString& notice)
{
	for (const QString& line : notice.split(QLatin1Char('\n')))
	{
		if (line.startsWith(QStringLiteral("Note: "))) { return line; }
	}
	return QString();
}

//! A run stands in as "in flight" for as long as this object lives: the busy fact IS the pending slot, and a
//! second run is refused on it before anything is rendered. The slot is cleared and the stand-in deleted on the
//! way out, so a failed assertion cannot leave a phantom run behind for the next test.
struct PendingRunInFlight
{
	PendingRunInFlight() : run(new control::MasteringPendingRun()) { control::setMasteringPendingRun(run); }
	~PendingRunInFlight() { control::setMasteringPendingRun(nullptr); delete run; }
	PendingRunInFlight(const PendingRunInFlight&) = delete;
	PendingRunInFlight& operator=(const PendingRunInFlight&) = delete;
	control::MasteringPendingRun* run;
};

} // namespace

class MasteringChoicesGuiTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_home;
	//! The folder a run in these tests writes into: a template with no dot in it, so the path the message area
	//! shows is only a path (a dotted one would read as a command id to implementationMarkers).
	QTemporaryDir m_outDir{QDir::tempPath() + QStringLiteral("/mastering-out-XXXXXX")};
	QString m_mechanism;     //!< how the last capture was produced (window.screenshot, or the widget's own grab)

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		// A refusal has somebody to be shown to, as in MasteringReleaseGuiTest.
		ControlRegistry::instance()->setHeadless(false);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The menu entry opens the report, the report is mastering.get_state, and it has no rows before a run.
	void theProjectMenuOpensTheReportBeforeAnyRun()
	{
		QMenu menu;
		ShellCommandMenus::populateProject(&menu);
		QAction* entry = lmms::test::menuAction(&menu, {QStringLiteral("Mastering Report...")});
		QVERIFY2(entry != nullptr, "Project Tools has no Mastering Report entry");
		QCOMPARE(entry->property("controlCommand").toString(), QStringLiteral("mastering.get_state"));
		QCOMPARE(CommandLists::masteringReport().listId, QStringLiteral("mastering.get_state"));

		entry->trigger();
		CommandListDialog* dialog = nullptr;
		QTRY_VERIFY_WITH_TIMEOUT((dialog = visible<CommandListDialog>()) != nullptr, 3000);
		QCOMPARE(dialog->windowTitle(), QStringLiteral("Mastering Report"));
		QCOMPARE(dialog->rowCount(), 0);  // no run has completed in this process
		dialog->close();
	}

	//! A completed last_run's rows are the report's rows, and each row shows the genre and target it was run with.
	void theReportShowsEachRowsRetainedChoices()
	{
		QJsonObject report;
		report.insert(QStringLiteral("candidates"), QJsonArray{
			candidate(QStringLiteral("Loud"), QStringLiteral("electronic"), QStringLiteral("streaming-14"), QStringLiteral("/tmp/loud.wav")),
			candidate(QStringLiteral("Open"), QStringLiteral("electronic"), QStringLiteral("streaming-16"), QStringLiteral("/tmp/open.wav"))});
		control::setMasteringLastRun(report);
		control::setMasteringRunState(QStringLiteral("completed"));

		QMenu menu;
		ShellCommandMenus::populateProject(&menu);
		QAction* entry = lmms::test::menuAction(&menu, {QStringLiteral("Mastering Report...")});
		QVERIFY(entry != nullptr);
		entry->trigger();
		CommandListDialog* dialog = nullptr;
		QTRY_VERIFY_WITH_TIMEOUT((dialog = visible<CommandListDialog>()) != nullptr, 3000);
		QCOMPARE(dialog->rowCount(), 2);
		ListTable* table = dialog->table();
		// Assert the rendered table, not only its unfiltered source JSON: removing either visible
		// choice column must make this regression fail even though the command still returns it.
		QCOMPARE(table->columnCount(), 7);
		QCOMPARE(table->horizontalHeaderItem(1)->text(), QStringLiteral("Genre"));
		QCOMPARE(table->horizontalHeaderItem(2)->text(), QStringLiteral("Delivery target"));
		QCOMPARE(table->item(0, 1)->text(), QStringLiteral("electronic"));
		QCOMPARE(table->item(0, 2)->text(), QStringLiteral("streaming-14"));
		QCOMPARE(table->item(1, 1)->text(), QStringLiteral("electronic"));
		QCOMPARE(table->item(1, 2)->text(), QStringLiteral("streaming-16"));
		dialog->close();
	}

	//! Auto-Master's form offers both choices with the published lists, refuses an off-list genre, and keeps both on a refusal.
	void autoMasterFormOffersTheChoicesAndKeepsThemOnRefusal()
	{
		const ControlResult published = run(QStringLiteral("mastering.list_candidates"));
		QVERIFY(published.ok);
		const QStringList genres = publishedList(published.result, "genres");
		const QStringList targets = publishedList(published.result, "delivery_targets");
		QVERIFY(!genres.isEmpty());
		QVERIFY(!targets.isEmpty());

		QMenu menu;
		ShellCommandMenus::populateProject(&menu);
		QAction* entry = lmms::test::menuAction(&menu, {QStringLiteral("Auto-Master...")});
		QVERIFY2(entry != nullptr, "Project Tools has no Auto-Master entry");
		QCOMPARE(entry->property("controlCommand").toString(), QStringLiteral("mastering.run"));

		entry->trigger();
		CommandForm* form = nullptr;
		QTRY_VERIFY_WITH_TIMEOUT((form = visible<CommandForm>()) != nullptr, 3000);
		QVERIFY(form->fields().contains(QStringLiteral("genre")));
		QVERIFY(form->fields().contains(QStringLiteral("delivery_target")));

		auto* genreBox = form->findChild<QComboBox*>(QStringLiteral("field:genre"));
		auto* targetBox = form->findChild<QComboBox*>(QStringLiteral("field:delivery_target"));
		QVERIFY2(genreBox != nullptr, "the genre field is not a choice list");
		QVERIFY2(targetBox != nullptr, "the delivery_target field is not a choice list");
		// An optional choice carries the command's own default first, then exactly the published values.
		QCOMPARE(genreBox->count(), genres.size() + 1);
		QCOMPARE(targetBox->count(), targets.size() + 1);
		QCOMPARE(valuesOf(genreBox).mid(1), genres);
		QCOMPARE(valuesOf(targetBox).mid(1), targets);

		// The list is closed and lower-case: a case-folded value is refused, the exact one is taken.
		QVERIFY(!form->setField(QStringLiteral("genre"), QStringLiteral("Electronic")));
		QVERIFY(form->setField(QStringLiteral("genre"), QStringLiteral("electronic")));
		QVERIFY(form->setField(QStringLiteral("delivery_target"), QStringLiteral("streaming-14")));
		QVERIFY(form->setField(QStringLiteral("out_dir"), QStringLiteral(":/not-a-path")));

		// The run is refused on out_dir (checked first); the form stays open with the reason and both choices.
		clickRun(form);
		QTRY_VERIFY_WITH_TIMEOUT(!form->errorText().isEmpty(), 3000);
		QVERIFY(!form->result().ok);
		QVERIFY(form->errorText().contains(QStringLiteral("out_dir")));
		QVERIFY(form->isVisible());
		QVERIFY(form->fields().contains(QStringLiteral("genre")));
		QVERIFY(form->fields().contains(QStringLiteral("delivery_target")));
		// The selection is the value it was set to, not the display label ("Electronic").
		QCOMPARE(genreBox->currentData().value<QJsonValue>().toString(), QStringLiteral("electronic"));
		QCOMPARE(targetBox->currentData().value<QJsonValue>().toString(), QStringLiteral("streaming-14"));
		form->close();
	}

	/*! The Auto-Master form explains the run to a musician, not to the machinery. The form shows the
	 *  display-formatted command description, so that paragraph is what this checks: no C++ class name or call, no
	 *  raw command id, no C++ null word - and still the facts a person acts on, the candidates, the
	 *  folder they go in and the undo bound. Before the fix it read "branch every candidate of
	 *  MasteringJob::defaultCandidates() off that one render ... the control surface (control.ping
	 *  included) stays answerable ... appears in `mastering.get_state`'s `last_run`". */
	void autoMasterFormReadsAsProseNotAsApi()
	{
		QMenu menu;
		ShellCommandMenus::populateProject(&menu);
		QAction* entry = lmms::test::menuAction(&menu, {QStringLiteral("Auto-Master...")});
		QVERIFY2(entry != nullptr, "Project Tools has no Auto-Master entry");
		entry->trigger();
		CommandForm* form = nullptr;
		QTRY_VERIFY_WITH_TIMEOUT((form = visible<CommandForm>()) != nullptr, 3000);
		QLabel* about = form->findChild<QLabel*>(QStringLiteral("commandFormAbout"));
		QVERIFY2(about != nullptr, "the Auto-Master form has no about paragraph");
		const QString text = about->text();
		QCOMPARE(text, commandDescriptionInWords(QStringLiteral("mastering.run")));
		QVERIFY(!text.contains(QLatin1Char('`')));
		const QStringList markers = implementationMarkers(text);
		QVERIFY2(markers.isEmpty(), qPrintable(QStringLiteral("the Auto-Master form shows implementation or "
			"control API prose: %1").arg(markers.join(QStringLiteral(", ")))));
		for (const QString& word : {QStringLiteral("candidate"), QStringLiteral("folder"), QStringLiteral("undo")})
		{
			QVERIFY2(text.contains(word), qPrintable(QStringLiteral("the paragraph never says '%1'").arg(word)));
		}
		form->close();
		// The rest of the family reads the same way: no description in it names the engine's C++ class
		// (the help window shows these descriptions, and the candidate list's is one of them).
		for (const QString& description : masteringDescriptions())
		{
			QVERIFY2(!description.contains(QStringLiteral("MasteringJob")) && !description.contains(QStringLiteral("defaultCandidates")),
				qPrintable(QStringLiteral("a mastering description names the engine's class: %1").arg(description.left(90))));
		}
	}

	/*! cluster gui-1203 (GUI sweep T04): the mastering family's own messages read to the person who asked for
	 *  them. A reply's note is shown verbatim (resultSummary), so it names what a person sees - the report, the
	 *  files, the folder - and never a command id, a reply key or an engine class. Before the fix the candidate
	 *  set's note opened "read from the engine (MasteringJob::defaultCandidates)" and the status note read
	 *  "`state` is what a caller polls: mastering.run STARTS the render ...". */
	void theMasteringMessagesReadAsProseNotAsApi()
	{
		const ControlResult candidates = run(QStringLiteral("mastering.list_candidates"));
		QVERIFY(candidates.ok);
		const ControlResult status = run(QStringLiteral("mastering.get_state"));
		QVERIFY(status.ok);
		for (const QString& reading : {resultSummary(candidates.result), resultSummary(status.result)})
		{
			QVERIFY2(!reading.contains(QLatin1Char('`')), qPrintable(reading));
			const QStringList markers = implementationMarkers(reading);
			QVERIFY2(markers.isEmpty(), qPrintable(QStringLiteral("a mastering message shows implementation or "
				"control API prose (%1): %2").arg(markers.join(QStringLiteral(", ")), reading)));
		}
		// The facts a person acts on stay in the words they are said in (the note is what the reply says; the
		// message area shows its first 199 characters, where the set and its measurements are named).
		QVERIFY2(candidates.result.value(QStringLiteral("note")).toString().contains(QStringLiteral("preferred")),
			"the candidate set no longer says that nothing prefers a candidate");
		QVERIFY2(resultSummary(status.result).contains(QStringLiteral("report")),
			"the status message no longer says where a run's measurements are");
		// The entry itself: what a person reads over the window after Project Tools > Mastering Status.
		QMenu menu(getGUI()->mainWindow());
		ShellCommandMenus::populateProject(&menu);
		const QString notice = noticeOf(getGUI()->mainWindow(), lmms::test::menuAction(&menu, {QStringLiteral("Mastering Status")}));
		QVERIFY2(!notice.isEmpty(), "Mastering Status floated no message");
		QVERIFY2(implementationMarkers(notice).isEmpty(), qPrintable(notice));
	}

	/*! cluster gui-1203 (GUI sweep T04, the observed control): Auto-Master's acknowledgement is read in the wide
	 *  message area, and it points a person at the place the run reports itself, by that place's NAME - never at
	 *  a command id or a reply key. The render's OUTCOME is not asserted here: the ACK is what the person reads
	 *  before it, and a render with audio is the core mastering test's job. */
	void theAcknowledgementReadsAsProseInTheMessageArea()
	{
		QVERIFY(m_outDir.isValid());
		silentClipOnANewTrack();
		// Only the acknowledgement is read below: the earlier messages' floats are cleared first (they outlive the
		// test that showed them, and a notice is read for as long as it is on screen).
		qDeleteAll(getGUI()->mainWindow()->findChildren<TextFloat*>());
		QMenu menu(getGUI()->mainWindow());
		ShellCommandMenus::populateProject(&menu);
		QAction* entry = lmms::test::menuAction(&menu, {QStringLiteral("Auto-Master...")});
		QVERIFY2(entry != nullptr, "Project Tools has no Auto-Master entry");
		entry->trigger();
		QPointer<CommandForm> form;
		QTRY_VERIFY_WITH_TIMEOUT((form = visible<CommandForm>()) != nullptr, 3000);
		QVERIFY2(form->setField(QStringLiteral("out_dir"), m_outDir.path()), "the form refused an absolute folder");
		clickRun(form);
		// A change closes the form with its outcome floated over the window (UX 96); a refusal keeps it open.
		QTRY_VERIFY_WITH_TIMEOUT(form == nullptr || !form->errorText().isEmpty(), 15000);
		QVERIFY2(form == nullptr, qPrintable(QStringLiteral("Auto-Master was refused: %1")
			.arg(form ? form->errorText() : QString())));
		QTRY_VERIFY_WITH_TIMEOUT(!messagesShown(getGUI()->mainWindow()).isEmpty(), 5000);
		const QString notice = messagesShown(getGUI()->mainWindow());
		QVERIFY2(notice.contains(QStringLiteral("ACCEPTED")), qPrintable(notice));
		QVERIFY2(notice.contains(QStringLiteral("Poll: %1").arg(commandName(QStringLiteral("mastering.get_state")))),
			qPrintable(notice));
		QVERIFY2(!notice.contains(QStringLiteral("mastering.get_state")), qPrintable(notice));
		const QString note = noteLine(notice);
		QVERIFY2(!note.isEmpty(), qPrintable(notice));
		QVERIFY2(!note.contains(QLatin1Char('`')), qPrintable(note));
		const QStringList markers = implementationMarkers(note);
		QVERIFY2(markers.isEmpty(), qPrintable(QStringLiteral("the acknowledgement shows implementation or control "
			"API prose (%1): %2").arg(markers.join(QStringLiteral(", ")), note)));
		QVERIFY2(note.contains(QStringLiteral("Mastering Status")), qPrintable(note));
		TextFloat* const acknowledgement = noticeShowing(getGUI()->mainWindow(), QStringLiteral("ACCEPTED"));
		QVERIFY2(acknowledgement != nullptr, "the acknowledgement is not on screen");
		QRect at;
		const QString shot = captureAcknowledgement(acknowledgement, &at);
		QVERIFY2(!shot.isEmpty(), qPrintable(QStringLiteral("the acknowledgement could not be captured (%1)").arg(m_mechanism)));
		const QImage image(shot);
		QVERIFY2(!image.isNull(), qPrintable(shot));
		QVERIFY2(image.copy(at) == acknowledgement->grab().toImage(),
			"the captured picture does not show the acknowledgement it claims");
		qInfo().noquote() << "captured the Auto-Master acknowledgement:" << shot << "via" << m_mechanism;
		// The run this ACK started has to finish before this class takes its engine down.
		QTRY_VERIFY_WITH_TIMEOUT(control::masteringPendingRun() == nullptr, 30000);
	}

	//! cluster gui-1203 (T04), the family's other message: a second run's refusal names the surface that reports
	//! the first one, never the poll verb. A run in flight is all the busy fact needs, so nothing is rendered.
	void aSecondRunIsToldWhereTheFirstOneReportsItself()
	{
		silentClipOnANewTrack();  // the pre-flight refuses an empty session before it reads the busy fact
		PendingRunInFlight inFlight;
		const ControlResult refused = run(QStringLiteral("mastering.run"), {{QStringLiteral("out_dir"), m_outDir.path()}});
		QVERIFY2(!refused.ok, "a second run was accepted while one was in flight");
		QCOMPARE(refused.errorKind, ControlErrorKind::Busy);
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("Mastering Status")), qPrintable(refused.errorMessage));
		QVERIFY2(!refused.errorMessage.contains(QStringLiteral("mastering.get_state")), qPrintable(refused.errorMessage));
		QVERIFY2(implementationMarkers(refused.errorMessage).isEmpty(), qPrintable(refused.errorMessage));
	}

private:
	//! A session with something in it: a silent clip on its own sample track, so a run's pre-flight (an empty
	//! session is refused) passes. It makes no sound, so nothing here waits for audio to be rendered.
	void silentClipOnANewTrack()
	{
		Song* song = Engine::getSong();
		auto* track = new SampleTrack(song);
		auto* clip = new SampleClip(track);
		std::vector<SampleFrame> frames(1000);
		clip->setSampleBuffer(std::make_shared<const SampleBuffer>(std::move(frames), 44100));
		clip->movePosition(TimePos(0));
		song->updateLength();
	}

	//! The product's own window.screenshot of the main window, with the acknowledgement floating in it where a
	//! person sees it, plus the rectangle that holds the notice. A notice is a frameless tool window of its own
	//! (`Qt::Tool | Qt::WindowDoesNotAcceptFocus`, src/gui/widgets/TextFloat.cpp:70-77), so no main-window grab
	//! can contain it: the artifact is the screenshot with the notice's own rendering painted at its place, and
	//! the test then checks that region of the saved PNG IS the notice. @a m_mechanism records the recipe.
	QString captureAcknowledgement(TextFloat* notice, QRect* at)
	{
		MainWindow* window = getGUI()->mainWindow();
		const QString base = QDir::current().absoluteFilePath(QStringLiteral("mastering-window.png"));
		const QString path = QDir::current().absoluteFilePath(QStringLiteral("mastering-acknowledgement.png"));
		QCoreApplication::processEvents();
		const ControlResult taken = run(QStringLiteral("window.screenshot"), {{QStringLiteral("path"), base}});
		QPixmap shot;
		const bool screenshot = taken.ok && shot.load(base);
		if (!screenshot) { shot = window->grab(); }
		if (shot.isNull() || notice == nullptr) { return QString(); }
		QRect rect(notice->mapTo(window, QPoint(0, 0)), notice->size());
		if (!shot.rect().contains(rect)) { return QString(); }
		QPainter painter(&shot);
		painter.drawPixmap(rect.topLeft(), notice->grab());
		painter.end();
		if (at != nullptr) { *at = rect; }
		// The notice alone too: the same bytes in place, readable without hunting for them in the window.
		notice->grab().save(QDir::current().absoluteFilePath(QStringLiteral("mastering-notice.png")), "PNG");
		m_mechanism = screenshot
			? QStringLiteral("window.screenshot of the main window, the notice painted where it floats")
			: QStringLiteral("the main window's own grab, the notice painted where it floats");
		return shot.save(path, "PNG") ? path : QString();
	}
};

QTEST_MAIN(MasteringChoicesGuiTest)
#include "MasteringChoicesGuiTest.moc"
