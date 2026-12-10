/*
 * ZynAddSubFx.cpp - ZynAddSubxFX-embedding plugin
 *
 * Copyright (c) 2008-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "lmmsconfig.h"

#include <QDir>
#include <QDomDocument>
#include <QTemporaryFile>
#include <QtGlobal>
#include <QDropEvent>
#include <QGridLayout>
#include <QPushButton>
#include <QRegularExpression>

#include "ZynAddSubFx.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "Knob.h"
#include "LedCheckBox.h"
#include "DataFile.h"
#include "InstrumentPlayHandle.h"
#include "InstrumentTrack.h"
#include "Song.h"
#include "StringPairDrag.h"
#include "RemoteZynAddSubFx.h"
#include "LocalZynAddSubFx.h"
#include "AudioEngine.h"
#include "Clipboard.h"

#include "embed.h"
#include "FontHelper.h"
#include "plugin_export.h"

namespace lmms
{


extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT zynaddsubfx_plugin_descriptor =
{
	LMMS_STRINGIFY( PLUGIN_NAME ),
	"ZynAddSubFX",
	QT_TRANSLATE_NOOP( "PluginBrowser",
			"Embedded ZynAddSubFX" ),
	"Tobias Doerffel <tobydox/at/users.sf.net>",
	0x0100,
	Plugin::Type::Instrument,
	new PluginPixmapLoader( "logo" ),
	"xiz",
	nullptr,
} ;

}



ZynAddSubFxRemotePlugin::ZynAddSubFxRemotePlugin(RemotePluginAudioPortsController& audioPorts) :
	RemotePlugin(audioPorts)
{
	init( "RemoteZynAddSubFx", false );
}



bool ZynAddSubFxRemotePlugin::processMessage( const message & _m )
{
	switch( _m.id )
	{
		case IdHideUI:
			emit clickedCloseButton();
			return true;
		default:
			break;
	}

	return RemotePlugin::processMessage( _m );
}





ZynAddSubFxInstrument::ZynAddSubFxInstrument(
									InstrumentTrack * _instrumentTrack ) :
	AudioPlugin(&zynaddsubfx_plugin_descriptor, _instrumentTrack, nullptr,
		Flag::IsSingleStreamed | Flag::IsMidiBased, /* beginAsRemote */ false),
	m_hasGUI( false ),
	m_localPlugin( nullptr ),
	m_remotePlugin( nullptr ),
	m_portamentoModel( 0, 0, 127, 1, this, tr( "Portamento" ) ),
	m_filterFreqModel( 64, 0, 127, 1, this, tr( "Filter frequency" ) ),
	m_filterQModel( 64, 0, 127, 1, this, tr( "Filter resonance" ) ),
	m_bandwidthModel( 64, 0, 127, 1, this, tr( "Bandwidth" ) ),
	m_fmGainModel( 127, 0, 127, 1, this, tr( "FM gain" ) ),
	m_resCenterFreqModel( 64, 0, 127, 1, this, tr( "Resonance center frequency" ) ),
	m_resBandwidthModel( 64, 0, 127, 1, this, tr( "Resonance bandwidth" ) ),
	m_forwardMidiCcModel( true, this, tr( "Forward MIDI control change events" ) ),
	m_separateProcessModel( false, this, tr( "Run in a separate process" ) )
{
	initPlugin();

	connect( &m_portamentoModel, SIGNAL( dataChanged() ),
			this, SLOT( updatePortamento() ), Qt::DirectConnection );
	connect( &m_filterFreqModel, SIGNAL( dataChanged() ),
			this, SLOT( updateFilterFreq() ), Qt::DirectConnection );
	connect( &m_filterQModel, SIGNAL( dataChanged() ),
			this, SLOT( updateFilterQ() ), Qt::DirectConnection );
	connect( &m_bandwidthModel, SIGNAL( dataChanged() ),
			this, SLOT( updateBandwidth() ), Qt::DirectConnection );
	connect( &m_fmGainModel, SIGNAL( dataChanged() ),
			this, SLOT( updateFmGain() ), Qt::DirectConnection );
	connect( &m_resCenterFreqModel, SIGNAL( dataChanged() ),
			this, SLOT( updateResCenterFreq() ), Qt::DirectConnection );
	connect( &m_resBandwidthModel, SIGNAL( dataChanged() ),
			this, SLOT( updateResBandwidth() ), Qt::DirectConnection );

	// now we need a play-handle which cares for calling play()
	auto iph = new InstrumentPlayHandle(this, _instrumentTrack);
	Engine::audioEngine()->addPlayHandle( iph );

	connect( Engine::audioEngine(), SIGNAL( sampleRateChanged() ),
			this, SLOT( reloadPlugin() ) );

	connect( instrumentTrack()->pitchRangeModel(), SIGNAL( dataChanged() ),
			this, SLOT( updatePitchRange() ), Qt::DirectConnection );
}




ZynAddSubFxInstrument::~ZynAddSubFxInstrument()
{
	Engine::audioEngine()->removePlayHandlesOfTypes( instrumentTrack(),
				PlayHandle::Type::NotePlayHandle
				| PlayHandle::Type::InstrumentPlayHandle );

	m_pluginMutex.lock();
	delete m_localPlugin;
	delete m_remotePlugin;
	m_localPlugin = nullptr;
	m_remotePlugin = nullptr;
	m_pluginMutex.unlock();
}




void ZynAddSubFxInstrument::saveSettings( QDomDocument & _doc,
											QDomElement & _this )
{
	m_portamentoModel.saveSettings( _doc, _this, "portamento" );
	m_filterFreqModel.saveSettings( _doc, _this, "filterfreq" );
	m_filterQModel.saveSettings( _doc, _this, "filterq" );
	m_bandwidthModel.saveSettings( _doc, _this, "bandwidth" );
	m_fmGainModel.saveSettings( _doc, _this, "fmgain" );
	m_resCenterFreqModel.saveSettings( _doc, _this, "rescenterfreq" );
	m_resBandwidthModel.saveSettings( _doc, _this, "resbandwidth" );

	QString modifiedControllers;
	for( QMap<int, bool>::ConstIterator it = m_modifiedControllers.begin();
									it != m_modifiedControllers.end(); ++it )
	{
		if( it.value() )
		{
			modifiedControllers += QString( "%1," ).arg( it.key() );
		}
	}
	_this.setAttribute( "modifiedcontrollers", modifiedControllers );

	m_forwardMidiCcModel.saveSettings( _doc, _this, "forwardmidicc" );
	m_separateProcessModel.saveSettings( _doc, _this, "separateprocess" );

	QTemporaryFile tf;
	if( tf.open() )
	{
		const std::string fn = QSTR_TO_STDSTR(
									QDir::toNativeSeparators( tf.fileName() ) );
		m_pluginMutex.lock();
		if( m_remotePlugin )
		{
			m_remotePlugin->lock();
			m_remotePlugin->sendMessage( RemotePlugin::message( IdSaveSettingsToFile ).addString( fn ) );
			m_remotePlugin->waitForMessage( IdSaveSettingsToFile );
			m_remotePlugin->unlock();
		}
		else
		{
			m_localPlugin->saveXML( fn );
		}
		m_pluginMutex.unlock();
		QByteArray a = tf.readAll();
		QDomDocument doc( "mydoc" );
		if( doc.setContent( a ) )
		{
			QDomNode n = _doc.importNode( doc.documentElement(), true );
			_this.appendChild( n );
		}
	}
}




void ZynAddSubFxInstrument::loadSettings( const QDomElement & _this )
{
	// The hosting choice is a plain attribute of this element and it decides
	// which implementation has to exist before the patch data is loaded, so it
	// is read first - and before the early return below, because a project may
	// carry the choice with no saved Zyn patch data at all. The constructor has
	// already instantiated the default (in-process) synth; when the stored
	// choice differs from what is running, re-instantiate here. reloadPlugin()
	// would re-enter this function.
	m_separateProcessModel.loadSettings( _this, "separateprocess" );
	if( ( m_separateProcessModel.value() || m_hasGUI ) != ( m_remotePlugin != nullptr ) )
	{
		initPlugin();
	}

	if( !_this.hasChildNodes() )
	{
		// No patch data: nothing else re-applies the track's pitch bend range
		// (a freshly initialized synth above is at its default), so do it here
		// rather than leaving the synth at the default range.
		updatePitchRange();
		return;
	}

	m_portamentoModel.loadSettings( _this, "portamento" );
	m_filterFreqModel.loadSettings( _this, "filterfreq" );
	m_filterQModel.loadSettings( _this, "filterq" );
	m_bandwidthModel.loadSettings( _this, "bandwidth" );
	m_fmGainModel.loadSettings( _this, "fmgain" );
	m_resCenterFreqModel.loadSettings( _this, "rescenterfreq" );
	m_resBandwidthModel.loadSettings( _this, "resbandwidth" );
	m_forwardMidiCcModel.loadSettings( _this, "forwardmidicc" );

	QDomDocument doc;
	QDomElement data = _this.firstChildElement( "ZynAddSubFX-data" );
	if( data.isNull() )
	{
		data = _this.firstChildElement();
	}
	doc.appendChild( doc.importNode( data, true ) );

	QTemporaryFile tf;
	if( tf.open() )
	{
		QByteArray a = doc.toString( 0 ).toUtf8();
		tf.write( a );
		tf.flush();

		const std::string fn = QSTR_TO_STDSTR( QDir::toNativeSeparators( tf.fileName() ) );
		m_pluginMutex.lock();
		if( m_remotePlugin )
		{
			m_remotePlugin->lock();
			m_remotePlugin->sendMessage( RemotePlugin::message( IdLoadSettingsFromFile ).addString( fn ) );
			m_remotePlugin->waitForMessage( IdLoadSettingsFromFile );
			m_remotePlugin->unlock();
		}
		else
		{
			m_localPlugin->loadXML( fn );
		}
		m_pluginMutex.unlock();

		m_modifiedControllers.clear();
		for( const QString & c : _this.attribute( "modifiedcontrollers" ).split( ',' ) )
		{
			if( !c.isEmpty() )
			{
				switch( c.toInt() )
				{
					case C_portamento: updatePortamento(); break;
					case C_filtercutoff: updateFilterFreq(); break;
					case C_filterq: updateFilterQ(); break;
					case C_bandwidth: updateBandwidth(); break;
					case C_fmamp: updateFmGain(); break;
					case C_resonance_center: updateResCenterFreq(); break;
					case C_resonance_bandwidth: updateResBandwidth(); break;
					default:
						break;
				}
			}
		}

		emit settingsChanged();
	}
	// Loading the patch reset the parts to the bend range saved in it (or to
	// the default when it carries none); the track's range is the one the
	// pitch-range control shows, so re-apply it after the load.
	updatePitchRange();
	emit instrumentTrack()->pitchModel()->dataChanged();
}




void ZynAddSubFxInstrument::loadFile( const QString & _file )
{
	const std::string fn = QSTR_TO_STDSTR( _file );
	// The choice of the plugin and its use belong under one lock. A hosting-mode switch
	// (the instrument view's checkbox and the control surface's oop.set_mode both end in
	// reloadPlugin()) deletes the running instance and creates another one under this
	// very mutex, so a caller that chose an instance without the lock could use it after
	// it was gone - and the local branch would load the preset into a null pointer.
	m_pluginMutex.lock();
	if( m_remotePlugin )
	{
		testHook();
		m_remotePlugin->lock();
		m_remotePlugin->sendMessage( RemotePlugin::message( IdLoadPresetFile ).addString( fn ) );
		m_remotePlugin->waitForMessage( IdLoadPresetFile );
		m_remotePlugin->unlock();
	}
	else
	{
		testHook();
		m_localPlugin->loadPreset( fn );
	}
	m_pluginMutex.unlock();

	instrumentTrack()->setName(QFileInfo(_file).baseName().replace(QRegularExpression("^[0-9]{4}-"), QString()));

	m_modifiedControllers.clear();

	emit settingsChanged();
}




QString ZynAddSubFxInstrument::nodeName() const
{
	return zynaddsubfx_plugin_descriptor.name;
}




auto ZynAddSubFxInstrument::processImpl(PlanarBufferView<const float, 0> in, PlanarBufferView<float, 2> out)
	-> ProcessStatus
{
	// MIDI queued since the last period goes to the synth first, in order. A channel whose events the full queue
	// refused is cut with all-notes-off at the point of the refusal (see forwardQueuedMidi()).
	forwardQueuedMidi();

	if (m_remotePlugin)
	{
		// The remote client fills the shared block the ports expose; with no
		// inputs its content is already this instrument's output.
		m_remotePlugin->process();
	}
	else
	{
		m_localPlugin->process(out);
	}

	(void)in;
	return ProcessStatus::Continue;
}




void ZynAddSubFxInstrument::forwardQueuedMidi()
{
	// A cut has to follow the events queued before the refusal. Those can be waiting at a later frame of
	// this period, and a cut applied at once would end nothing and leave their notes stuck, so it is placed
	// at the latest frame forwarded so far.
	f_cnt_t latestOffset = 0;
	drainMidi(m_midiHandoff, m_midiOverflow, m_midiHandoff.capacity(),
		[this, &latestOffset](const HandoffMidiEvent& queued) -> bool
		{
			if (static_cast<f_cnt_t>(queued.offset) > latestOffset) { latestOffset = static_cast<f_cnt_t>(queued.offset); }
			const MidiEvent event(static_cast<MidiEventTypes>(queued.type), queued.channel, queued.param1, queued.param2);
#ifdef LMMS_TESTING
			m_testLastForwardedOffset = static_cast<int>(queued.offset);
#endif
			// The remote client gets the frame offset, so it can place the event inside the
			// period. The in-process synth has no sub-period placement: its API takes the
			// event, not a position, so it applies it at the start of the period it renders.
			if (m_remotePlugin) { m_remotePlugin->processMidiEvent(event, queued.offset); }
			else { m_localPlugin->processMidiEvent(event, queued.offset); }
			return true;
		},
		[this, &latestOffset](int channel) -> bool
		{
			const MidiEvent allNotesOff(MidiControlChange, static_cast<int8_t>(channel), 123, 0);
			if (m_remotePlugin) { m_remotePlugin->processMidiEvent(allNotesOff, latestOffset); }
			else { m_localPlugin->processMidiEvent(allNotesOff, latestOffset); }
			return true;
		});
}




auto ZynAddSubFxInstrument::processLock() -> bool
{
	// Realtime: the audio path never WAITS for this mutex. The main thread holds it for
	// as long as a plugin operation takes - a client handshake is seconds, and a preset
	// load waits for the client to answer - and the old policy made the audio thread
	// wait for it while the song was exporting, so a render could stall for the whole
	// reload (and for as long as the main thread needed the lock, which is unbounded).
	// The period is skipped instead: the lock is a try, never a wait.
	return m_pluginMutex.tryLock(audioLockWaitMs());
}




auto ZynAddSubFxInstrument::renderIsExporting() const -> bool
{
	return Engine::getSong()->isExporting();
}




auto ZynAddSubFxInstrument::audioLockWaitMs() const -> int
{
	// The audio path does not wait for the plugin mutex at all. The export case is why
	// it matters: an export renders periods back to back, so a wait here stalled the
	// render for as long as the main thread held the mutex.
	return 0;
}




void ZynAddSubFxInstrument::processUnlock()
{
	m_pluginMutex.unlock();
}




bool ZynAddSubFxInstrument::handleMidiEvent( const MidiEvent& event, const TimePos& time, f_cnt_t offset )
{
	// do not forward external MIDI Control Change events if the according
	// LED is not checked
	if( event.type() == MidiControlChange &&
		event.sourcePort() != this &&
		m_forwardMidiCcModel.value() == false )
	{
		return true;
	}

	// Realtime: this is called from the audio thread too, so it never takes m_pluginMutex. The event goes to
	// the synth (remote or local, chosen in processImpl()) in the next processed period, on channel 0.
	HandoffMidiEvent queued;
	queued.type = static_cast<std::uint8_t>( event.type() );
	queued.channel = 0;
	queued.param1 = event.param( 0 );
	queued.param2 = event.param( 1 );
	// The frame offset inside the period travels with the event: the remote client places
	// the event at that frame, and dropping it here put every event at the period start.
	queued.offset = static_cast<std::uint32_t>( offset );
	pushOrRecord( m_midiHandoff, m_midiOverflow, queued );

	return true;
}




QString ZynAddSubFxInstrument::hostingState() const
{
	// The plugin pointer is read under the lock: a hosting-mode switch deletes the
	// instance and creates another one under this very mutex, so an unlocked read
	// could ask an instance that is already gone.
	m_pluginMutex.lock();
	testHook();
	QString state;
	if( m_remotePlugin == nullptr )
	{
		state = QStringLiteral( "in-process" );
	}
	else
	{
		state = (m_remotePlugin->isRunning() && !m_remotePlugin->failed())
			? QStringLiteral( "separate-process" )
			: QStringLiteral( "separate-process-exited" );
	}
	m_pluginMutex.unlock();
	return state;
}




qint64 ZynAddSubFxInstrument::hostingProcessId() const
{
	// The client is the instrument's own ZynAddSubFxRemotePlugin; its pid is
	// the QProcess's (feature row 80). Zero means no client is running - the
	// in-process synth, or a client that has gone away. Read under the lock, like
	// hostingState() above: the instance can be replaced while it is being asked.
	m_pluginMutex.lock();
	testHook();
	const auto pid = (m_remotePlugin == nullptr) ? 0 : m_remotePlugin->hostProcessId();
	m_pluginMutex.unlock();
	return pid;
}




void ZynAddSubFxInstrument::testHook() const
{
#ifdef LMMS_TESTING
	if( m_testHook )
	{
		m_testHook();
	}
#endif
}




bool ZynAddSubFxInstrument::setHostingMode( bool separateProcess )
{
	if( m_separateProcessModel.value() == separateProcess )
	{
		// Asking for the mode already in force is not a change: no re-host, and
		// the caller is told so rather than being told it succeeded.
		return false;
	}

	m_separateProcessModel.setValue( separateProcess );
	// Switching implementation re-instantiates the instrument and carries the
	// patch over. Not done live: the shared audio block and the synth state do
	// not survive a switch mid-render.
	reloadPlugin();
	return true;
}




void ZynAddSubFxInstrument::reloadPlugin()
{
	// save state of current plugin instance
	DataFile m( DataFile::Type::InstrumentTrackSettings );
	saveSettings( m, m.content() );

	// init plugin (will delete current one and create a new instance)
	initPlugin();

	// and load the settings again
	loadSettings( m.content() );
}



void ZynAddSubFxInstrument::updatePitchRange()
{
	m_pluginMutex.lock();
	if( m_remotePlugin )
	{
		m_remotePlugin->sendMessage( RemotePlugin::message( IdZasfSetPitchWheelBendRange ).
											addInt( instrumentTrack()->midiPitchRange() ) );
	}
	else
	{
		m_localPlugin->setPitchWheelBendRange( instrumentTrack()->midiPitchRange() );
	}
	m_pluginMutex.unlock();
}


#define GEN_CC_SLOT(slotname,midictl,modelname)						\
			void ZynAddSubFxInstrument::slotname()					\
			{														\
				sendControlChange( midictl, modelname.value() );	\
				m_modifiedControllers[midictl] = true;				\
			}


GEN_CC_SLOT(updatePortamento,C_portamento,m_portamentoModel);
GEN_CC_SLOT(updateFilterFreq,C_filtercutoff,m_filterFreqModel);
GEN_CC_SLOT(updateFilterQ,C_filterq,m_filterQModel);
GEN_CC_SLOT(updateBandwidth,C_bandwidth,m_bandwidthModel);
GEN_CC_SLOT(updateFmGain,C_fmamp,m_fmGainModel);
GEN_CC_SLOT(updateResCenterFreq,C_resonance_center,m_resCenterFreqModel);
GEN_CC_SLOT(updateResBandwidth,C_resonance_bandwidth,m_resBandwidthModel);




void ZynAddSubFxInstrument::initPlugin()
{
	m_pluginMutex.lock();
	delete m_localPlugin;
	delete m_remotePlugin;
	m_localPlugin = nullptr;
	m_remotePlugin = nullptr;

	// The separate-process path is opt-in per instance; the Zyn GUI always
	// needs it, because the GUI is the client's own window (the Show-GUI
	// button below). With neither set, the in-process synth runs - exactly the
	// behaviour every existing project has today.
	if( m_separateProcessModel.value() || m_hasGUI )
	{
		audioPorts().setBufferType(true);

		m_remotePlugin = new ZynAddSubFxRemotePlugin(audioPorts().controller());
		m_remotePlugin->lock();
		m_remotePlugin->waitForInitDone( false );

		m_remotePlugin->sendMessage(
			RemotePlugin::message( IdZasfLmmsWorkingDirectory ).
				addString(
					QSTR_TO_STDSTR(
						QString( ConfigManager::inst()->workingDir() ) ) ) );
		m_remotePlugin->sendMessage(
			RemotePlugin::message( IdZasfPresetDirectory ).
				addString(
					QSTR_TO_STDSTR(
						QDir( ConfigManager::inst()->factoryPresetsDir() +
								"/ZynAddSubFX" ).absolutePath() ) ) );

		m_remotePlugin->updateSampleRate( Engine::audioEngine()->outputSampleRate() );

		// temporary workaround until the VST synchronization feature gets stripped out of the RemotePluginClient class
		// causing not to send buffer size information requests
		m_remotePlugin->sendMessage( RemotePlugin::message( IdBufferSizeInformation ).addInt( Engine::audioEngine()->framesPerPeriod() ) );

		// Only when the user asked for the Zyn window: a headless render
		// (`lmms render`) or the toggle on its own hosts the client without
		// asking it to open a window it has no display for.
		if( m_hasGUI )
		{
			m_remotePlugin->showUI();
		}
		m_remotePlugin->unlock();
	}
	else
	{
		audioPorts().setBufferType(false);

		m_localPlugin = new LocalZynAddSubFx;
		m_localPlugin->setSampleRate( Engine::audioEngine()->outputSampleRate() );
		m_localPlugin->setBufferSize( Engine::audioEngine()->framesPerPeriod() );

		// There is no remote client to activate the ports for the local synth
		audioPorts().activate(Engine::audioEngine()->framesPerPeriod());
	}

	m_pluginMutex.unlock();

	// A new synth starts at its default bend range, and the track's pitch
	// range is not re-announced after this point (it was set before the
	// instrument existed, or does not change across a reload), so apply the
	// range the track currently carries to the instance just created.
	updatePitchRange();
}




void ZynAddSubFxInstrument::sendControlChange( MidiControllers midiCtl, float value )
{
	handleMidiEvent( MidiEvent( MidiControlChange, instrumentTrack()->midiPort()->realOutputChannel(), midiCtl, (int) value, this ) );
}



gui::PluginView* ZynAddSubFxInstrument::instantiateView( QWidget * _parent )
{
	return new gui::ZynAddSubFxView( this, _parent );
}




namespace gui
{


ZynAddSubFxView::ZynAddSubFxView( Instrument * _instrument, QWidget * _parent ) :
        InstrumentViewFixedSize( _instrument, _parent )
{
	setAutoFillBackground( true );
	QPalette pal;
	pal.setBrush( backgroundRole(), PLUGIN_NAME::getIconPixmap(
								"artwork" ) );
	setPalette( pal );

	auto l = new QGridLayout(this);
	l->setContentsMargins( 20, 80, 10, 10 );
	l->setVerticalSpacing( 16 );
	l->setHorizontalSpacing( 10 );

	m_portamento = new Knob(KnobType::Bright26, tr("PORT"), SMALL_FONT_SIZE, this);
	m_portamento->setHintText( tr( "Portamento:" ), "" );

	m_filterFreq = new Knob(KnobType::Bright26, tr("FREQ"), SMALL_FONT_SIZE, this);
	m_filterFreq->setHintText( tr( "Filter frequency:" ), "" );

	m_filterQ = new Knob(KnobType::Bright26, tr("RES"), SMALL_FONT_SIZE, this);
	m_filterQ->setHintText( tr( "Filter resonance:" ), "" );

	m_bandwidth = new Knob(KnobType::Bright26, tr("BW"), SMALL_FONT_SIZE, this);
	m_bandwidth->setHintText( tr( "Bandwidth:" ), "" );

	m_fmGain = new Knob(KnobType::Bright26, tr("FM GAIN"), SMALL_FONT_SIZE, this);
	m_fmGain->setHintText( tr( "FM gain:" ), "" );

	m_resCenterFreq = new Knob(KnobType::Bright26, tr("RES CF"), SMALL_FONT_SIZE, this);
	m_resCenterFreq->setHintText( tr( "Resonance center frequency:" ), "" );

	m_resBandwidth = new Knob(KnobType::Bright26, tr("RES BW"), SMALL_FONT_SIZE, this);
	m_resBandwidth->setHintText( tr( "Resonance bandwidth:" ), "" );

	m_forwardMidiCC = new LedCheckBox( tr( "Forward MIDI control changes" ), this );

	m_separateProcess = new LedCheckBox( tr( "Run in a separate process" ), this );
	m_separateProcess->setToolTip( tr( "Host this instrument in its own process "
		"(RemoteZynAddSubFx) instead of inside the DAW, so a crash in it cannot take "
		"the project down. Saved with the project; switching it reloads the Zyn patch." ) );

	m_toggleUIButton = new QPushButton( tr( "Show GUI" ), this );
	m_toggleUIButton->setCheckable( true );
	m_toggleUIButton->setChecked( false );
	m_toggleUIButton->setIcon( embed::getIconPixmap( "zoom" ) );
	QFont f = m_toggleUIButton->font();
	m_toggleUIButton->setFont(adjustedToPixelSize(f, DEFAULT_FONT_SIZE));

	connect( m_toggleUIButton, SIGNAL( toggled( bool ) ), this,
							SLOT( toggleUI() ) );
	connect( m_separateProcess, SIGNAL( toggled( bool ) ), this,
							SLOT( separateProcessToggled() ) );

	l->addWidget( m_toggleUIButton, 0, 0, 1, 4 );
	l->setRowStretch( 1, 5 );
	l->addWidget( m_portamento, 2, 0 );
	l->addWidget( m_filterFreq, 2, 1 );
	l->addWidget( m_filterQ, 2, 2 );
	l->addWidget( m_bandwidth, 2, 3 );
	l->addWidget( m_fmGain, 3, 0 );
	l->addWidget( m_resCenterFreq, 3, 1 );
	l->addWidget( m_resBandwidth, 3, 2 );
	l->addWidget( m_forwardMidiCC, 4, 0, 1, 4 );
	l->addWidget( m_separateProcess, 5, 0, 1, 4 );

	l->setRowStretch( 6, 10 );
	l->setColumnStretch( 4, 10 );

	setAcceptDrops( true );
}




void ZynAddSubFxView::dragEnterEvent( QDragEnterEvent * _dee )
{
	// For mimeType() and MimeType enum class
	using namespace Clipboard;

	if( _dee->mimeData()->hasFormat( mimeType( MimeType::StringPair ) ) )
	{
		QString txt = _dee->mimeData()->data(
						mimeType( MimeType::StringPair ) );
		if( txt.section( ':', 0, 0 ) == "pluginpresetfile" )
		{
			_dee->acceptProposedAction();
		}
		else
		{
			_dee->ignore();
		}
	}
	else
	{
		_dee->ignore();
	}
}




void ZynAddSubFxView::dropEvent( QDropEvent * _de )
{
	const QString type = StringPairDrag::decodeKey( _de );
	const QString value = StringPairDrag::decodeValue( _de );
	if( type == "pluginpresetfile" )
	{
		castModel<ZynAddSubFxInstrument>()->loadFile( value );
		_de->accept();
		return;
	}
	_de->ignore();
}




void ZynAddSubFxView::modelChanged()
{
	auto m = castModel<ZynAddSubFxInstrument>();

	// set models for controller knobs
	m_portamento->setModel( &m->m_portamentoModel );
	m_filterFreq->setModel( &m->m_filterFreqModel );
	m_filterQ->setModel( &m->m_filterQModel );
	m_bandwidth->setModel( &m->m_bandwidthModel );
	m_fmGain->setModel( &m->m_fmGainModel );
	m_resCenterFreq->setModel( &m->m_resCenterFreqModel );
	m_resBandwidth->setModel( &m->m_resBandwidthModel );

	m_forwardMidiCC->setModel( &m->m_forwardMidiCcModel );

	m_toggleUIButton->setChecked( m->m_hasGUI );
	m_separateProcess->setChecked( m->m_separateProcessModel.value() );
}




void ZynAddSubFxView::toggleUI()
{
	auto model = castModel<ZynAddSubFxInstrument>();
	if( model->m_hasGUI != m_toggleUIButton->isChecked() )
	{
		model->m_hasGUI = m_toggleUIButton->isChecked();
		model->reloadPlugin();

		if( model->m_remotePlugin )
		{
			connect( model->m_remotePlugin, SIGNAL( clickedCloseButton() ),
						m_toggleUIButton, SLOT( toggle() ) );
		}
	}
}

void ZynAddSubFxView::separateProcessToggled()
{
	auto model = castModel<ZynAddSubFxInstrument>();
	// The button is an AutomatableButton, whose isChecked() is private: its
	// own small BoolModel is the state the user sees.
	const bool checked = m_separateProcess->model()->value();
	// The instrument's own settle point (feature row 80): it stores the choice
	// and re-instantiates when it changed, which is exactly what the control
	// surface's oop.set_mode reaches too - one place decides, so the two
	// cannot drift.
	model->setHostingMode( checked );
}




} // namespace gui



extern "C"
{

// necessary for getting instance out of shared lib
PLUGIN_EXPORT Plugin * lmms_plugin_main(Model * m, void *)
{
	return new ZynAddSubFxInstrument(static_cast<InstrumentTrack *>(m));
}


}


} // namespace lmms
