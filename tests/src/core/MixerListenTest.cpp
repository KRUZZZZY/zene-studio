/*
 * MixerListenTest.cpp - the listen bus: AFL and PFL replace the mix on the output, and leave it alone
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

/*! MX-037 (0.5.0 L09): channel 1 carries a varying signal, channel 2 a constant 0.25, both at
 *  fader 0.5 into the master. Listening to channel 2 makes the output exactly its signal after the
 *  fader (AFL, 0.125) or before it (PFL, 0.25); stopping the listen gives back the mix bit for bit;
 *  deleting a channel clears the bus; the listened render allocates nothing. Driven through
 *  mixer.listen / mixer.listen_mode, as the menu drives it. */

#include <QtTest>

#include <limits>
#include <vector>

#include "AllocationProbe.h"
#include "AudioBus.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AutomationRamp.h"
#include "AutomatableModel.h"
#include "ControlMixerSupport.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Mixer.h"
#include "MixerListen.h"
#include "MixerPostInserts.h"
#include "PhaseDMixerTestSupport.h"
#include "ProjectJournal.h"
#include "SampleFrame.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! One period: channel 1 fed a varying signal, channel 2 a constant, the master output returned.
std::vector<SampleFrame> period(Mixer* mixer, int index)
{
	// AudioEngine runs the serial model prepass once per period, before mixing. A setter's pending
	// old/new ramp is consumed there; skipping it would replay the ramp into the measured period.
	{
		auto changeGuard = Engine::audioEngine()->requestChangesGuard();
		Engine::audioEngine()->prepareAutomatableModelBuffers();
	}
	const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
	std::vector<SampleFrame> out(fpp);
	std::vector<SampleFrame> varying(fpp);
	std::vector<SampleFrame> constant(fpp, SampleFrame(0.25f, 0.25f));
	for (f_cnt_t f = 0; f < fpp; ++f)
	{
		const float v = static_cast<float>(((index * 7919 + f * 131) % 2048) - 1024) / 2048.f;
		varying[f] = SampleFrame(v, -v);
	}
	SampleFrame* one[1] = {varying.data()};
	SampleFrame* two[1] = {constant.data()};
	mixer->mixToChannel(AudioBus{one, 1, fpp}, 1);
	mixer->mixToChannel(AudioBus{two, 1, fpp}, 2);
	mixer->prepareMasterMix();
	zeroSampleFrames(out.data(), fpp);
	mixer->masterMix(out.data());
	AutomatableModel::incrementPeriodCounter();
	return out;
}

bool identical(const std::vector<SampleFrame>& a, const std::vector<SampleFrame>& b)
{
	if (a.size() != b.size()) { return false; }
	for (std::size_t i = 0; i < a.size(); ++i)
	{
		if (a[i][0] != b[i][0] || a[i][1] != b[i][1]) { return false; }
	}
	return true;
}

bool constantAt(const std::vector<SampleFrame>& out, float level)
{
	for (const SampleFrame& frame : out)
	{
		if (std::abs(frame[0] - level) > 1e-6f || std::abs(frame[1] - level) > 1e-6f) { return false; }
	}
	return true;
}

bool hasSignal(const std::vector<SampleFrame>& out)
{
	for (const SampleFrame& frame : out)
	{
		if (frame[0] != 0.f || frame[1] != 0.f) { return true; }
	}
	return false;
}

//! A cleared project and a mixer with channels 0..lastIndex: the removal tests need a known layout,
//! and clearProject() itself drops every channel above the master through Mixer::deleteChannel.
Mixer* mixerWithChannels(int lastIndex)
{
	Engine::getSong()->clearProject();
	Mixer* mixer = Engine::mixer();
	while (static_cast<int>(mixer->numChannels()) <= lastIndex) { mixer->createChannel(); }
	return mixer;
}

void publishMasterFaderValue(MixerChannel& master, float value)
{
	master.m_volumeModel.setValue(value);
	AutomationRamp ramp;
	ramp.reset(Engine::audioEngine()->framesPerPeriod());
	ramp.setBlockValue(value);
	master.m_volumeModel.publishAutomationRamp(ramp);
}

bool scaledFrom(const std::vector<SampleFrame>& out, const std::vector<SampleFrame>& source, float scale)
{
	if (out.size() != source.size()) { return false; }
	for (std::size_t i = 0; i < out.size(); ++i)
	{
		if (std::abs(out[i][0] - source[i][0] * scale) > 1e-6f
			|| std::abs(out[i][1] - source[i][1] * scale) > 1e-6f) { return false; }
	}
	return true;
}

} // namespace

class MixerListenTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		Mixer* mixer = Engine::mixer();
		while (mixer->numChannels() <= 2) { mixer->createChannel(); }
		mixer->mixerChannel(1)->m_volumeModel.setValue(0.5f);
		mixer->mixerChannel(2)->m_volumeModel.setValue(0.5f);
		ControlRegistry::setReady(true);
		for (int i = 0; i < 3; ++i) { period(mixer, 0); }  // let the fader ramps settle
	}

	void cleanupTestCase()
	{
		mixerlisten::clear();
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void afterAndBeforeTheFader()
	{
		Mixer* mixer = Engine::mixer();
		const QString two = control::channelIdOf(mixer->mixerChannel(2));
		const std::vector<SampleFrame> mix = period(mixer, 5);
		QVERIFY(run(QStringLiteral("mixer.listen"), {{QStringLiteral("channel"), two}}).ok);
		QVERIFY(constantAt(period(mixer, 5), 0.125f));  // AFL: 0.25 through the 0.5 fader
		QVERIFY(run(QStringLiteral("mixer.listen_mode"), {{QStringLiteral("mode"), QStringLiteral("pfl")}}).ok);
		QVERIFY(constantAt(period(mixer, 5), 0.25f));   // PFL: before the fader
		QVERIFY(run(QStringLiteral("mixer.listen"), {{QStringLiteral("channel"), two}, {QStringLiteral("on"), false}}).ok);
		QVERIFY2(identical(period(mixer, 5), mix), "stopping the listen does not give the mix back exactly");
		run(QStringLiteral("mixer.listen_mode"), {{QStringLiteral("mode"), QStringLiteral("afl")}});
	}

	void theListenedRenderAllocatesNothing()
	{
		Mixer* mixer = Engine::mixer();
		mixerlisten::setListening(2, true);
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		std::vector<SampleFrame> out(fpp);
		mixer->prepareMasterMix();
		test::resetAllocationCount();
		test::tlCountAllocations = true;
		mixer->masterMix(out.data());
		test::tlCountAllocations = false;
		QCOMPARE(static_cast<qulonglong>(test::tlAllocationCount), static_cast<qulonglong>(0));
		mixerlisten::clear();
	}

	void deletingAChannelClearsTheBus()
	{
		Mixer* mixer = Engine::mixer();
		const int added = mixer->createChannel();
		mixerlisten::setListening(1, true);
		QVERIFY(mixerlisten::anyListening());
		mixer->deleteChannel(added);
		QVERIFY(!mixerlisten::anyListening());
	}

	//! Cluster new-p8-21: the listen flags are kept per index, so removing a channel BELOW a listening
	//! one must clear them - a flag left behind names the channel that shifted into the slot. Removal
	//! happens through the command the report names (mixer.remove_channel), with a channel still above
	//! the removed one so the stored index stays in range and would address the wrong channel.
	void removingBelowAListenedChannelLeavesNoListenState()
	{
		Mixer* mixer = mixerWithChannels(3);
		const QString listenedId = control::channelIdOf(mixer->mixerChannel(2));
		const QString removedId = control::channelIdOf(mixer->mixerChannel(1));
		QVERIFY(run(QStringLiteral("mixer.listen"), {{QStringLiteral("channel"), listenedId}}).ok);
		QVERIFY(mixerlisten::listening(2));

		const ControlResult removed = run(QStringLiteral("mixer.remove_channel"), {{QStringLiteral("channel"), removedId}});
		QVERIFY(removed.ok);
		QCOMPARE(static_cast<int>(mixer->numChannels()), 3);  // index 2 is still a live channel
		QVERIFY2(!mixerlisten::listening(2), "the channel that moved into the listened slot is heard as listened");
		QVERIFY2(!mixerlisten::anyListening(), "a listen flag survived a removal below its channel");

		const ControlResult state = run(QStringLiteral("mixer.listen_mode"));
		QVERIFY(state.ok);
		QVERIFY2(state.result.value(QStringLiteral("listening")).toArray().isEmpty(), "the bus still reports a channel");
		QVERIFY(!state.result.value(QStringLiteral("active")).toBool());
	}

	//! The same removal when the listened channel is the last one: its index falls off the end, and a
	//! flag left behind would replace the master with an empty bus (silence) instead of the mix.
	void removingBelowTheLastListenedChannelKeepsTheMixOnTheMaster()
	{
		Mixer* mixer = mixerWithChannels(3);
		const QString listenedId = control::channelIdOf(mixer->mixerChannel(3));
		const QString removedId = control::channelIdOf(mixer->mixerChannel(1));
		QVERIFY(run(QStringLiteral("mixer.listen"), {{QStringLiteral("channel"), listenedId}}).ok);
		QVERIFY(mixerlisten::listening(3));

		QVERIFY(run(QStringLiteral("mixer.remove_channel"), {{QStringLiteral("channel"), removedId}}).ok);
		QCOMPARE(static_cast<int>(mixer->numChannels()), 3);  // index 3 is past the end
		QVERIFY2(!mixerlisten::anyListening(), "an out-of-range listen flag survived the removal");
		QVERIFY2(hasSignal(period(mixer, 31)), "the master carries the empty listen bus instead of the mix");
	}

	void listeningToMasterAppliesItsFaderOnceOrBypassesIt()
	{
		Mixer* mixer = Engine::mixer();
		MixerChannel* master = mixer->mixerChannel(0);
		master->m_volumeModel.setValue(1.f);
		for (int i = 0; i < 3; ++i) { period(mixer, 11); }
		const std::vector<SampleFrame> mix = period(mixer, 11);

		publishMasterFaderValue(*master, 0.5f);
		mixerlisten::setListening(0, true);
		mixerlisten::setMode(mixerlisten::Mode::AfterFader);
		const std::vector<SampleFrame> afl = period(mixer, 11);
		QVERIFY2(scaledFrom(afl, mix, 0.5f), "master AFL should apply the master fader once");

		publishMasterFaderValue(*master, 0.5f);
		mixerlisten::setMode(mixerlisten::Mode::PreFader);
		const std::vector<SampleFrame> pfl = period(mixer, 11);
		QVERIFY2(identical(pfl, mix), "master PFL should bypass the master fader");
		mixerlisten::clear();
		mixerlisten::setMode(mixerlisten::Mode::AfterFader);
	}

	//! A send-pan undo must follow its persistent endpoints after a mixer reorder.
	void aSendPanUndoFollowsItsChannelsThroughAReorder()
	{
		Engine::getSong()->clearProject();
		Mixer* mixer = Engine::mixer();
		while (mixer->numChannels() <= 4) { mixer->createChannel(); }
		const QString fromId = control::channelIdOf(mixer->mixerChannel(1));
		const QString toId = control::channelIdOf(mixer->mixerChannel(2));
		const QString otherId = control::channelIdOf(mixer->mixerChannel(3));
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), fromId}, {QStringLiteral("to"), toId}}).ok);
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), fromId}, {QStringLiteral("to"), otherId}}).ok);
		QVERIFY(run(QStringLiteral("mixer.send_pan"), {{QStringLiteral("channel"), fromId}, {QStringLiteral("to"), otherId},
			{QStringLiteral("pan"), 0.75}}).ok);
		QVERIFY(run(QStringLiteral("mixer.send_pan"), {{QStringLiteral("channel"), fromId}, {QStringLiteral("to"), toId},
			{QStringLiteral("pan"), 0.5}}).ok);
		MixerRoute* target = control::findMixerRoute(1, 2);
		MixerRoute* other = control::findMixerRoute(1, 3);
		QVERIFY(target != nullptr);
		QVERIFY(other != nullptr);

		// A GUI topology change does not add a journal step. The old positions
		// now belong to the other route.
		mixer->moveChannelLeft(3);
		QCOMPARE(control::findMixerRoute(1, 2), other);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(other->pan()->value(), 0.75f);
		QCOMPARE(control::findMixerRoute(1, 3), target);
		QCOMPARE(target->pan()->value(), 0.0f);

		const int removed = mixer->createChannel();
		const QString removedId = control::channelIdOf(mixer->mixerChannel(removed));
		const QString masterId = control::channelIdOf(mixer->mixerChannel(0));
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), removedId}, {QStringLiteral("to"), masterId}}).ok);
		QVERIFY(run(QStringLiteral("mixer.send_pan"), {{QStringLiteral("channel"), removedId}, {QStringLiteral("to"), masterId},
			{QStringLiteral("pan"), 0.25}}).ok);
		mixer->deleteChannel(removed);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(static_cast<int>(mixer->numChannels()), removed);
	}

	void feedbackDisableUndoFollowsItsEndpointsAfterAReorder()
	{
		Engine::getSong()->clearProject();
		Mixer* mixer = Engine::mixer();
		while (mixer->numChannels() <= 3) { mixer->createChannel(); }
		MixerChannel* from = mixer->mixerChannel(1);
		MixerChannel* to = mixer->mixerChannel(2);
		MixerChannel* other = mixer->mixerChannel(3);
		mixer->setFeedbackMode(true);
		QVERIFY(mixer->createChannelSend(from->index(), to->index()) != nullptr);
		MixerRoute* edge = mixer->createChannelSend(to->index(), from->index());
		QVERIFY(edge != nullptr);
		QVERIFY(edge->feedback());
		QVERIFY(run(QStringLiteral("feedback.disable")).ok);
		QVERIFY(!mixer->feedbackMode());
		QVERIFY(mixer->channelSendModel(to->index(), from->index()) == nullptr);

		mixer->moveChannelLeft(3);
		QCOMPARE(to->index(), 3);
		QCOMPARE(other->index(), 2);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(mixer->feedbackMode());
		MixerRoute* restored = control::findMixerRoute(to->index(), from->index());
		QVERIFY(restored != nullptr);
		QVERIFY(restored->feedback());
		QVERIFY(control::findMixerRoute(other->index(), from->index()) == nullptr);
	}

	//! A cycle-permitted send must carry the same signal an ordinary post-fader send carries: the fader
	//! and the post-fader devices baked in. The receiver multiplies the committed snapshot by
	//! faderValue(sender, route), so with devices that product has to be fader x device (0.25 here).
	void feedbackSendCarriesThePostFaderInserts()
	{
		Engine::getSong()->clearProject();
		Mixer* mixer = Engine::mixer();
		while (mixer->numChannels() <= 3) { mixer->createChannel(); }
		mixer->setFeedbackMode(true);
		MixerChannel* a = mixer->mixerChannel(1);
		MixerChannel* b = mixer->mixerChannel(2);
		// The A -> B send only closes the loop: at amount 0 the loop's return never re-enters B, so B's
		// snapshot is exactly its own input each period.
		const bool ordinarySend = mixer->createChannelSend(a->index(), b->index(), 0.0f) != nullptr;
		MixerRoute* edge = mixer->createChannelSend(b->index(), a->index(), 1.0f);
		const bool edgeIsFeedback = edge != nullptr && edge->feedback();
		if (!ordinarySend || !edgeIsFeedback)
		{
			mixer->setFeedbackMode(false);
			Engine::getSong()->clearProject();
			while (mixer->numChannels() <= 3) { mixer->createChannel(); }
		}
		QVERIFY(ordinarySend);
		QVERIFY(edge != nullptr);
		QVERIFY(edgeIsFeedback);

		const f_cnt_t frames = partd::periodFrames();
		const auto renderPeriod = [&](float input) {
			{
				auto changeGuard = Engine::audioEngine()->requestChangesGuard();
				Engine::audioEngine()->prepareAutomatableModelBuffers();
			}
			std::vector<SampleFrame> in(frames, SampleFrame(input, input));
			std::vector<SampleFrame> out(frames);
			SampleFrame* only[1] = {in.data()};
			mixer->mixToChannel(AudioBus{only, 1, frames}, b->index());
			mixer->prepareMasterMix();
			zeroSampleFrames(out.data(), frames);
			mixer->masterMix(out.data());
			AutomatableModel::incrementPeriodCounter();
			mixer->prepareMasterMix();  // commits this period's feedback snapshot
		};

		b->m_volumeModel.setValue(0.5f);
		renderPeriod(0.f);  // the setter's one-period old -> new ramp is spent here, so the fader reads 0.5 flat
		auto* half = new partd::FixedGainEffect(&b->m_postInserts.chain(), 0.5f, 0.5f);
		b->m_postInserts.chain().appendEffect(half);
		renderPeriod(1.f);
		const float withDevice = edge->feedbackCommitted()[3][0] * postinserts::faderValue(*b, edge);

		b->m_postInserts.chain().removeEffect(half);
		delete half;
		renderPeriod(1.f);
		const float committedWithoutDevice = edge->feedbackCommitted()[3][0];
		const float faderWithoutDevice = postinserts::faderValue(*b, edge);

		b->m_volumeModel.setValue(1.f);
		mixer->setFeedbackMode(false);
		Engine::getSong()->clearProject();
		while (mixer->numChannels() <= 3) { mixer->createChannel(); }  // the later tests address channels 1..3

		QCOMPARE(withDevice, 0.25f);  // 1 x fader 0.5 x the post-fader device 0.5, as an ordinary send gets
		QCOMPARE(committedWithoutDevice, 1.f);
		QCOMPARE(faderWithoutDevice, 0.5f);
	}

	//! Cluster new-p22-26 pin: transport.low_latency's channel walk
	//! (ControlCommandsLowLatency.cpp addChannel) cuts a real feedback send
	//! loop instead of recursing into it forever, and still reaches the
	//! latent effect downstream of the loop-closing send.
	void lowLatencyTerminatesOnAFeedbackSendLoop()
	{
		Engine::getSong()->clearProject();
		Mixer* mixer = Engine::mixer();
		while (mixer->numChannels() <= 2) { mixer->createChannel(); }
		MixerChannel* a = mixer->mixerChannel(1);
		MixerChannel* b = mixer->mixerChannel(2);
		auto* probe = new partd::LatentDelayEffect(&b->m_fxChain, 1000);
		b->m_fxChain.appendEffect(probe);
		Engine::audioEngine()->renderNextPeriod();
		mixer->setFeedbackMode(true);
		const bool ordinarySend = mixer->createChannelSend(a->index(), b->index()) != nullptr;
		MixerRoute* loop = mixer->createChannelSend(b->index(), a->index());
		const bool loopIsFeedback = loop != nullptr && loop->feedback();
		bool onOk = false;
		bool bypassed = false;
		bool restored = false;
		if (ordinarySend && loopIsFeedback)
		{
			onOk = run(QStringLiteral("transport.low_latency"), {{QStringLiteral("enabled"), true},
				{QStringLiteral("max_ms"), 1}, {QStringLiteral("scope"), QStringLiteral("all")}}).ok;
			bypassed = probe->dontRun();
			restored = run(QStringLiteral("transport.low_latency"), {{QStringLiteral("enabled"), false}}).ok
				&& !probe->dontRun();
		}
		b->m_fxChain.removeEffect(probe);
		delete probe;
		mixer->setFeedbackMode(false);
		Engine::getSong()->clearProject();
		while (mixer->numChannels() <= 3) { mixer->createChannel(); }  // the later tests address channels 1..3

		QVERIFY(ordinarySend);
		QVERIFY(loopIsFeedback);
		QVERIFY(onOk);
		QVERIFY(bypassed);
		QVERIFY(restored);
	}

	void findMixerRouteRejectsAnOutOfRangeSender()
	{
		QVERIFY(control::findMixerRoute(std::numeric_limits<mix_ch_t>::max(), 0) == nullptr);
	}

	//! A NaN send pan is a typed InvalidArgs refusal, not a successful edit.
	void aNonFiniteSendPanIsRefused()
	{
		Engine::getSong()->clearProject();
		Mixer* mixer = Engine::mixer();
		while (mixer->numChannels() <= 2) { mixer->createChannel(); }
		const QString fromId = control::channelIdOf(mixer->mixerChannel(1));
		const QString toId = control::channelIdOf(mixer->mixerChannel(2));
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), fromId}, {QStringLiteral("to"), toId}}).ok);
		const ControlResult refused = run(QStringLiteral("mixer.send_pan"), {{QStringLiteral("channel"), fromId},
			{QStringLiteral("to"), toId}, {QStringLiteral("pan"), std::numeric_limits<double>::quiet_NaN()}});
		QVERIFY2(!refused.ok, "a NaN send pan was accepted as a successful edit");
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
	}

	//! A refused NaN send pan must leave the send's pan untouched.
	void aNonFiniteSendPanChangesNothing()
	{
		Engine::getSong()->clearProject();
		Mixer* mixer = Engine::mixer();
		while (mixer->numChannels() <= 2) { mixer->createChannel(); }
		const QString fromId = control::channelIdOf(mixer->mixerChannel(1));
		const QString toId = control::channelIdOf(mixer->mixerChannel(2));
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), fromId}, {QStringLiteral("to"), toId}}).ok);
		MixerRoute* route = control::findMixerRoute(1, 2);
		QVERIFY(route != nullptr);
		const ControlResult refused = run(QStringLiteral("mixer.send_pan"), {{QStringLiteral("channel"), fromId},
			{QStringLiteral("to"), toId}, {QStringLiteral("pan"), std::numeric_limits<double>::quiet_NaN()}});
		QCOMPARE(route->pan()->value(), 0.f);
		QVERIFY2(!refused.ok, "a NaN send pan was accepted as a successful edit");
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
	}

	//! A refused NaN send pan must record no undo step: undo takes back only the valid 0.5 edit.
	void aRefusedSendPanRecordsNoUndoStep()
	{
		Engine::getSong()->clearProject();
		Mixer* mixer = Engine::mixer();
		while (mixer->numChannels() <= 2) { mixer->createChannel(); }
		const QString fromId = control::channelIdOf(mixer->mixerChannel(1));
		const QString toId = control::channelIdOf(mixer->mixerChannel(2));
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), fromId}, {QStringLiteral("to"), toId}}).ok);
		MixerRoute* route = control::findMixerRoute(1, 2);
		QVERIFY(route != nullptr);
		QVERIFY(run(QStringLiteral("mixer.send_pan"), {{QStringLiteral("channel"), fromId}, {QStringLiteral("to"), toId},
			{QStringLiteral("pan"), 0.5}}).ok);
		QCOMPARE(route->pan()->value(), 0.5f);
		const ControlResult refused = run(QStringLiteral("mixer.send_pan"), {{QStringLiteral("channel"), fromId},
			{QStringLiteral("to"), toId}, {QStringLiteral("pan"), std::numeric_limits<double>::quiet_NaN()}});
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		route = control::findMixerRoute(1, 2);
		QVERIFY(route != nullptr);
		QCOMPARE(route->pan()->value(), 0.f);
		QVERIFY2(!refused.ok, "a NaN send pan was accepted as a successful edit");
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
	}

	//! Cluster 5710 setup: a send between channels 1 and 3 that the test then
	//! removes, leaving the channels at 0..3 for the renumbering steps.
	void removedSendFixture(const QString& command, const QJsonObject& args, QString* fromId,
		QString* toId)
	{
		Engine::getSong()->clearProject();
		Mixer* mixer = Engine::mixer();
		// Four channels: after channel 2 is removed, index 3 is still a live
		// channel (the one the removed send's receiver renumbered from), so
		// the "different send at the recorded positions" can be placed there.
		while (mixer->numChannels() <= 4) { mixer->createChannel(); }
		*fromId = control::channelIdOf(mixer->mixerChannel(1));
		*toId = control::channelIdOf(mixer->mixerChannel(3));
		QJsonObject made = args;
		made.insert(QStringLiteral("channel"), *fromId);
		made.insert(QStringLiteral("to"), *toId);
		QVERIFY(run(command, made).ok);
		QJsonObject remove{{QStringLiteral("channel"), *fromId}, {QStringLiteral("to"), *toId}};
		if (command == QStringLiteral("mixer.sidechain_to"))
		{
			remove.insert(QStringLiteral("sidechain"), true);
		}
		QVERIFY(run(QStringLiteral("mixer.route_remove"), remove).ok);
	}

	/*! Cluster 5710: a route_remove undo step resolves its channels BY ID when it
	 *  runs, not by the positions recorded when it was written.
	 *
	 *  Removing a send records positions 1 and 3; channel 2 is then removed
	 *  straight on the mixer and a DIFFERENT send is placed at those recorded
	 *  positions. Undo must re-create the removed send between the channels
	 *  it named and leave the route now at the recorded positions alone.
	 *
	 *  clearProject() empties the journal (Song.cpp:2129), so the remove step
	 *  recorded here is the only step: ONE control.undo must run it. */
	void aRouteRemoveUndoFollowsItsChannelsThroughARenumbering()
	{
		QString fromId;
		QString toId;
		removedSendFixture(QStringLiteral("mixer.send_to"),
			{{QStringLiteral("amount"), 0.37}}, &fromId, &toId);
		Mixer* mixer = Engine::mixer();
		QVERIFY(control::findMixerRoute(1, 3) == nullptr);
		mixer->deleteChannel(2);  // (fromId, toId) renumber from (1, 3) to (1, 2)
		QVERIFY(mixer->createChannelSend(1, 3, 0.61f) != nullptr);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		MixerRoute* restored = control::findMixerRoute(1, 2);
		MixerRoute* other = control::findMixerRoute(1, 3);
		const bool restoredOk = restored != nullptr && restored->amount()->value() == 0.37f;
		const bool otherOk = other != nullptr && other->amount()->value() == 0.61f;
		mixer->deleteChannelSend(1, 2);
		mixer->deleteChannelSend(1, 3);
		mixer->createChannel();
		QVERIFY2(restoredOk, "the route_remove undo did not restore the removed send between its own channels");
		QVERIFY2(otherOk, "the route_remove undo changed the send now at the recorded positions");
	}

	//! The sidechain sibling of the test above: same stale-position pattern on
	//! mixer.route_remove with sidechain true.
	void aSidechainRemoveUndoFollowsItsChannelsThroughARenumbering()
	{
		QString fromId;
		QString toId;
		removedSendFixture(QStringLiteral("mixer.sidechain_to"),
			{{QStringLiteral("amount"), 0.37}, {QStringLiteral("tap_point"), QStringLiteral("pre_fader")}},
			&fromId, &toId);
		Mixer* mixer = Engine::mixer();
		QVERIFY(mixer->channelSidechainSend(1, 3) == nullptr);
		mixer->deleteChannel(2);
		QVERIFY(mixer->createSidechainSend(1, 3, 0.61f, SidechainTapPoint::PostFader) != nullptr);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		MixerSidechainRoute* restored = mixer->channelSidechainSend(1, 2);
		MixerSidechainRoute* other = mixer->channelSidechainSend(1, 3);
		const bool restoredOk = restored != nullptr && restored->amount()->value() == 0.37f
			&& restored->mode() == SidechainTapPoint::PreFader;
		const bool otherOk = other != nullptr && other->amount()->value() == 0.61f
			&& other->mode() == SidechainTapPoint::PostFader;
		mixer->deleteSidechainSend(1, 2);
		mixer->deleteSidechainSend(1, 3);
		mixer->createChannel();
		QVERIFY2(restoredOk, "the sidechain remove undo did not restore the removed send between its own channels");
		QVERIFY2(otherOk, "the sidechain remove undo changed the send now at the recorded positions");
	}
};

QTEST_MAIN(MixerListenTest)
#include "MixerListenTest.moc"
