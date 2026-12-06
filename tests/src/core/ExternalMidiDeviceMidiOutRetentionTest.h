/*
 * ExternalMidiDeviceMidiOutRetentionTest.h - cluster 1213: the destinations a switched-off MIDI
 *                                            output keeps, through save/open and the undo journal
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

/*! Definitions split from ExternalMidiDeviceTest.cpp to keep that file inside the 500-code-line
 *  ratchet (tests/src/core/ExportWavDitherInterleavedTest.h is the same shape). Same slots, same
 *  assertions, same fixtures; the class declares them and includes this file before QTEST_MAIN.
 *
 *  What they hold: a MIDI output switched off keeps the destinations it was set to, so the choice
 *  must survive a project save/open and a track-journal undo step - and a project that never had
 *  one must not gain one. */

void ExternalMidiDeviceTest::aDisabledOutputKeepsItsDestinationThroughSaveAndOpen()
{
	InstrumentTrack* track = newTrack();
	QVERIFY(set(track, {{QStringLiteral("port"), QStringLiteral("Synth:out")}, {QStringLiteral("channel"), 11}}).ok);
	QVERIFY(set(track, {{QStringLiteral("enabled"), false}}).ok);
	QVERIFY(!track->midiPort()->isWritable());

	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString project = dir.filePath(QStringLiteral("disabled-midi-out.mmp"));
	const ControlResult wrote = run(QStringLiteral("project.save"), {{QStringLiteral("path"), project}});
	QVERIFY2(wrote.ok, qPrintable(wrote.errorMessage));
	Engine::getSong()->clearProject();
	Engine::getSong()->setLoadOnLaunch(false);
	const ControlResult opened = run(QStringLiteral("project.open"), {{QStringLiteral("path"), project}});
	QVERIFY2(opened.ok, qPrintable(opened.errorMessage));

	InstrumentTrack* reloaded = nullptr;
	for (Track* candidate : Engine::getSong()->tracks())
	{
		auto* instrument = dynamic_cast<InstrumentTrack*>(candidate);
		if (instrument != nullptr && instrument->midiPort()->outputChannel() == 11) { reloaded = instrument; }
	}
	QVERIFY2(reloaded != nullptr, "the reopened project has no track with the saved MIDI output channel");
	QVERIFY(!reloaded->midiPort()->isWritable());  // still off, as it was saved
	reloaded->midiPort()->rebindClientForTest(&m_client);  // a reopened port uses the engine's client
	const ControlResult on = run(QStringLiteral("track.midi_out"),
		{{QStringLiteral("track"), control::trackIdOf(reloaded)}, {QStringLiteral("enabled"), true}});
	QVERIFY2(on.ok, qPrintable(on.errorMessage));
	const QJsonArray ports = on.result.value(QStringLiteral("ports")).toArray();
	QCOMPARE(ports.size(), 1);
	QCOMPARE(ports[0].toString(), QStringLiteral("Synth:out"));
}

void ExternalMidiDeviceTest::undoingADestinationChangeRestoresTheRetainedOne()
{
	InstrumentTrack* track = newTrack();
	QVERIFY(set(track, {{QStringLiteral("port"), QStringLiteral("Synth:out")}}).ok);
	QVERIFY(set(track, {{QStringLiteral("enabled"), false}}).ok);
	QVERIFY(set(track, {{QStringLiteral("port"), QStringLiteral("Other:out")}}).ok);  // named while off: replaces A, switches on
	QCOMPARE(stateOf(track).value(QStringLiteral("port")).toString(), QStringLiteral("Other:out"));
	const int depth = undoDepth();
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(undoDepth(), depth - 1);
	QVERIFY(!track->midiPort()->isWritable());  // the snapshot was the disabled state
	const ControlResult on = set(track, {{QStringLiteral("enabled"), true}});
	QVERIFY2(on.ok, qPrintable(on.errorMessage));
	const QJsonArray ports = on.result.value(QStringLiteral("ports")).toArray();
	QCOMPARE(ports.size(), 1);
	QCOMPARE(ports[0].toString(), QStringLiteral("Synth:out"));
}

void ExternalMidiDeviceTest::aDisabledPortWithoutDestinationsLoadsWithNothingKept()
{
	InstrumentTrack* track = newTrack();
	QVERIFY(set(track, {{QStringLiteral("port"), QStringLiteral("Synth:out")}}).ok);
	QDomDocument doc;
	QVERIFY(doc.setContent(QStringLiteral("<midiport inputchannel=\"0\" outputchannel=\"2\" outputprogram=\"4\" writable=\"0\" readable=\"0\"/>")));
	track->midiPort()->restoreState(doc.documentElement());
	QVERIFY(!track->midiPort()->isWritable());
	const ControlResult on = set(track, {{QStringLiteral("enabled"), true}});
	QVERIFY2(on.ok, qPrintable(on.errorMessage));
	QCOMPARE(on.result.value(QStringLiteral("ports")).toArray().size(), 0);
}
