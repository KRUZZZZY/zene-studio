/*
 * BasicFiltersSampleRateTest.cpp - zero-sample-rate refusal proof for BasicFilters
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
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor
 * Boston, MA 02110-1301 USA.
 *
 */

#include "BasicFilters.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <new>
#include <vector>
#include <QObject>
#include <QtTest>

using namespace lmms;

class BasicFiltersSampleRateTest : public QObject
{
    Q_OBJECT
private slots:
    void zeroSampleRatePoisonsCoeffs();
    void negativeSampleRateSetterIsRejected();
    void negativeSampleRateConstructorFallsBack();
    void zeroCutoffLowpassStaysFinite();
    void zeroCutoffHighpassStaysFinite();
    void unsetTypeDefaultsToLowpass();
    void aboveNyquistLowpassIsClamped();
    void aboveNyquistHighpassIsClamped();
    void aboveNyquistLowpassStaysStableLong();
    void aboveNyquistHighpassStaysStableLong();
    void rateChangeLowpassStaysStableLong();
    void rateChangeHighpassStaysStableLong();
};

void BasicFiltersSampleRateTest::zeroSampleRatePoisonsCoeffs()
{
    // A zero rate must not poison the sample ratio in the constructor:
    // coefficients and processed audio must stay finite.
    BasicFilters<2> zeroFilter( 0 );
    zeroFilter.setFilterType( BasicFilters<2>::FilterType::LowPass );
    zeroFilter.calcFilterCoeffs( 1000.0f, 1.0f );
    for ( int i = 0; i < 16; ++i )
    {
        QVERIFY( std::isfinite( zeroFilter.update( 1.0f, 0 ) ) );
    }

    // setSampleRate(0) must be rejected: the filter must keep processing
    // exactly like a filter whose rate was never touched.
    BasicFilters<2> filter( 44100 );
    filter.setSampleRate( 0 );
    BasicFilters<2> reference( 44100 );
    filter.setFilterType( BasicFilters<2>::FilterType::LowPass );
    filter.calcFilterCoeffs( 1000.0f, 1.0f );
    reference.setFilterType( BasicFilters<2>::FilterType::LowPass );
    reference.calcFilterCoeffs( 1000.0f, 1.0f );
    for ( int i = 0; i < 16; ++i )
    {
        const sample_t out = filter.update( 1.0f, 0 );
        QVERIFY( std::isfinite( out ) );
        QVERIFY( out == reference.update( 1.0f, 0 ) );
    }
}

void BasicFiltersSampleRateTest::negativeSampleRateSetterIsRejected()
{
    // A signed -1 must not wrap to UINT32_MAX at the unsigned setter: the
    // rate must stay at 44100, so the filter processes exactly like an
    // untouched 44100 Hz filter.
    BasicFilters<2> filter( 44100 );
    filter.setSampleRate( -1 );
    BasicFilters<2> reference( 44100 );
    filter.setFilterType( BasicFilters<2>::FilterType::LowPass );
    filter.calcFilterCoeffs( 1000.0f, 1.0f );
    reference.setFilterType( BasicFilters<2>::FilterType::LowPass );
    reference.calcFilterCoeffs( 1000.0f, 1.0f );
    for ( int i = 0; i < 16; ++i )
    {
        QVERIFY( filter.update( 1.0f, 0 ) == reference.update( 1.0f, 0 ) );
    }
}

void BasicFiltersSampleRateTest::negativeSampleRateConstructorFallsBack()
{
    // A negative rate must take the same fallback as a zero rate in the
    // constructor, not wrap to UINT32_MAX first. The fallback rate is 1 Hz,
    // where a whole-number cutoff gives a degenerate response (omega is a
    // multiple of 2*pi), so 1000.5 Hz is used to make the two paths differ.
    BasicFilters<2> negative( -1 );
    BasicFilters<2> zero( sample_rate_t{ 0 } );
    negative.setFilterType( BasicFilters<2>::FilterType::LowPass );
    zero.setFilterType( BasicFilters<2>::FilterType::LowPass );
    negative.calcFilterCoeffs( 1000.5f, 1.0f );
    zero.calcFilterCoeffs( 1000.5f, 1.0f );
    const sample_t expected = zero.update( 1.0f, 0 );
    QVERIFY( expected != 0.0f );
    QVERIFY( negative.update( 1.0f, 0 ) == expected );
    for ( int i = 1; i < 16; ++i )
    {
        const sample_t out = negative.update( 1.0f, 0 );
        QVERIFY( std::isfinite( out ) );
        QVERIFY( out == zero.update( 1.0f, 0 ) );
    }
}

void BasicFiltersSampleRateTest::zeroCutoffLowpassStaysFinite()
{
    LinkwitzRiley<2> filter( 44100.0f );
    filter.setLowpass( 0.0f );

    QVERIFY( std::isfinite( filter.update( 1.0f, 0 ) ) );
}

void BasicFiltersSampleRateTest::zeroCutoffHighpassStaysFinite()
{
    LinkwitzRiley<2> filter( 44100.0f );
    filter.setHighpass( 0.0f );

    QVERIFY( std::isfinite( filter.update( 1.0f, 0 ) ) );
}

// Out of line so the compiler cannot see that the type was never written
// (it would otherwise reject the read at compile time under -Werror).
#if defined(_MSC_VER)
__declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void impulseResponse( BasicFilters<2>& filter, std::array<sample_t, 16>& out )
{
    filter.calcFilterCoeffs( 1000.0f, 1.0f );
    for ( std::size_t i = 0; i < out.size(); ++i )
    {
        out[i] = filter.update( i == 0 ? 1.0f : 0.0f, 0 );
    }
}

void BasicFiltersSampleRateTest::unsetTypeDefaultsToLowpass()
{
    // A filter whose type was never set must not read an indeterminate
    // FilterType. Stale memory is simulated by a 0x000000FF word in the
    // storage, which matches no enumerator; construction in place must then
    // give the type the documented default (LowPass) before any use.
    alignas( BasicFilters<2> ) std::array<unsigned char, sizeof( BasicFilters<2> )> storage{};
    for ( std::size_t i = 0; i < storage.size(); i += 4 )
    {
        storage[i] = 0xFF;
    }

    auto* filter = new ( storage.data() ) BasicFilters<2>( 44100 );
    std::array<sample_t, 16> actual{};
    impulseResponse( *filter, actual );
    filter->~BasicFilters();

    BasicFilters<2> reference( 44100 );
    reference.setFilterType( BasicFilters<2>::FilterType::LowPass );
    std::array<sample_t, 16> expected{};
    impulseResponse( reference, expected );

    bool produced = false;
    for ( std::size_t i = 0; i < actual.size(); ++i )
    {
        QVERIFY( std::isfinite( actual[i] ) );
        QVERIFY( actual[i] == expected[i] );
        produced = produced || actual[i] != 0.0f;
    }
    QVERIFY( produced );
}

namespace
{

constexpr std::size_t shortRun = 256;
// Long enough for a filter with a pole on the unit circle to grow past the bound.
constexpr std::size_t longRun = 80000;

// Impulse, then DC, then a Nyquist-rate alternation: enough to excite an
// unstable or NaN-producing filter. Returns the peak and fills `out`.
float driveFilter( LinkwitzRiley<2>& filter, std::vector<float>& out )
{
    float peak = 0.0f;
    for ( std::size_t i = 0; i < out.size(); ++i )
    {
        const float in = i < 128 ? 1.0f : ( i % 2 ? 1.0f : -1.0f );
        out[i] = filter.update( in, 0 );
        peak = std::max( peak, std::abs( out[i] ) );
    }
    return peak;
}

float aboveNyquistRun( float cutoff, bool lowpass, std::vector<float>& out )
{
    LinkwitzRiley<2> filter( 8000.0f );
    if ( lowpass ) { filter.setLowpass( cutoff ); }
    else { filter.setHighpass( cutoff ); }
    return driveFilter( filter, out );
}

// 8 kHz rate: Nyquist is 4 kHz, so the 5 kHz default band 3/4 crossover and
// the 20 kHz model maximum are both out of range and must give one and the
// same, finite, bounded filter.
void checkAboveNyquist( bool lowpass, std::size_t length )
{
    std::vector<float> a( length );
    std::vector<float> b( length );
    const float peakA = aboveNyquistRun( 5000.0f, lowpass, a );
    const float peakB = aboveNyquistRun( 20000.0f, lowpass, b );
    QVERIFY( std::isfinite( peakA ) );
    QVERIFY( peakA < 4.0f );
    QVERIFY( peakB < 4.0f );
    for ( std::size_t i = 0; i < a.size(); ++i )
    {
        QVERIFY( std::isfinite( a[i] ) );
        QVERIFY( a[i] == b[i] );
    }
}

// A filter running at 44.1 kHz is moved to 8 kHz; the same 5 kHz cutoff is now
// above Nyquist and must stay bounded over a sustained input.
void checkRateChange( bool lowpass )
{
    LinkwitzRiley<2> filter( 44100.0f );
    std::vector<float> warm( shortRun );
    if ( lowpass ) { filter.setLowpass( 5000.0f ); }
    else { filter.setHighpass( 5000.0f ); }
    driveFilter( filter, warm );

    filter.setSampleRate( 8000.0f );
    if ( lowpass ) { filter.setLowpass( 5000.0f ); }
    else { filter.setHighpass( 5000.0f ); }
    std::vector<float> out( longRun );
    const float peak = driveFilter( filter, out );
    QVERIFY( std::isfinite( peak ) );
    QVERIFY( peak < 4.0f );
}

} // namespace

void BasicFiltersSampleRateTest::aboveNyquistLowpassIsClamped() { checkAboveNyquist( true, shortRun ); }

void BasicFiltersSampleRateTest::aboveNyquistHighpassIsClamped() { checkAboveNyquist( false, shortRun ); }

void BasicFiltersSampleRateTest::aboveNyquistLowpassStaysStableLong() { checkAboveNyquist( true, longRun ); }

void BasicFiltersSampleRateTest::aboveNyquistHighpassStaysStableLong() { checkAboveNyquist( false, longRun ); }

void BasicFiltersSampleRateTest::rateChangeLowpassStaysStableLong() { checkRateChange( true ); }

void BasicFiltersSampleRateTest::rateChangeHighpassStaysStableLong() { checkRateChange( false ); }

QTEST_GUILESS_MAIN(BasicFiltersSampleRateTest)
#include "BasicFiltersSampleRateTest.moc"
