/*
 * EffectRackAddTest.cpp - the effect rack's own "Add effect" picks from the device picker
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

/*! The rack (a mixer channel's or an instrument's effect chain, EffectRackView) adds an effect through
 *  the searchable device picker the Device panel uses (DevicePicker.h), not the older select dialog.
 *  What it did before is kept: the chosen device is appended to THIS rack's chain, the rack draws it,
 *  and its controls open; a cancelled picker adds nothing. Runs the real GuiApplication (an effect's
 *  view needs the main window) over the build's own plug-in modules (LMMS_TEST_PLUGIN_DIR). */

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QDomDocument>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHeaderView>
#include <QImage>
#include <QLineEdit>
#include <QPainter>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>

#include <algorithm>
#include <functional>

#include "ConfigManager.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "DesignTokens.h"
#include "DevicePicker.h"
#include "DummyEffect.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "EffectRackView.h"
#include "EffectView.h"
#include "Engine.h"
#include "GroupBox.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "Knob.h"
#include "Mixer.h"
#include "PixmapButton.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QPushButton* addButton(QWidget* rack)
{
	for (QPushButton* button : rack->findChildren<QPushButton*>())
	{
		if (button->text() == EffectRackView::tr("Add effect")) { return button; }
	}
	return nullptr;
}

//! The catalogue after a device was uninstalled: the source the picker regression injects.
QList<ControlDeviceEntry> gChangedCatalogue;

QList<ControlDeviceEntry> changedCatalogueSource()
{
	return gChangedCatalogue;
}

//! When ZENE_GUI_SHOT_DIR names a directory, @a widget is saved there as picker-after-catalogue-change.png.
void saveShotOf(QWidget* widget)
{
	const QString dir = qEnvironmentVariable("ZENE_GUI_SHOT_DIR");
	if (!dir.isEmpty()) { widget->grab().save(dir + QStringLiteral("/picker-after-catalogue-change.png")); }
}

//! Runs @a handle on the modal dialog the next click opens, once it is up (it is shown inside exec()).
void onceModal(const std::function<void(QWidget*)>& handle, int triesLeft = 50)
{
	QTimer::singleShot(10, [handle, triesLeft] {
		QWidget* modal = QApplication::activeModalWidget();
		if (modal == nullptr && triesLeft > 0) { onceModal(handle, triesLeft - 1); return; }
		handle(modal);
	});
}

QString rectText(const QRect& rect)
{
	return QStringLiteral("%1,%2 %3x%4").arg(rect.x()).arg(rect.y()).arg(rect.width()).arg(rect.height());
}

//! cluster new-p18-30: what the picker the rack opens showed while it was up, read inside its own modal loop.
struct PickerRead
{
	QStringList allFormats;
	QStringList nativeFormats;
	int formatColumn = -1;
	int formatColumnWidth = 0;
	int widestShownText = 0;
	int rowsForAnUnmatchedWord = -1;
	bool captured = false;
};

//! The column of @a rows whose header says @a title, or -1.
int columnTitled(const QTreeWidget* rows, const QString& title)
{
	for (int column = 0; column < rows->columnCount(); ++column)
	{
		const QTreeWidgetItem* header = rows->headerItem();
		if (header != nullptr && header->text(column) == title) { return column; }
	}
	return -1;
}

//! The cell of @a column in every row @a rows shows now, top to bottom.
QStringList shownCells(const QTreeWidget* rows, int column)
{
	QStringList cells;
	for (int i = 0; i < rows->topLevelItemCount(); ++i)
	{
		const QTreeWidgetItem* item = rows->topLevelItem(i);
		if (!item->isHidden()) { cells << item->text(column); }
	}
	return cells;
}

//! The width the widest of @a texts needs in @a rows' own font.
int widestTextOf(const QTreeWidget* rows, const QStringList& texts)
{
	const QFontMetrics metrics(rows->font());
	int widest = 0;
	for (const QString& text : texts) { widest = std::max(widest, metrics.horizontalAdvance(text)); }
	return widest;
}

//! The product's own window.screenshot of @a dialog while it is the active window (window=active is the
//! command src/gui/ControlCommandsShell.cpp serves); the offscreen platform keeps no active-window
//! bookkeeping of its own, so when it names another window the dialog's own grab() renders it.
bool captureDialog(QWidget* dialog, const QString& path)
{
	dialog->activateWindow();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == dialog)
	{
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		const QSize shot(taken.result.value(QStringLiteral("width")).toInt(),
			taken.result.value(QStringLiteral("height")).toInt());
		if (taken.ok && shot == dialog->size()) { return true; }
	}
	return dialog->grab().save(path, "PNG");
}

//! Reads the Format column of the picker @a modal, then the same column after the person types the native
//! format into the search field - the picker's own filter - then takes @a shot of it, and closes it.
void readFormatColumn(QWidget* modal, PickerRead& read, const QString& shot)
{
	auto* picker = qobject_cast<DevicePicker*>(modal);
	if (picker == nullptr)
	{
		if (auto* dialog = qobject_cast<QDialog*>(modal)) { dialog->reject(); }
		return;
	}
	auto* rows = picker->findChild<QTreeWidget*>(QStringLiteral("devicePickerRows"));
	auto* search = picker->findChild<QLineEdit*>(QStringLiteral("devicePickerSearch"));
	read.formatColumn = (rows == nullptr ? -1 : columnTitled(rows, DevicePicker::tr("Format")));
	if (rows == nullptr || search == nullptr || read.formatColumn < 0) { picker->reject(); return; }
	read.allFormats = shownCells(rows, read.formatColumn);
	QTest::keyClicks(search, DevicePicker::tr("Built-in"));  // what the column reads, typed as a person would
	QCoreApplication::processEvents();
	read.nativeFormats = shownCells(rows, read.formatColumn);
	read.formatColumnWidth = rows->columnWidth(read.formatColumn);
	read.widestShownText = widestTextOf(rows, read.nativeFormats);
	// A word no device carries empties the list, so the search - not the catalogue - is what narrows it.
	search->clear();
	QTest::keyClicks(search, QStringLiteral("no-such-device-in-this-build"));
	QCoreApplication::processEvents();
	read.rowsForAnUnmatchedWord = shownCells(rows, read.formatColumn).size();
	// Back to the native rows: the state a person leaves the picker in while reading them.
	search->clear();
	QTest::keyClicks(search, DevicePicker::tr("Built-in"));
	QCoreApplication::processEvents();
	read.captured = captureDialog(picker, shot);
	qInfo() << "the picker's Format column is" << read.formatColumnWidth << "px wide for" << read.nativeFormats
		<< "needing" << read.widestShownText << "px; captured" << read.captured << shot;
	picker->reject();
}

//! @a widget rendered into an image of its own size by its own paintEvent. The image is filled first, so the
//! pixels a widget leaves unpainted are the same in every render and only what it DRAWS can differ.
QImage renderOf(QWidget* widget)
{
	QImage image(widget->size(), QImage::Format_ARGB32_Premultiplied);
	image.fill(Qt::transparent);
	QPainter painter(&image);
	widget->render(&painter);
	painter.end();
	return image;
}

//! The rectangle in which @a left and @a right differ, or a null rectangle when they are identical.
QRect differingPixels(const QImage& left, const QImage& right)
{
	if (left.size() != right.size()) { return QRect(); }
	int leftMost = left.width(), topMost = left.height(), rightMost = -1, bottomMost = -1;
	for (int y = 0; y < left.height(); ++y)
	{
		for (int x = 0; x < left.width(); ++x)
		{
			if (left.pixel(x, y) == right.pixel(x, y)) { continue; }
			leftMost = std::min(leftMost, x);
			topMost = std::min(topMost, y);
			rightMost = std::max(rightMost, x);
			bottomMost = std::max(bottomMost, y);
		}
	}
	return rightMost < 0 ? QRect() : QRect(QPoint(leftMost, topMost), QPoint(rightMost, bottomMost));
}

//! Where @a view draws its effect's name: the pixels of its own rendering that change when the name it is
//! given changes. The view is told nothing about where it thinks the name goes, so the measurement cannot
//! agree with the defect - a name drawn over the knobs is found over the knobs.
QRect paintedNameRect(EffectView* view)
{
	Effect* effect = view->effect();
	const QString painted = effect->displayName();
	effect->setDisplayName(QStringLiteral("Hamburgefonstiv 0123456789"));
	const QImage named = renderOf(view);
	// One space, not an empty string: Plugin::displayName() falls back to the descriptor's name when the
	// model's own name is empty, and a space draws no ink.
	effect->setDisplayName(QStringLiteral(" "));
	const QImage blank = renderOf(view);
	effect->setDisplayName(painted);
	view->update();
	return differingPixels(named, blank);
}

//! Appends @a count placeholder effects to @a chain: the tile the product builds for a device whose plug-in is
//! missing (DummyEffect) carries the same W/D and DECAY knobs as any other effect, and needs no plug-in module.
void addPlaceholderEffects(EffectChain* chain, int count, const QDomElement& element)
{
	for (int i = 0; i < count; ++i) { chain->appendEffect(new DummyEffect(chain, element)); }
}

//! The tile draws the effect's name and its knobs' labels; a knob draws its label inside its own rectangle, so
//! the name must clear every knob's rectangle, and stay inside the card it is drawn on.
void checkNameClearsTheKnobs(EffectView* view)
{
	const QRect name = paintedNameRect(view);
	QVERIFY2(!name.isEmpty(), "the tile drew no effect name at all");
	QVERIFY2(name.bottom() < view->height(), qPrintable(QStringLiteral("the name %1 runs off the %2 px card")
		.arg(rectText(name)).arg(view->height())));
	const QList<Knob*> knobs = view->findChildren<Knob*>();
	QVERIFY2(knobs.size() == 2, qPrintable(QStringLiteral("the tile drew %1 of its 2 knobs").arg(knobs.size())));
	for (Knob* knob : knobs)
	{
		QVERIFY2(!name.intersects(knob->geometry()), qPrintable(QStringLiteral("the name %1 is drawn over the "
			"%2's rectangle %3 (label \"%4\")").arg(rectText(name), QString::fromLatin1(knob->metaObject()->className()),
			rectText(knob->geometry()), knob->getLabel())));
	}
}

//! Accessible mode's knob targets are taller than the inherited card was drawn for and the card must grow with
//! them; the normal mode must still draw exactly the inherited card.
void checkTileFollowsItsKnobs(EffectView* view)
{
	if (!tokens::accessibleMode())
	{
		QCOMPARE(view->height(), int{EffectView::DEFAULT_HEIGHT});
		return;
	}
	QVERIFY2(view->height() > EffectView::DEFAULT_HEIGHT, qPrintable(QStringLiteral("accessible mode's %1 px "
		"knobs still sit on the %2 px card").arg(tokens::targetSize()).arg(view->height())));
}

//! The rack stacks its tiles by the height each one has: a taller card must not land on the one under it.
void checkTilesDoNotOverlap(const QList<EffectView*>& views)
{
	for (EffectView* view : views)
	{
		for (EffectView* other : views)
		{
			if (view == other) { continue; }
			QVERIFY2(!view->geometry().intersects(other->geometry()), qPrintable(QStringLiteral("the tiles %1 and "
				"%2 overlap").arg(rectText(view->geometry()), rectText(other->geometry()))));
		}
	}
}

} // namespace

class EffectRackAddTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		QVERIFY(m_home.isValid());
		// Accessible mode is captured by the design tokens the first time they are read, which is while
		// GuiApplication is built: a process started with ZENE_TEST_ACCESSIBLE has it (the shape
		// TouchLayoutTest and KnobAccessibleTargetSizingTest use), every other run has the normal mode.
		if (qEnvironmentVariableIsSet("ZENE_TEST_ACCESSIBLE"))
		{
			ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("density"), QStringLiteral("accessible"));
		}
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		// The last slot tears the engine down itself; it must not be torn down twice.
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	//! cluster gui-1105-tab-mixer-add-effect: one mouse click on a mixer channel rack's "Add effect" reaches
	//! DevicePicker::pick with the effect catalogue and the title "Add effect". The picker is answered through
	//! its test seam (DevicePicker::setChooser), so no modal dialog, timer or event-loop wait is involved;
	//! the empty answer is the cancel path, which adds nothing.
	void addEffectClickReachesThePicker()
	{
		MixerChannel* channel = Engine::mixer()->mixerChannel(Engine::mixer()->createChannel());
		EffectChain* chain = &channel->m_fxChain;
		EffectRackView rack(chain);
		rack.show();
		QPushButton* add = addButton(&rack);
		QVERIFY(add != nullptr);
		QVERIFY(add->isEnabled());

		int calls = 0;
		DevicePicker::Kind kind = DevicePicker::Kind::Instrument;
		QString title;
		DevicePicker::setChooser([&](DevicePicker::Kind k, const QString& t) {
			++calls;
			kind = k;
			title = t;
			return QString();
		});
		QTest::mouseClick(add, Qt::LeftButton);
		DevicePicker::setChooser({});

		QCOMPARE(calls, 1);
		QVERIFY(kind == DevicePicker::Kind::Effect);
		QCOMPARE(title, EffectRackView::tr("Add effect"));
		QCOMPARE(static_cast<int>(chain->effects().size()), 0);
	}

	void addEffectPicksFromTheDevicePicker()
	{
		MixerChannel* channel = Engine::mixer()->mixerChannel(Engine::mixer()->createChannel());
		EffectChain* chain = &channel->m_fxChain;
		EffectRackView rack(chain);
		rack.show();
		QPushButton* add = addButton(&rack);
		QVERIFY(add != nullptr);

		QString modalClass;
		QString picked;
		onceModal([&modalClass, &picked](QWidget* modal) {
			modalClass = modal != nullptr ? QString::fromLatin1(modal->metaObject()->className()) : QString();
			auto* picker = qobject_cast<DevicePicker*>(modal);
			if (picker == nullptr)
			{
				if (auto* dialog = qobject_cast<QDialog*>(modal)) { dialog->reject(); }
				return;
			}
			picker->setQuery(QStringLiteral("Amplifier"));
			picked = picker->selectedDevice();
			if (picked.isEmpty()) { picker->reject(); return; }
			static_cast<QDialog*>(picker)->accept();  // the picker's own accept(), as Enter does
		});
		QTest::mouseClick(add, Qt::LeftButton);
		QCOMPARE(modalClass, QStringLiteral("lmms::gui::DevicePicker"));
		if (picked.isEmpty()) { QSKIP("this host catalogues no effect called Amplifier"); }

		// The picked device, appended to this rack's chain, with its controls open - as the old dialog did.
		ControlDeviceEntry entry;
		int index = -1;
		ControlResult error;
		QVERIFY(controlDeviceById(picked, &entry, &index, &error));
		QString pluginName;
		Plugin::Descriptor::SubPluginFeatures::Key key;
		bool useKey = false;
		QVERIFY(controlDeviceModule(entry, &pluginName, &key, &useKey, &error));
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		Effect* effect = chain->effects().front();
		QCOMPARE(QString::fromUtf8(effect->descriptor()->name), pluginName);
		QVERIFY2(effect->controls()->isViewVisible(), "the new effect's controls did not open");

		// Cancelled: nothing is added.
		onceModal([](QWidget* modal) {
			if (auto* dialog = qobject_cast<QDialog*>(modal)) { dialog->reject(); }
		});
		QTest::mouseClick(add, Qt::LeftButton);
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
	}

	//! Cluster new-p9-80: the picker hands out the dev-<n> the catalogue numbered each device, so a row
	//! still names its own device after the plug-in directory changed - removing a device moves every
	//! entry behind it up one place, and an id taken from the row's POSITION would then load its neighbour.
	void pickerIdsNameTheirOwnRowAfterTheCatalogueChanged()
	{
		QList<ControlDeviceEntry> changed = controlDeviceCatalogue();  // numbers every device while it is listed
		int first = -1;
		for (int i = 0; i < changed.size() && first < 0; ++i)
		{
			if (changed.at(i).kind == QLatin1String("effect") && changed.at(i).loadable) { first = i; }
		}
		QVERIFY2(first >= 0 && first + 1 < changed.size(), "this build lists no loadable effect to move");
		changed.removeAt(first);
		gChangedCatalogue = changed;
		controlDeviceCatalogueSetSourceForTest(&changedCatalogueSource);

		DevicePicker picker(DevicePicker::Kind::Effect, QStringLiteral("Add"));
		picker.show();
		int checked = 0;
		for (int i = first; i < changed.size() && checked < 6; ++i)
		{
			if (changed.at(i).kind != QLatin1String("effect") || !changed.at(i).loadable) { continue; }
			picker.setQuery(changed.at(i).displayName);
			const QString rowName = picker.shownRowText(0).section(QStringLiteral(" | "), 0, 0);
			ControlDeviceEntry entry;
			int index = -1;
			ControlResult error;
			const bool resolved = controlDeviceById(picker.selectedDevice(), &entry, &index, &error);
			QVERIFY2(resolved, qPrintable(QStringLiteral("the picker's id for row '%1' does not resolve: %2")
				.arg(rowName, error.errorMessage)));
			QVERIFY2(entry.displayName == rowName, qPrintable(QStringLiteral("the row '%1' hands out the id of '%2'")
				.arg(rowName, entry.displayName)));
			++checked;
		}
		saveShotOf(&picker);
		controlDeviceCatalogueSetSourceForTest(nullptr);
		QVERIFY2(checked >= 1, "no row was checked");
	}

	//! gui-1106: one click on the EFFECTS CHAIN LED toggles the chain and the LED shows it, and so does
	//! the next click (a fresh chain starts off).
	void effectsChainLedTogglesOnClick()
	{
		MixerChannel* channel = Engine::mixer()->mixerChannel(Engine::mixer()->createChannel());
		EffectChain* chain = &channel->m_fxChain;
		EffectRackView rack(chain);
		rack.resize(EffectRackView::DEFAULT_WIDTH, 250);
		rack.show();
		QVERIFY(QTest::qWaitForWindowExposed(&rack));
		const auto groups = rack.findChildren<GroupBox*>();
		QCOMPARE(groups.size(), 1);
		auto* led = groups.front()->findChild<PixmapButton*>();
		QVERIFY(led != nullptr);
		QVERIFY(!chain->isEnabled());
		const QImage off = led->grab().toImage();

		// Clicked through the window, as a user (or the GUI sweep) does, so a sibling stacked over the
		// LED takes the click if it covers it. The LED's centre is where its accessible rect says it is.
		const QPoint centre = led->mapTo(&rack, led->rect().center());
		qInfo() << "LED geometry" << led->geometry() << "title bar" << groups.front()->titleBarHeight();
		QVERIFY2(rack.childAt(centre) == led, qPrintable(QStringLiteral("the LED's centre is covered by %1")
			.arg(rack.childAt(centre) ? QString::fromLatin1(rack.childAt(centre)->metaObject()->className())
				: QStringLiteral("nothing"))));
		QTest::mouseClick(rack.windowHandle(), Qt::LeftButton, {}, centre);
		QVERIFY2(chain->isEnabled(), "the click did not enable the chain");
		QVERIFY2(led->grab().toImage() != off, "the LED looks the same after the click");

		QTest::mouseClick(rack.windowHandle(), Qt::LeftButton, {}, centre);
		QVERIFY(!chain->isEnabled());
		QCOMPARE(led->grab().toImage(), off);
	}

	//! gui-1201 session B, V03 (chunk-05): one tile carries two rows of text - the effect's name, and the
	//! labels the W/D and DECAY knobs draw inside their own rectangles. Accessible mode gives a knob a taller
	//! target than the inherited 215 x 60 card was drawn for, and the name was painted straight across "W/D"
	//! and "DECAY". The card has to make room for both. Read off the tile's own pixels: where the name lands
	//! is measured, not asked for.
	//! The mode is fixed for the whole process at start, so `theNameStaysOffTheKnobsInAccessibleMode` runs this
	//! slot in a fresh process that has accessible mode on; here it runs in this process's mode.
	void theTileKeepsItsNameClearOfTheKnobs()
	{
		QDomDocument document;
		QDomElement element = document.createElement(QStringLiteral("effect"));
		document.appendChild(element);
		EffectChain chain(nullptr);
		EffectRackView rack(&chain, nullptr);
		rack.show();
		QVERIFY(QTest::qWaitForWindowExposed(&rack));
		addPlaceholderEffects(&chain, 2, element);

		const QList<EffectView*> views = rack.findChildren<EffectView*>();
		QVERIFY2(views.size() == 2, qPrintable(QStringLiteral("the rack drew %1 of its 2 tiles").arg(views.size())));
		for (EffectView* view : views)
		{
			checkNameClearsTheKnobs(view);
			checkTileFollowsItsKnobs(view);
		}
		checkTilesDoNotOverlap(views);
	}

	//! Accessible mode is read once at process start, so the tile's accessible-mode geometry is measured in a
	//! fresh process that has it - the whole-executable run above has the normal mode (the same shape as
	//! KnobAccessibleTargetSizingTest, which is registered as a process of its own for the same reason).
	void theNameStaysOffTheKnobsInAccessibleMode()
	{
		QProcess child;
		QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
		environment.insert(QStringLiteral("ZENE_TEST_ACCESSIBLE"), QStringLiteral("1"));
		child.setProcessEnvironment(environment);
		child.setProcessChannelMode(QProcess::MergedChannels);
		child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("theTileKeepsItsNameClearOfTheKnobs")});
		QVERIFY2(child.waitForStarted(), qPrintable(child.errorString()));
		QVERIFY2(child.waitForFinished(120000), "the accessible-mode child did not finish");
		QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
			qPrintable(QString::fromLocal8Bit(child.readAll())));
	}

	//! cluster new-p18-30 (revised): the effect picker a person actually opens - the rack's own "Add effect",
	//! src/gui/EffectRackView.cpp:250-256 -> DevicePicker - names the native format in full and narrows to it.
	//! The dialog the finding names, EffectSelectDialog, has no product entry point (nothing constructs it);
	//! this is the workflow that replaced it, driven through the rack's button and captured as a picture.
	void theNativeFormatIsReadWholeInTheRealPicker()
	{
		MixerChannel* channel = Engine::mixer()->mixerChannel(Engine::mixer()->createChannel());
		EffectRackView rack(&channel->m_fxChain);
		rack.show();
		QPushButton* add = addButton(&rack);
		QVERIFY(add != nullptr);

		QString shotDir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (shotDir.isEmpty()) { shotDir = m_home.path(); }
		else { QVERIFY(QDir().mkpath(shotDir)); }
		const QString shot = shotDir + QStringLiteral("/effect-rack-picker-built-in.png");

		PickerRead read;
		onceModal([&read, &shot](QWidget* modal) { readFormatColumn(modal, read, shot); });
		QTest::mouseClick(add, Qt::LeftButton);

		QVERIFY2(read.formatColumn >= 0, "the picker the rack opens shows no Format column");
		QVERIFY2(!read.allFormats.isEmpty(), "the picker lists no effect at all for this build");
		// The native plug-ins carry the whole word, not an elided fragment of it.
		QVERIFY2(read.allFormats.contains(DevicePicker::tr("Built-in")),
			qPrintable(QStringLiteral("the Format column reads [%1]").arg(read.allFormats.join(QStringLiteral(", ")))));
		// Typing what the column says narrows the list to exactly the native rows: the native filter, reached
		// the way a person reaches it.
		QCOMPARE(read.nativeFormats, read.allFormats.filter(DevicePicker::tr("Built-in")));
		QVERIFY2(!read.nativeFormats.isEmpty(), "typing the native format narrowed the picker to nothing");
		QCOMPARE(read.rowsForAnUnmatchedWord, 0);   // the search is what narrows the list
		// The column is drawn at least as wide as the text it carries, so no cell can be cut off.
		QVERIFY2(read.formatColumnWidth >= read.widestShownText,
			qPrintable(QStringLiteral("the Format column is %1 px wide; its text needs %2 px")
				.arg(read.formatColumnWidth).arg(read.widestShownText)));
		QVERIFY2(read.captured, qPrintable(shot));
		QVERIFY2(QFileInfo(shot).size() > 0, qPrintable(shot));
	}

	//! The track resolver (ControlDeviceSupport.cpp:resolveTrackTarget) answers a
	//! trk-<n> with no song open as a typed not_found, not a crash: the engine-free
	//! remote.target reaches it before a song exists. Runs last - it tears the
	//! engine down itself, and cleanupTestCase() leaves a destroyed engine alone.
	void trackTargetWithNoSongIsNotFound()
	{
		Engine::destroy();
		QVERIFY(Engine::getSong() == nullptr);
		ControlTarget target;
		ControlResult error;
		QVERIFY(!resolveControlTarget(QStringLiteral("trk-1"), &target, &error));
		QVERIFY2(error.errorKind == ControlErrorKind::NotFound, qPrintable(error.errorMessage));
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(EffectRackAddTest)
#include "EffectRackAddTest.moc"
