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
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QTemporaryDir>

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
#include "ShellCommandMenus.h"
#include "TextFloat.h"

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

//! The floating notice a run added (they are children of the main window), or nullptr.
TextFloat* noticeAddedTo(const QList<TextFloat*>& before)
{
	for (TextFloat* message : getGUI()->mainWindow()->findChildren<TextFloat*>())
	{
		if (!before.contains(message)) { return message; }
	}
	return nullptr;
}

//! What @a notice says - its labels' text, one per line, as a person reads it.
QString noticeText(const TextFloat* notice)
{
	QString text;
	if (notice == nullptr) { return text; }
	for (const QLabel* label : notice->findChildren<QLabel*>()) { text += label->text() + QLatin1Char('\n'); }
	return text;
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
 *  scope or call, the C++ null words, a raw "group.verb" command id, a wire word said as one (the
 *  reply's `state`, the refusal's `busy`, the status answer's `last_run`), and the two specification
 *  headings the paragraph used to carry. Each of them names the machinery or the wire where the person
 *  should be told what happens. (proseText has already spaced any snake_case key, so the wire words are
 *  matched as words: the form read "arrives in the status answer's last run ... refused with busy".)
 */
QStringList implementationMarkers(const QString& text)
{
	static const QRegularExpression commandId(QStringLiteral("[a-z][a-z0-9_]+\\.[a-z][a-z0-9_]+"));
	static const QRegularExpression snakeWord(QStringLiteral("(?<![\\w./])[a-z][a-z0-9]*(?:_[a-z0-9]+)+(?![\\w/])"));
	static const QRegularExpression wireWord(QStringLiteral("\\b(state|busy|error)\\b|\\blast run\\b|\\bout dir\\b"));
	QStringList found;
	for (const char* marker : {"::", "()", "nullptr", "undefined", "NaN", "MasteringJob", "defaultCandidates",
		"ASYNCHRONOUS", "REVERSIBLE", "DEFECT", "child process", "control surface"})
	{
		if (text.contains(QLatin1String(marker))) { found.append(QLatin1String(marker)); }
	}
	if (const QRegularExpressionMatch id = commandId.match(text); id.hasMatch()) { found.append(id.captured(0)); }
	if (const QRegularExpressionMatch key = snakeWord.match(text); key.hasMatch()) { found.append(key.captured(0)); }
	if (const QRegularExpressionMatch wire = wireWord.match(text); wire.hasMatch()) { found.append(wire.captured(0)); }
	return found;
}

/*! What the acknowledgement a person reads after a run must not carry (UX heuristics T03/T04): the
 *  defect tracker's reference, the render's own process, the control API's vocabulary, and the reply's
 *  `poll` route printed as a "Poll: <verb>" line. The note says in words where a person finds the
 *  result instead (Project Tools > Mastering Report...).
 */
QStringList acknowledgementLeaks(const QString& text)
{
	QStringList found;
	for (const char* marker : {"DEFECT", "child process", "ASYNCHRONOUS", "control surface", "Poll:",
		"mastering.get_state", "`", "::", "nullptr", "undefined", "NaN"})
	{
		if (text.contains(QLatin1String(marker))) { found.append(QLatin1String(marker)); }
	}
	return found;
}

//! A song a run can master: one sample track carrying a tone (the handler refuses an empty session).
bool songWithASampleTrack()
{
	const ControlResult track = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}});
	if (!track.ok) { return false; }
	const QString id = track.result.value(QStringLiteral("track")).toString();
	return run(QStringLiteral("sample.generate"), {{QStringLiteral("track"), id}, {QStringLiteral("position"), 0},
		{QStringLiteral("length"), 96}, {QStringLiteral("kind"), QStringLiteral("tone")},
		{QStringLiteral("frequency"), 440}, {QStringLiteral("amplitude"), 0.5}}).ok;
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

} // namespace

class MasteringChoicesGuiTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_home;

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
	 *  raw command id, no wire key, no C++ null word - and still the facts a person acts on, the candidates, the
	 *  folder they go in and the undo bound. Before the fix it read "branch every candidate of
	 *  MasteringJob::defaultCandidates() off that one render ... the control surface (control.ping
	 *  included) stays answerable ... appears in `mastering.get_state`'s `last_run`", and the form's foot
	 *  printed "Command ID: mastering.run" (gui-1204-session-a-mastering-run-t03). */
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
		// The foot names the command by the entry a person clicked, not by its wire id.
		QVERIFY2(form->findChild<QLabel*>(QStringLiteral("commandFormId")) == nullptr,
			"the Auto-Master form's foot prints the command id");
		form->close();
		// The rest of the family reads the same way: no description in it names the engine's C++ class
		// (the help window shows these descriptions, and the candidate list's is one of them).
		for (const QString& description : masteringDescriptions())
		{
			QVERIFY2(!description.contains(QStringLiteral("MasteringJob")) && !description.contains(QStringLiteral("defaultCandidates")),
				qPrintable(QStringLiteral("a mastering description names the engine's class: %1").arg(description.left(90))));
		}
	}

	/*! The Auto-Master form's ANSWER, after a run, is the acknowledgement in the words a person reads.
	 *  A change closes the form and floats its result (CommandForm::accept -> CommandRun::announce), and
	 *  that notice is `resultSummary` of the reply: the reply is the real `mastering.run` ACK and the run
	 *  it starts is the instance's own, so nothing here is composed. Before the fix the notice read
	 *  "Note: ACCEPTED, not finished: the render runs in a child process and this reply is the
	 *  acknowledgement ... (a blocking reply was DEFECT-D3, measured 2026-09-24). Poll
	 *  `mastering.get_state` ..." and the `poll` field printed as "Poll: mastering.get_state". */
	void theAcknowledgementReadsAsProseNotAsMachinery()
	{
		QVERIFY2(songWithASampleTrack(), "could not build the session the run masters");
		QMenu menu;
		ShellCommandMenus::populateProject(&menu);
		QAction* entry = lmms::test::menuAction(&menu, {QStringLiteral("Auto-Master...")});
		QVERIFY2(entry != nullptr, "Project Tools has no Auto-Master entry");
		entry->trigger();
		CommandForm* form = nullptr;
		QTRY_VERIFY_WITH_TIMEOUT((form = visible<CommandForm>()) != nullptr, 3000);
		const QString outDir = m_home.filePath(QStringLiteral("candidates"));
		QVERIFY(QDir().mkpath(outDir));
		QVERIFY(form->setField(QStringLiteral("out_dir"), outDir));
		// The form as the person reads it before running, for the GUI evidence: the about paragraph is
		// the registered description in words. A notice and a form are neither of them the main window
		// the socket's window.screenshot grabs (src/gui/ControlCommandsShell.cpp), so the test renders them.
		if (const QByteArray proof = qgetenv("MASTERING_ACK_PROOF_PNG"); !proof.isEmpty())
		{
			form->grab().save(QString::fromLocal8Bit(proof) + QStringLiteral("-form.png"));
		}
		const QList<TextFloat*> before = getGUI()->mainWindow()->findChildren<TextFloat*>();
		clickRun(form);
		// The form is gone by now (the run succeeded, so the answer is the notice), so it is not read.
		form = nullptr;
		QTRY_VERIFY_WITH_TIMEOUT(noticeAddedTo(before) != nullptr, 10000);
		const QString answer = noticeText(noticeAddedTo(before));
		// The facts a person acts on stayed: the run was taken, and here is where its result appears.
		QVERIFY2(answer.contains(QStringLiteral("ACCEPTED")), qPrintable(answer));
		QVERIFY2(answer.contains(QStringLiteral("Mastering Report")), qPrintable(answer));
		const QStringList leaked = acknowledgementLeaks(answer);
		QVERIFY2(leaked.isEmpty(), qPrintable(QStringLiteral("the acknowledgement shows %1:\n%2")
			.arg(leaked.join(QStringLiteral(", ")), answer)));
		// The rendering, for the GUI evidence the socket's window.screenshot cannot give a form or a
		// notice (src/gui/ControlCommandsShell.cpp grabs the main or the active window only).
		if (const QByteArray proof = qgetenv("MASTERING_ACK_PROOF_PNG"); !proof.isEmpty())
		{
			noticeAddedTo(before)->grab().save(QString::fromLocal8Bit(proof) + QStringLiteral("-notice.png"));
		}
		// The run this form started is the instance's run; its child is this test binary, which exits at
		// once on the mastering argv. Wait for the terminal state, so no run is in flight when the engine
		// is destroyed (a pending run is taken down by the application, not by cleanupTestCase).
		QTRY_VERIFY_WITH_TIMEOUT(control::masteringRunState() != QStringLiteral("running"), 30000);
	}
};

QTEST_MAIN(MasteringChoicesGuiTest)
#include "MasteringChoicesGuiTest.moc"
