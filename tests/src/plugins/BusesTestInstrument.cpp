/*
 * BusesTestInstrument.cpp - an instrument with extra output buses, so plugin.output_buses can be measured without a plug-in SDK
 *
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

/*! A TEST SUBJECT, not a product plug-in. The commands plugin.output_buses, plugin.output_bus_route and
 *  plugin.output_buses_create_channels act on an instrument's InstrumentOutputBuses, and the only instruments that
 *  own one are the hosted CLAP, VST3 and LV2 ones - which need an SDK, a built fixture plug-in and (for most of
 *  them) a host module that a build may lack. This module is the smallest instrument that has the model: a main
 *  stereo output and four extra buses -
 *
 *    1 Kick   active from the start
 *    2 Snare  active from the start
 *    3 Aux    inactive until a host asks for it (as a VST3 aux bus is); the enable hook activates it and
 *             the disable hook switches it off again, the way the undo of a route does (cluster new-p8-90)
 *    4 Locked inactive, and the enable hook REFUSES it (a plug-in that will not turn the bus on)
 *
 *  loadSettings(<busestestinstrument layout="sparse"/>) switches it to a layout with a hole: Kick, Snare and Tail
 *  (bus 4) inactive, Aux ACTIVE, every bus switchable on (with the buses before it, as a VST3 host does) and off.
 *
 *  It renders nothing. Never installed: tests/CMakeLists.txt builds it into its own directory, and the test that
 *  needs it points LMMS_PLUGIN_DIR there. */

#include <functional>
#include <vector>

#include "Instrument.h"
#include "InstrumentOutputBuses.h"
#include "InstrumentTrack.h"
#include "Plugin.h"
#include "SampleFrame.h"

#include "embed.h"

#if defined(_MSC_VER)
#define PLUGIN_EXPORT __declspec(dllexport)
#else
#define PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT buses_test_instrument_plugin_descriptor =
{
	LMMS_STRINGIFY( PLUGIN_NAME ),
	"Buses Test Instrument",
	QT_TRANSLATE_NOOP( "PluginBrowser", "test subject: an instrument with extra output buses" ),
	"Zene Studio test suite",
	0x0100,
	Plugin::Type::Instrument,
	nullptr,
	nullptr,
	nullptr,
};

} // extern "C"

namespace
{

//! Installs the disable hook where InstrumentOutputBuses has one. Probed (the template makes the requires-expression
//! a soft check), so this subject still builds against an InstrumentOutputBuses without it: a route then cannot
//! switch a bus off again, which is exactly what the regression tests measure.
template<class Buses>
void installDisableHook( Buses& buses, std::function<bool( int )> hook )
{
	if constexpr( requires { buses.setDisableHook( hook ); } ) { buses.setDisableHook( std::move( hook ) ); }
}

class BusesTestInstrument final : public Instrument
{
public:
	explicit BusesTestInstrument( InstrumentTrack* instrumentTrack ) :
		Instrument( instrumentTrack, &buses_test_instrument_plugin_descriptor )
	{
		applyMode( false );
		m_buses.setEnableHook( [this]( int bus ) { return enableBus( bus ); } );
		installDisableHook( m_buses, [this]( int bus ) { return disableBus( bus ); } );
	}

	auto outputBuses() -> InstrumentOutputBuses* override { return &m_buses; }

	QString nodeName() const override { return QStringLiteral( "busestestinstrument" ); }
	void saveSettings( QDomDocument& doc, QDomElement& parent ) override { m_buses.saveSettings( doc, parent ); }
	//! layout="sparse" selects the sparse mode (see applyMode); any other value, or none, the default layout.
	void loadSettings( const QDomElement& parent ) override
	{
		applyMode( parent.attribute( QStringLiteral( "layout" ) ) == QStringLiteral( "sparse" ) );
		m_buses.loadSettings( parent );
	}

	gui::PluginView* instantiateView( QWidget* ) override { return nullptr; }

protected:
	void playNoteImpl( NotePlayHandle*, std::span<SampleFrame> ) override {}

private:
	static constexpr int BusCount = 5;

	/*! Default mode: Kick and Snare on, Aux off (the host can switch it on and off), Locked off for good.
	 *  Sparse mode (cluster new-p8-90): Kick, Snare and Tail off, Aux ON - a layout with a hole, where
	 *  a bus is on although earlier ones are off - and every bus can be switched on (the way a VST3 host does:
	 *  the bus and every one before it) and off again. */
	void applyMode( bool sparse )
	{
		m_sparse = sparse;
		m_active = sparse ? std::vector<bool>{ true, false, false, true, false }
			: std::vector<bool>{ true, true, true, false, false };
		publish();
	}

	//! The layout the host reports for the current activation; an active bus owns its own channel pair.
	void publish()
	{
		static const char* const names[BusCount] = { "Main", "Kick", "Snare", "Aux", "Locked" };
		static const char* const sparseNames[BusCount] = { "Main", "Kick", "Snare", "Aux", "Tail" };
		std::vector<InstrumentOutputBus> layout;
		for( int bus = 0; bus < BusCount; ++bus )
		{
			const char* name = m_sparse ? sparseNames[bus] : names[bus];
			layout.push_back( { QString::fromLatin1( name ), 2, m_active[bus] ? 2 * bus : -1 } );
		}
		m_buses.setLayout( layout );
	}

	//! The host's activation of an inactive bus. Default mode: Aux turns on, Locked never does. Sparse mode: the
	//! bus and every bus before it turn on. The layout is reported again.
	bool enableBus( int bus )
	{
		if( !m_sparse && bus != 3 ) { return false; }
		for( int i = m_sparse ? 1 : bus; i <= bus; ++i ) { m_active[i] = true; }
		publish();
		return true;
	}

	//! The host switching a bus off again - the undo of a route that switched it on (cluster new-p8-90). Any
	//! bus can go off, whatever later buses are on; a bus already off reports the state asked for.
	bool disableBus( int bus )
	{
		if( bus < 1 || bus >= BusCount ) { return false; }
		m_active[bus] = false;
		publish();
		return true;
	}

	bool m_sparse = false;
	std::vector<bool> m_active;
	InstrumentOutputBuses m_buses;
};

} // namespace

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main( Model* parent, void* )
{
	return new BusesTestInstrument( static_cast<InstrumentTrack*>( parent ) );
}

} // extern "C"

} // namespace lmms
