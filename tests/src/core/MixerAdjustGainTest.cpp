/*
 * MixerAdjustGainTest.cpp - mixer.adjust's gain from 'volume_db' never reaches a fader as an infinity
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
 * License along with this program (see COPYING);
 * if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */
/*! cluster new-p14-27 (BUG 12), on mixer.adjust (MX-028): the command turns 'volume_db' into a gain,
 *  10^(db/20), and a finite but huge value made pow() overflow to infinity. A channel whose fader sits
 *  at zero then multiplied 0 by infinity - NaN - which std::clamp passes through, so the fader (and the
 *  project saved after it) held NaN. The gain saturates to the largest finite float: a zero fader stays
 *  silent, every other fader goes to its own top, and one undo step puts both back. */

#include <QtTest>

#include <cmath>

#include <QJsonArray>
#include <QJsonObject>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlMixerSupport.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "Mixer.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

MixerChannel* channel(int index) { return Engine::mixer()->mixerChannel(index); }

QString ch(int index) { return control::channelIdOf(channel(index)); }

//! Exactly @a count channels. Channels are deleted from the end, which moves none of the others.
void setChannelCount(int count)
{
	while (static_cast<int>(Engine::mixer()->numChannels()) < count) { Engine::mixer()->createChannel(); }
	while (static_cast<int>(Engine::mixer()->numChannels()) > count) { Engine::mixer()->deleteChannel(Engine::mixer()->numChannels() - 1); }
}

//! The gang move asked for the way a client asks for it: @a channels turned by @a db, panned by @a pan.
ControlResult adjust(const QJsonArray& channels, double db, double pan)
{
	return run(QStringLiteral("mixer.adjust"), {{QStringLiteral("channels"), channels},
		{QStringLiteral("volume_db"), db}, {QStringLiteral("pan"), pan}});
}

} // namespace

class MixerAdjustGainTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();  // the test reads and writes the faders itself
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		setChannelCount(3);
	}

	//! BUG 12 regression. A finite but huge 'volume_db' made 10^(db/20) overflow to infinity, and a
	//! channel whose fader sits at zero times an infinite gain is NaN - which std::clamp passes through,
	//! so the fader held NaN. The zero fader must stay silent, the other must go to its own top, both
	//! must stay ordinary numbers, and one undo step must put both back.
	void anExtremeFiniteGainNeverWritesNaNIntoAZeroFader()
	{
		channel(1)->m_volumeModel.setValue(0.f);
		channel(2)->m_volumeModel.setValue(0.5f);
		const ControlResult result = adjust(QJsonArray{ch(1), ch(2)}, 1e308, 0.0);
		QVERIFY2(result.ok, qPrintable(result.errorMessage));
		QCOMPARE(result.result.value(QStringLiteral("adjusted")).toInt(), 2);
		QVERIFY2(std::isfinite(channel(1)->m_volumeModel.value()), "a zero fader turned by 1e308 dB became NaN");
		QVERIFY2(std::isfinite(channel(2)->m_volumeModel.value()), "a fader turned by 1e308 dB became NaN");
		QCOMPARE(channel(1)->m_volumeModel.value(), 0.f);  // silence stays silence
		QCOMPARE(channel(2)->m_volumeModel.value(), 2.f);  // every other fader goes to its own top
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(channel(1)->m_volumeModel.value(), 0.f);
		QCOMPARE(channel(2)->m_volumeModel.value(), 0.5f);
	}

	//! new-p15-18 (ported by new-p15-18-port): the adjust step records journal ids, not model pointers
	//! (ProjectJournal::restoreStep resolves each id through m_joIDs, and JournallingObject's
	//! destructor frees it). A channel deleted after the adjust is therefore skipped by undo and redo,
	//! and the live one is still put back and moved again. Characterisation: it passes on the base,
	//! there is no defect.
	void undoAndRedoSkipAChannelDeletedAfterTheAdjust()
	{
		setChannelCount(4);
		channel(1)->m_volumeModel.setValue(1.f);
		channel(3)->m_volumeModel.setValue(1.f);
		QVERIFY(adjust(QJsonArray{ch(1), ch(3)}, -6.0206, 0.0).ok);
		Engine::mixer()->deleteChannel(3);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(channel(1)->m_volumeModel.value(), 1.f);
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QVERIFY(std::abs(channel(1)->m_volumeModel.value() - 0.5f) < 1e-3f);
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()), 3);
	}

	//! The other end of the same range: a finite but hugely negative 'volume_db' underflows the gain to
	//! zero, which silences every channel and leaves no NaN behind either.
	void anExtremeNegativeGainSilencesTheChannels()
	{
		channel(1)->m_volumeModel.setValue(0.25f);
		channel(2)->m_volumeModel.setValue(2.f);
		const ControlResult result = adjust(QJsonArray{ch(1), ch(2)}, -1e308, 0.0);
		QVERIFY2(result.ok, qPrintable(result.errorMessage));
		QCOMPARE(channel(1)->m_volumeModel.value(), 0.f);
		QCOMPARE(channel(2)->m_volumeModel.value(), 0.f);
	}

	//! A wide but ordinary move still lands exactly where it always did: the gain is saturated only where
	//! it would overflow, so a caller that legitimately asks for 40 dB (a hundredfold) gets it.
	void aWideButOrdinaryGainIsAppliedExactly()
	{
		channel(1)->m_volumeModel.setValue(0.001f);
		channel(2)->m_volumeModel.setValue(1.f);
		QVERIFY(adjust(QJsonArray{ch(1), ch(2)}, 40.0, 0.0).ok);
		QVERIFY(std::abs(channel(1)->m_volumeModel.value() - 0.1f) < 1e-4f);
		QCOMPARE(channel(2)->m_volumeModel.value(), 2.f);  // 1 * 100 is past the top, so it lands there
	}
};

QTEST_MAIN(MixerAdjustGainTest)

#include "MixerAdjustGainTest.moc"
