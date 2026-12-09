/* MidiExportTestSupport.h - the test's own Standard MIDI File reader for MidiExportTest
 *
 * Extracted from MidiExportTest.cpp unchanged (cluster new-p17-95) so that file stays
 * inside the 500-code-line cap; the exported file is parsed here, not by the product's
 * reader, and checked against what the test authored.
 * Copyright (c) 2026 Zene Studio contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <QByteArray>
#include <QtGlobal>

#include <vector>

namespace
{

struct SmfEvent
{
	quint32 tick = 0;
	int status = 0;      //!< 0xFF for meta, else the status byte with channel
	int type = 0;        //!< meta type, or the first data byte
	int data2 = 0;
	QByteArray payload;  //!< meta payload
};

struct SmfTrack { std::vector<SmfEvent> events; };

struct SmfFile
{
	int format = -1;
	int division = 0;
	std::vector<SmfTrack> tracks;
};

quint32 be32(const QByteArray& b, int o)
{
	return (quint32(uchar(b[o])) << 24) | (quint32(uchar(b[o + 1])) << 16)
		| (quint32(uchar(b[o + 2])) << 8) | quint32(uchar(b[o + 3]));
}
int be16(const QByteArray& b, int o) { return (uchar(b[o]) << 8) | uchar(b[o + 1]); }

quint32 readVlq(const QByteArray& b, int& o)
{
	quint32 v = 0;
	uchar c;
	do { c = uchar(b[o++]); v = (v << 7) | (c & 0x7F); } while (c & 0x80);
	return v;
}

//! Reads one event at o (after its delta time); running status is carried in `running`.
SmfEvent readEvent(const QByteArray& b, int& o, quint32 tick, int& running)
{
	SmfEvent e;
	e.tick = tick;
	int status = uchar(b[o]);
	if (status < 0x80) { status = running; } else { ++o; }
	e.status = status;
	if (status == 0xFF)
	{
		e.type = uchar(b[o++]);
		const quint32 len = readVlq(b, o);
		e.payload = b.mid(o, int(len));
		o += int(len);
		return e;
	}
	running = status;
	e.type = uchar(b[o++]);
	if ((status & 0xF0) != 0xC0 && (status & 0xF0) != 0xD0) { e.data2 = uchar(b[o++]); }
	return e;
}

bool parseSmf(const QByteArray& b, SmfFile* out)
{
	if (b.size() < 14 || b.left(4) != "MThd") { return false; }
	out->format = be16(b, 8);
	const int count = be16(b, 10);
	out->division = be16(b, 12);
	int o = 14;
	for (int t = 0; t < count; ++t)
	{
		if (b.mid(o, 4) != "MTrk") { return false; }
		const int end = o + 8 + int(be32(b, o + 4));
		o += 8;
		SmfTrack track;
		quint32 tick = 0;
		int running = 0;
		while (o < end)
		{
			tick += readVlq(b, o);
			track.events.push_back(readEvent(b, o, tick, running));
		}
		o = end;
		out->tracks.push_back(track);
	}
	return true;
}

int tempoMicros(const SmfEvent& e)
{
	return (uchar(e.payload[0]) << 16) | (uchar(e.payload[1]) << 8) | uchar(e.payload[2]);
}

} // namespace
