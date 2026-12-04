/*
 * InstrumentLoadRefusalTest.cpp - a refused instrument load keeps the track's instrument (Q050-359)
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
 */

/*! Q050-359 forward fix.
 *
 *  InstrumentTrack::loadInstrument() used to destroy the track's instrument before it knew whether the module it was
 *  asked for could be created, so a refusal (a module this build does not have, a Carla host with no runtime) cost the
 *  musician the device. The first fix built the candidate before the swap, but a hosted instrument registers its
 *  InstrumentPlayHandle in its constructor and sweeps ALL of its track's instrument handles in its destructor
 *  (CarlaInstrument, Vst3Instrument, ClapInstrument, ...), so the old instrument's teardown also removed the
 *  candidate's stream: a CLAP instrument then rendered silence (InstrumentLatencyPdcTest). The old instrument here is
 *  that hosted shape: it reports a latency, registers a stream and sweeps the track's streams when it goes. The
 *  candidates are the build's own "lb302" (registers a stream, does not sweep) and a module name nobody ships.
 *
 *  Pinned:
 *    - a refused load answers the track's unchanged instrument (never null: the file browser and the instrument
 *      window load a file into the answer) and leaves the instrument, the track's name, the live instrument's stream
 *      and its reported latency exactly as they were;
 *    - a refused load on a track with no instrument installs and answers the empty placeholder, as it always did;
 *    - an accepted replacement keeps ITS stream across the old instrument's sweeping teardown, and the old stream goes;
 *    - an empty request still clears the instrument to the placeholder (the pattern-store path relies on it). */

#include <QtTest>

#include "AudioBusHandle.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentPlayHandle.h"
#include "InstrumentTrack.h"
#include "PlayHandle.h"
#include "Plugin.h"
#include "Song.h"

using namespace lmms;

namespace
{

constexpr int kHostedLatencyFrames = 128;
const QString kRefused = QStringLiteral("q050359-module-nobody-ships");
const QString kCandidate = QStringLiteral("lb302");

Plugin::Descriptor g_hostedDescriptor =
{
	"q050359hosted",
	"Q050-359 hosted-shaped instrument",
	"test subject: registers a stream and a latency, sweeps the track's streams when it goes",
	"Zene Studio test suite",
	0x0100,
	Plugin::Type::Instrument,
	nullptr,
	nullptr,
	nullptr,
};

//! The hosted shape: stream and latency at construction, a sweep of the track's note and instrument handles at teardown.
class HostedShapedInstrument final : public Instrument
{
public:
	explicit HostedShapedInstrument(InstrumentTrack* track) :
		Instrument(track, &g_hostedDescriptor, nullptr, Flag::IsSingleStreamed)
	{
		reportLatency(kHostedLatencyFrames);
	}

	//! Registers the stream. A hosted instrument does it in its constructor; the fixture is installed with
	//! setInstrumentForTest(), which sweeps the track's handles, so it registers once it is in place.
	void startStream() { Engine::audioEngine()->addPlayHandle(new InstrumentPlayHandle(this, instrumentTrack())); }

	~HostedShapedInstrument() override
	{
		Engine::audioEngine()->removePlayHandlesOfTypes(instrumentTrack(),
			PlayHandle::Type::NotePlayHandle | PlayHandle::Type::InstrumentPlayHandle);
	}

	QString nodeName() const override { return QStringLiteral("q050359hosted"); }
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
	gui::PluginView* instantiateView(QWidget*) override { return nullptr; }

protected:
	void playNoteImpl(NotePlayHandle*, std::span<SampleFrame>) override {}
};

//! Whether @a instrument is the hosted-shaped fixture (by name, so a stand-in answered in its place is told apart).
bool isHosted(const Instrument* instrument)
{
	return instrument != nullptr && QString::fromUtf8(instrument->descriptor()->name) == QStringLiteral("q050359hosted");
}

//! The empty stand-in every reader can dereference (DummyInstrument; Plugin gives it the descriptor named "dummy").
bool isPlaceholder(const Instrument* instrument)
{
	return instrument != nullptr && QString::fromUtf8(instrument->descriptor()->name) == QStringLiteral("dummy");
}

//! The instrument play handles the engine renders for @a track (a render period first merges the staged ones in).
int streamsOf(InstrumentTrack& track)
{
	(void) Engine::audioEngine()->renderNextPeriod();
	int streams = 0;
	for (PlayHandle* handle : Engine::audioEngine()->playHandles())
	{
		if (handle->type() == PlayHandle::Type::InstrumentPlayHandle && handle->isFromTrack(&track)) { ++streams; }
	}
	return streams;
}

//! Installs the hosted-shaped instrument and checks the fixture is in the state the cases start from.
HostedShapedInstrument* installHosted(InstrumentTrack& track)
{
	auto* hosted = new HostedShapedInstrument(&track);
	track.setInstrumentForTest(hosted);
	hosted->startStream();
	const bool ready = track.instrument() == hosted && streamsOf(track) == 1
		&& track.audioBusHandle()->sourceLatencyFrames() == kHostedLatencyFrames;
	return ready ? hosted : nullptr;
}

} // namespace

class InstrumentLoadRefusalTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
	}

	void cleanupTestCase() { Engine::destroy(); }

	void aRefusedLoadKeepsTheInstrumentAndItsName()
	{
		InstrumentTrack track{Engine::getSong()};
		Instrument* const hosted = installHosted(track);
		QVERIFY(hosted != nullptr);
		track.setName(QStringLiteral("Lead"));

		Instrument* const answered = track.loadInstrument(kRefused);

		QVERIFY(isHosted(answered));
		QVERIFY(answered == hosted);
		QVERIFY(track.instrument() == hosted);
		QCOMPARE(track.name(), QStringLiteral("Lead"));
	}

	void aRefusedLoadLeavesTheLiveStreamAndLatency()
	{
		InstrumentTrack track{Engine::getSong()};
		QVERIFY(installHosted(track) != nullptr);

		QVERIFY(isHosted(track.loadInstrument(kRefused)));

		QCOMPARE(streamsOf(track), 1);
		QCOMPARE(track.audioBusHandle()->sourceLatencyFrames(), kHostedLatencyFrames);
	}

	void aRefusedFirstLoadStillAnswersAPlaceholder()
	{
		InstrumentTrack track{Engine::getSong()};

		Instrument* const placeholder = track.loadInstrument(kRefused);

		QVERIFY(placeholder != nullptr);  // nothing to keep: the empty stand-in, as a refused first load always answered
		QVERIFY(track.instrument() == placeholder);
		QVERIFY(isPlaceholder(placeholder));
	}

	void anAcceptedLoadKeepsItsOwnStreamAcrossTheOldTeardown()
	{
		InstrumentTrack track{Engine::getSong()};
		QVERIFY(installHosted(track) != nullptr);

		Instrument* const loaded = track.loadInstrument(kCandidate);

		QVERIFY2(loaded != nullptr, "this build has no lb302 module");
		QVERIFY(track.instrument() == loaded);
		QCOMPARE(QString::fromUtf8(loaded->descriptor()->name), kCandidate);
		QCOMPARE(streamsOf(track), 1);  // the candidate's own: the old one's went with the old instrument
		QCOMPARE(track.audioBusHandle()->sourceLatencyFrames(), 0);  // the old latency went with the old instrument
	}

	void anEmptyRequestStillClearsTheInstrument()
	{
		InstrumentTrack track{Engine::getSong()};
		Instrument* const hosted = installHosted(track);
		QVERIFY(hosted != nullptr);

		Instrument* const placeholder = track.loadInstrument(QString());

		QVERIFY(placeholder != nullptr);
		QVERIFY(track.instrument() == placeholder);
		QVERIFY(isPlaceholder(placeholder));
		QCOMPARE(streamsOf(track), 0);
	}
};

QTEST_GUILESS_MAIN(InstrumentLoadRefusalTest)
#include "InstrumentLoadRefusalTest.moc"
