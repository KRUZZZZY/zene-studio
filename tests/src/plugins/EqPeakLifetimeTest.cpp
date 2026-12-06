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

/*! The finding (new-p21-150): EqFader kept raw pointers to the peak meters of
 *  EqControls (EqBand::peakL/peakR carry the same addresses to the per-band
 *  faders), and the dialog the fader lives in is a window of the GUI shell, not
 *  of the plugin (MainWindow::addWindowedWidget), so the controls object can be
 *  destroyed with that dialog still open. MainWindow::periodicUpdate then runs
 *  EqFader::updateVuMeters on a widget whose meters are freed memory.
 *
 *  This test drives the real widget: a live EqFader, whose meter owner is a
 *  QObject holding the two atomics and the fader's model exactly as the three
 *  controls classes do, and the same private slot the timer invokes. It checks
 *  the normal tick (the meters are shown and cleared), then deletes the owner
 *  while the fader stays alive and ticks again - the fader must read nothing and
 *  show nothing new - then ticks twice more, and finally that a second device's
 *  fader still works.
 *
 *  Deterministic: no timer, no sleep, no thread. The tick is invoked directly on
 *  the widget (the seam is the slot MainWindow's timer is connected to), and the
 *  assertions read the fader's own peak fields, which the tick writes as straight
 *  copies (Fader::setPeak), so no wall-clock hold timer takes part.
 */

#include <atomic>
#include <memory>

#include <QString>
#include <QtTest>

#include "AutomatableModel.h"
#include "Engine.h"
#include "EqFader.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The shape the finding is about: the peak meters are members of the object that
//! also owns the fader's model - as EqControls, DelayControls and CompressorControls
//! declare them, each parenting its models to itself (Model::Model(Model*) ->
//! QObject(parent)), which is what the fader reads its meter owner from.
class PeakMeterOwner final : public Model
{
public:
	PeakMeterOwner() : Model( nullptr, QStringLiteral( "controls" ) ) {}

	std::atomic<float> leftPeak{ 0.0f };
	std::atomic<float> rightPeak{ 0.0f };
	FloatModel gainModel{ 0.0f, 0.0f, 1.0f, 0.001f, this, QStringLiteral( "gain" ) };
};

//! One MainWindow::periodicUpdate tick on the widget: the slot the timer drives.
bool tick( EqFader& fader )
{
	return QMetaObject::invokeMethod( &fader, "updateVuMeters", Qt::DirectConnection );
}

//! The fader's own decay of the peak line, spelled as the widget spells it.
constexpr float FallOff = 1.07f;

std::unique_ptr<EqFader> faderFor( PeakMeterOwner& owner )
{
	return std::make_unique<EqFader>( &owner.gainModel, QStringLiteral( "gain" ), nullptr,
		&owner.leftPeak, &owner.rightPeak );
}

} // namespace

class EqPeakLifetimeTest final : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase() { Engine::init( true ); }
	void cleanupTestCase() { Engine::destroy(); }

	//! Normal path: with the controls alive, one tick shows what the meters hold and
	//! clears them in the same atomic step; the next, quiet tick decays the line.
	void aTickShowsAndClearsTheMetersOfALiveOwner()
	{
		auto owner = std::make_unique<PeakMeterOwner>();
		auto fader = faderFor( *owner );

		owner->leftPeak.store( 0.5f );
		owner->rightPeak.store( 0.25f );
		QVERIFY( tick( *fader ) );
		QCOMPARE( fader->getPeak_L(), 0.5f );
		QCOMPARE( fader->getPeak_R(), 0.25f );
		QCOMPARE( owner->leftPeak.load(), 0.0f );
		QCOMPARE( owner->rightPeak.load(), 0.0f );

		QVERIFY( tick( *fader ) );
		QCOMPARE( fader->getPeak_L(), 0.5f / FallOff );
		QCOMPARE( fader->getPeak_R(), 0.25f / FallOff );
	}

	//! The finding: the device - and with it the controls that own the meters - is
	//! destroyed while its dialog, and this fader, are still alive. The GUI timer keeps
	//! firing: nothing may be read from the meters, and nothing may be published.
	void aTickAfterTheOwnerIsDestroyedReadsNothing()
	{
		auto owner = std::make_unique<PeakMeterOwner>();
		auto fader = faderFor( *owner );
		owner->leftPeak.store( 0.5f );
		owner->rightPeak.store( 0.25f );
		QVERIFY( tick( *fader ) );
		const float shownLeft = fader->getPeak_L();
		const float shownRight = fader->getPeak_R();
		QCOMPARE( shownLeft, 0.5f );
		QCOMPARE( shownRight, 0.25f );

		owner.reset();

		QVERIFY( tick( *fader ) );
		QCOMPARE( fader->getPeak_L(), shownLeft );
		QCOMPARE( fader->getPeak_R(), shownRight );
		QVERIFY( tick( *fader ) );
		QVERIFY( tick( *fader ) );
		QCOMPARE( fader->getPeak_L(), shownLeft );
		QCOMPARE( fader->getPeak_R(), shownRight );
	}

	//! Reconfiguration: a second device's fader must show its own meters, not inherit
	//! the first one's dead owner.
	void aSecondOwnersFaderStillShowsItsMeters()
	{
		auto firstOwner = std::make_unique<PeakMeterOwner>();
		auto firstFader = faderFor( *firstOwner );
		firstOwner.reset();
		QVERIFY( tick( *firstFader ) );

		auto owner = std::make_unique<PeakMeterOwner>();
		auto fader = faderFor( *owner );
		owner->leftPeak.store( 0.75f );
		owner->rightPeak.store( 0.125f );
		QVERIFY( tick( *fader ) );
		QCOMPARE( fader->getPeak_L(), 0.75f );
		QCOMPARE( fader->getPeak_R(), 0.125f );
		QCOMPARE( owner->leftPeak.load(), 0.0f );
	}
};

QTEST_MAIN( EqPeakLifetimeTest )

#include "EqPeakLifetimeTest.moc"
