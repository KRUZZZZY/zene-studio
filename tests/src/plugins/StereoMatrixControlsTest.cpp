/*
 * StereoMatrixControlsTest.cpp - cluster new-p17-177: the Stereo Matrix effect
 * reports every control it exposes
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

/*! The Stereo Matrix effect has four control models - the four matrix gains the
 *  dialog shows as knobs - but StereoMatrixControls::controlCount() said 1, so
 *  a generic reader was told the effect exposes one control (Amplifier and
 *  BassBooster report the count of their models). The plugin sources are
 *  compiled into this test binary (the DelayControlsTest pattern), so the
 *  regression needs no module loading and behaves the same on every host. */

#include <memory>

#include <QtTest>

#include "AutomatableModel.h"
#include "ControlDeviceSupport.h"
#include "EffectControls.h"
#include "Engine.h"
#include "StereoMatrix.h"
#include "StereoMatrixControls.h"

using namespace lmms;

namespace
{

//! The matrix gain names the effect's dialog and the generic listing expose.
auto matrixGainNames() -> const QStringList&
{
	static const QStringList names{
		QStringLiteral( "Left to Left" ),
		QStringLiteral( "Left to Right" ),
		QStringLiteral( "Right to Left" ),
		QStringLiteral( "Right to Right" ),
	};
	return names;
}

//! The models that belong to the effect's own controls object. A model without
//! a display name is internal bookkeeping (ControlDeviceSupport.cpp), so only
//! named ones count as controls.
auto ownedControlModels( EffectControls* controls ) -> QList<AutomatableModel*>
{
	QList<AutomatableModel*> named;
	for( AutomatableModel* model : controls->findChildren<AutomatableModel*>(
				QString(), Qt::FindChildrenRecursively ) )
	{
		if( !model->displayName().isEmpty() ) { named.append( model ); }
	}
	return named;
}

} // namespace

class StereoMatrixControlsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init( true );
	}

	void cleanupTestCase()
	{
		// The last slot tears the engine down itself; it must not be torn down twice.
		if( Engine::getSong() != nullptr ) { Engine::destroy(); }
	}

	//! The count describes the controls object that createView() shows: the four
	//! matrix gains. With the bug it reports one control for four models.
	void controlCountMatchesEveryControlModel()
	{
		const auto effect = std::make_unique<StereoMatrixEffect>( nullptr, nullptr );
		EffectControls* controls = effect->controls();
		QVERIFY( controls != nullptr );

		const QList<AutomatableModel*> owned = ownedControlModels( controls );
		QCOMPARE( owned.size(), 4 );
		QCOMPARE( controls->controlCount(), static_cast<int>( owned.size() ) );
	}

	//! The generic listing the device cards and plugin.param_get use
	//! (controlEffectParameters) exposes the four matrix gains. The public count
	//! must not describe a smaller set than the one a generic reader sees.
	void genericListingExposesTheFourMatrixGains()
	{
		const auto effect = std::make_unique<StereoMatrixEffect>( nullptr, nullptr );
		EffectControls* controls = effect->controls();
		QVERIFY( controls != nullptr );

		QStringList listed;
		for( const AutomatableModel* model : controlEffectParameters( effect.get() ) )
		{
			if( matrixGainNames().contains( model->displayName() ) )
			{
				listed.append( model->displayName() );
			}
		}
		listed.sort();
		QStringList expected = matrixGainNames();
		expected.sort();
		QCOMPARE( listed, expected );
		QCOMPARE( controls->controlCount(), static_cast<int>( listed.size() ) );
	}
};

QTEST_MAIN( StereoMatrixControlsTest )
#include "StereoMatrixControlsTest.moc"
