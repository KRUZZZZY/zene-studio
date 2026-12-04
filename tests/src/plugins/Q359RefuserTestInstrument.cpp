/*
 * Q359RefuserTestInstrument.cpp - an instrument that can decline to load, and remembers the file it was given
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

/*! A TEST SUBJECT, not a product plug-in (Q050-359).
 *
 *  The load-refusal contract has to be measured on a module that this build can really load and that can really
 *  say no, the way a hosted CLAP/VST3 wrapper does when the plug-in binary it was asked for is not installed
 *  (unavailableReason(), plugins/ClapInstrument/ClapInstrument.h, plugins/Vst3Instrument/Vst3Instrument.h). No
 *  module of this build does both, so this one does:
 *
 *    - it opens files of the extension "q359", so PluginFactory::pluginSupportingExtension() names it for them;
 *    - an instance built while the environment variable Q359_REFUSE is "1" is unavailable (the host's refusal); an
 *      instance built without it is a working device. The same module name can therefore be both the instrument a
 *      track keeps and the device a load is refused for, which is the ambiguity a name comparison cannot resolve;
 *    - loadFile() remembers the file, and saveSettings() writes it as the attribute "lastfile", so a test can tell
 *      whether anything was loaded into an instance.
 *
 *  Never installed: tests/CMakeLists.txt builds it into a directory of its own, and only the tests that name it copy
 *  it into the plug-in directory they build for themselves. */

#include <QDomDocument>
#include <QDomElement>
#include <QString>
#include <QtGlobal>

#include "Instrument.h"
#include "InstrumentTrack.h"
#include "InstrumentView.h"
#include "Plugin.h"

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

Plugin::Descriptor PLUGIN_EXPORT q359_refuser_test_instrument_plugin_descriptor =
{
	LMMS_STRINGIFY( PLUGIN_NAME ),
	"Q359 Refuser Test Instrument",
	QT_TRANSLATE_NOOP( "PluginBrowser", "test subject: an instrument that can decline to load" ),
	"Zene Studio test suite",
	0x0100,
	Plugin::Type::Instrument,
	nullptr,
	"q359",
	nullptr,
};

} // extern "C"

namespace
{

//! The instrument window builds a view for every instrument it shows, so an accepted load needs one to put there.
class Q359RefuserView final : public gui::InstrumentViewFixedSize
{
public:
	Q359RefuserView( Instrument* instrument, QWidget* parent ) : InstrumentViewFixedSize( instrument, parent ) {}
};

class Q359RefuserTestInstrument final : public Instrument
{
public:
	explicit Q359RefuserTestInstrument( InstrumentTrack* instrumentTrack ) :
		Instrument( instrumentTrack, &q359_refuser_test_instrument_plugin_descriptor ),
		m_refuse( qgetenv( "Q359_REFUSE" ) == "1" )
	{
	}

	QString unavailableReason() const override
	{
		return m_refuse ? QStringLiteral( "the test module was asked to decline" ) : QString();
	}

	void loadFile( const QString& file ) override { m_lastFile = file; }

	QString nodeName() const override { return QStringLiteral( "q359refuser" ); }
	void saveSettings( QDomDocument&, QDomElement& element ) override { element.setAttribute( "lastfile", m_lastFile ); }
	void loadSettings( const QDomElement& element ) override { m_lastFile = element.attribute( "lastfile" ); }

	gui::PluginView* instantiateView( QWidget* parent ) override { return new Q359RefuserView( this, parent ); }

protected:
	void playNoteImpl( NotePlayHandle*, std::span<SampleFrame> ) override {}

private:
	bool m_refuse;
	QString m_lastFile;
};

} // namespace

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main( Model* parent, void* )
{
	return new Q359RefuserTestInstrument( static_cast<InstrumentTrack*>( parent ) );
}

} // extern "C"

} // namespace lmms
