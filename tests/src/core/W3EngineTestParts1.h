/*
 * W3EngineTestParts1.h - the chain.receive and pre-fade slots of W3EngineTest.cpp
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

void W3EngineTest::aChannelReceivesAnotherInsideItsChain()
{
	for (const QString& target : {ch(1), QStringLiteral("trk-1")}) { QCOMPARE(run(QStringLiteral("chain.receive"), {{QStringLiteral("target"), target}, {QStringLiteral("from"), ch(1)}}).errorKind, ControlErrorKind::InvalidArgs); }
	const std::size_t devices = channel(3)->m_fxChain.effects().size();
	for (const double level : {0.0, 0.5, 1.0, 2.0})
	{
		const ControlResult made = run(QStringLiteral("chain.receive"), {{QStringLiteral("target"), ch(3)}, {QStringLiteral("from"), ch(1)},
			{QStringLiteral("level"), level}});
		if (!made.ok && made.errorKind == ControlErrorKind::NotFound) { QSKIP("this build has no Receiver module"); }
		QVERIFY2(made.ok, qPrintable(made.errorMessage));
		QVERIFY(made.result.value(QStringLiteral("send_created")).toBool());
		QVERIFY(Engine::mixer()->channelSidechainSend(1, 3) != nullptr);
		QCOMPARE(channel(3)->m_fxChain.effects().size(), devices + 1);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(Engine::mixer()->channelSidechainSend(1, 3) == nullptr);
		QCOMPARE(channel(3)->m_fxChain.effects().size(), devices);
	}
}

void W3EngineTest::aTrimmedClipSoundsItsHiddenAudioBeforeItsStart()
{
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	SampleClip* clip = toneClip(track, 1920);
	const auto half = static_cast<f_cnt_t>(clip->sample().sampleSize() / 2);
	clip->setSampleWindow(SampleWindow(half, clip->sample().sampleSize()));  // the first half second hidden
	QVERIFY(prefades::spanStart(*clip) == clip->startPosition());  // no pre-fade: the clip's own span and window
	QCOMPARE(prefades::window(*clip, clip->startPosition()).sourceIn, clip->sourceFrameAt(clip->startPosition()));
	const QString id = control::clipIdOf(clip);
	const ControlResult set = run(QStringLiteral("clip.pre_fade"), {{QStringLiteral("clip"), id}, {QStringLiteral("fade_in"), 24},
		{QStringLiteral("fade_out"), 24}});
	QVERIFY2(set.ok, qPrintable(set.errorMessage));
	QCOMPARE(set.result.value(QStringLiteral("lead_ticks")).toInt(), 24);
	QCOMPARE(prefades::spanStart(*clip).getTicks(), clip->startPosition().getTicks() - 24);
	const SampleWindow early = prefades::window(*clip, prefades::spanStart(*clip));
	QVERIFY(early.sourceIn < half);
	{
		SamplePlayHandle handle(clip, early);
		std::vector<SampleFrame> out(partd::periodFrames());
		handle.play(out);
		QVERIFY(out[0][0] == 0.f);  // the fade-in's first frame
		bool sounds = false;
		for (int period = 1; period < 8; ++period)  // still inside the pre-fade: the clip starts 24 ticks later
		{
			handle.play(out);
			for (const SampleFrame& frame : out) { sounds = sounds || frame[0] != 0.f; }
		}
		QVERIFY2(sounds, "the hidden audio before the clip's start did not sound");
	}
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(clip->clipEdits().preFadeInTicks, 0);
	QVERIFY(prefades::spanStart(*clip) == clip->startPosition());
	auto* instrument = Track::create(Track::Type::Instrument, Engine::getSong());
	Clip* midi = instrument->createClip(TimePos(0));
	QCOMPARE(run(QStringLiteral("clip.pre_fade"), {{QStringLiteral("clip"), control::clipIdOf(midi)}, {QStringLiteral("fade_in"), 24}}).errorKind,
		ControlErrorKind::InvalidArgs);
	delete instrument;
	delete track;
}
