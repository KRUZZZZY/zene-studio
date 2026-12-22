/*
 * ReversibleMutationTransactionsTest.cpp - the transaction record of the video.*, W3-engine and
 *                                          pre-fade mutations (cluster new-p14-63)
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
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
/*! Cluster new-p14-63: a command that changes the project and leaves an undo step must say HOW
 *  it is reversed, so a client can undo it (and report it) without guessing. These handlers
 *  edited the project but returned no "__transaction" payload at all, so the registry could
 *  only synthesise a generic record with an empty before-state:
 *  - video.attach / clip_add / clip_remove / detach / set_offset (ControlCommandsVideo.cpp)
 *    replace the clip list through one recorded action step;
 *  - video.extract_audio (the synchronous half) lands a created track the same way;
 *  - automation.latency_compensation, chain.receive and clip.pre_fade
 *    (ControlCommandsW3Engine.cpp) add an undo action or a clip checkpoint.
 *  A call that changes nothing (the value it already holds) records no transaction at all:
 *  the registry's changedNothing rule suppresses it, and inserting a payload would force a
 *  bogus record over the last real edit. The record is read back from control.transactions -
 *  the same stream a client sees. */

#include <QtTest>

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include <cmath>
#include <vector>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AutomationLatency.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Mixer.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "Track.h"
#include "VideoDecoder.h"
#include "VideoTestClip.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The newest record the registry holds for @a command, the stream a client reads.
QJsonObject transactionFor(const QString& command)
{
	const QJsonArray transactions = run(QStringLiteral("control.transactions")).result.value(
		QStringLiteral("transactions")).toArray();
	for (int i = transactions.size() - 1; i >= 0; --i)
	{
		const QJsonObject transaction = transactions.at(i).toObject();
		if (transaction.value(QStringLiteral("command")).toString() == command) { return transaction; }
	}
	return {};
}

int transactionCount()
{
	return run(QStringLiteral("control.transactions")).result.value(QStringLiteral("transactions")).toArray().size();
}

//! The record of @a command must name the inverse that undoes it.
void checkUndoable(const QString& command)
{
	const QJsonObject transaction = transactionFor(command);
	QVERIFY2(!transaction.isEmpty(), qPrintable(QStringLiteral("no transaction recorded for %1").arg(command)));
	QCOMPARE(transaction.value(QStringLiteral("inverse")).toObject().value(QStringLiteral("op")).toString(),
		QStringLiteral("control.undo"));
	QVERIFY(transaction.value(QStringLiteral("reversible")).toBool());
}

QJsonArray beforeClips(const QString& command)
{
	return transactionFor(command).value(QStringLiteral("before")).toObject().value(QStringLiteral("clips")).toArray();
}

QJsonArray clipList()
{
	return run(QStringLiteral("video.get_state")).result.value(QStringLiteral("clips")).toArray();
}

void ensureChannels()
{
	while (Engine::mixer()->numChannels() <= 3) { Engine::mixer()->createChannel(); }
}

//! A one-second 440 Hz tone on @a track at tick @a at (W3EngineTest's toneClip, trimmed to need).
SampleClip* toneClip(Track* track, tick_t at)
{
	const int rate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
	std::vector<SampleFrame> frames;
	for (int i = 0; i < rate; ++i)
	{
		const auto v = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / rate));
		frames.emplace_back(v, v);
	}
	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(at)));
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(frames.data(), frames.size(), rate));
	clip->movePosition(TimePos(at));
	return clip;
}

} // namespace

class ReversibleMutationTransactionsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		ControlRegistry::setReady(true);
		ensureChannels();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->stop();
		QVERIFY(run(QStringLiteral("project.new")).ok);
		ensureChannels();
		AutomationLatency::instance().setEnabled(false);
	}

	//! automation.latency_compensation added an undo action when the switch flipped, but its
	//! record carried no before-state; writing the switch it already holds records nothing.
	void latencyCompensationRecordsItsBeforeState()
	{
		const int beforeNoOp = transactionCount();
		QVERIFY(run(QStringLiteral("automation.latency_compensation"), {{QStringLiteral("enabled"), false}}).ok);
		QCOMPARE(transactionCount(), beforeNoOp);
		QVERIFY(AutomationLatency::instance().enabled() == false);

		const ControlResult on = run(QStringLiteral("automation.latency_compensation"),
			{{QStringLiteral("enabled"), true}});
		QVERIFY2(on.ok, qPrintable(on.errorMessage));
		checkUndoable(QStringLiteral("automation.latency_compensation"));
		const QJsonObject transaction = transactionFor(QStringLiteral("automation.latency_compensation"));
		QCOMPARE(transaction.value(QStringLiteral("before")).toObject(),
			(QJsonObject{{QStringLiteral("enabled"), false}}));
		QCOMPARE(transaction.value(QStringLiteral("mechanism")).toString(),
			QStringLiteral("action checkpoint: the recorded undo step puts the previous switch back "
				"and recomputes the clips' lags"));

		const int beforeRepeat = transactionCount();
		QVERIFY(run(QStringLiteral("automation.latency_compensation"), {{QStringLiteral("enabled"), true}}).ok);
		QCOMPARE(transactionCount(), beforeRepeat);

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(AutomationLatency::instance().enabled() == false);
	}

	//! clip.pre_fade checkpoints the clip when the pre-fades change, but its record carried no
	//! before-state; setting the fades it already has records nothing.
	void preFadeRecordsItsBeforeState()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		SampleClip* clip = toneClip(track, 1920);
		const QString id = control::clipIdOf(clip);
		QCOMPARE(clip->clipEdits().preFadeInTicks, 0);
		QCOMPARE(clip->clipEdits().preFadeOutTicks, 0);

		const ControlResult set = run(QStringLiteral("clip.pre_fade"), {{QStringLiteral("clip"), id},
			{QStringLiteral("fade_in"), 24}, {QStringLiteral("fade_out"), 12}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		QCOMPARE(clip->clipEdits().preFadeInTicks, 24);
		QCOMPARE(clip->clipEdits().preFadeOutTicks, 12);
		checkUndoable(QStringLiteral("clip.pre_fade"));
		QJsonObject transaction = transactionFor(QStringLiteral("clip.pre_fade"));
		QCOMPARE(transaction.value(QStringLiteral("before")).toObject(),
			(QJsonObject{{QStringLiteral("clip"), id}, {QStringLiteral("fade_in"), 0},
				{QStringLiteral("fade_out"), 0}}));
		QCOMPARE(transaction.value(QStringLiteral("mechanism")).toString(),
			QStringLiteral("clip journal checkpoint: control.undo restores the clip's previous pre-fades"));

		const int beforeRepeat = transactionCount();
		QVERIFY(run(QStringLiteral("clip.pre_fade"), {{QStringLiteral("clip"), id},
			{QStringLiteral("fade_in"), 24}, {QStringLiteral("fade_out"), 12}}).ok);
		QCOMPARE(transactionCount(), beforeRepeat);

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(clip->clipEdits().preFadeInTicks, 0);
		QCOMPARE(clip->clipEdits().preFadeOutTicks, 0);
		delete track;
	}

	//! chain.receive adds a device (and the send it makes) as one undo step, but its record
	//! carried no before-state; a second receive on the existing send says the send was there.
	void chainReceiveRecordsItsBeforeState()
	{
		const QString target = control::channelIdOf(Engine::mixer()->mixerChannel(3));
		const QString from = control::channelIdOf(Engine::mixer()->mixerChannel(1));
		QVERIFY(Engine::mixer()->channelSidechainSend(1, 3) == nullptr);

		const ControlResult made = run(QStringLiteral("chain.receive"),
			{{QStringLiteral("target"), target}, {QStringLiteral("from"), from}, {QStringLiteral("level"), 0.5}});
		QVERIFY2(made.ok, qPrintable(made.errorMessage));
		QVERIFY(made.result.value(QStringLiteral("send_created")).toBool());
		checkUndoable(QStringLiteral("chain.receive"));
		QJsonObject transaction = transactionFor(QStringLiteral("chain.receive"));
		QCOMPARE(transaction.value(QStringLiteral("before")).toObject(),
			(QJsonObject{{QStringLiteral("target"), target}, {QStringLiteral("from"), from},
				{QStringLiteral("route_existed"), false}}));
		QCOMPARE(transaction.value(QStringLiteral("mechanism")).toString(),
			QStringLiteral("action checkpoint: the recorded undo step removes the device and the send "
				"it made; its redo makes both again"));

		const ControlResult again = run(QStringLiteral("chain.receive"),
			{{QStringLiteral("target"), target}, {QStringLiteral("from"), from}, {QStringLiteral("level"), 1.0}});
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		QVERIFY(!again.result.value(QStringLiteral("send_created")).toBool());
		transaction = transactionFor(QStringLiteral("chain.receive"));
		QCOMPARE(transaction.value(QStringLiteral("before")).toObject().value(QStringLiteral("route_existed")).toBool(),
			true);

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(Engine::mixer()->channelSidechainSend(1, 3) != nullptr);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(Engine::mixer()->channelSidechainSend(1, 3) == nullptr);
	}

	//! Every video clip-list edit is one undo step over the whole list, but none of their
	//! records carried the list they replaced; extract_audio's created track is the same case.
	void videoClipEditsRecordTheirBeforeState()
	{
#if defined(ZENE_HAVE_FFMPEG)
		QVERIFY(VideoDecoder::available());
		const QString a = m_dir.filePath(QStringLiteral("first.mkv"));
		const QString b = m_dir.filePath(QStringLiteral("second.mkv"));
		QVERIFY(videotest::makeClip(a));
		QVERIFY(videotest::makeClip(b, videotest::Palette::GreenYellow));
		const QString absA = QFileInfo(a).absoluteFilePath();

		QVERIFY(run(QStringLiteral("video.attach"), {{QStringLiteral("path"), a}, {QStringLiteral("offset"), 0}}).ok);
		checkUndoable(QStringLiteral("video.attach"));
		QCOMPARE(beforeClips(QStringLiteral("video.attach")).size(), 0);
		QCOMPARE(clipList().size(), 1);
		const QString firstId = clipList().first().toObject().value(QStringLiteral("id")).toString();
		QVERIFY(!firstId.isEmpty());

		const ControlResult added = run(QStringLiteral("video.clip_add"),
			{{QStringLiteral("path"), b}, {QStringLiteral("offset"), 480}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		checkUndoable(QStringLiteral("video.clip_add"));
		QJsonArray before = beforeClips(QStringLiteral("video.clip_add"));
		QCOMPARE(before.size(), 1);
		QCOMPARE(before.first().toObject().value(QStringLiteral("path")).toString(), absA);
		QCOMPARE(before.first().toObject().value(QStringLiteral("offset")).toInt(), 0);
		const QString secondId = added.result.value(QStringLiteral("clip")).toObject()
			.value(QStringLiteral("id")).toString();
		QVERIFY(!secondId.isEmpty());

		const int beforeNoOp = transactionCount();
		QVERIFY(run(QStringLiteral("video.set_offset"), {{QStringLiteral("clip"), firstId},
			{QStringLiteral("offset"), 0}}).ok);
		QCOMPARE(transactionCount(), beforeNoOp);

		QVERIFY(run(QStringLiteral("video.set_offset"), {{QStringLiteral("clip"), firstId},
			{QStringLiteral("offset"), 96}}).ok);
		checkUndoable(QStringLiteral("video.set_offset"));
		before = beforeClips(QStringLiteral("video.set_offset"));
		QCOMPARE(before.size(), 2);
		QCOMPARE(before.at(0).toObject().value(QStringLiteral("offset")).toInt(), 0);
		QCOMPARE(before.at(1).toObject().value(QStringLiteral("offset")).toInt(), 480);
		QCOMPARE(transactionFor(QStringLiteral("video.set_offset")).value(QStringLiteral("mechanism")).toString(),
			QStringLiteral("action checkpoint: the recorded undo step puts the previous clip list "
				"back, ids included"));

		QVERIFY(run(QStringLiteral("video.clip_remove"), {{QStringLiteral("clip"), secondId}}).ok);
		checkUndoable(QStringLiteral("video.clip_remove"));
		QCOMPARE(beforeClips(QStringLiteral("video.clip_remove")).size(), 2);

		QVERIFY(run(QStringLiteral("video.detach")).ok);
		checkUndoable(QStringLiteral("video.detach"));
		before = beforeClips(QStringLiteral("video.detach"));
		QCOMPARE(before.size(), 1);
		QCOMPARE(before.first().toObject().value(QStringLiteral("path")).toString(), absA);
		QCOMPARE(before.first().toObject().value(QStringLiteral("offset")).toInt(), 96);

		QVERIFY(run(QStringLiteral("video.attach"), {{QStringLiteral("path"), a}, {QStringLiteral("offset"), 96}}).ok);
		const QString clipId = clipList().first().toObject().value(QStringLiteral("id")).toString();
		const QString wav = m_dir.filePath(QStringLiteral("extracted.wav"));
		const ControlResult extracted = run(QStringLiteral("video.extract_audio"), {{QStringLiteral("out"), wav}});
		QVERIFY2(extracted.ok, qPrintable(extracted.errorMessage));
		QVERIFY(QFileInfo(wav).isFile());
		checkUndoable(QStringLiteral("video.extract_audio"));
		QCOMPARE(transactionFor(QStringLiteral("video.extract_audio")).value(QStringLiteral("before")).toObject(),
			(QJsonObject{{QStringLiteral("clip"), clipId}}));
#endif
	}

private:
	QTemporaryDir m_dir;
};

QTEST_MAIN(ReversibleMutationTransactionsTest)
#include "ReversibleMutationTransactionsTest.moc"
