/*
 * EqPeakLifetimeTest.cpp - cluster new-p21-150: the peak meters EqFader reads on
 * the GUI timer are fields of the effect controls, and the dialog that hosts the
 * fader can outlive them.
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

/*! The finding (new-p21-150): EqFader keeps raw pointers to the peak meters of
 *  EqControls (EqBand::peakL/peakR carry the same addresses to the per-band
 *  faders), and the dialog the fader lives in is a window of the GUI shell, not
 *  of the plugin (MainWindow::addWindowedWidget), so the controls object - the
 *  effect's own - can be destroyed with that dialog still open. MainWindow's
 *  periodicUpdate then runs EqFader::updateVuMeters on a widget whose meters are
 *  freed memory, and the slot exchanges into it.
 *
 *  The widget cannot be built headlessly: its constructor asks
 *  getGUI()->mainWindow() for the signal it ticks on (EqFader.h:62), so no test
 *  binary can instantiate one - the same reason EqPeakHandoffTest, the accepted
 *  regression for this widget's handoff, pins its slot in the sources. What this
 *  test pins is the lifetime tie itself, in the two places it has to exist:
 *
 *   1. the constructor takes the controls object, so no call site can hand the
 *      widget meter addresses without saying whose they are;
 *   2. the timer slot checks that object *before* it touches the meters, and
 *      drops the addresses when it is gone.
 *
 *  Both cases also compile against the code before the fix, so the RED run is a
 *  failing test rather than a build failure.
 */

#include <atomic>
#include <type_traits>

#include <QByteArray>
#include <QFile>
#include <QtTest>

#include "EqFader.h"

using namespace lmms::gui;

namespace
{

QByteArray readSource(const QString& relativePath)
{
	QFile file{QCoreApplication::applicationDirPath() + QStringLiteral("/") + relativePath};
	if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) { return {}; }
	return file.readAll();
}

//! The timer slot and everything the header declares after it (its members).
QByteArray timerSlotOnwards(const QByteArray& header)
{
	const int from = header.indexOf("void updateVuMeters()");
	return from < 0 ? QByteArray{} : header.mid(from);
}

} // namespace

class EqPeakLifetimeTest final : public QObject
{
	Q_OBJECT

private slots:
	//! new-p21-150: before the fix EqFader's constructor is
	//! (FloatModel*, const QString&, QWidget*, std::atomic<float>*,
	//! std::atomic<float>*) - the two meter addresses and nothing that says which
	//! object owns them, while the meters are fields of EqControls
	//! (EqControls.h:57-77), DelayControls and CompressorControls. With the fix the
	//! controls object is a required argument.
	void newP21_150_theConstructorRequiresTheControlsThatOwnTheMeters()
	{
		QVERIFY2((std::is_constructible_v<EqFader, lmms::FloatModel*, const QString&, QWidget*, QObject*,
				std::atomic<float>*, std::atomic<float>*>),
			"EqFader takes the peak atomics without the controls object that owns them: the addresses "
			"it reads on the GUI timer are fields of EqControls, and the dialog can outlive them");
	}

	//! new-p21-150: updateVuMeters() is the slot MainWindow::periodicUpdate drives
	//! (EqFader.h:62). It used to start at `getPeak_L()` and go straight to
	//! `m_lPeak->exchange(0.0f, ...)`, on addresses that belong to the controls
	//! object. It must check that object's weak reference first, and drop the
	//! addresses once it is gone, so a dialog left open over a removed effect stops
	//! reading the plugin's meters instead of exchanging into freed memory.
	void newP21_150_theTimerSlotStopsReadingTheMetersWhenTheirOwnerIsGone()
	{
		const auto slot = timerSlotOnwards(readSource(QStringLiteral("../../plugins/Eq/EqFader.h")));
		QVERIFY(!slot.isEmpty());
		QVERIFY2(slot.contains("QPointer<QObject> m_peakOwner"),
			"the slot's meters have no weak reference to the controls object that owns them");
		QVERIFY2(slot.contains("m_lPeak = nullptr"),
			"the slot keeps the dead meter addresses instead of dropping them");
		const int guard = slot.indexOf("m_peakOwner.isNull()");
		const int read = slot.indexOf("m_lPeak->exchange");
		QVERIFY2(guard >= 0, "the slot does not check whether the controls object is still alive");
		QVERIFY2(read >= 0, "the slot no longer reads the meters it is supposed to show");
		QVERIFY2(guard < read, "the slot reads the meters before it checks that their owner is alive");
	}
};

QTEST_GUILESS_MAIN(EqPeakLifetimeTest)

#include "EqPeakLifetimeTest.moc"
