/*
 * LadspaControlIntBoundsTest.cpp - integer/enum LADSPA port metadata bounds
 *
 * This file is part of LMMS - https://lmms.io
 * Licensed under the GNU General Public License version 2 or later.
 */

#include <limits>

#include <QtTest>

#include "Engine.h"
#include "LadspaBase.h"
#include "LadspaControl.h"

using namespace lmms;

namespace
{

port_desc_t integerPort( float min, float max, float def,
	BufferDataType type = BufferDataType::Integer )
{
	port_desc_t port{};
	port.name = QStringLiteral( "TestPort" );
	port.data_type = type;
	port.min = min;
	port.max = max;
	port.def = def;
	port.suggests_logscale = false;
	return port;
}

float intMaxAsFloat()
{
	return static_cast<float>( std::numeric_limits<int>::max() );
}

float intMinAsFloat()
{
	return static_cast<float>( std::numeric_limits<int>::min() );
}

} // namespace



class LadspaControlIntBoundsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init( true );
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	// A normal integer port keeps its range, step, default and value.
	void normalIntegerPortKeepsItsRangeStepAndDefault()
	{
		auto port = integerPort( 0.0f, 10.0f, 3.0f );
		LadspaControl control( nullptr, &port, false );

		QCOMPARE( control.knobModel()->minValue(), 0.0f );
		QCOMPARE( control.knobModel()->maxValue(), 10.0f );
		QCOMPARE( control.knobModel()->step<float>(), 1.0f );
		QCOMPARE( control.value(), 3.0f );

		control.setValue( 7.0f );
		QCOMPARE( control.value(), 7.0f );
	}

	// Bounds outside the int range are clamped to the int range before the
	// float-to-int conversion, instead of invoking undefined behaviour (on
	// x86 the unchecked cast yields INT_MIN for both bounds).
	void hugeIntegerBoundsAreClampedToTheIntRange()
	{
		auto port = integerPort( -1.0e30f, 1.0e30f, 5.0f );
		LadspaControl control( nullptr, &port, false );

		QCOMPARE( control.knobModel()->minValue(), intMinAsFloat() );
		QCOMPARE( control.knobModel()->maxValue(), intMaxAsFloat() );
		QCOMPARE( control.value(), 5.0f );
		// 1 + (INT_MAX - INT_MIN as int64) / 400, as the old formula held.
		QCOMPARE( control.knobModel()->step<float>(), 10737419.0f );
	}

	// The enum flavour shares the integer code path and clamps the same way.
	void hugeEnumBoundsAreClampedToTheIntRange()
	{
		auto port = integerPort( 0.0f, 3.0e9f, 2.0f, BufferDataType::Enum );
		LadspaControl control( nullptr, &port, false );

		QCOMPARE( control.knobModel()->minValue(), 0.0f );
		QCOMPARE( control.knobModel()->maxValue(), intMaxAsFloat() );
		QCOMPARE( control.value(), 2.0f );
	}

	// NaN bounds and a NaN default convert to 0 (then the model clamps the
	// value into its range); the unchecked cast would make them INT_MIN.
	void nanIntegerMetadataConvertsToZero()
	{
		const float nan = std::numeric_limits<float>::quiet_NaN();
		auto port = integerPort( nan, nan, nan );
		LadspaControl control( nullptr, &port, false );

		QCOMPARE( control.knobModel()->minValue(), 0.0f );
		QCOMPARE( control.knobModel()->maxValue(), 0.0f );
		QCOMPARE( control.value(), 0.0f );
	}

	// Infinite bounds clamp to the int range, and a huge default clamps to
	// the (clamped) maximum instead of wrapping through INT_MIN to the minimum.
	void infiniteBoundsAndHugeDefaultAreClamped()
	{
		const float inf = std::numeric_limits<float>::infinity();
		auto port = integerPort( -inf, inf, 1.0e30f );
		LadspaControl control( nullptr, &port, false );

		QCOMPARE( control.knobModel()->minValue(), intMinAsFloat() );
		QCOMPARE( control.knobModel()->maxValue(), intMaxAsFloat() );
		QCOMPARE( control.value(), intMaxAsFloat() );
	}

	// setValue() with a huge value clamps to the corresponding end of the
	// knob range; NaN converts to 0 before that clamp.
	void setValueClampsHugeNegativeAndNanValues()
	{
		auto port = integerPort( -10.0f, 10.0f, 0.0f );
		LadspaControl control( nullptr, &port, false );

		control.setValue( 1.0e30f );
		QCOMPARE( control.value(), 10.0f );

		control.setValue( -1.0e30f );
		QCOMPARE( control.value(), -10.0f );

		control.setValue( std::numeric_limits<float>::quiet_NaN() );
		QCOMPARE( control.value(), 0.0f );

		control.setValue( std::numeric_limits<float>::infinity() );
		QCOMPARE( control.value(), 10.0f );
	}
};

QTEST_GUILESS_MAIN(LadspaControlIntBoundsTest)

#include "LadspaControlIntBoundsTest.moc"
