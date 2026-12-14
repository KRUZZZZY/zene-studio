/*
 * DrumSynth.cpp - DrumSynth DS file renderer
 *
 * Copyright (c) 1998-2000 Paul Kellett (mda-vst.com)
 * Copyright (c) 2007 Paul Giblock <drfaygo/at/gmail.com>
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

#include "DrumSynth.h"

#include <QFile>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <new>
#include <sstream>
#include <string>

#include "lmms_math.h"

#ifdef _MSC_VER
// not #if LMMS_BUILD_WIN32 because we have strncasecmp in mingw
#define strcasecmp _stricmp
#endif // _MSC_VER

namespace lmms {

using namespace std;

namespace {

bool checkedWaveSampleCount(int channels, long length, std::size_t& sampleCount)
{
	if (channels <= 0 || length <= 0) { return false; }
	if (static_cast<unsigned long long>(length) > numeric_limits<std::size_t>::max()) { return false; }
	const auto channelCount = static_cast<std::size_t>(channels);
	const auto frameCount = static_cast<std::size_t>(length);
	const auto maxSamplesByBytes = numeric_limits<std::size_t>::max() / sizeof(int16_t);
	if (frameCount > static_cast<std::size_t>(numeric_limits<long>::max()) / channelCount
		|| frameCount > maxSamplesByBytes / channelCount)
	{
		return false;
	}
	sampleCount = channelCount * frameCount;
	return true;
}

} // namespace

// const int     Fs    =  44100;
const int MAX = 0;
const int ENV = 1;
const int PNT = 2;
const int dENV = 3;
const int NEXTT = 4;

// Bah, I'll move these into the class once I separate DrumsynthFile from DrumSynth
// llama
//
// The parser state is thread local: a .ds file can be parsed while another thread
// parses one too, and the render state of one parse must not leak into the other.
thread_local float envpts[8][3][32];	 // envelope/time-level/point
thread_local float envData[8][6];	 // envelope running status
thread_local int chkOn[8], sliLev[8]; // section on/off and level
thread_local float timestretch;		 // overall time scaling
thread_local short DD[1200], clippoint;
thread_local float DF[1200];
thread_local float phi[1200];

thread_local long wavewords, wavemode = 0;
thread_local float mem_t = 1.0f, mem_o = 1.0f, mem_n = 1.0f, mem_b = 1.0f, mem_tune = 1.0f, mem_time = 1.0f;

// The renderer holds an open envelope end for this long, in 44.1 kHz samples. The longest envelope in the
// shipped library is 438020 samples (data/samples/drumsynth/misc/verylong.ds), so no real sample reaches it.
constexpr float maxEnvelopeHold = 442000.f;
// The largest stretch factor the parser allows; Stretch is clamped to 1000%.
constexpr float maxStretch = 10.f;

int DrumSynth::LongestEnv()
{
	float l = 0.f;

	for (long e = 1; e < 7; e++) // 3
	{
		long eon = e - 1;
		if (eon > 2)
		{
			eon = eon - 1;
		}
		long p = 0;
		while (envpts[e][0][p + 1] >= 0.f)
		{
			p++;
		}
		envData[e][MAX] = envpts[e][0][p] * timestretch;
		if (chkOn[eon] == 1 && envData[e][MAX] > l)
		{
			l = envData[e][MAX];
		}
	}
	// l *= timestretch;

	constexpr int blockLength = 1200;
	constexpr int baseLength = 2 * blockLength;
	constexpr int maxSteps = (numeric_limits<int>::max() - baseLength) / blockLength;
	const float steps = l / blockLength;
	if (!std::isfinite(steps) || steps >= static_cast<float>(maxSteps) + 1.0f) { return 0; }
	return baseLength + (blockLength * static_cast<int>(steps));
}

float DrumSynth::LoudestEnv()
{
	float loudest = 0.f;
	int i = 0;

	while (i < 5) // 2
	{
		if ((chkOn[i] == 1) && (sliLev[i] > loudest))
		{
			loudest = static_cast<float>(sliLev[i]);
		}
		i++;
	}
	return loudest * loudest;
}

void DrumSynth::UpdateEnv(int e, long t)
{
	// 0.2's added
	envData[e][NEXTT] = envpts[e][0][static_cast<long>(envData[e][PNT] + 1.f)] * timestretch; // get next point
	if (envData[e][NEXTT] < 0)
	{
		envData[e][NEXTT] = maxEnvelopeHold * timestretch; // if end point, hold
	}
	envData[e][ENV] = envpts[e][1][static_cast<long>(envData[e][PNT] + 0.f)] * 0.01f;		  // this level
	float endEnv = envpts[e][1][static_cast<long>(envData[e][PNT] + 1.f)] * 0.01f;			  // next level
	float dT = envData[e][NEXTT] - static_cast<float>(t);
	if (dT < 1.0)
	{
		dT = 1.0;
	}
	envData[e][dENV] = (endEnv - envData[e][ENV]) / dT;
	envData[e][PNT] = envData[e][PNT] + 1.0f;
}

// Each envelope row has 32 points; the last slot is reserved for the end-of-envelope sentinel.
constexpr int maxEnvelopePoints = 31;

// Stores one parsed envelope value. Points past the capacity are dropped, and malformed, empty or overlong
// tokens become 0. sscanf returns EOF (not 0) for an empty token, so only exactly one conversion is accepted.
static void storeEnvelopeValue(int env, int row, int point, const char* token, bool tokenTooLong)
{
	if (point >= maxEnvelopePoints)
	{
		return;
	}
	if (tokenTooLong || sscanf(token, "%f", &envpts[env][row][point]) != 1 || !std::isfinite(envpts[env][row][point]))
	{
		envpts[env][row][point] = 0.f;
	}
}

void DrumSynth::GetEnv(int env, const char* sec, const char* key, QString ini)
{
	char en[256], s[8];
	int i = 0, o = 0, ep = 0;
	bool tokenTooLong = false;
	GetPrivateProfileString(sec, key, "0,0 100,0", en, sizeof(en), ini);

	// be safe!
	en[255] = 0;
	s[0] = 0;

	// The parse state is thread local and outlives one file, so a row must not keep the points
	// of an earlier one. Every point this envelope carries is written below; a point it does
	// not carry stays at zero instead of the value the previous file left there.
	std::fill(std::begin(envpts[env][0]), std::end(envpts[env][0]), 0.f);
	std::fill(std::begin(envpts[env][1]), std::end(envpts[env][1]), 0.f);

	while (en[i] != 0)
	{
		if (en[i] == ',')
		{
			storeEnvelopeValue(env, 0, ep, s, tokenTooLong);
			o = 0;
			s[0] = 0;
			tokenTooLong = false;
		}
		else if (en[i] == ' ')
		{
			storeEnvelopeValue(env, 1, ep, s, tokenTooLong);
			o = 0;
			s[0] = 0;
			tokenTooLong = false;
			if (ep < maxEnvelopePoints)
			{
				ep++;
			}
		}
		else
		{
			if (o < static_cast<int>(sizeof(s)) - 1)
			{
				s[o] = en[i];
				o++;
				s[o] = 0;
			}
			else
			{
				tokenTooLong = true;
			}
		}
		i++;
	}
	storeEnvelopeValue(env, 1, ep, s, tokenTooLong);
	// ep saturates at the last usable point, so the sentinel always fits in its row
	const int lastPoint = std::min(ep, maxEnvelopePoints - 1);
	envpts[env][0][lastPoint + 1] = -1;

	envData[env][MAX] = envpts[env][0][lastPoint];
}

float DrumSynth::waveform(float ph, int form)
{
	// sine
	if (form == 0) { return std::sin(ph); }
	// sine^2
	if (form == 1) { return std::abs(2.f * std::sin(0.5f * ph)) - 1.f; }
	// sawtooth with range [0, 1], used to generate triangle, sawtooth, and square
	auto saw01 = absFraction(ph / (2 * std::numbers::pi_v<float>));
	// triangle
	if (form == 2) { return 1.f - 4.f * std::abs(saw01 - 0.5f); }
	// sawtooth
	if (form == 3) { return 2.f * saw01 - 1.f; }
	// square
	return (saw01 < 0.5f) ? 1.f : -1.f;
}

// The tone envelope can end at time zero, which leaves no positive duration to divide by.
static float durationOrOneSample(float duration)
{
	return duration == 0.f ? 1.f : duration;
}

// A tone without a positive envelope duration has no sweep to run, so it keeps its start frequency.
static float tonePhaseAtSample(float start, float difference, long sample, float duration)
{
	if (duration <= 0.f) { return start; }
	return start + (sample / duration) * difference;
}

std::size_t DrumSynth::GetPrivateProfileString(const char* sec,
	const char* key, const char* def, char* buffer, std::size_t size,
	QString file)
{
	const auto maxlen = std::max(std::size_t{1}, size) - 1; // TODO C++26: Use std::sub_sat(size, 1)
	stringstream is;
	bool inSection = false;
	// The lines are read into a dynamically sized string: a fixed buffer sets the
	// stream's failure state on an over-long line, which ends the scan and leaves
	// the settings behind it at their defaults without any error.
	std::string line;

	// Use QFile to handle unicode file name on Windows
	// Previously we used ifstream directly
	QFile f(file);
	f.open(QIODevice::ReadOnly);
	QByteArray dat = f.readAll().constData();
	is.str(string(dat.constData(), dat.size()));

	// If buffer[0] isn't overwritten after reading file, default value
	// `def` will be used.
	std::memset(buffer, '\0', size);

	while (is.good())
	{
		if (!inSection)
		{
			is.ignore(numeric_limits<streamsize>::max(), '[');
			if (!is.eof())
			{
				std::string section;
				std::getline(is, section, ']');
				if (!strcasecmp(section.c_str(), sec)) { inSection = true; }
			}
		}
		else if (!is.eof())
		{
			std::getline(is, line);
			if (!line.empty() && line[0] == '[') { break; }

			// Tokenise without strtok (process-wide state; unsafe across threads).
			const auto keyStart = line.find_first_not_of(" \t=");
			std::string keyToken;
			std::size_t valueStart = std::string::npos;
			if (keyStart != std::string::npos)
			{
				const auto keyEnd = line.find_first_of(" \t=", keyStart);
				if (keyEnd == std::string::npos)
				{
					keyToken = line.substr(keyStart);
				}
				else
				{
					keyToken = line.substr(keyStart, keyEnd - keyStart);
					valueStart = keyEnd + 1;
				}
			}
			// Skip leading CR/LF (matching strtok's second delimiter set).
			while (valueStart != std::string::npos && valueStart < line.size()
				&& (line[valueStart] == '\n' || line[valueStart] == '\r' || line[valueStart] == '\0'))
			{
				++valueStart;
			}
			std::string valueToken;
			if (valueStart != std::string::npos && valueStart < line.size())
			{
				const auto valueEnd = line.find_first_of("\n\r", valueStart);
				if (valueEnd == std::string::npos) { valueToken = line.substr(valueStart); }
				else { valueToken = line.substr(valueStart, valueEnd - valueStart); }
			}
			// Trim trailing whitespace from the value.
			auto last = valueToken.find_last_not_of(" \t");
			if (last == std::string::npos) { valueToken.clear(); }
			else { valueToken.erase(last + 1); }

			if (!keyToken.empty() && !strcasecmp(keyToken.c_str(), key))
			{
				if (!valueToken.empty())
				{
					std::strncpy(buffer, valueToken.c_str(), maxlen);
					buffer[maxlen] = '\0';
				}
				break;
			}
		}
	}

	// Use default value `def` if value is missing
	if (!buffer[0]) { std::strncpy(buffer, def, maxlen); }
	// Since nothing ever copies past `maxlen`, buffer must be null-terminated
	const auto len = std::strlen(buffer);
	return len;
}

int DrumSynth::GetPrivateProfileInt(const char* sec, const char* key, int def, QString file)
{
	char tmp[16];

	GetPrivateProfileString(sec, key, "", tmp, sizeof(tmp), file);
	// The conversion count of sscanf says nothing about a value that does not fit in
	// an int: that conversion overflows and its result is undefined. The value is
	// parsed with strtol, and a value outside the int range takes the default.
	char* end = nullptr;
	errno = 0;
	const long parsed = std::strtol(tmp, &end, 10);
	if (end == tmp || errno == ERANGE
		|| parsed < numeric_limits<int>::min() || parsed > numeric_limits<int>::max())
	{
		return def;
	}

	return static_cast<int>(parsed);
}

float DrumSynth::GetPrivateProfileFloat(const char* sec, const char* key, float def, QString file)
{
	char tmp[16];
	float f = 0.f;

	GetPrivateProfileString(sec, key, "", tmp, sizeof(tmp), file);
	if (sscanf(tmp, "%f", &f) != 1 || !std::isfinite(f))
	{
		f = def;
	}

	return f;
}

//  Constantly opening and scanning each file for the setting really sucks.
//  But, the original did this, and we know it works.  Will store file into
//  an associative array or something once we have a datastructure to load in to.
//  llama

// Converts a noise-band step quotient to a whole step count of at least one. A NaN quotient (a negative
// frequency makes the square root undefined) has no step and gives one. Other quotients are clamped into
// the int range before the conversion, so the cast is always defined and in-range values are unchanged.
long DrumSynth::noiseBandStepCount(double quotient)
{
	if (std::isnan(quotient)) { return 1; }
	const double clamped = std::clamp(quotient, 0.0, static_cast<double>(std::numeric_limits<int>::max() - 1));
	return 1 + static_cast<long>(clamped);
}

#ifdef LMMS_TESTING
thread_local long s_lastRenderedFramesForTesting = 0;
long DrumSynth::lastRenderedFramesForTesting() { return s_lastRenderedFramesForTesting; }
#endif

long DrumSynth::renderedFrameCount(long length, std::int64_t maxFrames)
{
	constexpr std::int64_t blockLength = 1200; // the renderer works in whole blocks
	if (maxFrames <= 0 || maxFrames >= length) { return length; }
	const std::int64_t covering = (maxFrames + blockLength - 1) / blockLength * blockLength;
	return static_cast<long>(std::min<std::int64_t>(length, covering));
}

int DrumSynth::GetDSFileSamples(QString dsfile, int16_t*& wave, int channels, sample_rate_t Fs, std::int64_t maxFrames)
{
	using namespace std::numbers;
	// input file
	char sec[32];
	char ver[32];
	char comment[256];
	int commentLen = 0;

	// generation
	long Length, tpos = 0, tplus, totmp, t, i, j;
	float x[3] = {0.f, 0.f, 0.f};
	float MasterTune;
	int MainFilter, HighPass;

	long NON, NT, TON, DiON, TDroop = 0, DStep;
	float a, b = 0.f, c = 0.f, d = 0.f, g, TT = 0.f, TL, NL, F1, F2;
	float TphiStart = 0.f, Tphi, TDroopRate, ddF, DAtten, DGain;

	long BON, BON2, BFStep, BFStep2, botmp;
	float BdF = 0.f, BdF2 = 0.f, BPhi, BPhi2, BF, BF2, BQ, BQ2, BL, BL2;

	long OON, OF1Sync = 0, OF2Sync = 0, OMode, OW1, OW2;
	float Ophi1, Ophi2, OF1, OF2, OL, Ot = 0 /*PG: init */, OBal1, OBal2, ODrive;
	float Ocf1, Ocf2, OcF, OcQ, OcA, Oc[6][2]; // overtone cymbal mode
	float Oc0 = 0.0f, Oc1 = 0.0f, Oc2 = 0.0f;

	float MFfb, MFtmp, MFres, MFin = 0.f, MFout = 0.f;
	float DownAve;
	long DownStart, DownEnd, jj;

	if (wavemode == 0) // semi-real-time adjustments if working in memory!!
	{
		mem_t = 1.0f;
		mem_o = 1.0f;
		mem_n = 1.0f;
		mem_b = 1.0f;
		mem_tune = 0.0f;
		mem_time = 1.0f;
	}

	// try to read version from input file
	std::strcpy(sec, "General");
	GetPrivateProfileString(sec, "Version", "", ver, sizeof(ver), dsfile);
	ver[9] = 0;
	if ((strcasecmp(ver, "DrumSynth") != 0) // input fail
		|| (ver[11] != '1' && ver[11] != '2'))  // version fail
	{
		return 0;
	}

	// read master parameters
	GetPrivateProfileString(sec, "Comment", "", comment, sizeof(comment), dsfile);
	while ((comment[commentLen] != 0) && (commentLen < 254))
	{
		commentLen++;
	}
	if (commentLen == 0)
	{
		comment[0] = 32;
		comment[1] = 0;
		commentLen = 1;
	}
	comment[commentLen + 1] = 0;
	commentLen++;
	if ((commentLen % 2) == 1)
	{
		commentLen++;
	}

	timestretch = .01f * mem_time * GetPrivateProfileFloat(sec, "Stretch", 100.0, dsfile);
	if (timestretch < 0.2f)
	{
		timestretch = 0.2f;
	}
	if (timestretch > maxStretch)
	{
		timestretch = maxStretch;
	}
	// the unit of envelope lengths is a sample in 44100Hz sample rate, so correct it
	timestretch *= Fs / 44100.f;

	DGain = 1.0f; // leave this here!
	DGain = fastPow10f(0.05f * GetPrivateProfileFloat(sec, "Level", 0, dsfile));

	MasterTune = GetPrivateProfileFloat(sec, "Tuning", 0.0, dsfile);
	MasterTune = std::pow(1.0594631f, MasterTune + mem_tune);
	MainFilter = 2 * GetPrivateProfileInt(sec, "Filter", 0, dsfile);
	MFres = 0.0101f * GetPrivateProfileFloat(sec, "Resonance", 0.0, dsfile);
	MFres = std::sqrt(MFres);

	HighPass = GetPrivateProfileInt(sec, "HighPass", 0, dsfile);
	GetEnv(7, sec, "FilterEnv", dsfile);

	// read noise parameters
	std::strcpy(sec, "Noise");
	chkOn[1] = GetPrivateProfileInt(sec, "On", 0, dsfile);
	sliLev[1] = GetPrivateProfileInt(sec, "Level", 0, dsfile);
	NT = GetPrivateProfileInt(sec, "Slope", 0, dsfile);
	GetEnv(2, sec, "Envelope", dsfile);
	NON = chkOn[1];
	NL = static_cast<float>(static_cast<std::int64_t>(sliLev[1]) * sliLev[1]) * mem_n;
	if (NT < 0)
	{
		a = 1.f + (NT / 105.f);
		d = -NT / 105.f;
		g = (1.f + 0.0005f * NT * NT) * NL;
	}
	else
	{
		a = 1.f;
		b = -NT / 50.f;
		c = std::abs(static_cast<float>(NT)) / 100.f;
		g = NL;
	}

	// read tone parameters
	std::strcpy(sec, "Tone");
	chkOn[0] = GetPrivateProfileInt(sec, "On", 0, dsfile);
	TON = chkOn[0];
	sliLev[0] = GetPrivateProfileInt(sec, "Level", 128, dsfile);
	TL = static_cast<float>(static_cast<std::int64_t>(sliLev[0]) * sliLev[0]) * mem_t;
	GetEnv(1, sec, "Envelope", dsfile);
	F1 = MasterTune * 2 * pi_v<float> * GetPrivateProfileFloat(sec, "F1", 200.0, dsfile) / Fs;
	if (std::abs(F1) < 0.001f)
	{
		F1 = 0.001f; // to prevent overtone ratio div0
	}
	F2 = MasterTune * 2 * pi_v<float> * GetPrivateProfileFloat(sec, "F2", 120.0, dsfile) / Fs;
	TDroopRate = GetPrivateProfileFloat(sec, "Droop", 0.f, dsfile);
	if (TDroopRate > 0.f)
	{
		TDroopRate = fastPow10f((TDroopRate - 20.0f) / 30.0f);
		const float duration = durationOrOneSample(envData[1][MAX]);
		TDroop = envData[1][MAX] > 0.f;
		TDroopRate = TDroopRate * -4.f / duration;
		F2 = F1 + ((F2 - F1) / (1.f - std::exp(TDroopRate * duration)));
		ddF = F1 - F2;
	}
	else
	{
		ddF = F2 - F1;
	}

	Tphi = GetPrivateProfileFloat(sec, "Phase", 90.f, dsfile) / 57.29578f; // degrees>radians

	// read overtone parameters
	std::strcpy(sec, "Overtones");
	chkOn[2] = GetPrivateProfileInt(sec, "On", 0, dsfile);
	OON = chkOn[2];
	sliLev[2] = GetPrivateProfileInt(sec, "Level", 128, dsfile);
	OL = static_cast<float>(static_cast<std::int64_t>(sliLev[2]) * sliLev[2]) * mem_o;
	GetEnv(3, sec, "Envelope1", dsfile);
	GetEnv(4, sec, "Envelope2", dsfile);
	OMode = GetPrivateProfileInt(sec, "Method", 2, dsfile);
	OF1 = MasterTune * 2 * pi_v<float> * GetPrivateProfileFloat(sec, "F1", 200.0, dsfile) / Fs;
	OF2 = MasterTune * 2 * pi_v<float> * GetPrivateProfileFloat(sec, "F2", 120.0, dsfile) / Fs;
	OW1 = GetPrivateProfileInt(sec, "Wave1", 0, dsfile);
	OW2 = GetPrivateProfileInt(sec, "Wave2", 0, dsfile);
	OBal2 = static_cast<float>(GetPrivateProfileInt(sec, "Param", 50, dsfile));
	ODrive = (OBal2 * OBal2 * OBal2) / 125000.0f;
	OBal2 *= 0.01f;
	OBal1 = 1.f - OBal2;
	Ophi1 = Tphi;
	Ophi2 = Tphi;
	if (MainFilter == 0)
	{
		MainFilter = GetPrivateProfileInt(sec, "Filter", 0, dsfile);
	}
	if ((GetPrivateProfileInt(sec, "Track1", 0, dsfile) == 1) && (TON == 1))
	{
		OF1Sync = 1;
		OF1 = OF1 / F1;
	}
	if ((GetPrivateProfileInt(sec, "Track2", 0, dsfile) == 1) && (TON == 1))
	{
		OF2Sync = 1;
		OF2 = OF2 / F1;
	}

	OcA = 0.28f + OBal1 * OBal1; // overtone cymbal mode
	OcQ = OcA * OcA;
	OcF = (1.8f - 0.7f * OcQ) * 0.92f; // multiply by env 2
	OcA *= 1.0f + 4.0f * OBal1;		   // level is a compromise!
	Ocf1 = 2 * pi_v<float> / OF1;
	Ocf2 = 2 * pi_v<float> / OF2;
	for (i = 0; i < 6; i++)
	{
		Oc[i][0] = Oc[i][1] = Ocf1 + (Ocf2 - Ocf1) * 0.2f * static_cast<float>(i);
	}

	// read noise band parameters
	std::strcpy(sec, "NoiseBand");
	chkOn[3] = GetPrivateProfileInt(sec, "On", 0, dsfile);
	BON = chkOn[3];
	sliLev[3] = GetPrivateProfileInt(sec, "Level", 128, dsfile);
	BL = static_cast<float>(static_cast<std::int64_t>(sliLev[3]) * sliLev[3]) * mem_b;
	BF = MasterTune * 2 * pi_v<float> * GetPrivateProfileFloat(sec, "F", 1000.0, dsfile) / Fs;
	BPhi = pi_v<float> / 4.f;
	GetEnv(5, sec, "Envelope", dsfile);
	BFStep = GetPrivateProfileInt(sec, "dF", 50, dsfile);
	BQ = static_cast<float>(BFStep);
	BQ = BQ * BQ / (10000.f - 6600.f * (std::sqrt(BF) - 0.19f));
	BFStep = noiseBandStepCount((40.f - (BFStep / 2.5f)) / (BQ + 1.f + (1.f * BF)));

	std::strcpy(sec, "NoiseBand2");
	chkOn[4] = GetPrivateProfileInt(sec, "On", 0, dsfile);
	BON2 = chkOn[4];
	sliLev[4] = GetPrivateProfileInt(sec, "Level", 128, dsfile);
	BL2 = static_cast<float>(static_cast<std::int64_t>(sliLev[4]) * sliLev[4]) * mem_b;
	BF2 = MasterTune * 2 * pi_v<float> * GetPrivateProfileFloat(sec, "F", 1000.0, dsfile) / Fs;
	BPhi2 = pi_v<float> / 4.f;
	GetEnv(6, sec, "Envelope", dsfile);
	BFStep2 = GetPrivateProfileInt(sec, "dF", 50, dsfile);
	BQ2 = static_cast<float>(BFStep2);
	BQ2 = BQ2 * BQ2 / (10000.f - 6600.f * (std::sqrt(BF2) - 0.19f));
	BFStep2 = noiseBandStepCount((40 - (BFStep2 / 2.5)) / (BQ2 + 1 + (1 * BF2)));

	// read distortion parameters
	std::strcpy(sec, "Distortion");
	chkOn[5] = GetPrivateProfileInt(sec, "On", 0, dsfile);
	DiON = chkOn[5];
	const int distortionRate = std::clamp(GetPrivateProfileInt(sec, "Rate", 0, dsfile), 0, 7);
	DStep = 1 + distortionRate;
	if (DStep == 7) { DStep = 20; }
	if (DStep == 6) { DStep = 10; }
	if (DStep == 5) { DStep = 8; }

	clippoint = 32700;
	DAtten = 1.0f;

	if (DiON == 1)
	{
		// LoudestEnv() can exceed the short range (Level=50000 gives 2.5e9), and converting
		// such a float to short is undefined, so clamp it first.
		const float loudestEnv = std::clamp(LoudestEnv(), 0.f, 32767.f);
		DAtten = DGain * static_cast<short>(loudestEnv);
		clippoint = DAtten > 32700 ? 32700 : static_cast<short>(DAtten);
		const int distortionBits = GetPrivateProfileInt(sec, "Bits", 0, dsfile);
		if (distortionBits < 0 || distortionBits > 7) { return 0; }
		DAtten = std::exp2(2.0 * distortionBits);
		if (!std::isfinite(DAtten) || DAtten <= 0.f) { return 0; }
		DGain = DAtten * DGain * fastPow10f(0.05f * GetPrivateProfileInt(sec, "Clipping", 0, dsfile));
	}

	// prepare envelopes
	for (i = 1; i < 8; i++)
	{
		envData[i][NEXTT] = 0;
		envData[i][PNT] = 0;
	}
	Length = LongestEnv();
	// Refuse a duration past the renderer's own hold at the largest stretch, before any buffer is sized from it.
	// LongestEnv adds a 2400 sample base and rounds down to whole blocks, so Length exceeds the envelope by at most 2400.
	if (static_cast<float>(Length) > maxEnvelopeHold * maxStretch * (Fs / 44100.f) + 2400.f) { return 0; }
	// Only the requested window is rendered and allocated; Length stays the file's full length (the return value).
	const long renderLength = renderedFrameCount(Length, maxFrames);
#ifdef LMMS_TESTING
	s_lastRenderedFramesForTesting = renderLength;
#endif
	std::size_t waveSampleCount = 0;
	if (!checkedWaveSampleCount(channels, renderLength, waveSampleCount)) { return 0; }

	// allocate the buffer
	// if(wave!=NULL) free(wave);
	// wave = new int16_t[channels * (Length + 1280)]; //wave memory buffer
	wave = new (std::nothrow) int16_t[waveSampleCount]; // wave memory buffer
	if (wave == nullptr)
	{
		return 0;
	}
	wavewords = 0;

	/*
	if(wavemode==0)
	{
	  //open output file
	  fp = fopen(wavfile, "wb");
	  if(!fp) {return 3;} //output fail

	   //set up INFO chunk
	  WI.list = 0x5453494C;
	  WI.listLength = 36 + commentLen;
	  WI.info = 0x4F464E49;
	  WI.isft = 0x54465349;
	  WI.isftLength = 16;
	  strcpy(WI.software, "DrumSynth v2.0 "); WI.software[15]=0;
	  WI.icmt = 0x544D4349;
	  WI.icmtLength = commentLen;

	  //write WAV header
	  WH.riff = 0x46464952;
	  WH.riffLength = 36 + (2 * Length) + 44 + commentLen;
	  WH.wave = 0x45564157;
	  WH.fmt = 0x20746D66;
	  WH.waveLength = 16;
	  WH.wFormatTag = WAVE_FORMAT_PCM;
	  WH.nChannels = 1;
	  WH.nSamplesPerSec = Fs;
	  WH.nAvgBytesPerSec = 2 * Fs;
	  WH.nBlockAlign = 2;
	  WH.wBitsPerSample = 16;
	  WH.data = 0x61746164;
	  WH.dataLength = 2 * Length;
	  fwrite(&WH, 1, 44, fp);
	}
	*/

	// generate
	tpos = 0;
	while (tpos < renderLength)
	{
		tplus = tpos + 1199;

		if (NON == 1) // noise
		{
			for (t = tpos; t <= tplus; t++)
			{
				if (t < envData[2][NEXTT])
				{
					envData[2][ENV] = envData[2][ENV] + envData[2][dENV];
				}
				else
				{
					UpdateEnv(2, t);
				}
				x[2] = x[1];
				x[1] = x[0];
				x[0] = fastRandInc(-1.f, 1.f);
				TT = a * x[0] + b * x[1] + c * x[2] + d * TT;
				DF[t - tpos] = TT * g * envData[2][ENV];
			}
			if (t >= envData[2][MAX])
			{
				NON = 0;
			}
		}
		else
		{
			for (j = 0; j < 1200; j++)
			{
				DF[j] = 0.f;
			}
		}

		if (TON == 1) // tone
		{
			TphiStart = Tphi;
			if (TDroop == 1)
			{
				for (t = tpos; t <= tplus; t++)
				{
					phi[t - tpos] = F2 + (ddF * std::exp(t * TDroopRate));
				}
			}
			else
			{
				for (t = tpos; t <= tplus; t++)
				{
					phi[t - tpos] = tonePhaseAtSample(F1, ddF, t, envData[1][MAX]);
				}
			}
			for (t = tpos; t <= tplus; t++)
			{
				totmp = t - tpos;
				if (t < envData[1][NEXTT])
				{
					envData[1][ENV] = envData[1][ENV] + envData[1][dENV];
				}
				else
				{
					UpdateEnv(1, t);
				}
				Tphi = Tphi + phi[totmp];
				DF[totmp] += TL * envData[1][ENV] * std::sin(Tphi); // overflow?
			}
			if (t >= envData[1][MAX])
			{
				TON = 0;
			}
		}
		else
		{
			for (j = 0; j < 1200; j++)
			{
				phi[j] = F2; // for overtone sync
			}
		}

		if (BON == 1) // noise band 1
		{
			for (t = tpos; t <= tplus; t++)
			{
				if (t < envData[5][NEXTT])
				{
					envData[5][ENV] = envData[5][ENV] + envData[5][dENV];
				}
				else
				{
					UpdateEnv(5, t);
				}
				if ((t % BFStep) == 0)
				{
					BdF = fastRandInc(-0.5f, 0.5f);
				}
				BPhi = BPhi + BF + BQ * BdF;
				botmp = t - tpos;
				DF[botmp] = DF[botmp] + std::cos(BPhi) * envData[5][ENV] * BL;
			}
			if (t >= envData[5][MAX])
			{
				BON = 0;
			}
		}

		if (BON2 == 1) // noise band 2
		{
			for (t = tpos; t <= tplus; t++)
			{
				if (t < envData[6][NEXTT])
				{
					envData[6][ENV] = envData[6][ENV] + envData[6][dENV];
				}
				else
				{
					UpdateEnv(6, t);
				}
				if ((t % BFStep2) == 0)
				{
					BdF2 = fastRandInc(-0.5f, 0.5f);
				}
				BPhi2 = BPhi2 + BF2 + BQ2 * BdF2;
				botmp = t - tpos;
				DF[botmp] = DF[botmp] + std::cos(BPhi2) * envData[6][ENV] * BL2;
			}
			if (t >= envData[6][MAX])
			{
				BON2 = 0;
			}
		}

		for (t = tpos; t <= tplus; t++)
		{
			if (OON == 1) // overtones
			{
				if (t < envData[3][NEXTT])
				{
					envData[3][ENV] = envData[3][ENV] + envData[3][dENV];
				}
				else
				{
					if (t >= envData[3][MAX]) // wait for OT2
					{
						envData[3][ENV] = 0;
						envData[3][dENV] = 0;
						envData[3][NEXTT] = 999999;
					}
					else
					{
						UpdateEnv(3, t);
					}
				}
				//
				if (t < envData[4][NEXTT])
				{
					envData[4][ENV] = envData[4][ENV] + envData[4][dENV];
				}
				else
				{
					if (t >= envData[4][MAX]) // wait for OT1
					{
						envData[4][ENV] = 0;
						envData[4][dENV] = 0;
						envData[4][NEXTT] = 999999;
					}
					else
					{
						UpdateEnv(4, t);
					}
				}
				//
				TphiStart = TphiStart + phi[t - tpos];
				if (OF1Sync == 1)
				{
					Ophi1 = TphiStart * OF1;
				}
				else
				{
					Ophi1 = Ophi1 + OF1;
				}
				if (OF2Sync == 1)
				{
					Ophi2 = TphiStart * OF2;
				}
				else
				{
					Ophi2 = Ophi2 + OF2;
				}
				Ot = 0.0f;
				switch (OMode)
				{
				case 0: // add
					Ot = OBal1 * envData[3][ENV] * waveform(Ophi1, OW1);
					Ot = OL * (Ot + OBal2 * envData[4][ENV] * waveform(Ophi2, OW2));
					break;

				case 1: // FM
					Ot = ODrive * envData[4][ENV] * waveform(Ophi2, OW2);
					Ot = OL * envData[3][ENV] * waveform(Ophi1 + Ot, OW1);
					break;

				case 2: // RM
					Ot = (1 - ODrive / 8) + (((ODrive / 8) * envData[4][ENV]) * waveform(Ophi2, OW2));
					Ot = OL * envData[3][ENV] * waveform(Ophi1, OW1) * Ot;
					break;

				case 3: // 808 Cymbal
					for (j = 0; j < 6; j++)
					{
						Oc[j][0] += 1.0f;

						if (Oc[j][0] > Oc[j][1])
						{
							Oc[j][0] -= Oc[j][1];
							Ot = OL * envData[3][ENV];
						}
					}
					Ocf1 = envData[4][ENV] * OcF; // filter freq
					Oc0 += Ocf1 * Oc1;
					Oc1 += Ocf1 * (Ot + Oc2 - OcQ * Oc1 - Oc0); // bpf
					Oc2 = Ot;
					Ot = Oc1;
					break;
				}
			}

			if (MainFilter == 1) // filter overtones
			{
				if (t < envData[7][NEXTT])
				{
					envData[7][ENV] = envData[7][ENV] + envData[7][dENV];
				}
				else
				{
					UpdateEnv(7, t);
				}

				MFtmp = envData[7][ENV];
				if (MFtmp > 0.2f)
				{
					MFfb = 1.001f - fastPow10f(MFtmp - 1);
				}
				else
				{
					MFfb = 0.999f - 0.7824f * MFtmp;
				}

				MFtmp = Ot + MFres * (1.f + (1.f / MFfb)) * (MFin - MFout);
				MFin = MFfb * (MFin - MFtmp) + MFtmp;
				MFout = MFfb * (MFout - MFin) + MFin;

				DF[t - tpos] = DF[t - tpos] + (MFout - (HighPass * Ot));
			}
			else if (MainFilter == 2) // filter all
			{
				if (t < envData[7][NEXTT])
				{
					envData[7][ENV] = envData[7][ENV] + envData[7][dENV];
				}
				else
				{
					UpdateEnv(7, t);
				}

				MFtmp = envData[7][ENV];
				if (MFtmp > 0.2f)
				{
					MFfb = 1.001f - fastPow10f(MFtmp - 1);
				}
				else
				{
					MFfb = 0.999f - 0.7824f * MFtmp;
				}

				MFtmp = DF[t - tpos] + Ot + MFres * (1.f + (1.f / MFfb)) * (MFin - MFout);
				MFin = MFfb * (MFin - MFtmp) + MFtmp;
				MFout = MFfb * (MFout - MFin) + MFin;

				DF[t - tpos] = MFout - (HighPass * (DF[t - tpos] + Ot));
			}
			// PG: Ot is uninitialized
			else
			{
				DF[t - tpos] = DF[t - tpos] + Ot; // no filter
			}
		}

		if (DiON == 1) // bit resolution
		{
			for (j = 0; j < 1200; j++)
			{
				if (!std::isfinite(DF[j])) { DF[j] = 0.f; }
				DF[j] = DGain * static_cast<int>(DF[j] / DAtten);
			}

			for (j = 0; j < 1200; j += DStep) // downsampling
			{
				DownAve = 0;
				DownStart = j;
				DownEnd = j + DStep - 1;
				for (jj = DownStart; jj <= DownEnd; jj++)
				{
					DownAve = DownAve + DF[jj];
				}
				DownAve = DownAve / DStep;
				for (jj = DownStart; jj <= DownEnd; jj++)
				{
					DF[jj] = DownAve;
				}
			}
		}
		else
		{
			for (j = 0; j < 1200; j++)
			{
				DF[j] *= DGain;
			}
		}

		for (j = 0; j < 1200; j++) // clipping + output
		{
			if (!std::isfinite(DF[j])) { DF[j] = 0.f; }
			if (DF[j] > clippoint)
			{
				wave[wavewords++] = clippoint;
			}
			else if (DF[j] < -clippoint)
			{
				wave[wavewords++] = -clippoint;
			}
			else
			{
				wave[wavewords++] = static_cast<short>(DF[j]);
			}

			for (int c = 1; c < channels; c++)
			{
				wave[wavewords] = wave[wavewords - 1];
				wavewords++;
			}
		}

		tpos = tpos + 1200;
	}

	/*
	if(wavemode==0)
	{
	  fwrite(wave, 2, Length, fp);  //write data
	  fwrite(&WI,  1, 44, fp); //write INFO chunk
	  fwrite(&comment, 1, commentLen, fp);
	  fclose(fp);
	}
	wavemode = 0; //force compatibility!!
	*/

	return Length;
}

} // namespace lmms
