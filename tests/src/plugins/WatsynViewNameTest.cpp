/*
 * WatsynViewNameTest.cpp - cluster new-p17-206: Watsyn's saw-wave button names its own waveform.
 *
 * Watsyn's editor builds its four wave-preset buttons with the waveform name as the button's
 * constructed name, which is what an accessibility walk falls back to when the button has none
 * (AccessibilityAudit.h's impliedAccessibleName: a custom control's constructed name is its
 * window title) and therefore what QAccessible::text(Name) - what a screen reader reads - returns
 * for it (AccessibleWidgets.cpp's Control::text). The saw-wave button was built with the triangle
 * wave's name, so a screen reader announced "Triangle wave" for it, exactly like the triangle
 * button beside it, while its visible name (its tooltip) said "Saw wave".
 *
 * The editor is the real one: the instrument comes from the build's own watsyn module through the
 * plug-in factory, and the names are asked for the way assistive technology asks for them.
 *
 * This file is part of LMMS - https://lmms.io
 * Licensed under the GNU General Public License version 2 or later.
 */

#include <QAccessible>
#include <QApplication>
#include <QList>
#include <QSet>
#include <QStringList>
#include <QtTest>

#include <memory>

#include "AccessibleWidgets.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "PixmapButton.h"
#include "PluginView.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

//! The four wave-preset buttons' visible names: the tooltip each carries, which is the waveform it draws.
const QStringList& waveformNames()
{
	static const QStringList names{QStringLiteral("Sine wave"), QStringLiteral("Triangle wave"),
		QStringLiteral("Saw wave"), QStringLiteral("Square wave")};
	return names;
}

//! The wave-preset button of @a view whose visible name (its tooltip) is @a name, or nullptr.
gui::PixmapButton* waveformButton(QWidget* view, const QString& name)
{
	for (gui::PixmapButton* button : view->findChildren<gui::PixmapButton*>())
	{
		if (button->toolTip() == name) { return button; }
	}
	return nullptr;
}

//! What a screen reader announces for @a widget: the name the platform's accessibility bridge is told.
QString announcedName(QWidget* widget)
{
	QAccessibleInterface* face = QAccessible::queryAccessibleInterface(widget);
	return face != nullptr ? face->text(QAccessible::Name).trimmed() : widget->accessibleName().trimmed();
}

} // namespace

class WatsynViewNameTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		// The editor under test is the build's own watsyn module, loaded through the plug-in factory.
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		a11y::installAccessibleWidgets();
	}

	void cleanupTestCase()
	{
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	//! Each wave-preset button is announced with the waveform it draws - the name it shows on hover -
	//! and the four names tell the four buttons apart, so a screen reader can pick one.
	void everyWaveButtonAnnouncesTheWaveformItDraws()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		Instrument* instrument = track->loadInstrument(QStringLiteral("watsyn"));
		QVERIFY2(instrument != nullptr, "the watsyn module did not load");
		QWidget parent;
		const std::unique_ptr<gui::PluginView> editor{instrument->createView(&parent)};
		QVERIFY2(editor != nullptr, "Watsyn's editor was not created");
		parent.show();
		editor->show();
		QVERIFY(editor->isVisible());

		QStringList announced;
		QList<gui::PixmapButton*> buttons;
		for (const QString& waveform : waveformNames())
		{
			gui::PixmapButton* button = waveformButton(editor.get(), waveform);
			QVERIFY2(button != nullptr, qPrintable(QStringLiteral("Watsyn's editor has no \"%1\" button").arg(waveform)));
			const QString said = announcedName(button);
			QVERIFY2(said == waveform,
				qPrintable(QStringLiteral("Watsyn's %1 button is announced as \"%2\"").arg(waveform, said)));
			announced.append(said);
			buttons.append(button);
		}

		// Two controls announced alike cannot be told apart: the numbered ones must not be.
		QStringList distinct = announced;
		distinct.removeDuplicates();
		QCOMPARE(distinct.size(), announced.size());

		// The four buttons are four different controls, so the check above read four widgets.
		QCOMPARE(QSet<gui::PixmapButton*>(buttons.begin(), buttons.end()).size(), buttons.size());
	}
};

QTEST_MAIN(WatsynViewNameTest)

#include "WatsynViewNameTest.moc"
