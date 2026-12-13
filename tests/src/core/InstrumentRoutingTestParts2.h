/*
 * InstrumentRoutingTestParts2.h - 0.5.0 MX-114: a project's <midiparts> is read
 *                                 into the parts' own zone list, so every part
 *                                 it stores must name a channel the engine can
 *                                 send on.
 *
 * A part's `chain` is a MIDI channel (0..15). The note path (InstrumentMidiParts
 * ::noteOnChannel) hands the stored chain straight to the note, and the
 * channel-mask path filters what it cannot address; the loader is therefore the
 * one place that decides what a project may store. InstrumentMidiParts::
 * loadSettings passes its own channel count, so a <zone chain="16"> (or a
 * negative one) is discarded while the parts load instead of routing a note
 * nowhere. The boundary matters both ways: channel 15 must still route, and a
 * key no part claims must keep the track's own channel.
 *
 * Deterministic: fixed project documents, direct reads of the part list and of
 * noteOnChannel - no timing, no thread, no file.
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

// Complete fixture method definitions; included once after the fixture declaration.

void InstrumentRoutingTest::midiPartsRefuseChannelsOutsideTheRange() {
	QDomDocument doc;
	QVERIFY(doc.setContent(QStringLiteral("<instrumenttrack><midiparts>"
		"<zone low_key=\"0\" high_key=\"127\" low_velocity=\"0\" high_velocity=\"200\" chain=\"16\"/>"
		"<zone low_key=\"0\" high_key=\"127\" low_velocity=\"0\" high_velocity=\"200\" chain=\"-1\"/>"
		"<zone low_key=\"30\" high_key=\"40\" low_velocity=\"0\" high_velocity=\"200\" chain=\"15\"/>"
		"<zone low_key=\"50\" high_key=\"60\" low_velocity=\"0\" high_velocity=\"200\" chain=\"0\"/>"
		"</midiparts></instrumenttrack>")));
	InstrumentMidiParts loaded;
	loaded.loadSettings(doc.documentElement());
	QCOMPARE(loaded.zones().zoneCount(), 2);
	QCOMPARE(loaded.zones().zone(0)->chain, 15);
	QCOMPARE(loaded.noteOnChannel(35, 100, 7), 15);  // 16 would be the unroutable first zone's channel
	QCOMPARE(loaded.noteOnChannel(55, 100, 7), 0);
	QCOMPARE(loaded.noteOnChannel(90, 100, 7), 7);   // no part claims it: the track's own channel

	QVERIFY(doc.setContent(QStringLiteral("<instrumenttrack><midiparts>"
		"<zone low_key=\"0\" high_key=\"127\" low_velocity=\"0\" high_velocity=\"200\" chain=\"3\"/>"
		"</midiparts></instrumenttrack>")));
	loaded.loadSettings(doc.documentElement());
	QCOMPARE(loaded.zones().zoneCount(), 1);
	QCOMPARE(loaded.noteOnChannel(35, 100, 7), 3);
}
