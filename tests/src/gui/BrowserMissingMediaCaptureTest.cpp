/*
 * BrowserMissingMediaCaptureTest.cpp - the GUI capture harness for cluster new-p12-334: the Search
 *                                      view's Project Media list in a TRANSLATED interface, and what
 *                                      Enter on a missing row leaves behind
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

/*! Cluster new-p12-334. The regression is tests/src/gui/BrowserProjectMediaTest.cpp, which needs no
 *  interface; this harness produces the REPORT's GUI artifact, because the change is in src/gui and the
 *  review asks to see the entry point really used. It runs the REAL GuiApplication, opens the shell's
 *  Browser panel, picks its "Search" source, CLICKS that view's own "Project Media" button, selects the
 *  row of a reference whose file is not on disk, and presses Enter on it - the changed entry point - with
 *  a translator installed that answers tr("missing") with another word, as a translated interface does.
 *  Each step is rendered by the product's `window.screenshot` command (src/gui/ControlCommandsShell.cpp).
 *  The PNGs go to $QWEN_CAPTURE_DIR, or to the throwaway home when unset:
 *  project-media-missing-before.png, project-media-missing-after.png. */

#include <QtTest>

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QMenu>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTemporaryDir>
#include <QTranslator>
#include <QTreeWidget>

#include "BrowserPanel.h"
#include "BrowserResults.h"
#include "BrowserSearchView.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(id, args);
}

bool writeBytes(const QString& path, const QByteArray& bytes)
{
	QDir().mkpath(QFileInfo(path).absolutePath());
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
	return file.write(bytes) == bytes.size();
}

QString quoted(const QString& path)
{
	return QString(path).replace(QLatin1Char('&'), QStringLiteral("&amp;"))
		.replace(QLatin1Char('<'), QStringLiteral("&lt;")).replace(QLatin1Char('"'), QStringLiteral("&quot;"));
}

/*! A translated interface, as far as one word goes: it answers the wire kind "missing" with another
 *  word, which is what any locale that translates the Search view's strings does. */
class TranslatedMissing : public QTranslator
{
public:
	QString translate(const char*, const char* sourceText, const char*, int) const override
	{
		return QLatin1String(sourceText) == QLatin1String("missing") ? QStringLiteral("fehlt") : QString();
	}
	bool isEmpty() const override { return false; }
};

//! Installs @a translator while the test runs, and takes it out again however the test ends.
class InstalledTranslator
{
public:
	explicit InstalledTranslator(QTranslator* translator) : m_translator(translator)
	{
		QCoreApplication::installTranslator(m_translator);
	}
	~InstalledTranslator() { QCoreApplication::removeTranslator(m_translator); }
	InstalledTranslator(const InstalledTranslator&) = delete;
	InstalledTranslator& operator=(const InstalledTranslator&) = delete;

private:
	QTranslator* m_translator;
};

//! The Search view's own "Project Media" button: the one whose click runs project.media_usage.
QPushButton* projectMediaButton(BrowserSearchView* view)
{
	for (QPushButton* button : view->findChildren<QPushButton*>())
	{
		if (button->property("controlCommand").toString() == QLatin1String("project.media_usage")
			&& button->objectName().isEmpty())
		{
			return button;  // Unused Only carries the same command; it is named
		}
	}
	return nullptr;
}

QTreeWidgetItem* rowWithState(QTreeWidget* results, const QString& state)
{
	for (int row = 0; row < results->topLevelItemCount(); ++row)
	{
		if (results->topLevelItem(row)->text(browserresults::State) == state) { return results->topLevelItem(row); }
	}
	return nullptr;
}

} // namespace

class BrowserMissingMediaCaptureTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid() && m_project.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		getGUI()->mainWindow()->show();
		ControlRegistry::setReady(true);
		m_dir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (m_dir.isEmpty()) { m_dir = m_home.filePath(QStringLiteral("capture")); }
		QVERIFY2(QDir().mkpath(m_dir), qPrintable(m_dir));

		// A project whose media folder holds one file, and a reference to a file that is not there.
		const QString media = QDir(m_project.path()).filePath(QStringLiteral("media"));
		QVERIFY(QDir().mkpath(media));
		const QString used = media + QStringLiteral("/used.wav");
		const QString gone = media + QStringLiteral("/gone.wav");
		const QString external = QDir(m_project.path()).filePath(QStringLiteral("external.wav"));
		for (const QString& path : {used, external}) { QVERIFY(writeBytes(path, QByteArray("RIFF....WAVEfmt "))); }
		QVERIFY(!QFileInfo::exists(gone));
		m_projectFile = QDir(m_project.path()).filePath(QStringLiteral("song.mmp"));
		const QString xml = QStringLiteral(
			"<?xml version=\"1.0\"?>\n"
			"<zene-project creator=\"Zene Studio\" version=\"1.0\" type=\"song\" creatorversion=\"0.5.0\">\n"
			"  <song><trackcontainer type=\"song\"><track name=\"Audio\" type=\"0\">\n"
			"    <instrumenttrack><instrument name=\"audiofileprocessor\">\n"
			"      <audiofileprocessor src=\"%1\" amp=\"100\"/></instrument>\n"
			"      <sampleclip pos=\"0\" len=\"192\" src=\"%1\"/>\n"
			"      <sampleclip pos=\"384\" len=\"192\" src=\"%2\"/>\n"
			"      <sampleclip pos=\"576\" len=\"192\" src=\"%3\"/>\n"
			"    </instrumenttrack>\n"
			"  </track></trackcontainer></song>\n"
			"</zene-project>\n").arg(quoted(used), quoted(gone), quoted(external));
		QVERIFY(writeBytes(m_projectFile, xml.toUtf8()));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	/*! The reported interaction, in the real interface: the Browser panel's Search source lists the
	 *  project's media, its "Project Media" button shows them, the missing reference's row is selected,
	 *  and Enter on it loads nothing - no "is not a file" failure on the status line - while the row
	 *  menu offers no Load entry. Both states are rendered by the product's window.screenshot command. */
	void enterOnAMissingRowLeavesNothingToLoad()
	{
		MainWindow* window = getGUI()->mainWindow();
		Engine::getSong()->noteProjectSaved(m_projectFile);  // the project the media list is read from
		auto* panel = window->findChild<BrowserPanel*>();
		QVERIFY2(panel != nullptr, "the shell has no Browser panel");
		QVERIFY2(panel->selectSource(QStringLiteral("Search")), "the Browser panel lists no Search source");
		auto* view = panel->findChild<BrowserSearchView*>();
		QVERIFY(view != nullptr);
		QPushButton* media = projectMediaButton(view);
		QVERIFY2(media != nullptr, "the Search view has no Project Media button");

		TranslatedMissing german;
		InstalledTranslator installed(&german);
		QCOMPARE(BrowserSearchView::tr("missing"), QStringLiteral("fehlt"));  // the interface IS translated

		media->click();  // the view's own button, not the command behind it
		QCoreApplication::processEvents();
		QVERIFY2(screenshot(QStringLiteral("project-media-missing-before")).ok, "no capture of the list");
		QTreeWidgetItem* missing = rowWithState(view->results(), QStringLiteral("missing"));
		QVERIFY2(missing != nullptr, "Project Media does not list the missing reference");
		{
			// Making the row current also asks the panel's waveform preview for it (browser.peaks), which
			// refuses a file that is not there and says so in the panel. That is the peaks path, not the
			// load path this harness captures: only the tree's own currentItemChanged is held off.
			const QSignalBlocker quiet(view->results());
			view->results()->setCurrentItem(missing);
		}
		const QString summary = view->statusText();
		QVERIFY2(!summary.isEmpty(), "Project Media left no status line to compare");
		Song* song = Engine::getSong();
		const std::size_t tracks = song->tracks().size();

		QTest::keyClick(view->results(), Qt::Key_Return);  // Enter: the row cannot be loaded
		QCoreApplication::processEvents();
		QCOMPARE(view->statusText(), summary);  // still the list's own summary, no load failure
		QCOMPARE(song->tracks().size(), tracks);  // and nothing was put on a track
		QVERIFY2(screenshot(QStringLiteral("project-media-missing-after")).ok, "no capture after Enter");

		// The same guard builds the row menu's Load entry: a missing row has none.
		QMenu menu;
		view->actions()->addLoadEntry(&menu, missing->data(browserresults::Name, browserresults::PathRole).toString(),
			missing->text(browserresults::Kind));
		QVERIFY2(menu.actions().isEmpty(), "the row menu offered a Load entry for a missing file");
	}

private:
	//! The product's window.screenshot command: the main window to @a name.png under the capture directory.
	ControlResult screenshot(const QString& name)
	{
		const QString path = m_dir + QLatin1Char('/') + name + QStringLiteral(".png");
		const ControlResult taken = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("main")}});
		qInfo() << name << path << taken.ok << taken.result.value(QStringLiteral("width")).toInt()
			<< taken.result.value(QStringLiteral("height")).toInt();
		return taken;
	}

	QTemporaryDir m_home;
	QTemporaryDir m_project;
	QString m_dir;
	QString m_projectFile;
};

QTEST_MAIN(BrowserMissingMediaCaptureTest)
#include "BrowserMissingMediaCaptureTest.moc"
