/*
 * SessionTuningTest.cpp - the registered proof for board card #712 (lane 3):
 *                         the session-wide dynamic-tuning table and mts.*
 *
 * Slots: (1) INACTIVE table == the pre-#712 branch; (2) THE PROOF - transport
 * PLAYING, two sounding notes, one .scl, BOTH handles on the ONE table,
 * control.undo brings the old sound back, transport never stopping; (3) junk
 * paths are typed errors with no table write and no undo step; (4) table ==
 * Microtuner over 128 keys from the SAME Scale/Keymap; (5) mts.master_set.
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
 * License along with this program (see COPYING); if not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301 USA.
 *
 */

#include <QtTest>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#include <memory>
#include <vector>
#include <utility>
#include <vector>
#include <limits>

#include <QDir>
#include <QDomDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Keymap.h"
#include "Microtuner.h"
#include "MidiEvent.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "ProjectJournal.h"
#include "Scale.h"
#include "SessionTuning.h"
#include "Song.h"
#include "Track.h"

#include "ReversibilityTestSupport.h"
#include "../../../thirdparty/mts-esp/libMTSClient.h"

// cluster new-p14-143: the client's master table (`global`) is internal to
// libMTSClient.cpp, and the installed IPC library (libMTS.so) may be absent -
// in which case every online query is inert - so the note-filter regression
// below drives the client through a fake master. This file therefore compiles
// that source itself, the same idiom and for the same duplicate-symbol reason
// as AafImportTest.cpp, with the exported MTS_* names renamed so this copy
// cannot collide with the one lmmsobjs already links.
#define MTS_RegisterClient             localMtsRegisterClient
#define MTS_DeregisterClient           localMtsDeregisterClient
#define MTS_HasMaster                  localMtsHasMaster
#define MTS_Client_ShouldUpdateLibrary localMtsClientShouldUpdateLibrary
#define MTS_ShouldFilterNote           localMtsShouldFilterNote
#define MTS_NoteToFrequency            localMtsNoteToFrequency
#define MTS_RetuningAsRatio            localMtsRetuningAsRatio
#define MTS_RetuningInSemitones        localMtsRetuningInSemitones
#define MTS_FrequencyToNote            localMtsFrequencyToNote
#define MTS_FrequencyToNoteAndChannel  localMtsFrequencyToNoteAndChannel
#define MTS_GetScaleName               localMtsGetScaleName
#define MTS_GetPeriodRatio             localMtsGetPeriodRatio
#define MTS_GetPeriodSemitones         localMtsGetPeriodSemitones
#define MTS_GetMapSize                 localMtsGetMapSize
#define MTS_GetMapStartKey             localMtsGetMapStartKey
#define MTS_GetRefKey                  localMtsGetRefKey
#define MTS_ParseMIDIDataU             localMtsParseMidiDataU
#define MTS_ParseMIDIData              localMtsParseMidiData
#define MTS_HasReceivedMTSSysEx        localMtsHasReceivedMtsSysEx
#include "../../../thirdparty/mts-esp/libMTSClient.cpp"
#undef MTS_RegisterClient
#undef MTS_DeregisterClient
#undef MTS_HasMaster
#undef MTS_Client_ShouldUpdateLibrary
#undef MTS_ShouldFilterNote
#undef MTS_NoteToFrequency
#undef MTS_RetuningAsRatio
#undef MTS_RetuningInSemitones
#undef MTS_FrequencyToNote
#undef MTS_FrequencyToNoteAndChannel
#undef MTS_GetScaleName
#undef MTS_GetPeriodRatio
#undef MTS_GetPeriodSemitones
#undef MTS_GetMapSize
#undef MTS_GetMapStartKey
#undef MTS_GetRefKey
#undef MTS_ParseMIDIDataU
#undef MTS_ParseMIDIData
#undef MTS_HasReceivedMTSSysEx

using namespace lmms;
using namespace revtest;

namespace
{

//! The fixture .scl (module DATA): a 3-degree JI scale whose keyboard
//! mapping is nothing like 12-TET, so "the frequency moved" cannot be luck.
const QStringList& jiSclLines()
{
	static const QStringList lines{
		QStringLiteral("! lane712-parity.scl"),
		QStringLiteral("3-note just scale for board card #712"),
		QStringLiteral("3"),
		QStringLiteral("1/1"),
		QStringLiteral("5/4"),
		QStringLiteral("3/2")};
	return lines;
}

QString writeJiScl(QTemporaryDir& dir)
{
	const QString path = dir.filePath(QStringLiteral("ji3.scl"));
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) { return QString(); }
	file.write(jiSclLines().join(QLatin1Char('\n')).toUtf8());
	file.write("\n");
	file.close();
	return path;
}

//! A one-off .scl holding exactly \a body lines, for the scales this test
//! writes itself rather than shares.
QString writeScl(QTemporaryDir& dir, const QString& name, const QStringList& body)
{
	const QString path = dir.filePath(name);
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) { return QString(); }
	file.write(body.join(QLatin1Char('\n')).toUtf8());
	file.write("\n");
	file.close();
	return path;
}

bool closeTo(double actual, double expected)
{
	return std::fabs(actual - expected) <= 1e-4 * std::fmax(1.0, std::fabs(expected));
}

//! Exactly the three keys mts.set_tuning's schema carries - the stated cap,
//! and what the undo assertions compare.
QJsonObject snapshotState(const QJsonObject& fullState)
{
	QJsonObject state;
	state.insert(QStringLiteral("active"), fullState.value(QStringLiteral("active")));
	state.insert(QStringLiteral("source"), fullState.value(QStringLiteral("source")));
	state.insert(QStringLiteral("frequencies"), fullState.value(QStringLiteral("frequencies")));
	return state;
}

//! \a mismatchKey names the first difference (-1 = flag/source, -2 = length).
bool sameTable(const QJsonObject& a, const QJsonObject& b, int* mismatchKey)
{
	if (a.value(QStringLiteral("active")) != b.value(QStringLiteral("active"))
		|| a.value(QStringLiteral("source")) != b.value(QStringLiteral("source")))
	{
		*mismatchKey = -1;
		return false;
	}
	const QJsonArray left = a.value(QStringLiteral("frequencies")).toArray();
	const QJsonArray right = b.value(QStringLiteral("frequencies")).toArray();
	if (left.size() != right.size()) { *mismatchKey = -2; return false; }
	for (int key = 0; key < left.size(); ++key)
	{
		if (!closeTo(left.at(key).toDouble(), right.at(key).toDouble()))
		{
			*mismatchKey = key;
			return false;
		}
	}
	return true;
}

QJsonArray frequenciesOf(int size, double value)
{
	QJsonArray frequencies;
	for (int key = 0; key < size; ++key) { frequencies.append(value); }
	return frequencies;
}

//! 440 Hz everywhere except key 60 (0 = unmapped): a table MTS-ESP cannot
//! publish whole, because its master table wants 128 live frequencies.
QJsonArray holedFrequencies()
{
	QJsonArray frequencies;
	for (int key = 0; key < SessionTuning::TableSize; ++key)
	{
		frequencies.append(key == 60 ? 0.0 : 440.0);
	}
	return frequencies;
}

//! Controllable-backend seam guard (new-p17-169 r2): forces the test build's
//! MTS-ESP presence probe to answer "present" (the LMMS_TESTING env override
//! in SessionTuning::mtsEspLibraryPresent) for its scope, restoring the prior
//! environment on destruction - including the early return a failed QVERIFY
//! takes. With presence forced, the vendored wrapper's MTS_* calls stay inert
//! no-ops on a box without libMTS.so, which is exactly what the armed-master
//! state machine under test needs (flags + publish gating, not IPC transport).
struct ForcedMtsEspPresence
{
	ForcedMtsEspPresence()
		: m_hadValue(qEnvironmentVariableIsSet("ZENE_TEST_MTS_ESP_PRESENT"))
		, m_value(qgetenv("ZENE_TEST_MTS_ESP_PRESENT"))
	{
		qputenv("ZENE_TEST_MTS_ESP_PRESENT", "1");
	}
	~ForcedMtsEspPresence()
	{
		if (m_hadValue) { qputenv("ZENE_TEST_MTS_ESP_PRESENT", m_value); }
		else { qunsetenv("ZENE_TEST_MTS_ESP_PRESENT"); }
	}
	ForcedMtsEspPresence(const ForcedMtsEspPresence&) = delete;
	ForcedMtsEspPresence& operator=(const ForcedMtsEspPresence&) = delete;
	bool m_hadValue;
	QByteArray m_value;
};

//! mts.get_state's master flag as clients/state report it.
bool masterArmed()
{
	return run(QStringLiteral("mts.get_state")).result
		.value(QStringLiteral("mts_master")).toBool();
}

//! mts.get_state's unmapped-key count for the current table.
int unmappedKeyCount()
{
	return run(QStringLiteral("mts.get_state")).result
		.value(QStringLiteral("mts_unmapped_keys")).toInt();
}

//! The 12-TET value the pre-#712 branch computes - from the MODELS: base
//! note, master pitch, pitch knob (no detune automation, no slide).
double baseline12Tet(int key, int baseNote, int masterPitch, double pitchCents)
{
	const double semitones = (key - baseNote + masterPitch) / 12.0 + pitchCents / 1200.0;
	return DefaultBaseFreq * std::exp2(semitones);
}

//! Render until the pending retune mark is consumed (bounded periods). The
//! dummy device is stopped (AutomationModesTest pattern): the test drives
//! AudioEngine::renderNextPeriod() itself - the REAL period pipeline
//! (Song::processNextBuffer inside stage 0, the play-handle render in stage
//! 1 - that is where NotePlayHandle::play() consumes the retune mark) - and
//! the transport stays PLAYING through every one of them.
float renderedFrequency(NotePlayHandle* note, double expected, int periods = 64)
{
	float seen = note->frequency();
	for (int period = 0; period < periods && !closeTo(seen, expected); ++period)
	{
		Engine::audioEngine()->renderNextPeriod();
		seen = note->frequency();
	}
	return seen;
}

QVector<InstrumentTrack*> instrumentTracks()
{
	QVector<InstrumentTrack*> tracks;
	for (Track* track : Engine::getSong()->tracks())
	{
		if (auto* instrumentTrack = dynamic_cast<InstrumentTrack*>(track))
		{
			tracks.append(instrumentTrack);
		}
	}
	return tracks;
}

//! The SAME mapping as \a source (getters -> the value constructor): the Song
//! takes a non-const shared_ptr, the session's is shared as const.
std::shared_ptr<Keymap> copyOfKeymap(const std::shared_ptr<const Keymap>& source)
{
	return std::make_shared<Keymap>(source->getDescription(), source->getMap(),
		source->getFirstKey(), source->getLastKey(), source->getMiddleKey(),
		source->getBaseKey(), source->getBaseFreq());
}

void installNegativeDegreeFixture(Song* song, const std::vector<int>& degrees)
{
	std::vector<Interval> intervals;
	intervals.reserve(13);
	for (int degree = 0; degree <= 12; ++degree)
	{
		intervals.emplace_back(degree * 100.0f);
	}
	song->setScale(0, std::make_shared<Scale>(QStringLiteral("12-tone equal temperament"),
		std::move(intervals)));
	song->setKeymap(0, std::make_shared<Keymap>(QStringLiteral("negative degree fixture"), degrees,
		0, 127, 69, 69, 440.0f));
}

//! A keymap element in the shape Song::saveKeymapStates() writes: a 12-entry
//! 1:1 map whose middle and base key are both 69, so its base key's own pitch
//! is the reference frequency itself and no interval ratio can hide a zero one.
QDomElement twelveDegreeKeymapElement(QDomDocument& document)
{
	QDomElement element = document.createElement(QStringLiteral("keymap"));
	document.appendChild(element);
	element.setAttribute(QStringLiteral("description"), QStringLiteral("unusable base"));
	element.setAttribute(QStringLiteral("first_key"), 0);
	element.setAttribute(QStringLiteral("last_key"), 127);
	element.setAttribute(QStringLiteral("middle_key"), 69);
	element.setAttribute(QStringLiteral("base_key"), 69);
	for (int degree = 0; degree < 12; ++degree)
	{
		QDomElement degreeElement = document.createElement(QStringLiteral("degree"));
		degreeElement.setAttribute(QStringLiteral("value"), degree);
		element.appendChild(degreeElement);
	}
	return element;
}

struct RefusalCase
{
	QString id;
	QJsonObject args;
	ControlErrorKind kind;
};

const QVector<RefusalCase>& refusalCases(const QString& missingPath)
{
	static const QVector<RefusalCase> cases{
		{QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), QString()}},
			ControlErrorKind::InvalidArgs},
		{QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), missingPath}},
			ControlErrorKind::NotFound},
		{QStringLiteral("mts.load_keymap"),
			QJsonObject{{QStringLiteral("path"), QString()}},
			ControlErrorKind::InvalidArgs},
		{QStringLiteral("mts.load_keymap"),
			QJsonObject{{QStringLiteral("path"), missingPath}},
			ControlErrorKind::NotFound},
		// Relative paths: both error strings promise "must be absolute", so a
		// RELATIVE name is an argument error, not a missing-file one - even when
		// it happens to exist in the process's working directory.
		{QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), QStringLiteral("ji3.scl")}},
			ControlErrorKind::InvalidArgs},
		{QStringLiteral("mts.load_keymap"),
			QJsonObject{{QStringLiteral("path"), QStringLiteral("ji3.kbm")}},
			ControlErrorKind::InvalidArgs},
		// Mixed shapes: a whole-table write never carries a note-shaped field, and
		// a half pair is not a pair.
		{QStringLiteral("mts.set_tuning"),
			QJsonObject{{QStringLiteral("frequencies"), frequenciesOf(128, 440.0)},
				{QStringLiteral("note"), 5}},
			ControlErrorKind::InvalidArgs},
		{QStringLiteral("mts.set_tuning"),
			QJsonObject{{QStringLiteral("frequencies"), frequenciesOf(128, 440.0)},
				{QStringLiteral("frequency"), 440.0}},
			ControlErrorKind::InvalidArgs},
		{QStringLiteral("mts.set_tuning"),
			QJsonObject{{QStringLiteral("frequency"), 440.0}},
			ControlErrorKind::InvalidArgs},
		{QStringLiteral("mts.set_tuning"), QJsonObject{}, ControlErrorKind::InvalidArgs},
		{QStringLiteral("mts.set_tuning"),
			QJsonObject{{QStringLiteral("note"), 5}},
			ControlErrorKind::InvalidArgs},
		// Wrong length: the cap is 128 exactly, refused whole-cloth.
		{QStringLiteral("mts.set_tuning"),
			QJsonObject{{QStringLiteral("frequencies"), frequenciesOf(127, 440.0)}},
			ControlErrorKind::Refused},
		// Right length, illegal content: a snapshot replays exactly or not at all
		// (0 is the unmapped marker, negatives are not frequencies).
		{QStringLiteral("mts.set_tuning"),
			QJsonObject{{QStringLiteral("frequencies"), frequenciesOf(128, -5.0)}},
			ControlErrorKind::Refused},
		{QStringLiteral("mts.set_tuning"),
			QJsonObject{{QStringLiteral("note"), 0}, {QStringLiteral("frequency"), 0.0}},
			ControlErrorKind::InvalidArgs},
		{QStringLiteral("mts.set_note"),
			QJsonObject{{QStringLiteral("note"), 5}, {QStringLiteral("frequency"), -3.0}},
			ControlErrorKind::InvalidArgs},
		{QStringLiteral("mts.master_set"), QJsonObject{}, ControlErrorKind::InvalidArgs}};
	return cases;
}

using MtsClientPtr = std::unique_ptr<MTSClient, decltype(&MTS_DeregisterClient)>;

// cluster new-p14-143: a fake MTS-ESP master for the note-filter regression.
// libMTS is what normally answers these four callbacks, and it is not
// installed on this box, so the queries would never reach the online paths.
constexpr int MtsChannelCount = 16;
constexpr int MtsNoteCount = 128;

bool s_mtsAllChannels[MtsNoteCount] = {};
bool s_mtsChannelFiltered[MtsChannelCount][MtsNoteCount] = {};
bool s_mtsMultiChannelFiltered[MtsChannelCount][MtsNoteCount] = {};
bool s_mtsMultiChannelTuning[MtsChannelCount] = {};
double s_mtsFrequencies[MtsNoteCount] = {};
double s_mtsMultiChannelFrequencies[MtsChannelCount][MtsNoteCount] = {};

bool fakeMtsHasMaster() { return true; }

//! MTS_ShouldFilterNote as libMTS answers it: the -1 "all channels" entry and
//! the queried channel's own entry are both consulted.
bool fakeMtsShouldFilterNote(char note, signed char channel)
{
	const int index = note & 127;
	if (s_mtsAllChannels[index]) { return true; }
	if (channel < 0 || channel >= MtsChannelCount) { return false; }
	return s_mtsChannelFiltered[channel][index];
}

bool fakeMtsShouldFilterNoteMultiChannel(char note, signed char channel)
{
	if (channel < 0 || channel >= MtsChannelCount) { return false; }
	return s_mtsMultiChannelFiltered[channel][note & 127];
}

bool fakeMtsUseMultiChannelTuning(signed char channel)
{
	return channel >= 0 && channel < MtsChannelCount && s_mtsMultiChannelTuning[channel];
}

//! Installs that master for one slot and puts the real callbacks back on the
//! way out, so a host that does ship libMTS.so sees no change afterwards.
class FakeMtsMaster
{
public:
	FakeMtsMaster()
	{
		for (int note = 0; note < MtsNoteCount; ++note)
		{
			s_mtsFrequencies[note] = 440.0 * std::pow(2.0, (note - 69) / 12.0);
			s_mtsAllChannels[note] = false;
			for (int channel = 0; channel < MtsChannelCount; ++channel)
			{
				s_mtsChannelFiltered[channel][note] = false;
				s_mtsMultiChannelFiltered[channel][note] = false;
				s_mtsMultiChannelFrequencies[channel][note] = s_mtsFrequencies[note];
			}
		}
		for (int channel = 0; channel < MtsChannelCount; ++channel)
		{
			s_mtsMultiChannelTuning[channel] = false;
			m_savedMultiChannelEspRetuning[channel] = global.multi_channel_esp_retuning[channel];
		}

		m_savedHasMaster = global.HasMaster;
		m_savedShouldFilterNote = global.ShouldFilterNote;
		m_savedShouldFilterNoteMultiChannel = global.ShouldFilterNoteMultiChannel;
		m_savedUseMultiChannelTuning = global.UseMultiChannelTuning;
		m_savedEspRetuning = global.esp_retuning;

		global.HasMaster = &fakeMtsHasMaster;
		global.ShouldFilterNote = &fakeMtsShouldFilterNote;
		global.ShouldFilterNoteMultiChannel = &fakeMtsShouldFilterNoteMultiChannel;
		global.UseMultiChannelTuning = &fakeMtsUseMultiChannelTuning;
		global.esp_retuning = s_mtsFrequencies;
		for (int channel = 0; channel < MtsChannelCount; ++channel)
		{
			global.multi_channel_esp_retuning[channel] = s_mtsMultiChannelFrequencies[channel];
		}
	}

	~FakeMtsMaster()
	{
		global.HasMaster = m_savedHasMaster;
		global.ShouldFilterNote = m_savedShouldFilterNote;
		global.ShouldFilterNoteMultiChannel = m_savedShouldFilterNoteMultiChannel;
		global.UseMultiChannelTuning = m_savedUseMultiChannelTuning;
		global.esp_retuning = m_savedEspRetuning;
		for (int channel = 0; channel < MtsChannelCount; ++channel)
		{
			global.multi_channel_esp_retuning[channel] = m_savedMultiChannelEspRetuning[channel];
		}
	}

	FakeMtsMaster(const FakeMtsMaster&) = delete;
	FakeMtsMaster& operator=(const FakeMtsMaster&) = delete;

	//! MTS_FilterNote(true, note, -1): filtered on every MIDI channel.
	void filterEveryChannel(int note) { s_mtsAllChannels[note] = true; }
	void filterChannel(int note, int channel) { s_mtsChannelFiltered[channel][note] = true; }
	void filterMultiChannel(int note, int channel) { s_mtsMultiChannelFiltered[channel][note] = true; }
	void enableMultiChannelTuning(int channel) { s_mtsMultiChannelTuning[channel] = true; }
	double frequency(int note) const { return s_mtsFrequencies[note]; }
	double multiChannelFrequency(int note, int channel) const
	{
		return s_mtsMultiChannelFrequencies[channel][note];
	}

private:
	mts_bool__void m_savedHasMaster = nullptr;
	mts_bool__char_schar m_savedShouldFilterNote = nullptr;
	mts_bool__char_schar m_savedShouldFilterNoteMultiChannel = nullptr;
	mts_bool__schar m_savedUseMultiChannelTuning = nullptr;
	const double* m_savedEspRetuning = nullptr;
	const double* m_savedMultiChannelEspRetuning[MtsChannelCount] = {};
};

std::vector<unsigned char> localMtsScaleOctaveDump()
{
	std::vector<unsigned char> message{0xF0, 0x7E, 0x7F, 0x08, 0x05, 0x00, 0x00};
	for (const char character : QByteArrayLiteral("Test scale"))
	{
		message.push_back(static_cast<unsigned char>(character));
	}
	message.insert(message.end(), 6, 0);
	for (int degree = 0; degree < 12; ++degree)
	{
		message.push_back(static_cast<unsigned char>(degree == 0 ? 65 : 64));
	}
	message.push_back(0);
	message.push_back(0xF7);
	return message;
}

void seedLocalMtsScale(MTSClient* client)
{
	const auto message = localMtsScaleOctaveDump();
	MTS_ParseMIDIDataU(client, message.data(), static_cast<int>(message.size()));
}

void sendLocalMtsTuningDumpRequest(MTSClient* client)
{
	constexpr unsigned char request[]{0xF0, 0x7E, 0x7F, 0x08, 0x00, 0x00, 0xF7};
	MTS_ParseMIDIDataU(client, request, static_cast<int>(sizeof(request)));
}

//! An MTS tuning entry: a 7-bit semitone over a 14-bit fraction, so the packed
//! value is 21 bits. 7F 7F 7F ("no change") packs to 0x1FFFFF; its neighbour
//! 7F 7F 7E is the highest pitch the format can name, and must still be applied.
constexpr int mtsNoChangeEntry = 0x1FFFFF;
constexpr int mtsHighestEntry = 0x1FFFFE;

//! A format 1 (bulk) tuning dump: 128 entries, every one the 21-bit \a packed
//! value except the notes \a overrides names.
std::vector<unsigned char> localMtsBulkTuningDump(int packed,
	const std::vector<std::pair<int, int>>& overrides = {})
{
	std::vector<unsigned char> message{0xF0, 0x7E, 0x7F, 0x08, 0x01, 0x00};
	const QByteArray name = QByteArrayLiteral("Cluster 5090");
	for (int character = 0; character < 16; ++character)
	{
		message.push_back(static_cast<unsigned char>(character < name.size()
			? name.at(character) : 0));
	}
	for (int note = 0; note < 128; ++note)
	{
		int entry = packed;
		for (const std::pair<int, int>& override : overrides)
		{
			if (override.first == note) { entry = override.second; }
		}
		message.push_back(static_cast<unsigned char>((entry >> 14) & 0x7F));
		message.push_back(static_cast<unsigned char>((entry >> 7) & 0x7F));
		message.push_back(static_cast<unsigned char>(entry & 0x7F));
	}
	message.push_back(0x00); // checksum
	message.push_back(0xF7);
	return message;
}

//! A format 2 (single-note) tuning dump for \a note carrying the 21-bit \a packed.
std::vector<unsigned char> localMtsSingleTuningDump(int note, int packed)
{
	std::vector<unsigned char> message{0xF0, 0x7E, 0x7F, 0x08, 0x02, 0x00, 0x01};
	message.push_back(static_cast<unsigned char>(note & 0x7F));
	message.push_back(static_cast<unsigned char>((packed >> 14) & 0x7F));
	message.push_back(static_cast<unsigned char>((packed >> 7) & 0x7F));
	message.push_back(static_cast<unsigned char>(packed & 0x7F));
	message.push_back(0x00); // checksum
	message.push_back(0xF7);
	return message;
}

void sendLocalMts(MTSClient* client, const std::vector<unsigned char>& message)
{
	MTS_ParseMIDIDataU(client, message.data(), static_cast<int>(message.size()));
}

//! Encode one two-byte scale-octave detune (14-bit value 0..16383, centred at 8192).
int twoByteDetuneValue(double detuneSemitones)
{
	int value = 8192;
	if (detuneSemitones >= 0.0)
	{
		value = 8192 + static_cast<int>(detuneSemitones * 8191.0 + 0.5);
	}
	else
	{
		value = 8192 + static_cast<int>(detuneSemitones * 8192.0 - 0.5);
	}
	return std::clamp(value, 0, 16383);
}

std::pair<unsigned char, unsigned char> twoByteDetuneBytes(double detuneSemitones)
{
	const int value = twoByteDetuneValue(detuneSemitones);
	return {static_cast<unsigned char>((value >> 7) & 0x7F),
		static_cast<unsigned char>(value & 0x7F)};
}

//! The detune libMTSClient.cpp recovers from the encoded 14-bit value.
double decodedTwoByteDetune(double detuneSemitones)
{
	const int value = twoByteDetuneValue(detuneSemitones);
	return (static_cast<double>(value) - 8192.0) / (value > 8192 ? 8191.0 : 8192.0);
}

//! A format 6 (two-byte scale/octave) SysEx dump: 12 detunes, one per pitch class.
std::vector<unsigned char> localMtsScaleOctaveTwoByteDump(const std::vector<double>& detunes)
{
	std::vector<unsigned char> message{0xF0, 0x7E, 0x7F, 0x08, 0x06, 0x00, 0x00};
	const QByteArray name = QByteArrayLiteral("Cluster 2287");
	for (int character = 0; character < 16; ++character)
	{
		message.push_back(static_cast<unsigned char>(character < name.size()
			? name.at(character) : 0));
	}
	for (const double detune : detunes)
	{
		const auto bytes = twoByteDetuneBytes(detune);
		message.push_back(bytes.first);
		message.push_back(bytes.second);
	}
	message.push_back(0x00); // checksum
	message.push_back(0xF7);
	return message;
}

//! A format 9 (two-byte scale/octave, extended) SysEx dump with no checksum byte:
//! the parser goes straight from the three channel-bitmap bytes to tuning data
//! (no bank/programme/name fields for the extended formats).
std::vector<unsigned char> localMtsScaleOctaveTwoByteExtDump(const std::vector<double>& detunes)
{
	std::vector<unsigned char> message{0xF0, 0x7E, 0x7F, 0x08, 0x09, 0x7F, 0x7F, 0x7F};
	for (const double detune : detunes)
	{
		const auto bytes = twoByteDetuneBytes(detune);
		message.push_back(bytes.first);
		message.push_back(bytes.second);
	}
	message.push_back(0xF7);
	return message;
}

//! The frequency of a MIDI note under 12-TET, which is what the client's local
//! table holds until an MTS message moves it.
double twelveTetFrequency(int note)
{
	return 440.0 * std::pow(2.0, (note - 69.0) / 12.0);
}

//! Same frequency to within a rounding error: "retained" means the table was
//! left alone, not recomputed from a neighbouring entry.
bool sameFrequency(double actual, double expected)
{
	return std::fabs(actual - expected) <= expected * 1e-12;
}

} // namespace

class SessionTuningTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		// MEASURED first-run requirements: the note pool's own init (else the
		// first note-on segfaults), setReady(true) (else engine_starting),
		// device stopped - THIS test renders (AutomationModesTest pattern).
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		NotePlayHandleManager::init();
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	//! Metadata children and malformed degree values must not enter the map.
	void keymapLoadingIgnoresNonDegreeChildrenAndInvalidValues()
	{
		QDomDocument document;
		QDomElement element = document.createElement(QStringLiteral("keymap"));
		document.appendChild(element);
		element.appendChild(document.createComment(QStringLiteral("annotation")));

		QDomElement metadata = document.createElement(QStringLiteral("metadata"));
		metadata.setAttribute(QStringLiteral("value"), 91);
		element.appendChild(metadata);

		QDomElement firstDegree = document.createElement(QStringLiteral("degree"));
		firstDegree.setAttribute(QStringLiteral("value"), 3);
		element.appendChild(firstDegree);

		QDomElement invalidDegree = document.createElement(QStringLiteral("degree"));
		invalidDegree.setAttribute(QStringLiteral("value"), QStringLiteral("not-an-integer"));
		element.appendChild(invalidDegree);

		QDomElement lastDegree = document.createElement(QStringLiteral("degree"));
		lastDegree.setAttribute(QStringLiteral("value"), 8);
		element.appendChild(lastDegree);

		Keymap keymap;
		keymap.loadSettings(element);

		QCOMPARE(keymap.getSize(), std::size_t{2});
		QCOMPARE(keymap.getMap().at(0), 3);
		QCOMPARE(keymap.getMap().at(1), 8);
	}

	//! INACTIVE table -> the pre-#712 branch, computed from the models.
	void baselineInactiveKeepsTheOldRenderPath()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();
		QVERIFY2(!tuning->isActive(), "the table must start inactive (mts.reset)");

		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->processInEvent(MidiEvent(MidiNoteOn, 1, 69, 100));
		NotePlayHandle* note = track->playingNote(69);
		QVERIFY2(note != nullptr, "the note-on did not start a note handle");

		const double expected = baseline12Tet(69, track->baseNoteModel()->value(),
			song->masterPitch(), track->pitchModel()->value());
		const double seen = note->frequency();
		std::fprintf(stdout, "MTS712_EVIDENCE baseline key69=%.4f expected=%.4f active=%d\n",
			seen, expected, tuning->isActive() ? 1 : 0);
		QVERIFY2(closeTo(seen, expected),
			qPrintable(QStringLiteral("inactive table changed the baseline: got %1, the "
				"pre-#712 branch says %2").arg(seen).arg(expected)));

		track->processInEvent(MidiEvent(MidiNoteOff, 1, 69));
	}

	void negativeNoteDegreeUsesFloorOctaveDivision()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		installNegativeDegreeFixture(song, {0, -2});
		float actual = 0.0f;
		{
			Microtuner microtuner;
			actual = microtuner.keyToFreq(70, 69);
		}
		song->clearProject();

		const double expected = 440.0 * std::exp2(-2.0 / 12.0);
		QVERIFY2(closeTo(actual, expected),
			qPrintable(QStringLiteral("degree -2 should be two scale steps below the base note: got %1 Hz, expected %2 Hz")
				.arg(actual).arg(expected)));
	}

	void negativeBaseDegreeUsesFloorOctaveDivision()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		installNegativeDegreeFixture(song, {-2, 0});
		float actual = 0.0f;
		{
			Microtuner microtuner;
			actual = microtuner.keyToFreq(70, 69);
		}
		song->clearProject();

		const double expected = 440.0 * std::exp2(2.0 / 12.0);
		QVERIFY2(closeTo(actual, expected),
			qPrintable(QStringLiteral("base degree -2 should shift the reference up to its equivalent octave: got %1 Hz, expected %2 Hz")
				.arg(actual).arg(expected)));
	}

	//! The public Scale constructor takes an empty interval list and Song::setScale
	//! stores it. A mapped key must then read 0 Hz from keyToFreq, not index the
	//! empty list (the octave degree would be -1).
	void emptyStoredScaleReadsSilenceForAMappedKey()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		song->setScale(0, std::make_shared<Scale>(QStringLiteral("empty scale"), std::vector<Interval>{}));
		song->setKeymap(0, std::make_shared<Keymap>(QStringLiteral("empty scale fixture"), std::vector<int>{0, 2},
			0, 127, 69, 69, 440.0f));
		QVERIFY2(song->getKeymap(0)->getDegree(70) != -1, "key 70 must be mapped so keyToFreq reaches the scale");
		float actual = -1.0f;
		{
			Microtuner microtuner;
			actual = microtuner.keyToFreq(70, 69);
		}
		song->clearProject();

		QCOMPARE(actual, 0.0f);
	}

	//! THE PROOF: transport playing, two sounding notes, one .scl, both tracks
	//! on the ONE table, undo brings the old sound back - transport never stops.
	void loadScaleWhileTransportPlaysRetunesSoundingNotes()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = writeJiScl(dir);
		QVERIFY2(!path.isEmpty(), "the fixture .scl could not be written");

		const ControlResult played = run(QStringLiteral("transport.play"));
		QVERIFY2(played.ok, qPrintable(QStringLiteral("transport.play refused: %1")
			.arg(played.errorMessage)));
		QVERIFY2(song->isPlaying(), "the transport is not playing after transport.play");

		const QString trackAId = addInstrumentTrack();
		const QString trackBId = addInstrumentTrack();
#ifdef Q_OS_WIN
		if (trackAId.isEmpty() || trackBId.isEmpty())
		{
			song->stop();
			QSKIP("no instrument could be loaded: on Windows the plugin modules link the zene executable, "
				"so a test host cannot load them (the same limit ControlAutomationModesTest skips for)");
		}
#endif
		QVERIFY2(!trackAId.isEmpty() && !trackBId.isEmpty(),
			"two instrument tracks with a real instrument could not be created");
		QVector<InstrumentTrack*> tracks = instrumentTracks();
		QVERIFY2(tracks.size() == 2,
			"clearProject did not leave exactly the two tracks this slot created");
		InstrumentTrack* first = tracks.at(0);
		InstrumentTrack* second = tracks.at(1);

		first->processInEvent(MidiEvent(MidiNoteOn, 1, 60, 100));
		second->processInEvent(MidiEvent(MidiNoteOn, 1, 60, 100));

		// The manual render loop below must be the ONLY renderer. transport.play
		// started the device's render thread, which races the direct
		// renderNextPeriod() calls on m_processHandles (one side deletes a
		// finished NotePlayHandle while the other's fillJobQueue still iterates
		// it -> use-after-free in isFinished, the abort this test hit at the
		// merged tip). Stopping processing keeps the transport PLAYING (the
		// song state is separate) while making the renders single-threaded -
		// the AutomationModesTest pattern the helper's comment already states.
		Engine::audioEngine()->audioDev()->stopProcessing();
		NotePlayHandle* noteA = first->playingNote(60);
		NotePlayHandle* noteB = second->playingNote(60);
		QVERIFY(noteA != nullptr && noteB != nullptr);
		const double bornFrequency = baseline12Tet(60, first->baseNoteModel()->value(),
			song->masterPitch(), first->pitchModel()->value());
		QVERIFY2(closeTo(noteA->frequency(), bornFrequency),
			"the first note was not born on the 12-TET baseline");

		const QJsonObject before = snapshotState(run(QStringLiteral("mts.get_state")).result);
		const ControlResult loaded = run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), path}});
		QVERIFY2(loaded.ok, qPrintable(QStringLiteral("mts.load_scale failed: %1")
			.arg(loaded.errorMessage)));
		QVERIFY(tuning->isActive());

		// The ONE table both tracks read AT RENDER - through the engine's own
		// render function: that is "while the transport plays" (playSong has
		// been playing since transport.play).
		const double tableFrequency = tuning->noteToFreq(60);
		QVERIFY2(!closeTo(tableFrequency, bornFrequency),
			"the JI fixture maps key 60 to the same Hz as 12-TET - fix the fixture, "
			"not the test: it would prove nothing");
		const double seenA = renderedFrequency(noteA, tableFrequency);
		const double seenB = renderedFrequency(noteB, tableFrequency);
		std::fprintf(stdout,
			"MTS712_EVIDENCE after load_scale: table=%.4f noteA=%.4f noteB=%.4f "
			"(born %.4f) playing=%d\n",
			tableFrequency, seenA, seenB, bornFrequency, song->isPlaying() ? 1 : 0);
		QVERIFY2(closeTo(seenA, tableFrequency),
			qPrintable(QStringLiteral("first SOUNDING track off the table: handle %1, "
				"table %2").arg(seenA).arg(tableFrequency)));
		QVERIFY2(closeTo(seenB, tableFrequency),
			qPrintable(QStringLiteral("second SOUNDING track off the same table: handle "
				"%1, table %2").arg(seenB).arg(tableFrequency)));
		QVERIFY2(song->isPlaying(), "the transport stopped during the table change");

		// Undo: the table, and through it the SOUND, comes back.
		REV_UNDO_OR_FAIL();
		int mismatchKey = 0;
		const QJsonObject undone = snapshotState(
			run(QStringLiteral("mts.get_state")).result);
		QVERIFY2(sameTable(before, undone, &mismatchKey),
			qPrintable(QStringLiteral("control.undo did not restore the table "
				"(first difference: %1)").arg(mismatchKey)));
		const double seenBackA = renderedFrequency(noteA, bornFrequency);
		const double seenBackB = renderedFrequency(noteB, bornFrequency);
		std::fprintf(stdout,
			"MTS712_EVIDENCE after control.undo: noteA=%.4f noteB=%.4f playing=%d\n",
			seenBackA, seenBackB, song->isPlaying() ? 1 : 0);
		QVERIFY2(closeTo(seenBackA, bornFrequency),
			"undo restored the table but the sounding first track kept the new tuning");
		QVERIFY2(closeTo(seenBackB, bornFrequency),
			"undo restored the table but the sounding second track kept the new tuning");
		QVERIFY2(song->isPlaying(), "the transport stopped during the undo");

		first->processInEvent(MidiEvent(MidiNoteOff, 1, 60));
		second->processInEvent(MidiEvent(MidiNoteOff, 1, 60));
		QVERIFY(run(QStringLiteral("transport.stop")).ok);
		tuning->reset();
	}

	//! Typed error, NO table write, NO undo step - every junk path.
	void typedRefusalsWriteNothingAndPushNoUndoStep()
	{
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString missing = dir.filePath(QStringLiteral("absent.scl"));
		const QJsonObject before = snapshotState(run(QStringLiteral("mts.get_state")).result);
		const int depthBefore = journal->undoDepth();

		for (const RefusalCase& refusals : refusalCases(missing))
		{
			const ControlResult result = run(refusals.id, refusals.args);
			QVERIFY2(!result.ok, qPrintable(QStringLiteral("%1 with junk arguments SUCCEEDED "
				"- it must be a typed refusal").arg(refusals.id)));
			QCOMPARE(result.errorKind, refusals.kind);
			QVERIFY2(!result.errorMessage.isEmpty(),
				qPrintable(refusals.id + " failed without a message"));
			QCOMPARE(journal->undoDepth(), depthBefore);
			int mismatchKey = 0;
			const QJsonObject now = snapshotState(run(QStringLiteral("mts.get_state")).result);
			QVERIFY2(sameTable(before, now, &mismatchKey),
				qPrintable(QStringLiteral("%1 refused yet wrote the table; first "
					"difference at entry %2").arg(refusals.id).arg(mismatchKey)));
		}
	}

	//! Luna 3530: MaxSourceLength is a stated cap (include/SessionTuning.h:88),
	//! and setState() already refuses an over-cap source. The OTHER mutating
	//! entry point did not: setNoteFrequency() handed the source straight to
	//! commit(), which silently kept source.left(MaxSourceLength) - so a caller
	//! asking for a 300-character label got a success and a 256-character one.
	//! Over-cap is REFUSED, typed, writing nothing (the same rule setState
	//! applies), and the exactly-at-the-cap source still succeeds.
	void aSourceOverTheCapIsRefusedRatherThanSilentlyTruncated()
	{
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();
		QTemporaryDir dir;
		QVERIFY(dir.isValid());

		// A long .scl PATH: loadScaleFile() passes the path itself as the
		// source, so a file under a deep enough directory reaches commit() the
		// same way a long label does.
		// Segments stay well under the 255-byte NAME_MAX so the deep path really
		// is created; the whole PATH is what has to pass the source cap.
		QString deepPath = dir.path();
		while (deepPath.size() < SessionTuning::MaxSourceLength + 40)
		{
			const QString segment(60, QLatin1Char('d'));
			deepPath += QLatin1Char('/') + segment;
			if (!QDir().mkpath(deepPath)) { break; }
		}
		QVERIFY2(deepPath.size() > SessionTuning::MaxSourceLength,
			"the deep fixture path did not pass the source cap, so this half cannot run");
		const QString sclPath = deepPath + QStringLiteral("/ji3.scl");
		QFile scl(sclPath);
		QVERIFY(scl.open(QIODevice::WriteOnly | QIODevice::Text));
		scl.write(jiSclLines().join(QLatin1Char('\n')).toUtf8() + "\n");
		scl.close();

		const QJsonObject beforeLoad = snapshotState(run(QStringLiteral("mts.get_state")).result);
		const ControlResult loaded = run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), sclPath}});
		QVERIFY2(!loaded.ok,
			"a scale whose path is over the source cap loaded successfully: the "
			"recorded source was silently truncated");
		QCOMPARE(loaded.errorKind, ControlErrorKind::Refused);
		int mismatch = 0;
		const QJsonObject afterLoad = snapshotState(run(QStringLiteral("mts.get_state")).result);
		QVERIFY2(sameTable(beforeLoad, afterLoad, &mismatch),
			qPrintable(QStringLiteral("the refused load still changed the table at key %1")
				.arg(mismatch)));

		// The note path: an over-cap source label is refused, and mts.set_note
		// does NOT push an undo step for the refusal.
		const int depthBefore = Engine::projectJournal()->undoDepth();
		const QString longSource(SessionTuning::MaxSourceLength + 1, QLatin1Char('s'));
		const ControlResult refused = run(QStringLiteral("mts.set_note"),
			QJsonObject{{QStringLiteral("note"), 5}, {QStringLiteral("frequency"), 500.0},
				{QStringLiteral("source"), longSource}});
		QVERIFY2(!refused.ok,
			"an over-cap source was accepted: m_source silently lost its tail");
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore);

		// Exactly at the cap is legal - the boundary is inclusive.
		const QString atCap(SessionTuning::MaxSourceLength, QLatin1Char('t'));
		QVERIFY2(run(QStringLiteral("mts.set_note"),
			QJsonObject{{QStringLiteral("note"), 5}, {QStringLiteral("frequency"), 500.0},
				{QStringLiteral("source"), atCap}}).ok,
			"a source of exactly MaxSourceLength characters was refused: the cap is inclusive");
		QCOMPARE(run(QStringLiteral("mts.get_state")).result
			.value(QStringLiteral("source")).toString().size(), qint64(SessionTuning::MaxSourceLength));
		tuning->reset();
	}

	//! GUI-fed scales use their description as the table source. An over-cap
	//! description must leave both the current table and its built-from scale.
	void anOverCapScaleFeedLeavesTheSessionTuningUnchanged()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = writeJiScl(dir);
		QVERIFY2(run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), path}}).ok, "the JI fixture did not load");

		const QJsonObject before = tuning->stateJson();
		const std::shared_ptr<const Scale> beforeScale = tuning->scale();
		const QString longDescription(SessionTuning::MaxSourceLength + 1, QLatin1Char('s'));
		auto overCapScale = std::make_shared<Scale>(longDescription,
			beforeScale->getIntervals());
		tuning->feedScale(overCapScale, longDescription);

		const bool tableUnchanged = tuning->stateJson() == before;
		const bool scaleUnchanged = tuning->scale() == beforeScale;
		QVERIFY2(tableUnchanged && scaleUnchanged,
			"an over-cap GUI scale feed changed the table or its built-from scale");
		tuning->reset();
	}

	//! GUI-fed keymaps use their description as the table source. An over-cap
	//! description must leave both the current table and its built-from keymap.
	void anOverCapKeymapFeedLeavesTheSessionTuningUnchanged()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = writeJiScl(dir);
		QVERIFY2(run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), path}}).ok, "the JI fixture did not load");

		const QJsonObject before = tuning->stateJson();
		const std::shared_ptr<const Keymap> beforeKeymap = tuning->keymap();
		const QString longDescription(SessionTuning::MaxSourceLength + 1, QLatin1Char('k'));
		auto overCapKeymap = copyOfKeymap(beforeKeymap);
		overCapKeymap->setDescription(longDescription);
		tuning->feedKeymap(overCapKeymap, longDescription);

		const bool tableUnchanged = tuning->stateJson() == before;
		const bool keymapUnchanged = tuning->keymap() == beforeKeymap;
		QVERIFY2(tableUnchanged && keymapUnchanged,
			"an over-cap GUI keymap feed changed the table or its built-from keymap");
		tuning->reset();
	}

	//! The anti-reimplementation anchor: same Scale, same Keymap, 128 keys.
	void sessionTableMatchesTheMicrotunerOverAll128Keys()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = writeJiScl(dir);
		QVERIFY(!path.isEmpty());
		const ControlResult loaded = run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), path}});
		QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
		QVERIFY(tuning->isActive());
		const std::shared_ptr<const Scale> sessionScale = tuning->scale();
		const std::shared_ptr<const Keymap> sessionKeymap = tuning->keymap();
		QVERIFY(sessionScale != nullptr && sessionKeymap != nullptr);

		// The Microtuner reads the SAME objects through the Song (slots 0/0,
		// keyRangeImport on - the default): Interval/Scale stay ITS contract.
		song->setScale(0, std::make_shared<Scale>(sessionScale->getDescription(),
			sessionScale->getIntervals()));
		song->setKeymap(0, copyOfKeymap(sessionKeymap));
		Microtuner microtuner;
		const int baseNoteForKeyRange = sessionKeymap->getBaseKey();
		for (int key = 0; key < SessionTuning::TableSize; ++key)
		{
			const double expected = microtuner.keyToFreq(key, baseNoteForKeyRange);
			const double actual = tuning->noteToFreq(key);
			if (!closeTo(actual, expected))
			{
				QFAIL(qPrintable(QStringLiteral("key %1: the session table says %2 Hz, "
					"the Microtuner reading the SAME Scale/Keymap says %3 Hz - table "
					"construction and the Microtuner have diverged")
					.arg(key).arg(actual).arg(expected)));
			}
		}
		std::fprintf(stdout, "MTS712_EVIDENCE parity: 128 keys table==Microtuner, "
			"scale='%s' keymap='%s'\n",
			qPrintable(sessionScale->getDescription()),
			qPrintable(sessionKeymap->getDescription()));
		tuning->reset();
	}

	//! Luna 4449: an .scl ratio line is n/d. The denominator parse ignored its
	//! own result and BOTH halves were clamped up to 1, so 3/nope loaded as 3/1
	//! and 0/2 as 1/2 - the table then held an interval the file never asked for.
	//! A line that is not a positive ratio is a bad LINE: it is refused, typed,
	//! and the table that was already loaded is left standing.
	void anInvalidRatioLineIsRefusedInsteadOfRewrittenToADifferentOne()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString good = writeJiScl(dir);
		QVERIFY(!good.isEmpty());
		QVERIFY2(run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), good}}).ok, "the JI fixture did not load");
		const QJsonObject before = snapshotState(run(QStringLiteral("mts.get_state")).result);

		// A .scl is name line, degree count, then that many interval lines.
		// Three interval lines for the declared three degrees - the point of
		// these bodies is the RATIO on one of them, so none of them may also be
		// a truncated scale.
		const QStringList badOne{QStringLiteral("bad ratio fixture"), QStringLiteral("3"),
			QStringLiteral("1/1"), QStringLiteral("3/nope"), QStringLiteral("3/2")};
		const QStringList badZeroDen{QStringLiteral("bad ratio fixture"), QStringLiteral("3"),
			QStringLiteral("1/1"), QStringLiteral("3/0"), QStringLiteral("3/2")};
		const QStringList badExtraSlash{QStringLiteral("bad ratio fixture"), QStringLiteral("3"),
			QStringLiteral("1/1"), QStringLiteral("3/2/7"), QStringLiteral("3/2")};
		const QStringList badZeroNum{QStringLiteral("bad ratio fixture"), QStringLiteral("3"),
			QStringLiteral("1/1"), QStringLiteral("0/2"), QStringLiteral("3/2")};
		const QStringList badInMiddle{QStringLiteral("bad ratio fixture"), QStringLiteral("3"),
			QStringLiteral("1/1"), QStringLiteral("3/nope"), QStringLiteral("3/2")};
		const QVector<QStringList> badBodies{badOne, badZeroDen, badExtraSlash, badZeroNum, badInMiddle};
		for (const QStringList& body : badBodies)
		{
			const QString path = writeScl(dir, QStringLiteral("bad-%1.scl").arg(qHash(body)), body);
			QVERIFY2(!path.isEmpty(), "the fixture .scl could not be written");
			const ControlResult loaded = run(QStringLiteral("mts.load_scale"),
				QJsonObject{{QStringLiteral("path"), path}});
			QVERIFY2(!loaded.ok, qPrintable(QStringLiteral("'%1' was accepted: the bad ratio "
				"line became a different, valid interval").arg(body.at(3))));
			QCOMPARE(loaded.errorKind, ControlErrorKind::Refused);

			int mismatch = 0;
			const QJsonObject after = snapshotState(run(QStringLiteral("mts.get_state")).result);
			QVERIFY2(sameTable(before, after, &mismatch),
				qPrintable(QStringLiteral("the refused scale still changed the table at key %1")
					.arg(mismatch)));
		}

		// Scala ignores description text after the interval value, including
		// slashes inside that text.
		const QStringList describedRatio{QStringLiteral("ratio with description"),
			QStringLiteral("3"), QStringLiteral("1/1"),
			QStringLiteral("3/2 description/variant"), QStringLiteral("3/2")};
		const QString describedPath = writeScl(dir, QStringLiteral("described-ratio.scl"),
			describedRatio);
		QVERIFY2(!describedPath.isEmpty(), "the described-ratio .scl could not be written");
		const ControlResult describedLoad = run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), describedPath}});
		QVERIFY2(describedLoad.ok, qPrintable(QStringLiteral("valid trailing description was refused: %1")
			.arg(describedLoad.errorMessage)));
	}

	//! A .kbm with the standard 12-TET shape but \a baseFrequency in field 5 -
//! everything else exactly what a hand-written keymap carries.
QString writeKbm(QTemporaryDir& dir, const QString& name, const QString& baseFrequency)
{
	return writeScl(dir, name,
		// size, then first / last / middle / base key - the whole keyboard, so
		// every key (base included) is mapped by the lines below.
		{QStringLiteral("12"),
			QStringLiteral("0"),
			QStringLiteral("127"),
			QStringLiteral("0"),
			QStringLiteral("0"),
			baseFrequency,
			QStringLiteral("12"),
			// 12 mapping lines, one per scale degree (x = unmapped).
			QStringLiteral("0"), QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3"),
			QStringLiteral("4"), QStringLiteral("5"), QStringLiteral("6"), QStringLiteral("7"),
			QStringLiteral("8"), QStringLiteral("9"), QStringLiteral("10"), QStringLiteral("11")});
}

//! Luna 5317: noteToFreq() hands the table to the render path as a FLOAT, so a
	//! built entry has to be inside float's range before it is committed. A .kbm
	//! base frequency of 1e100 parses fine and builds fine as a double, and
	//! arrives at the audio thread as infinity - so such a table is refused whole,
	//! leaving the one already loaded standing.
	void aKeymapThatWouldOverflowFloatIsRefusedWithTheTableLeftStanding()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();

		QTemporaryDir dir;
		QVERIFY(dir.isValid());

		// A keymap is CONTENT over whatever scale is loaded, so the test loads
		// the 12-degree scale its keymap maps (reset() leaves the session's
		// scale alone, and a mismatched pair is not what this case is about).
		QStringList twelveTetScale{QStringLiteral("12-tone scale for board card #712"),
			QStringLiteral("12")};
		for (int degree = 0; degree < 12; ++degree)
		{
			twelveTetScale.append(QStringLiteral("%1/1").arg(degree + 1));
		}
		const QString scalePath = writeScl(dir, QStringLiteral("twelve.scl"), twelveTetScale);
		QVERIFY2(!scalePath.isEmpty(), "the 12-tone .scl could not be written");
		QVERIFY2(run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), scalePath}}).ok, "the 12-tone scale did not load");

		const QString good = writeKbm(dir, QStringLiteral("good.kbm"), QStringLiteral("440.0"));
		QVERIFY2(!good.isEmpty(), "the fixture .kbm could not be written");
		QVERIFY2(run(QStringLiteral("mts.load_keymap"),
			QJsonObject{{QStringLiteral("path"), good}}).ok, "the 440 Hz fixture did not load");
		const QJsonObject before = snapshotState(run(QStringLiteral("mts.get_state")).result);

		// Finite as a double, far past float's maximum.
		const QString huge = writeKbm(dir, QStringLiteral("huge.kbm"), QStringLiteral("1e100"));
		QVERIFY2(!huge.isEmpty(), "the huge .kbm could not be written");
		const ControlResult loaded = run(QStringLiteral("mts.load_keymap"),
			QJsonObject{{QStringLiteral("path"), huge}});
		QVERIFY2(!loaded.ok, "a keymap whose frequencies overflow float was accepted: the "
			"render path would read them as infinity");
		QCOMPARE(loaded.errorKind, ControlErrorKind::Refused);

		int mismatch = 0;
		const QJsonObject after = snapshotState(run(QStringLiteral("mts.get_state")).result);
		QVERIFY2(sameTable(before, after, &mismatch),
			qPrintable(QStringLiteral("the refused keymap still changed the table at key %1")
				.arg(mismatch)));

		// And nothing in the standing table is out of the render path's range.
		for (int key = 0; key < SessionTuning::TableSize; ++key)
		{
			const float frequency = tuning->noteToFreq(key);
			QVERIFY2(std::isfinite(frequency),
				qPrintable(QStringLiteral("key %1 reads %2 Hz through the render path")
					.arg(key).arg(frequency)));
		}
	}

	//! Luna 5318: a .scl's second non-comment line DECLARES how many degrees the
	//! scale has, so a file that ends early has not declared the scale it carries.
	//! readScaleLines() only checked that it read at least one interval, so a file
	//! declaring 5 degrees and holding 1 loaded happily as a 1-degree scale - a
	//! table built from a scale the file never described. The truncation is
	//! refused, typed, and the standing table is left alone.
	void aScaleFileShorterThanItsDeclaredDegreeCountIsRefused()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString good = writeJiScl(dir);
		QVERIFY(!good.isEmpty());
		QVERIFY2(run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), good}}).ok, "the JI fixture did not load");
		const QJsonObject before = snapshotState(run(QStringLiteral("mts.get_state")).result);

		// Declares five degrees, carries one interval: it would otherwise build a
		// one-degree scale out of the file's own 5-degree name.
		const QStringList truncated{QStringLiteral("a five degree scale, truncated"),
			QStringLiteral("5"), QStringLiteral("9/8")};
		const QString path = writeScl(dir, QStringLiteral("truncated.scl"), truncated);
		QVERIFY2(!path.isEmpty(), "the fixture .scl could not be written");
		const ControlResult loaded = run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), path}});
		QVERIFY2(!loaded.ok, "a .scl with fewer interval lines than its declared degree "
			"count was accepted: it built a scale the file never described");
		QCOMPARE(loaded.errorKind, ControlErrorKind::Refused);

		int mismatch = 0;
		const QJsonObject after = snapshotState(run(QStringLiteral("mts.get_state")).result);
		QVERIFY2(sameTable(before, after, &mismatch),
			qPrintable(QStringLiteral("the refused scale still changed the table at key %1")
				.arg(mismatch)));
	}

	//! An .scl has to NAME the scale and DECLARE how many degrees it has before
	//! it can describe one. readScaleLines() left its degree count at zero when
	//! the stream carried neither header line, and its "the file carries as many
	//! interval lines as it declared" check compared zero against zero - so an
	//! empty .scl was accepted, and the scale built from it held the single 1/1
	//! interval that loadScaleFile() always starts with: a table in which every
	//! key has the same pitch. Such a file is refused, typed, and the standing
	//! table is left alone.
	void aScaleFileWithoutNameOrDegreeCountIsRefused()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString good = writeJiScl(dir);
		QVERIFY(!good.isEmpty());
		QVERIFY2(run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), good}}).ok, "the JI fixture did not load");
		const QJsonObject before = snapshotState(run(QStringLiteral("mts.get_state")).result);

		// A zero-byte file: no name and no degree count at all.
		const QString empty = dir.filePath(QStringLiteral("empty.scl"));
		QFile emptyFile(empty);
		QVERIFY(emptyFile.open(QIODevice::WriteOnly | QIODevice::Text));
		emptyFile.close();
		// A file that names the scale but never declares how many degrees it has.
		const QString nameOnly = writeScl(dir, QStringLiteral("name-only.scl"),
			{QStringLiteral("missing degree count")});
		QVERIFY(!nameOnly.isEmpty());

		const QStringList incompletePaths{empty, nameOnly};
		for (const QString& path : incompletePaths)
		{
			const ControlResult loaded = run(QStringLiteral("mts.load_scale"),
				QJsonObject{{QStringLiteral("path"), path}});
			QVERIFY2(!loaded.ok, qPrintable(QStringLiteral("incomplete .scl '%1' was accepted: "
				"it built a one-interval scale whose every key has the same pitch")
				.arg(path)));
			QCOMPARE(loaded.errorKind, ControlErrorKind::Refused);

			int mismatch = 0;
			const QJsonObject after = snapshotState(run(QStringLiteral("mts.get_state")).result);
			QVERIFY2(sameTable(before, after, &mismatch),
				qPrintable(QStringLiteral("the refused scale changed the table at key %1")
					.arg(mismatch)));
		}
	}

	//! A .kbm with the standard 12-TET shape but \a declaredSize in field 0 and
//! exactly \a mappingLines after the header, for the keymaps this test writes
//! itself.
QString writeKbmSized(QTemporaryDir& dir, const QString& name, const QString& declaredSize,
	const QStringList& headerFields, const QStringList& mappingLines)
{
	QStringList body{declaredSize};
	body += headerFields;
	body.append(QStringLiteral("12")); // octave degree, ignored
	body += mappingLines;
	return writeScl(dir, name, body);
}

	//! Luna 5320: a .kbm's first field is the SIZE of the mapping that follows -
	//! the number of mapping lines the file promises. Only its positivity was
	//! checked, so a file declaring a 12-entry map and carrying one line built a
	//! Keymap whose map period is 1, and getDegree() then answered with that one
	//! degree for every key on the keyboard. The mismatch is refused, typed, and
	//! the standing table is left alone.
	void aKeymapWhoseMappingLinesDoNotMatchItsDeclaredSizeIsRefused()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();

		QTemporaryDir dir;
		QVERIFY(dir.isValid());

		// first / last / middle / base key, then the base frequency: the shape
		// writeKbm() hands the parser, so only the size and the lines below it move.
		const QStringList keys{QStringLiteral("0"), QStringLiteral("127"),
			QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("440.0")};
		QStringList twelveLines;
		for (int degree = 0; degree < 12; ++degree)
		{
			twelveLines.append(QString::number(degree));
		}

		QStringList scaleLines{QStringLiteral("12-tone scale for Luna 5320"),
			QStringLiteral("12")};
		for (int degree = 0; degree < 12; ++degree)
		{
			scaleLines.append(QStringLiteral("%1/1").arg(degree + 1));
		}
		const QString scalePath = writeScl(dir, QStringLiteral("twelve.scl"), scaleLines);
		QVERIFY2(!scalePath.isEmpty(), "the 12-tone .scl could not be written");
		QVERIFY2(run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), scalePath}}).ok, "the 12-tone scale did not load");

		const QString good = writeKbmSized(dir, QStringLiteral("good.kbm"),
			QStringLiteral("12"), keys, twelveLines);
		QVERIFY2(!good.isEmpty(), "the fixture .kbm could not be written");
		QVERIFY2(run(QStringLiteral("mts.load_keymap"),
			QJsonObject{{QStringLiteral("path"), good}}).ok,
			"the matching-size keymap did not load");
		const QJsonObject before = snapshotState(run(QStringLiteral("mts.get_state")).result);

		// Declares 12, carries one: the map would repeat with a one-entry period.
		const QString shortMap = writeKbmSized(dir, QStringLiteral("short.kbm"),
			QStringLiteral("12"), keys, QStringList{QStringLiteral("0")});
		QVERIFY2(!shortMap.isEmpty(), "the short fixture .kbm could not be written");
		// And the other direction: declares 3, carries twelve.
		const QString longMap = writeKbmSized(dir, QStringLiteral("long.kbm"),
			QStringLiteral("3"), keys, twelveLines);
		QVERIFY2(!longMap.isEmpty(), "the long fixture .kbm could not be written");
		for (const QString& path : QStringList{shortMap, longMap})
		{
			const ControlResult loaded = run(QStringLiteral("mts.load_keymap"),
				QJsonObject{{QStringLiteral("path"), path}});
			QVERIFY2(!loaded.ok, qPrintable(QStringLiteral("'%1' was accepted: its mapping "
				"does not have the period it declares").arg(path)));
			QCOMPARE(loaded.errorKind, ControlErrorKind::Refused);
		}

		int mismatch = 0;
		const QJsonObject after = snapshotState(run(QStringLiteral("mts.get_state")).result);
		QVERIFY2(sameTable(before, after, &mismatch),
			qPrintable(QStringLiteral("the refused keymap still changed the table at key %1")
				.arg(mismatch)));
	}

	//! Luna 5321: the four key fields were read with toInt() and no ok check, so
	//! "oops" became 0 and was then clamped into range like a real key - a middle
	//! key of 0 instead of a refusal, and a table built from a keymap nobody
	//! wrote. Each key field's conversion is checked; an invalid one is refused,
	//! typed, and the standing table is left alone.
	void aKeymapWithAMalformedKeyFieldIsRefused()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();

		QTemporaryDir dir;
		QVERIFY(dir.isValid());

		QStringList scaleLines{QStringLiteral("12-tone scale for Luna 5321"),
			QStringLiteral("12")};
		for (int degree = 0; degree < 12; ++degree)
		{
			scaleLines.append(QStringLiteral("%1/1").arg(degree + 1));
		}
		const QString scalePath = writeScl(dir, QStringLiteral("twelve.scl"), scaleLines);
		QVERIFY2(!scalePath.isEmpty(), "the 12-tone .scl could not be written");
		QVERIFY2(run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), scalePath}}).ok, "the 12-tone scale did not load");

		const QStringList goodKeys{QStringLiteral("0"), QStringLiteral("127"),
			QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("440.0")};
		QStringList twelveLines;
		for (int degree = 0; degree < 12; ++degree)
		{
			twelveLines.append(QString::number(degree));
		}
		const QString good = writeKbmSized(dir, QStringLiteral("good.kbm"),
			QStringLiteral("12"), goodKeys, twelveLines);
		QVERIFY2(!good.isEmpty(), "the fixture .kbm could not be written");
		QVERIFY2(run(QStringLiteral("mts.load_keymap"),
			QJsonObject{{QStringLiteral("path"), good}}).ok, "the good keymap did not load");
		const QJsonObject before = snapshotState(run(QStringLiteral("mts.get_state")).result);

		// One field at a time, each in the position it occupies on disk: first,
		// last, middle and base key. The malformed text is the whole field, so
		// these cannot pass as something else.
		const QVector<QPair<QString, QStringList>> badKeys{
			{QStringLiteral("first"), {QStringLiteral("oops"), QStringLiteral("127"),
				QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("440.0")}},
			{QStringLiteral("last"), {QStringLiteral("0"), QStringLiteral("nope"),
				QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("440.0")}},
			{QStringLiteral("middle"), {QStringLiteral("0"), QStringLiteral("127"),
				QStringLiteral("oops"), QStringLiteral("0"), QStringLiteral("440.0")}},
			{QStringLiteral("base"), {QStringLiteral("0"), QStringLiteral("127"),
				QStringLiteral("0"), QStringLiteral("oops"), QStringLiteral("440.0")}},
			// A fractional key is not a MIDI key either, and it used to be
			// truncated into a plausible one.
			{QStringLiteral("fractional"), {QStringLiteral("0"), QStringLiteral("127"),
				QStringLiteral("0"), QStringLiteral("0.5"), QStringLiteral("440.0")}},
		};
		for (const auto& badKey : badKeys)
		{
			const QString path = writeKbmSized(dir,
				QStringLiteral("badkey-%1.kbm").arg(badKey.first), QStringLiteral("12"),
				badKey.second, twelveLines);
			QVERIFY2(!path.isEmpty(), "the fixture .kbm could not be written");
			const ControlResult loaded = run(QStringLiteral("mts.load_keymap"),
				QJsonObject{{QStringLiteral("path"), path}});
			QVERIFY2(!loaded.ok, qPrintable(QStringLiteral("a .kbm whose %1 key field is "
				"malformed was accepted: it loaded as a real key").arg(badKey.first)));
			QCOMPARE(loaded.errorKind, ControlErrorKind::Refused);
		}

		int mismatch = 0;
		const QJsonObject after = snapshotState(run(QStringLiteral("mts.get_state")).result);
		QVERIFY2(sameTable(before, after, &mismatch),
			qPrintable(QStringLiteral("the refused keymap still changed the table at key %1")
				.arg(mismatch)));
	}

	//! new-p10-395: a .kbm bound of -1 is the format's sentinel for "no bound
	//! on this side" - the lowest key for the first field, the highest for the
	//! last. The field-blind clamp in keyFieldOf() turned both into key 0, so
	//! -1/-1 loaded as the single-key range 0..0 (every other key unmapped)
	//! and a concrete first key with last=-1 was refused as first > last.
	//! The sentinel is translated at the parse boundary, before that check:
	//! first=-1 becomes 0 and last=-1 becomes NumKeys-1, while middle and
	//! base keys keep their existing clamp.
	void aKeymapWithSentinelBoundsLoadsAsTheFullRange()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();

		QTemporaryDir dir;
		QVERIFY(dir.isValid());

		QStringList scaleLines{QStringLiteral("12-tone scale for new-p10-395"),
			QStringLiteral("12")};
		for (int degree = 0; degree < 12; ++degree)
		{
			scaleLines.append(QStringLiteral("%1/1").arg(degree + 1));
		}
		const QString scalePath = writeScl(dir, QStringLiteral("twelve.scl"), scaleLines);
		QVERIFY2(!scalePath.isEmpty(), "the 12-tone .scl could not be written");
		QVERIFY2(run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), scalePath}}).ok, "the 12-tone scale did not load");

		QStringList twelveLines;
		for (int degree = 0; degree < 12; ++degree)
		{
			twelveLines.append(QString::number(degree));
		}

		struct SentinelCase
		{
			QString name;
			QString first;
			QString last;
			QString middle;
			QString baseKey;
			int expectedFirst;
			int expectedLast;
		};
		// Middle/base inside each case's range: the table builder refuses a
		// base key outside the mapped range (no reference frequency), which
		// is not what these cases are about.
		const QVector<SentinelCase> cases{
			{QStringLiteral("both"), QStringLiteral("-1"), QStringLiteral("-1"),
				QStringLiteral("0"), QStringLiteral("0"), 0, 127},
			{QStringLiteral("first-only"), QStringLiteral("-1"), QStringLiteral("60"),
				QStringLiteral("0"), QStringLiteral("0"), 0, 60},
			{QStringLiteral("last-only"), QStringLiteral("60"), QStringLiteral("-1"),
				QStringLiteral("60"), QStringLiteral("60"), 60, 127},
		};
		for (const SentinelCase& sentinelCase : cases)
		{
			const QString path = writeKbmSized(dir,
				QStringLiteral("sentinel-%1.kbm").arg(sentinelCase.name), QStringLiteral("12"),
				QStringList{sentinelCase.first, sentinelCase.last, sentinelCase.middle,
					sentinelCase.baseKey, QStringLiteral("440.0")},
				twelveLines);
			QVERIFY2(!path.isEmpty(), "the sentinel fixture .kbm could not be written");
			const ControlResult loaded = run(QStringLiteral("mts.load_keymap"),
				QJsonObject{{QStringLiteral("path"), path}});
			QVERIFY2(loaded.ok, qPrintable(QStringLiteral("a .kbm with sentinel bounds "
				"(%1, %2) was refused: %3")
					.arg(sentinelCase.first, sentinelCase.last, loaded.errorMessage)));
			QVERIFY(tuning->keymap() != nullptr);
			QCOMPARE(tuning->keymap()->getFirstKey(), sentinelCase.expectedFirst);
			QCOMPARE(tuning->keymap()->getLastKey(), sentinelCase.expectedLast);
			QVERIFY2(tuning->keymap()->getDegree(sentinelCase.expectedFirst) != -1,
				"the first key of the sentinel range is unmapped");
			QVERIFY2(tuning->keymap()->getDegree(sentinelCase.expectedLast) != -1,
				"the last key of the sentinel range is unmapped");
			QVERIFY2(tuning->noteToFreq(60) > 0.0f,
				"a key inside the sentinel range renders no frequency");
		}
	}

	//! Positive doubles that narrow to float zero are not usable render
	//! frequencies. Mapped zero is different from the intentional unmapped marker.
	void aKeymapFrequencyThatUnderflowsTheRenderFloatIsRefused()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();
		QTemporaryDir dir;
		QVERIFY(dir.isValid());

		QStringList scaleLines{QStringLiteral("12-tone scale"), QStringLiteral("12")};
		for (int degree = 0; degree < 12; ++degree)
		{
			scaleLines.append(QStringLiteral("%1/1").arg(degree + 1));
		}
		const QString scalePath = writeScl(dir, QStringLiteral("twelve.scl"), scaleLines);
		QVERIFY(!scalePath.isEmpty());
		QVERIFY2(run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), scalePath}}).ok, "the scale did not load");
		const QJsonObject before = snapshotState(run(QStringLiteral("mts.get_state")).result);

		const QString tinyBase = writeKbm(dir, QStringLiteral("tiny-base.kbm"),
			QStringLiteral("1e-100"));
		QVERIFY(!tinyBase.isEmpty());
		const ControlResult tiny = run(QStringLiteral("mts.load_keymap"),
			QJsonObject{{QStringLiteral("path"), tinyBase}});
		QVERIFY2(!tiny.ok, "a positive .kbm base frequency that narrows to float zero was accepted");
		QCOMPARE(tiny.errorKind, ControlErrorKind::Refused);

		// This base is the smallest positive float. Key 0 is mapped one scale
		// octave below the reference, so its positive double narrows to float 0.
		const QStringList lowHeader{QStringLiteral("0"), QStringLiteral("127"),
			QStringLiteral("127"), QStringLiteral("127"), QStringLiteral("1.40129846e-45")};
		QStringList wideMap;
		for (int degree = 0; degree < 128; ++degree)
		{
			wideMap.append(degree == 2 ? QStringLiteral("x") : QStringLiteral("0"));
		}
		const QString lowPath = writeKbmSized(dir, QStringLiteral("low-render-frequency.kbm"),
			QStringLiteral("128"), lowHeader, wideMap);
		QVERIFY(!lowPath.isEmpty());
		const ControlResult low = run(QStringLiteral("mts.load_keymap"),
			QJsonObject{{QStringLiteral("path"), lowPath}});
		QVERIFY2(!low.ok, "a mapped positive frequency that narrows to float zero was accepted");
		QCOMPARE(low.errorKind, ControlErrorKind::Refused);

		int mismatch = 0;
		QVERIFY2(sameTable(before, snapshotState(run(QStringLiteral("mts.get_state")).result),
			&mismatch), qPrintable(QStringLiteral("a refused keymap changed the table at key %1")
				.arg(mismatch)));

		// An actual 'x' entry remains a valid zero in the table.
		QStringList sparseMap;
		for (int degree = 0; degree < 12; ++degree)
		{
			sparseMap.append(degree == 1 ? QStringLiteral("x") : QString::number(degree));
		}
		const QString sparsePath = writeKbmSized(dir, QStringLiteral("sparse.kbm"),
			QStringLiteral("12"), {QStringLiteral("0"), QStringLiteral("127"),
				QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("440.0")}, sparseMap);
		QVERIFY(!sparsePath.isEmpty());
		QVERIFY2(run(QStringLiteral("mts.load_keymap"),
			QJsonObject{{QStringLiteral("path"), sparsePath}}).ok,
			"a keymap's intentional unmapped entry was rejected");
		QCOMPARE(tuning->noteToFreq(1), 0.0f);
		QVERIFY(tuning->noteToFreq(0) > 0.0f);
	}

	//! {FIXTURES}/tuning/19-edo.scl of the 050/m0-train-57 sweep: the scale the
	//! session had loaded when its keymap was refused.
	QString writeNineteenEdoScl(QTemporaryDir& dir)
	{
		QStringList body{QStringLiteral("! 19-edo.scl"),
			QStringLiteral("19 equal divisions of the octave"),
			QStringLiteral("19")};
		for (int degree = 1; degree <= 19; ++degree)
		{
			body.append(QString::number(degree * 1200.0 / 19.0, 'f', 5));
		}
		return writeScl(dir, QStringLiteral("19-edo.scl"), body);
	}

	//! The two .kbm files a zero size must NOT license: a header that stops
	//! before its octave-degree line, and a size that is not a whole number.
	QStringList refusedZeroSizeKeymaps(QTemporaryDir& dir)
	{
		return QStringList{
			writeScl(dir, QStringLiteral("short-header.kbm"),
				{QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("127"),
					QStringLiteral("60"), QStringLiteral("69"), QStringLiteral("440.0")}),
			writeScl(dir, QStringLiteral("negative-size.kbm"),
				{QStringLiteral("-1"), QStringLiteral("0"), QStringLiteral("127"),
					QStringLiteral("60"), QStringLiteral("69"), QStringLiteral("440.0"),
					QStringLiteral("0")})};
	}

	//! The sweep's middle-c.kbm is a VALID Scala keyboard map: a size of zero and
	//! no mapping line, which is the format's own spelling of "no mapping" - the
	//! Microtuner dialog's loader stops after the seven header fields for it and
	//! Keymap::getDegree() reads an empty map as linear 1:1 (Keymap.cpp:78). The
	//! parser wanted eight fields and then a POSITIVE size, so Edit > Session
	//! Tuning > Load Keymap... refused a file the same rules accept everywhere
	//! else. It loads now, the table is the linear reading of it, and a zero size
	//! still licenses neither a truncated header nor a negative size.
	void aZeroEntryKeymapLoadsAsALinearMapping()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString scalePath = writeNineteenEdoScl(dir);
		QVERIFY2(!scalePath.isEmpty(), "the 19-edo .scl could not be written");
		QVERIFY2(run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), scalePath}}).ok, "the 19-edo scale did not load");

		// middle-c.kbm as the sweep writes it: seven header fields, no mapping.
		const QString keymapPath = writeScl(dir, QStringLiteral("middle-c.kbm"),
			{QStringLiteral("! middle-c.kbm"), QStringLiteral("0"),
				QStringLiteral("0"), QStringLiteral("127"), QStringLiteral("60"),
				QStringLiteral("69"), QStringLiteral("440.0"), QStringLiteral("0")});
		QVERIFY2(!keymapPath.isEmpty(), "the middle-c .kbm could not be written");
		const ControlResult loaded = run(QStringLiteral("mts.load_keymap"),
			QJsonObject{{QStringLiteral("path"), keymapPath}});
		QVERIFY2(loaded.ok, qPrintable(QStringLiteral("a zero-entry .kbm was refused: %1")
			.arg(loaded.errorMessage)));
		QCOMPARE(tuning->keymap()->getSize(), std::size_t{0});
		QVERIFY2(tuning->isActive(), "loading a keymap must leave the .scl's activation alone");

		// Linear 1:1 over the scale: the base note sounds at the 440 Hz the file
		// states, and 19 keys up is exactly one octave up (19-edo).
		QVERIFY2(closeTo(tuning->noteToFreq(69), 440.0),
			qPrintable(QStringLiteral("the base note reads %1 Hz, not the file's 440")
				.arg(tuning->noteToFreq(69))));
		for (int key = 0; key + 19 < SessionTuning::TableSize; ++key)
		{
			const float low = tuning->noteToFreq(key);
			const float high = tuning->noteToFreq(key + 19);
			QVERIFY2(low > 0.0f && closeTo(high, 2.0 * low),
				qPrintable(QStringLiteral("keys %1 and %2 do not read as a linear mapping "
					"over 19-edo: %3 Hz then %4 Hz").arg(key).arg(key + 19).arg(low).arg(high)));
		}

		// The loosened header rule refuses neither of the two malformed files it
		// could be mistaken for a licence for, and the standing table stays.
		const QJsonObject before = snapshotState(run(QStringLiteral("mts.get_state")).result);
		for (const QString& path : refusedZeroSizeKeymaps(dir))
		{
			QVERIFY2(!path.isEmpty(), "a refusal fixture could not be written");
			const ControlResult refused = run(QStringLiteral("mts.load_keymap"),
				QJsonObject{{QStringLiteral("path"), path}});
			QVERIFY2(!refused.ok, qPrintable(QStringLiteral("'%1' was accepted").arg(path)));
			QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		}
		int mismatch = 0;
		QVERIFY2(sameTable(before, snapshotState(run(QStringLiteral("mts.get_state")).result),
			&mismatch), qPrintable(QStringLiteral("a refused keymap changed the table at key %1")
				.arg(mismatch)));
	}

	//! Project keymap XML used to retain arbitrary integer key fields, so a
	//! minimum middle_key overflowed key - middle_key during pitch mapping. The
	//! XML loader applies the same MIDI bounds as the .kbm loader, and Keymap's
	//! public constructor still gets overflow-safe offset arithmetic.
	void aKeymapWithOutOfRangeLoadedMiddleKeyIsClampedBeforeMapping()
	{
		QDomDocument document(QStringLiteral("keymap-test"));
		QDomElement element = document.createElement(QStringLiteral("keymap"));
		document.appendChild(element);
		element.setAttribute(QStringLiteral("first_key"), 0);
		element.setAttribute(QStringLiteral("last_key"), 127);
		element.setAttribute(QStringLiteral("middle_key"),
			std::numeric_limits<int>::min());
		element.setAttribute(QStringLiteral("base_key"), 0);
		element.setAttribute(QStringLiteral("base_freq"), 440.0);
		std::vector<int> degrees;
		for (int degree = 0; degree < 12; ++degree)
		{
			degrees.push_back(degree);
			QDomElement degreeElement = document.createElement(QStringLiteral("degree"));
			degreeElement.setAttribute(QStringLiteral("value"), degree);
			element.appendChild(degreeElement);
		}

		Keymap loaded;
		loaded.loadSettings(element);
		QCOMPARE(loaded.getMiddleKey(), 0);
		QCOMPARE(loaded.getDegree(60), 0);
		QCOMPARE(loaded.getOctave(60), 5);

		Keymap directlyConstructed(QStringLiteral("extreme"), std::move(degrees),
			0, 127, std::numeric_limits<int>::min(), 0, 440.0f);
		QCOMPARE(directlyConstructed.getDegree(60), 8);
		QCOMPARE(directlyConstructed.getOctave(60), 178956975);
	}

	//! A keymap's persisted base_freq is the reference pitch every keymap-derived
	//! frequency starts from: Microtuner::keyToFreq() divides it by the base
	//! degree and multiplies by the interval ratios (Microtuner.cpp). The XML
	//! attribute went through QString::toDouble(), whose 0.0 answer for a missing
	//! or malformed value overwrote the constructor's 440 Hz default, so every
	//! key of such a keymap read 0 Hz. The loader now keeps the default unless
	//! the attribute is a positive frequency the render path can carry - the rule
	//! the .kbm loader already applies to its field 6 (SessionTuningScala.cpp).
	void aKeymapWithAnUnusableBaseFrequencyKeepsTheReferencePitch()
	{
		// A QStringList cannot hold "attribute absent", and an absent attribute
		// and an empty one mean the same "no frequency here": the empty string
		// stands for the absent case.
		const QStringList unusableValues{QString(), QStringLiteral("not-a-frequency"),
			QStringLiteral("0"), QStringLiteral("-440"), QStringLiteral("inf"),
			QStringLiteral("nan"), QStringLiteral("1e-320")};
		for (const QString& value : unusableValues)
		{
			checkUnusableBaseFrequencyKeepsTheDefault(value);
		}
	}

	//! The other half of the contract: a frequency that IS usable is loaded
	//! exactly as written, and the fallback does not stick to the object.
	void aUsableBaseFrequencyIsLoadedAsWritten()
	{
		QDomDocument document;
		QDomElement element = twelveDegreeKeymapElement(document);

		element.setAttribute(QStringLiteral("base_freq"), QStringLiteral("432.5"));
		Keymap loaded;
		loaded.loadSettings(element);
		QCOMPARE(loaded.getBaseFreq(), 432.5f);

		element.setAttribute(QStringLiteral("base_freq"), QStringLiteral("not-a-frequency"));
		loaded.loadSettings(element);
		QCOMPARE(loaded.getBaseFreq(), DefaultBaseFreq);

		element.setAttribute(QStringLiteral("base_freq"), QStringLiteral("415"));
		loaded.loadSettings(element);
		QCOMPARE(loaded.getBaseFreq(), 415.0f);
	}

	//! \a value is the base_freq attribute text; empty means the attribute is
	//! absent. Both the stored reference frequency and the pitch it produces
	//! must stay usable.
	void checkUnusableBaseFrequencyKeepsTheDefault(const QString& value)
	{
		QDomDocument document;
		QDomElement element = twelveDegreeKeymapElement(document);
		if (!value.isEmpty()) { element.setAttribute(QStringLiteral("base_freq"), value); }

		Keymap loaded;
		loaded.loadSettings(element);
		const QString shown = value.isEmpty() ? QStringLiteral("(absent)") : value;
		QVERIFY2(loaded.getBaseFreq() == DefaultBaseFreq,
			qPrintable(QStringLiteral("base_freq %1 loaded as %2 Hz, not the %3 Hz default")
				.arg(shown).arg(loaded.getBaseFreq()).arg(DefaultBaseFreq)));

		// The consequence on the pitch side: this keymap's own base key, through
		// the same Microtuner a track reads its frequencies from.
		Song* song = Engine::getSong();
		song->clearProject();
		installNegativeDegreeFixture(song, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11});
		song->setKeymap(0, std::make_shared<Keymap>(loaded.getDescription(), loaded.getMap(),
			loaded.getFirstKey(), loaded.getLastKey(), loaded.getMiddleKey(),
			loaded.getBaseKey(), loaded.getBaseFreq()));
		float pitch = 0.0f;
		{
			Microtuner microtuner;
			pitch = microtuner.keyToFreq(69, 69);
		}
		song->clearProject();
		QVERIFY2(closeTo(pitch, DefaultBaseFreq),
			qPrintable(QStringLiteral("base_freq %1 makes the keymap's base key %2 Hz")
				.arg(shown).arg(pitch)));
	}

	//! The recorded undo step restores the Scale/Keymap the table was BUILT from,
	//! not just the frequencies: stateJson() carries the table alone, so without
	//! this mts.get_state kept reporting the scale an undone load had installed.
	void undoOfALoadScaleAlsoUndoesTheScaleItInstalled()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		SessionTuning* tuning = SessionTuning::instance();
		tuning->reset();

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		// Its OWN scale file, so the description this slot installs cannot be
		// the one an earlier slot left behind: the undo must restore whatever was
		// reported BEFORE the load, whatever that was.
		const QString path = dir.filePath(QStringLiteral("theory-undo.scl"));
		QFile file(path);
		QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
		file.write("! theory-undo.scl\nthe scale this slot installs\n2\n1/1\n9/8\n");
		file.close();

		const QString reportedBefore = run(QStringLiteral("mts.get_state")).result
			.value(QStringLiteral("scale")).toString();
		const ControlResult loaded = run(QStringLiteral("mts.load_scale"),
			QJsonObject{{QStringLiteral("path"), path}});
		QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
		const QString installed = run(QStringLiteral("mts.get_state")).result
			.value(QStringLiteral("scale")).toString();
		QCOMPARE(installed, QStringLiteral("the scale this slot installs"));

		REV_UNDO_OR_FAIL();
		QVERIFY2(run(QStringLiteral("mts.get_state")).result
				.value(QStringLiteral("scale")).toString() == reportedBefore,
			qPrintable(QStringLiteral("control.undo restored the table but mts.get_state "
				"still reports '%1' instead of the pre-load '%2'")
				.arg(installed, reportedBefore)));
		tuning->reset();
	}

	void localMtsTuningDumpRequestPreservesScaleName()
	{
		MtsClientPtr client(MTS_RegisterClient(), &MTS_DeregisterClient);
		QVERIFY(client != nullptr);
		seedLocalMtsScale(client.get());
		const QByteArray name(MTS_GetScaleName(client.get()));
		QCOMPARE(name, QByteArrayLiteral("Test scale"));

		sendLocalMtsTuningDumpRequest(client.get());

		QCOMPARE(QByteArray(MTS_GetScaleName(client.get())), name);
	}

	void localMtsFrequencyToNoteMapsNanToFallback()
	{
		MtsClientPtr client(MTS_RegisterClient(), &MTS_DeregisterClient);
		QVERIFY(client != nullptr);
		const double nan = std::numeric_limits<double>::quiet_NaN();
		const char expected = MTS_FrequencyToNote(nullptr, nan, -1);
		QCOMPARE(expected, static_cast<char>(60));

		QCOMPARE(MTS_FrequencyToNote(client.get(), nan, -1), expected);

		signed char channel = -1;
		QCOMPARE(MTS_FrequencyToNoteAndChannel(client.get(), nan, &channel), expected);
		QCOMPARE(channel, static_cast<signed char>(0));
	}

	//! cluster new-p14-143: MTS_FilterNote(true, note, -1) means "ignore this
	//! note on all MIDI channels", so a client asking about channel 0 - a
	//! channel inside the multi-channel tuning system - is still told to
	//! filter it. Before the fix the multi-channel filter was the only one
	//! consulted there and the note was allowed through.
	void localMtsAllChannelFilterSurvivesMultiChannelTuning()
	{
		FakeMtsMaster master;
		master.filterEveryChannel(60);
		master.enableMultiChannelTuning(0);

		MTSClient client;
		QVERIFY(localMtsShouldFilterNote(&client, 60, 0));
		QVERIFY(!localMtsShouldFilterNote(&client, 59, 0));
	}

	//! The same hole in its per-channel form: MTS_FilterNote(true, 61, 0).
	void localMtsChannelFilterSurvivesMultiChannelTuning()
	{
		FakeMtsMaster master;
		master.filterChannel(61, 0);
		master.enableMultiChannelTuning(0);

		MTSClient client;
		QVERIFY(localMtsShouldFilterNote(&client, 61, 0));
		QVERIFY(!localMtsShouldFilterNote(&client, 61, 1));
	}

	//! The multi-channel filter set keeps working beside the general one.
	void localMtsMultiChannelFilterStillApplies()
	{
		FakeMtsMaster master;
		master.filterMultiChannel(62, 0);
		master.filterEveryChannel(60);
		master.enableMultiChannelTuning(0);

		MTSClient client;
		QVERIFY(localMtsShouldFilterNote(&client, 62, 0));
		QVERIFY(localMtsShouldFilterNote(&client, 60, 0));
		QVERIFY(!localMtsShouldFilterNote(&client, 62, 1));
	}

	void localMtsUnfilteredNoteIsAllowed()
	{
		FakeMtsMaster master;
		master.enableMultiChannelTuning(0);

		MTSClient client;
		QVERIFY(!localMtsShouldFilterNote(&client, 60, 0));
		QVERIFY(!localMtsShouldFilterNote(&client, 60, 1));
	}

	//! Without multi-channel tuning the general filter was consulted all
	//! along; that path must not change.
	void localMtsAllChannelFilterAppliesWithoutMultiChannelTuning()
	{
		FakeMtsMaster master;
		master.filterEveryChannel(60);

		MTSClient client;
		QVERIFY(localMtsShouldFilterNote(&client, 60, 0));
		QVERIFY(localMtsShouldFilterNote(&client, 60, 15));
		QVERIFY(!localMtsShouldFilterNote(&client, 61, 0));
	}

	//! Frequency-to-note: note 60's own frequency must not map back to note 60
	//! while 60 is filtered on every channel and multi-channel tuning is on.
	//! Notes 59 and 61 are equidistant, and the search breaks that tie upwards.
	void localMtsFrequencyToNoteSkipsAllChannelFilteredNote()
	{
		FakeMtsMaster master;
		master.filterEveryChannel(60);
		master.enableMultiChannelTuning(0);

		MTSClient client;
		QCOMPARE(static_cast<int>(localMtsFrequencyToNote(&client, master.multiChannelFrequency(60, 0), 0)), 61);
	}

	//! The multi-channel filter keeps excluding notes from that same search.
	void localMtsFrequencyToNoteSkipsMultiChannelFilteredNote()
	{
		FakeMtsMaster master;
		master.filterMultiChannel(60, 0);
		master.enableMultiChannelTuning(0);

		MTSClient client;
		QCOMPARE(static_cast<int>(localMtsFrequencyToNote(&client, master.multiChannelFrequency(60, 0), 0)), 61);
	}

	//! The channel-reporting overload walks every multi-channel pair, so the
	//! all-channel filter has to exclude the (channel 0, note 60) pair there.
	void localMtsFrequencyToNoteAndChannelSkipsAllChannelFilteredNote()
	{
		FakeMtsMaster master;
		master.filterEveryChannel(60);
		master.enableMultiChannelTuning(0);

		MTSClient client;
		signed char channel = -1;
		const char note = localMtsFrequencyToNoteAndChannel(&client,
			master.multiChannelFrequency(60, 0), &channel);
		QCOMPARE(static_cast<int>(note), 61);
		QCOMPARE(static_cast<int>(channel), 0);
	}

	void localMtsFrequencyToNoteSkipsAllChannelFilteredNoteWithoutMultiChannelTuning()
	{
		FakeMtsMaster master;
		master.filterEveryChannel(60);

		MTSClient client;
		QCOMPARE(static_cast<int>(localMtsFrequencyToNote(&client, master.frequency(60), 0)), 61);
	}

	//! A client that supplies no channel (-1) has always taken the general
	//! filter; the frequency of a filtered note still maps to its neighbour.
	void localMtsFrequencyToNoteSkipsFilteredNoteWhenChannelIsUnknown()
	{
		FakeMtsMaster master;
		master.filterEveryChannel(60);

		MTSClient client;
		QCOMPARE(static_cast<int>(localMtsFrequencyToNote(&client, master.frequency(60),
			static_cast<signed char>(-1))), 61);
	}

	void localMtsTuningDumpRequestPreservesMapMetadata()
	{
		MtsClientPtr client(MTS_RegisterClient(), &MTS_DeregisterClient);
		QVERIFY(client != nullptr);
		seedLocalMtsScale(client.get());
		QCOMPARE(MTS_GetMapSize(client.get()), static_cast<signed char>(12));
		QCOMPARE(MTS_GetMapStartKey(client.get()), static_cast<signed char>(60));
		const double frequency = MTS_NoteToFrequency(client.get(), 0, 0);
		const double expectedFrequency = 440.0 * std::pow(2.0, (0.01 - 69.0) / 12.0);
		QVERIFY(std::abs(frequency - expectedFrequency) < expectedFrequency * 1e-12);

		sendLocalMtsTuningDumpRequest(client.get());

		QCOMPARE(MTS_GetMapSize(client.get()), static_cast<signed char>(12));
		QCOMPARE(MTS_GetMapStartKey(client.get()), static_cast<signed char>(60));
		QCOMPARE(MTS_NoteToFrequency(client.get(), 0, 0), frequency);
	}

	//! A bulk entry marked "no change" (7F 7F 7F, packed 0x1FFFFF) retains the
	//! note's tuning. The parser compared the packed 21-bit value with 16383 (the
	//! fraction mask), so every no-change entry retuned its note to semitone 127
	//! plus a full-semitone fraction - MIDI 128's frequency (cluster 5090).
	void localMtsBulkNoChangeEntryKeepsTheCurrentTuning()
	{
		MtsClientPtr client(MTS_RegisterClient(), &MTS_DeregisterClient);
		QVERIFY(client != nullptr);

		// Phase 1: note 60 moves to MIDI 69 (440 Hz); every other entry says
		// "no change", which on a fresh table must leave 12-TET standing.
		sendLocalMts(client.get(), localMtsBulkTuningDump(mtsNoChangeEntry, {{60, 69 << 14}}));
		const double moved = MTS_NoteToFrequency(client.get(), 60, 0);
		std::fprintf(stdout, "MTS5090_EVIDENCE bulk note60=%.4f Hz\n", moved);
		QVERIFY2(sameFrequency(moved, 440.0),
			qPrintable(QStringLiteral("a bulk entry with a real value did not retune note "
				"60 to 440 Hz: got %1 Hz").arg(moved)));

		const int untouched[] = {0, 61, 69, 126, 127};
		for (const int note : untouched)
		{
			const double expected = twelveTetFrequency(note);
			const double seen = MTS_NoteToFrequency(client.get(), static_cast<char>(note), 0);
			QVERIFY2(sameFrequency(seen, expected),
				qPrintable(QStringLiteral("a 'no change' bulk entry moved note %1: got "
					"%2 Hz, the note was tuned to %3 Hz")
					.arg(note).arg(seen, 0, 'f', 4).arg(expected, 0, 'f', 4)));
		}

		// Phase 2: "no change" retains the tuning a previous dump installed, so an
		// all-no-change dump must leave note 60 at 440 Hz instead of resetting it.
		sendLocalMts(client.get(), localMtsBulkTuningDump(mtsNoChangeEntry));
		const double retained = MTS_NoteToFrequency(client.get(), 60, 0);
		std::fprintf(stdout, "MTS5090_EVIDENCE bulk retained note60=%.4f Hz\n", retained);
		QVERIFY2(sameFrequency(retained, 440.0),
			qPrintable(QStringLiteral("an all-'no change' bulk dump did not retain the "
				"previous tuning of note 60: got %1 Hz, expected 440 Hz")
				.arg(retained, 0, 'f', 4)));
	}

	//! The same sentinel reaches updateTuning() through the single-note dump
	//! (format 2): 7F 7F 7F in its frequency field must change nothing.
	void localMtsSingleNoChangeEntryKeepsTheCurrentTuning()
	{
		MtsClientPtr client(MTS_RegisterClient(), &MTS_DeregisterClient);
		QVERIFY(client != nullptr);

		sendLocalMts(client.get(), localMtsSingleTuningDump(61, mtsNoChangeEntry));
		const double seen = MTS_NoteToFrequency(client.get(), 61, 0);
		std::fprintf(stdout, "MTS5090_EVIDENCE single note61=%.4f Hz\n", seen);
		QVERIFY2(sameFrequency(seen, twelveTetFrequency(61)),
			qPrintable(QStringLiteral("a 'no change' single-note entry moved note 61: "
				"got %1 Hz, expected %2 Hz")
				.arg(seen, 0, 'f', 4).arg(twelveTetFrequency(61), 0, 'f', 4)));

		// Note 127 is the one entry the old guard tried to exempt; 7F 7F 7F on it is
		// 127|0x1FFFFF, never 16383, so it was retuned like every other sentinel.
		sendLocalMts(client.get(), localMtsSingleTuningDump(127, mtsNoChangeEntry));
		QVERIFY2(sameFrequency(MTS_NoteToFrequency(client.get(), 127, 0), twelveTetFrequency(127)),
			qPrintable(QStringLiteral("a 'no change' single-note entry moved note 127")));

		// The other path into updateTuning still applies a real value.
		sendLocalMts(client.get(), localMtsSingleTuningDump(62, 60 << 14));
		QVERIFY2(sameFrequency(MTS_NoteToFrequency(client.get(), 62, 0), twelveTetFrequency(60)),
			qPrintable(QStringLiteral("a single-note entry with a real value did not retune "
				"note 62 to MIDI 60's frequency")));
	}

	//! 7F 7F 7E is the highest frequency the format can name, not the sentinel:
	//! the fix must not swallow its neighbours.
	void localMtsHighestTuningEntryIsStillApplied()
	{
		MtsClientPtr client(MTS_RegisterClient(), &MTS_DeregisterClient);
		QVERIFY(client != nullptr);
		const double expected = 440.0 * std::pow(2.0, ((127.0 + 16382.0 / 16383.0) - 69.0) / 12.0);

		sendLocalMts(client.get(), localMtsBulkTuningDump(mtsHighestEntry));
		QVERIFY2(sameFrequency(MTS_NoteToFrequency(client.get(), 60, 0), expected),
			qPrintable(QStringLiteral("the highest bulk entry (7F 7F 7E) was not applied to "
				"note 60: got %1 Hz, expected %2 Hz")
				.arg(MTS_NoteToFrequency(client.get(), 60, 0), 0, 'f', 4)
				.arg(expected, 0, 'f', 4)));

		sendLocalMts(client.get(), localMtsSingleTuningDump(61, mtsHighestEntry));
		QVERIFY2(sameFrequency(MTS_NoteToFrequency(client.get(), 61, 0), expected),
			qPrintable(QStringLiteral("the highest single-note entry (7F 7F 7E) was not "
				"applied to note 61")));
	}

	//! This box has no libMTS.so: arming is a typed REFUSAL that writes nothing
	//! and names the library; the installed-library branch stays runnable.
	void masterSetReportsItsOwnMtsEspState()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		const int depthBefore = Engine::projectJournal()->undoDepth();
		if (SessionTuning::mtsEspLibraryPresent())
		{
			const ControlResult armed = run(QStringLiteral("mts.master_set"),
				QJsonObject{{QStringLiteral("enabled"), true}});
			QVERIFY2(armed.ok, qPrintable(armed.errorMessage));
			QCOMPARE(run(QStringLiteral("mts.get_state")).result
				.value(QStringLiteral("mts_library")).toString(), QStringLiteral("present"));
			QVERIFY(run(QStringLiteral("mts.get_state")).result
				.value(QStringLiteral("mts_master")).toBool());
			const ControlResult disarmed = run(QStringLiteral("mts.master_set"),
				QJsonObject{{QStringLiteral("enabled"), false}});
			QVERIFY(disarmed.ok);
			QVERIFY(!run(QStringLiteral("mts.get_state")).result
				.value(QStringLiteral("mts_master")).toBool());
			// A repeated disarm changes nothing and takes no undo step, so ONE undo
			// must reach the real disarm above and bring the master back.
			const ControlResult repeated = run(QStringLiteral("mts.master_set"),
				QJsonObject{{QStringLiteral("enabled"), false}});
			QVERIFY2(repeated.ok, qPrintable(repeated.errorMessage));
			REV_UNDO_OR_FAIL();
			QVERIFY(run(QStringLiteral("mts.get_state")).result
				.value(QStringLiteral("mts_master")).toBool());
			return;
		}

		const ControlResult armed = run(QStringLiteral("mts.master_set"),
			QJsonObject{{QStringLiteral("enabled"), true}});
		QVERIFY2(!armed.ok, "arming the MTS-ESP master succeeded with no MTS-ESP "
			"library installed - the wrapper's calls would be inert no-ops");
		QCOMPARE(armed.errorKind, ControlErrorKind::Refused);
		QVERIFY2(armed.errorMessage.contains(QStringLiteral("libMTS.so")),
			qPrintable(QStringLiteral("the refusal must name the library: %1")
				.arg(armed.errorMessage)));
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore);
		const QJsonObject state = run(QStringLiteral("mts.get_state")).result;
		QCOMPARE(state.value(QStringLiteral("mts_library")).toString(),
			QStringLiteral("absent"));
		QVERIFY(!state.value(QStringLiteral("mts_master")).toBool());
		std::fprintf(stdout, "MTS712_EVIDENCE mts master arm refused: %s\n",
			qPrintable(armed.errorMessage));

		// Disarming what was never armed is idempotent, and a value the flag already
		// has changes nothing, so it takes NO undo step - the refused arm above
		// recorded none either.
		const ControlResult disarmed = run(QStringLiteral("mts.master_set"),
			QJsonObject{{QStringLiteral("enabled"), false}});
		QVERIFY2(disarmed.ok, qPrintable(disarmed.errorMessage));
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore);
	}

	//! The armed-master lifecycle over unmapped keys (new-p17-169, r2): with
	//! the controllable backend PRESENT (ForcedMtsEspPresence), arming over a
	//! whole table succeeds; loading a holed table while armed brings the
	//! master down (state must not claim publication of a table clients never
	//! received); undoing that mutation restores BOTH the whole table and the
	//! armed master; redoing it reproduces the disarmed state; and arming
	//! directly over the holed table is refused naming the unmapped keys.
	//! Every transition is asserted on this host - no library-present branch.
	void masterSetRefusesTableWithUnmappedKeys()
	{
		const ForcedMtsEspPresence forced;
		QVERIFY2(SessionTuning::mtsEspLibraryPresent(),
			"the controllable-backend seam did not force presence");
		Song* song = Engine::getSong();
		song->clearProject();
		const ControlResult disarmed = run(QStringLiteral("mts.master_set"),
			QJsonObject{{QStringLiteral("enabled"), false}});
		QVERIFY2(disarmed.ok, qPrintable(disarmed.errorMessage));
		QVERIFY(!masterArmed());

		const ControlResult whole = run(QStringLiteral("mts.set_tuning"),
			QJsonObject{{QStringLiteral("frequencies"),
					frequenciesOf(SessionTuning::TableSize, 440.0)},
				{QStringLiteral("source"), QStringLiteral("whole-table fixture")}});
		QVERIFY2(whole.ok, qPrintable(whole.errorMessage));
		QCOMPARE(unmappedKeyCount(), 0);

		const ControlResult armed = run(QStringLiteral("mts.master_set"),
			QJsonObject{{QStringLiteral("enabled"), true}});
		QVERIFY2(armed.ok, qPrintable(armed.errorMessage));
		QVERIFY2(masterArmed(), "arming over a whole table did not arm the master");

		const ControlResult holed = run(QStringLiteral("mts.set_tuning"),
			QJsonObject{{QStringLiteral("frequencies"), holedFrequencies()},
				{QStringLiteral("source"), QStringLiteral("holed-while-armed fixture")}});
		QVERIFY2(holed.ok, qPrintable(holed.errorMessage));
		QCOMPARE(unmappedKeyCount(), 1);
		QVERIFY2(!masterArmed(),
			"mts_master still claims publication after a holed table replaced "
			"the published one");

		const ControlResult records = run(QStringLiteral("control.transactions"));
		QVERIFY(records.ok);
		const QJsonArray transactions = records.result.value(QStringLiteral("transactions")).toArray();
		QVERIFY(!transactions.isEmpty());
		const QJsonObject inverse = transactions.last().toObject().value(QStringLiteral("inverse")).toObject();
		QCOMPARE(inverse.value(QStringLiteral("op")).toString(), QStringLiteral("control.undo"));
		QVERIFY(inverse.value(QStringLiteral("args")).toObject().isEmpty());

		REV_UNDO_OR_FAIL();
		QCOMPARE(unmappedKeyCount(), 0);
		QVERIFY2(masterArmed(),
			"undoing the holed load restored the table but not the master "
			"publication it had automatically disarmed");

		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QCOMPARE(unmappedKeyCount(), 1);
		QVERIFY2(!masterArmed(),
			"redoing the holed load did not reproduce the disarmed state");

		QString error;
		QVERIFY2(!SessionTuning::instance()->setMtsMaster(true, &error),
			"arming the MTS-ESP master succeeded over a table with an unmapped key");
		QVERIFY2(error.contains(QStringLiteral("unmapped")), qPrintable(error));
		QVERIFY(!SessionTuning::instance()->mtsMasterEnabled());

		const ControlResult reset = run(QStringLiteral("mts.reset"));
		QVERIFY2(reset.ok, qPrintable(reset.errorMessage));
		const ControlResult down = run(QStringLiteral("mts.master_set"),
			QJsonObject{{QStringLiteral("enabled"), false}});
		QVERIFY2(down.ok, qPrintable(down.errorMessage));
	}

	//! A repeated mts.master_set changes nothing and must not sit on the undo
	//! stack: the real table edit before it is the step control.undo unwinds.
	void repeatedMasterSetLeavesTheRealEditForUndo()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		const ControlResult firstDisarm = run(QStringLiteral("mts.master_set"),
			QJsonObject{{QStringLiteral("enabled"), false}});
		QVERIFY2(firstDisarm.ok, qPrintable(firstDisarm.errorMessage));
		const int depthBefore = Engine::projectJournal()->undoDepth();
		const QJsonObject before = snapshotState(run(QStringLiteral("mts.get_state")).result);

		const ControlResult noted = run(QStringLiteral("mts.set_note"),
			QJsonObject{{QStringLiteral("note"), 60}, {QStringLiteral("frequency"), 432.0},
				{QStringLiteral("source"), QStringLiteral("repeated-master-set")}});
		QVERIFY2(noted.ok, qPrintable(noted.errorMessage));
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore + 1);

		const ControlResult repeated = run(QStringLiteral("mts.master_set"),
			QJsonObject{{QStringLiteral("enabled"), false}});
		QVERIFY2(repeated.ok, qPrintable(repeated.errorMessage));
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore + 1);

		REV_UNDO_OR_FAIL();
		int mismatchKey = 0;
		const QJsonObject undone = snapshotState(run(QStringLiteral("mts.get_state")).result);
		QVERIFY2(sameTable(before, undone, &mismatchKey),
			qPrintable(QStringLiteral("control.undo unwound the repeated mts.master_set "
				"instead of the set_note before it (first difference: %1)").arg(mismatchKey)));
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore);
	}

	//! A null buffer with len 0, -5 or 1 must be ignored: the local client keeps its scale.
	void localMtsParseIgnoresNullUnsignedBuffer()
	{
		MtsClientPtr client(MTS_RegisterClient(), &MTS_DeregisterClient);
		QVERIFY(client != nullptr);
		seedLocalMtsScale(client.get());
		const QByteArray name(MTS_GetScaleName(client.get()));
		QCOMPARE(name, QByteArrayLiteral("Test scale"));
		const signed char mapSize = MTS_GetMapSize(client.get());
		const signed char mapStartKey = MTS_GetMapStartKey(client.get());
		const double frequency = MTS_NoteToFrequency(client.get(), 60, 0);

		MTS_ParseMIDIDataU(client.get(), nullptr, 0);
		MTS_ParseMIDIDataU(client.get(), nullptr, -5);
		MTS_ParseMIDIDataU(client.get(), nullptr, 1);
		QCOMPARE(QByteArray(MTS_GetScaleName(client.get())), name);
		QCOMPARE(MTS_GetMapSize(client.get()), mapSize);
		QCOMPARE(MTS_GetMapStartKey(client.get()), mapStartKey);
		QCOMPARE(MTS_NoteToFrequency(client.get(), 60, 0), frequency);

		seedLocalMtsScale(client.get());
		QCOMPARE(QByteArray(MTS_GetScaleName(client.get())), name);
		QCOMPARE(MTS_NoteToFrequency(client.get(), 60, 0), frequency);
	}

	//! Cluster 2287-port: the two-byte scale/octave parser accumulates
	//! sysex_value across all 12 detune pairs without clearing it, so pairs
	//! after the first read garbage (and signed-overflow UB). Each pair must
	//! decode independently, in both format 6 and format 9.
	void localMtsTwoByteScaleOctaveDoesNotAccumulateAcrossNotes()
	{
		MtsClientPtr client(MTS_RegisterClient(), &MTS_DeregisterClient);
		QVERIFY(client != nullptr);

		std::vector<double> detunes(12, 0.0);
		detunes[0] = 0.0;
		detunes[1] = 0.5;
		detunes[2] = -0.5;
		detunes[3] = 0.25;
		detunes[11] = -1.0;

		sendLocalMts(client.get(), localMtsScaleOctaveTwoByteDump(detunes));

		for (int pitchClass = 0; pitchClass < 12; ++pitchClass)
		{
			const double expected = 440.0 * std::pow(2.0,
				((pitchClass + decodedTwoByteDetune(detunes[pitchClass])) - 69.0) / 12.0);
			const int note = pitchClass;
			const double seen = MTS_NoteToFrequency(client.get(), static_cast<char>(note), 0);
			QVERIFY2(sameFrequency(seen, expected),
				qPrintable(QStringLiteral("format 6 pitch class %1: got %2 Hz, expected %3 Hz "
					"(detune %4)")
					.arg(pitchClass).arg(seen, 0, 'f', 4).arg(expected, 0, 'f', 4)
					.arg(detunes[pitchClass])));
		}
		const double expectedOctave = 440.0 * std::pow(2.0,
			((60 + decodedTwoByteDetune(detunes[0])) - 69.0) / 12.0);
		QVERIFY2(sameFrequency(MTS_NoteToFrequency(client.get(), 60, 0), expectedOctave),
			qPrintable(QStringLiteral("format 6 note 60: got %1 Hz, expected %2 Hz")
				.arg(MTS_NoteToFrequency(client.get(), 60, 0), 0, 'f', 4)
				.arg(expectedOctave, 0, 'f', 4)));

		MtsClientPtr extClient(MTS_RegisterClient(), &MTS_DeregisterClient);
		QVERIFY(extClient != nullptr);
		sendLocalMts(extClient.get(), localMtsScaleOctaveTwoByteExtDump(detunes));
		for (int pitchClass = 0; pitchClass < 12; ++pitchClass)
		{
			const double expected = 440.0 * std::pow(2.0,
				((pitchClass + decodedTwoByteDetune(detunes[pitchClass])) - 69.0) / 12.0);
			const double seen = MTS_NoteToFrequency(
				extClient.get(), static_cast<char>(pitchClass), 0);
			QVERIFY2(sameFrequency(seen, expected),
				qPrintable(QStringLiteral("format 9 pitch class %1: got %2 Hz, expected %3 Hz")
					.arg(pitchClass).arg(seen, 0, 'f', 4).arg(expected, 0, 'f', 4)));
		}
	}

	//! A null signed buffer with len 3 must be ignored: no MTS sysex is recorded.
	void localMtsParseIgnoresNullSignedBuffer()
	{
		MtsClientPtr client(MTS_RegisterClient(), &MTS_DeregisterClient);
		QVERIFY(client != nullptr);
		QCOMPARE(MTS_HasReceivedMTSSysEx(client.get()), false);
		QCOMPARE(QByteArray(MTS_GetScaleName(client.get())), QByteArrayLiteral("12-TET"));

		MTS_ParseMIDIData(client.get(), nullptr, 3);
		QCOMPARE(MTS_HasReceivedMTSSysEx(client.get()), false);
		QCOMPARE(QByteArray(MTS_GetScaleName(client.get())), QByteArrayLiteral("12-TET"));

		seedLocalMtsScale(client.get());
		QCOMPARE(QByteArray(MTS_GetScaleName(client.get())), QByteArrayLiteral("Test scale"));
		QCOMPARE(MTS_HasReceivedMTSSysEx(client.get()), true);
	}
};

QTEST_GUILESS_MAIN(SessionTuningTest)
#include "SessionTuningTest.moc"
