/*
 * CompressorExternalSidechainMidSideTest.cpp - the external key follows the mid/side detector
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

//! Cluster new-p16-340: with Mid/Side on, the compressor's internal detector listens to the
//! mid/side signal, and its two gains are applied to the mid and the side channel. The external
//! sidechain branch replaced the detector input with the raw left/right key, so detector 0 and 1
//! no longer matched the mid and side channels that receive their gains: a dual-mono key (no side
//! content) compressed the side channel, and a side-only key compressed the mid channel.
//!
//! The test drives the real compressor module through an EffectChain with a sidechain buffer,
//! with the stereo link off so each channel is compressed by its own detector only. The signals
//! are constants, so the result is exact and needs no clock, sleep or thread.
//!
//! The module is dlopen()ed (the PhaseDSidechainTest precedent), which a Windows test host cannot
//! do, so the test is not registered there (tests/CMakeLists.txt).

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <cmath>
#include <memory>

#include "AudioBuffer.h"
#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"

using namespace lmms;

namespace
{

constexpr f_cnt_t BlockFrames = 256;
constexpr int Blocks = 12;
constexpr float OutGainTrim = 0.999f; //!< the compressor's own constant output trim
constexpr float Program = 0.5f;

//! A constant stereo signal.
struct Pair
{
	float l;
	float r;
};

//! The key: the planar sidechain buffer the mixer hands the chain.
void fillKey(AudioBuffer& buffer, Pair value)
{
	for (float& v : buffer.buffer(0)) { v = value.l; }
	for (float& v : buffer.buffer(1)) { v = value.r; }
	buffer.updateAllSilenceFlags(); // the silence tracking reads the samples just written
}

//! The program: the AudioBuffer entry point processes the interleaved buffer in place.
void fillProgram(AudioBuffer& buffer, Pair value)
{
	for (f_cnt_t f = 0; f < buffer.frames(); ++f)
	{
		buffer.interleavedBuffer()[f][0] = value.l;
		buffer.interleavedBuffer()[f][1] = value.r;
	}
	buffer.assumeNonSilent(0);
	buffer.assumeNonSilent(1);
}

//! A fast, hard, peak-mode compressor with each channel on its own detector.
QDomElement compressorState(QDomDocument& doc, bool midSide)
{
	QDomElement effect = doc.createElement("effect");
	effect.setAttribute("on", "1");
	effect.setAttribute("wet", "1");
	QDomElement controls = doc.createElement("CompressorControls");
	controls.setAttribute("threshold", "-20");
	controls.setAttribute("ratio", "20");
	controls.setAttribute("attack", "0.1");
	controls.setAttribute("release", "50");
	controls.setAttribute("knee", "0");
	controls.setAttribute("peakmode", "1");
	controls.setAttribute("rms", "1");
	controls.setAttribute("autoMakeup", "0");
	controls.setAttribute("outGain", "0");
	controls.setAttribute("stereoLink", "0"); // unlinked: each gain from its own detector
	controls.setAttribute("midside", midSide ? "1" : "0");
	effect.appendChild(controls);
	return effect;
}

} // namespace

class CompressorExternalSidechainMidSideTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		// The plugin factory scans $LMMS_PLUGIN_DIR once, on first access: point it at a private
		// directory holding just the compressor built by this tree.
		const QString compressor = QString::fromUtf8(COMPRESSOR_LIBRARY);
		QVERIFY2(QFile::exists(compressor), qPrintable(compressor));
		m_pluginDir = std::make_unique<QTemporaryDir>();
		QVERIFY(m_pluginDir->isValid());
		const QString link = m_pluginDir->path() + QLatin1Char('/') + QFileInfo(compressor).fileName();
		QVERIFY2(QFile::link(compressor, link), qPrintable(link));
		qputenv("LMMS_PLUGIN_DIR", m_pluginDir->path().toUtf8());

		ConfigManager::inst()->setValue(QStringLiteral("audioengine"), QStringLiteral("samplerate"),
			QStringLiteral("44100"));
		Engine::init(true);
	}

	void cleanupTestCase() { Engine::destroy(); }

	//! Mid/Side on, program with side content only, dual-mono key: the key has no side content,
	//! so the side channel must not be compressed.
	void aDualMonoKeyDoesNotCompressTheSideChannel()
	{
		// L = 0.5, R = -0.5: mid 0, side 1.0. Key L = R = 0.5: key mid 0.5, key side 0.
		const float out = leftAfterBlocks(true, {Program, -Program}, {Program, Program});
		QVERIFY2(std::abs(out - Program * OutGainTrim) < 0.01f,
			qPrintable(QStringLiteral("left %1, expected %2 (side must pass uncompressed)")
				.arg(out).arg(Program * OutGainTrim)));
	}

	//! Mid/Side on, program with mid content only, side-only key: the key has no mid content, so
	//! the mid channel must not be compressed.
	void aSideOnlyKeyDoesNotCompressTheMidChannel()
	{
		// L = R = 0.5: mid 0.5, side 0. Key L = 0.5, R = -0.5: key mid 0, key side 1.0.
		const float out = leftAfterBlocks(true, {Program, Program}, {Program, -Program});
		QVERIFY2(std::abs(out - Program * OutGainTrim) < 0.01f,
			qPrintable(QStringLiteral("left %1, expected %2 (mid must pass uncompressed)")
				.arg(out).arg(Program * OutGainTrim)));
	}

	//! Left/right mode is unchanged: the key's channels are the detectors' channels, so a
	//! dual-mono key compresses both.
	void leftRightModeStillKeysEachChannel()
	{
		const float out = leftAfterBlocks(false, {Program, -Program}, {Program, Program});
		QVERIFY2(out < 0.5f * Program,
			qPrintable(QStringLiteral("left %1: a loud left/right key must compress").arg(out)));
	}

private:
	//! The first program channel after the compressor has settled on the key.
	float leftAfterBlocks(bool midSide, Pair program, Pair key)
	{
		EffectChain chain(nullptr);
		Effect* compressor = Effect::instantiate("compressor", &chain, nullptr);
		if (!compressor) { QTest::qFail("the compressor module did not load", __FILE__, __LINE__); return 0.f; }
		chain.appendEffect(compressor);
		QDomDocument doc;
		compressor->restoreState(compressorState(doc, midSide));

		AudioBuffer buffer(BlockFrames);
		buffer.allocateInterleavedBuffer();
		AudioBuffer sidechain(BlockFrames);
		for (int block = 0; block < Blocks; ++block)
		{
			fillProgram(buffer, program);
			fillKey(sidechain, key);
			chain.processAudioBuffer(buffer, &sidechain);
		}
		return buffer.interleavedBuffer()[BlockFrames - 1][0];
	}

	std::unique_ptr<QTemporaryDir> m_pluginDir;
};

QTEST_GUILESS_MAIN(CompressorExternalSidechainMidSideTest)
#include "CompressorExternalSidechainMidSideTest.moc"
