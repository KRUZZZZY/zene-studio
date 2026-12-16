/*
 * AudioClipLoopTest.cpp - an audio clip's content looped inside the clip (ED-029), measured on rendered PCM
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

/*! 0.5.0 ED-029 (audio): clip.set_loop on an audio clip. The source is a staircase - eight steps of eight ticks,
 *  step k at level 0.05 * (k + 1) - so a rendered frame's level names the source tick it came from, and a constant
 *  survives the resampler. Every render goes through the real export path (ProjectRenderer, the code `lmms render`
 *  uses), so SampleTrack's scheduling is exercised along with the play handle. Claims: a looped clip repeats its
 *  loop across the whole clip; a pass that begins past the loop's end starts on the folded frame; the loop is an
 *  additive attribute an unlooped clip never writes, and undo takes it off; refusals are typed; the looped render
 *  allocates nothing per period. ED-028: note.rotate on an audio clip turns its content with wrap-around - inside
 *  the clip, or inside its loop - one undo step each. */

#include <QtTest>

#include <QDomDocument>
#include <QFile>
#include <QTemporaryDir>

#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <vector>

#include "AllocationProbe.h"

#include "AudioEngine.h"
#include "ClipAudioLoop.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "OutputSettings.h"
#include "ProjectRenderer.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SamplePlayHandle.h"
#include "SampleTrack.h"
#include "Song.h"

using namespace lmms;

namespace
{

constexpr int kRate = 44100;
constexpr int kStepTicks = 8;
constexpr int kSteps = 8;  //!< the source is 64 ticks long

double framesPerTick() { return Engine::framesPerTick(kRate); }

float stepLevel(int step) { return 0.05f * static_cast<float>(step + 1); }

std::shared_ptr<const SampleBuffer> staircase()
{
	const auto stepFrames = static_cast<std::size_t>(std::llround(kStepTicks * framesPerTick()));
	std::vector<SampleFrame> frames;
	for (int step = 0; step < kSteps; ++step)
	{
		for (std::size_t i = 0; i < stepFrames; ++i) { frames.emplace_back(stepLevel(step), stepLevel(step)); }
	}
	return std::make_shared<const SampleBuffer>(frames.data(), frames.size(), kRate);
}

ControlResult run(const QString& id, const QJsonObject& args = {}) { return ControlRegistry::instance()->invoke(id, args); }

int dataOffset(const QByteArray& wav)
{
	int offset = 12;
	while (offset + 8 <= wav.size())
	{
		qint32 size = 0;
		std::memcpy(&size, wav.constData() + offset + 4, sizeof(size));
		if (wav.mid(offset, 4) == QByteArrayLiteral("data")) { return offset + 8; }
		offset += 8 + size + (size & 1);
	}
	return -1;
}

//! The rendered left channel at the middle of song tick @a tick.
float levelAtTick(const QByteArray& wav, double tick)
{
	const int offset = dataOffset(wav);
	const auto frame = static_cast<int>((tick + 0.5) * framesPerTick());
	if (offset < 0 || offset + frame * 4 + 2 > wav.size()) { return -1.f; }
	qint16 value = 0;
	std::memcpy(&value, wav.constData() + offset + frame * 4, sizeof(value));
	return static_cast<float>(value) / 32768.0f;
}

//! The source tick a looped clip plays at content tick @a content: itself before the loop's end, folded after it.
int folded(int content, int loopStart, int loopLength)
{
	return content < loopStart + loopLength ? content : loopStart + (content - loopStart) % loopLength;
}

//! A source of three frames - 0.1, 0.2, 0.3 at @a rate - so a rendered frame's level names the source frame it came
//! from, and a pass that begins at frame k plays level 0.1 * (k + 1).
std::shared_ptr<const SampleBuffer> cycle(int rate)
{
	const std::vector<SampleFrame> frames{SampleFrame(0.1f, 0.1f), SampleFrame(0.2f, 0.2f), SampleFrame(0.3f, 0.3f)};
	return std::make_shared<const SampleBuffer>(frames.data(), frames.size(), rate);
}

} // namespace

class AudioClipLoopTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! A clip 160 ticks long over 64 ticks of audio, looping ticks 16..48: the audio plays to 48, then 16..48 again
	//! and again to the clip's end - where without the loop it fell silent at 64.
	void aLoopedClipRepeatsItsLoopAcrossTheClip()
	{
		SampleClip* subject = buildSong(160);
		const ControlResult set = run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), control::clipIdOf(subject)},
			{QStringLiteral("start"), 16}, {QStringLiteral("length"), 32}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		const QByteArray wav = render();
		QVERIFY2(!wav.isEmpty(), "the export produced no file");
		expectContent(wav, 0, 160, 0, 16, 32);
	}

	//! A clip whose origin lies 100 ticks before its start (trimmed on the left): the first pass begins at content
	//! tick 100, past the loop's end, so the render must start on the FOLDED frame - not on a frame past the audio.
	void aPassThatBeginsPastTheLoopStartsOnTheFoldedFrame()
	{
		SampleClip* subject = buildSong(96);
		subject->setStartTimeOffset(TimePos(-100));
		const ControlResult set = run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), control::clipIdOf(subject)},
			{QStringLiteral("start"), 16}, {QStringLiteral("length"), 32}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		expectContent(render(), 0, 96, 100, 16, 32);
	}

	//! Additive format: the loop is written only on a looped clip (an unlooped clip's element is what it was), read
	//! back from the attributes, and a journal undo takes it off; clearing it renders exactly as before it was set.
	void theLoopIsAnAdditiveAttributeAndUndoes()
	{
		SampleClip* subject = buildSong(160);
		const QByteArray before = render();
		QDomDocument doc;
		QDomElement parent = doc.createElement(QStringLiteral("track"));
		QDomElement plain = subject->saveState(doc, parent);
		QVERIFY(!plain.hasAttribute(QStringLiteral("loopframes")) && !plain.hasAttribute(QStringLiteral("loopfrom")));
		QVERIFY(!plain.hasAttribute(QStringLiteral("loop")) && !plain.hasAttribute(QStringLiteral("loopoffset")));

		const QString id = control::clipIdOf(subject);
		QVERIFY(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), id}, {QStringLiteral("start"), 16}, {QStringLiteral("length"), 32}}).ok);
		QDomElement looped = subject->saveState(doc, parent);
		QCOMPARE(looped.attribute(QStringLiteral("loopframes")).toLongLong(), std::llround(32 * framesPerTick()));
		QCOMPARE(looped.attribute(QStringLiteral("loopfrom")).toLongLong(), std::llround(16 * framesPerTick()));
		const QByteArray loopedRender = render();
		QVERIFY(loopedRender != before);

		// A fresh clip restored from the looped element plays the loop; one restored from the plain one does not.
		subject->restoreState(plain);
		QCOMPARE(render(), before);
		subject->restoreState(looped);
		QCOMPARE(render(), loopedRender);

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(!subject->saveState(doc, parent).hasAttribute(QStringLiteral("loopframes")));
		QCOMPARE(render(), before);
		QVERIFY(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), id}, {QStringLiteral("length"), 32}}).ok);
		QVERIFY(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), id}, {QStringLiteral("length"), 0}}).ok);
		QCOMPARE(render(), before);
	}

	//! Pins the contract that answers cluster new-p9-10: a project file cannot supply a negative loop start - the loader
	//! (Clip.cpp loadClipEdits) clamps `loopfrom` to 0 - so engaged()/fold() never see one and never return a negative frame.
	void aProjectFileCannotSupplyANegativeLoopStart()
	{
		SampleClip* subject = buildSong(160);
		QVERIFY(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), control::clipIdOf(subject)}, {QStringLiteral("start"), 16}, {QStringLiteral("length"), 32}}).ok);
		QDomDocument doc;
		QDomElement parent = doc.createElement(QStringLiteral("track"));
		QDomElement element = subject->saveState(doc, parent);
		element.setAttribute(QStringLiteral("loopfrom"), QStringLiteral("-100"));
		element.setAttribute(QStringLiteral("loopframes"), QStringLiteral("200"));
		subject->restoreState(element);
		QCOMPARE(subject->clipEdits().audioLoopFrames, std::int64_t{200});
		QCOMPARE(subject->clipEdits().audioLoopStart, std::int64_t{0});
		QVERIFY(audioloop::engaged(*subject));
		for (const std::int64_t position : {std::int64_t{-100}, std::int64_t{0}, std::int64_t{199}, std::int64_t{200}, std::int64_t{1000}})
		{
			QVERIFY(audioloop::fold(subject->clipEdits(), position) >= 0);
		}
	}

	void refusalsAreTyped()
	{
		SampleClip* subject = buildSong(160);
		const QString id = control::clipIdOf(subject);
		// Past the end of the audio (64 ticks of it).
		QCOMPARE(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), id}, {QStringLiteral("start"), 48}, {QStringLiteral("length"), 32}}).errorKind,
			ControlErrorKind::InvalidArgs);
		subject->setWarpTempoMode(WarpTempoMode::SourceTempo);
		subject->setSourceTempo(120.f);
		QCOMPARE(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), id}, {QStringLiteral("length"), 32}}).errorKind,
			ControlErrorKind::Refused);
		subject->setWarpTempoMode(WarpTempoMode::FollowProject);
		auto* instrument = Track::create(Track::Type::Instrument, Engine::getSong());
		const QString midi = control::clipIdOf(instrument->createClip(TimePos(0)));
		QCOMPARE(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), midi}, {QStringLiteral("start"), 8}, {QStringLiteral("length"), 32}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QVERIFY(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), midi}, {QStringLiteral("length"), 32}}).ok);
		delete instrument;
	}

	//! Pins the contract that answers cluster new-p14-275: the stretcher path (SamplePlayHandle) has no loop wrapping
	//! because a clip that renders through the pitch-preserving stretcher never has its audio loop engaged - the loop
	//! stays in ClipEdits (an old project file may store one), but audioloop::engaged() is false for it.
	void aClipThatRendersThroughTheStretcherNeverEngagesItsLoop()
	{
		SampleClip* subject = buildSong(160);
		QVERIFY(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), control::clipIdOf(subject)}, {QStringLiteral("length"), 32}}).ok);
		QVERIFY(audioloop::engaged(*subject));

		// A: warped (tempo-leading) with a pitch-keeping WSOLA mode - the rate varies, so the stretcher renders it.
		subject->setWarpTempoMode(WarpTempoMode::SourceTempo);
		subject->setSourceTempo(120.f);
		subject->setWarpStretchMode(WarpStretchMode::PreservePitch);
		QVERIFY(!subject->rendersLinearly());
		QVERIFY(subject->clipEdits().hasAudioLoop());
		QVERIFY(!audioloop::engaged(*subject));
		subject->setWarpTempoMode(WarpTempoMode::FollowProject);
		subject->setWarpStretchMode(WarpStretchMode::Resample);
		QVERIFY(audioloop::engaged(*subject));

		// B: transposed with a Rubber Band-backed mode - the pitch scale is rendered by the stretcher at a linear rate.
		ClipEdits edits = subject->clipEdits();
		edits.transpose = 2;
		subject->setClipEdits(edits);
		subject->setWarpStretchMode(WarpStretchMode::Beats);
		QVERIFY(subject->clipEdits().hasAudioLoop());
		QVERIFY(!audioloop::engaged(*subject));
	}

	//! I8: the looped render allocates nothing per period, across many wraps. The handle is built outside the probe
	//! (what allocates on this path is the handle, not the render loop), over a pass four times the audio's length.
	void theLoopedRenderAllocatesNothing()
	{
		SampleClip* subject = buildSong(160);
		QVERIFY(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), control::clipIdOf(subject)}, {QStringLiteral("start"), 8},
			{QStringLiteral("length"), 4}}).ok);
		const auto size = static_cast<f_cnt_t>(subject->sample().sampleSize());
		SamplePlayHandle handle(subject, SampleWindow(0, 4 * size));
		std::vector<SampleFrame> buffer(1024, SampleFrame(0.f, 0.f));
		const auto span = std::span<SampleFrame>(buffer);
		test::resetAllocationCount();
		test::tlCountAllocations = true;
		for (int period = 0; period < 64; ++period) { handle.play(span); }
		test::tlCountAllocations = false;
		QCOMPARE(static_cast<qulonglong>(test::tlAllocationCount), static_cast<qulonglong>(0));
		// The 64th period lies past the audio's end: it sounds only because the loop wrapped (step 1, level 0.1).
		QVERIFY2(std::abs(buffer[512][0] - stepLevel(1)) < 0.01f, qPrintable(QString::number(buffer[512][0])));
	}

	//! ED-028: note.rotate on an audio clip turns its content with wrap-around, inside the clip: the audio 16 ticks
	//! later, what falls off the end coming round at the start - one undo step per rotation.
	void rotatingAudioTurnsItsContentWithWrap()
	{
		SampleClip* subject = buildSong(64);  // exactly as long as its audio
		const QString id = control::clipIdOf(subject);
		const ControlResult turned = run(QStringLiteral("note.rotate"), {{QStringLiteral("clip"), id}, {QStringLiteral("amount"), 16}});
		QVERIFY2(turned.ok, qPrintable(turned.errorMessage));
		QCOMPARE(turned.result.value(QStringLiteral("rotated")).toInt(), 1);
		expectContent(render(), 0, 64, 48, 0, 64);  // tick t plays source tick (t - 16) mod 64
		QVERIFY(run(QStringLiteral("note.rotate"), {{QStringLiteral("clip"), id}, {QStringLiteral("amount"), -8}}).ok);
		expectContent(render(), 0, 64, 56, 0, 64);  // (t - 8) mod 64
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		expectContent(render(), 0, 64, 48, 0, 64);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		expectContent(render(), 0, 64, 0, 0, 64);  // as it was
		// A whole number of turns is no edit at all.
		const ControlResult whole = run(QStringLiteral("note.rotate"), {{QStringLiteral("clip"), id}, {QStringLiteral("amount"), 128}});
		QVERIFY(whole.ok);
		QCOMPARE(whole.result.value(QStringLiteral("rotated")).toInt(), 0);
		QVERIFY(!subject->clipEdits().hasAudioLoop());
	}

	//! A looped clip turns inside its loop: a 32-tick loop from the in-point, turned 8 ticks later, plays source tick
	//! (t - 8) mod 32 across the whole 160-tick clip.
	void aLoopedClipTurnsInsideItsLoop()
	{
		SampleClip* subject = buildSong(160);
		const QString id = control::clipIdOf(subject);
		QVERIFY(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), id}, {QStringLiteral("length"), 32}}).ok);
		QVERIFY(run(QStringLiteral("note.rotate"), {{QStringLiteral("clip"), id}, {QStringLiteral("amount"), 8}}).ok);
		expectContent(render(), 0, 160, 24, 0, 32);
	}

	void rotationRefusalsAreTyped()
	{
		SampleClip* subject = buildSong(160);
		const QString id = control::clipIdOf(subject);
		// Longer than its audio, with no loop: there is no content to wrap the silence into.
		QCOMPARE(run(QStringLiteral("note.rotate"), {{QStringLiteral("clip"), id}, {QStringLiteral("amount"), 8}}).errorKind,
			ControlErrorKind::InvalidArgs);
		// A loop that starts after the clip's first tick: the intro does not repeat, so it cannot turn.
		QVERIFY(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), id}, {QStringLiteral("start"), 16}, {QStringLiteral("length"), 32}}).ok);
		QCOMPARE(run(QStringLiteral("note.rotate"), {{QStringLiteral("clip"), id}, {QStringLiteral("amount"), 8}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QCOMPARE(subject->clipEdits().audioLoopOffset, std::int64_t{0});
	}

	//! A loop starting INT_MIN ticks from the in-point has no frame before the audio. std::abs(INT_MIN) used to be
	//! taken in int (undefined), which read the start as the in-point itself and accepted the loop there.
	void aLoopStartingAtIntMinIsRefusedNotTakenAtTheInPoint()
	{
		SampleClip* subject = buildSong(64);
		ClipEdits edits = subject->clipEdits();
		QString message;
		QVERIFY(!audioloop::withLoop(*subject, std::numeric_limits<int>::min(), 16, &edits, &message));
		QVERIFY(!message.isEmpty());
		QVERIFY(!subject->clipEdits().hasAudioLoop());
	}

	//! BUG new-p16-327: a refused withLoop() must leave the caller's edits untouched, including a non-zero
	//! rotation offset and unrelated fields. The production clip.set_loop path discards its copy on failure,
	//! so this exercises withLoop() directly. Success still clears the offset (and a zero length clears the loop).
	void aRefusedLoopEditLeavesEditsUntouched()
	{
		SampleClip* subject = buildSong(160);
		ClipEdits before = subject->clipEdits();
		QString message;
		QVERIFY2(audioloop::withLoop(*subject, 16, 32, &before, &message), qPrintable(message));
		before.audioLoopOffset = 12345;
		before.gain = 0.5f;

		ClipEdits pastEnd = before;
		QVERIFY(!audioloop::withLoop(*subject, 48, 32, &pastEnd, &message));
		QVERIFY(!message.isEmpty());
		QCOMPARE(pastEnd.audioLoopOffset, before.audioLoopOffset);
		QVERIFY2(pastEnd == before, "a past-the-end refusal must not mutate the caller's edits");

		ClipEdits negative = before;
		QVERIFY(!audioloop::withLoop(*subject, -8, 8, &negative, &message));
		QVERIFY(!message.isEmpty());
		QCOMPARE(negative.audioLoopOffset, before.audioLoopOffset);
		QVERIFY2(negative == before, "a negative-start refusal must not mutate the caller's edits");

		ClipEdits accepted = before;
		QVERIFY2(audioloop::withLoop(*subject, 0, 32, &accepted, &message), qPrintable(message));
		QCOMPARE(accepted.audioLoopOffset, std::int64_t{0});
		QCOMPARE(accepted.gain, 0.5f);
		QVERIFY(accepted.hasAudioLoop());

		ClipEdits cleared = before;
		QVERIFY(audioloop::withLoop(*subject, 0, 0, &cleared, &message));
		QCOMPARE(cleared.audioLoopStart, std::int64_t{0});
		QCOMPARE(cleared.audioLoopFrames, std::int64_t{0});
		QCOMPARE(cleared.audioLoopOffset, std::int64_t{0});
		QCOMPARE(cleared.gain, 0.5f);
	}

	//! BUG new-p16-326: a loop is checked against the clip's trimmed window [sourceIn, sourceOut), not the whole file.
	//! The clip is trimmed to source ticks 16..48 of the 64-tick staircase; a loop reaching past tick 48 (still inside
	//! the file) or starting before tick 16 would play audio the trim excluded.
	void aLoopOutsideTheTrimmedWindowIsRefused()
	{
		SampleClip* subject = buildTrimmed();
		const QString id = control::clipIdOf(subject);
		// Starts 8 ticks into the window (source tick 24), runs 32 ticks: ends at source tick 56, past the out-point.
		const ControlResult past = run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), id},
			{QStringLiteral("start"), 8}, {QStringLiteral("length"), 32}});
		QCOMPARE(past.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(!subject->clipEdits().hasAudioLoop());
		// Starts 8 ticks BEFORE the in-point (source tick 8: inside the file, outside the window).
		ClipEdits edits = subject->clipEdits();
		QString message;
		QVERIFY(!audioloop::withLoop(*subject, -8, 8, &edits, &message));
		QVERIFY(!message.isEmpty());
		QVERIFY(!edits.hasAudioLoop());
		// A loop filling the window exactly is accepted, and engaged.
		QVERIFY(audioloop::withLoop(*subject, 0, 32, &edits, &message));
		QVERIFY2(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), id}, {QStringLiteral("start"), 0},
			{QStringLiteral("length"), 32}}).ok, "a loop over exactly the window must be accepted");
		QVERIFY(audioloop::engaged(*subject));
	}

	//! engaged() applies the same window: a loop saved outside the window (an older project, or a window trimmed after
	//! the loop was set) does not play, whatever the file holds.
	void aLoopOutsideTheTrimmedWindowIsNotEngaged()
	{
		SampleClip* subject = buildTrimmed();
		const auto tick = static_cast<std::int64_t>(std::llround(framesPerTick() * kStepTicks)) / kStepTicks;
		const std::int64_t in = subject->sampleWindow().sourceIn;
		ClipEdits edits = subject->clipEdits();
		edits.audioLoopStart = in - 8 * tick;  // before the in-point, inside the file
		edits.audioLoopFrames = 8 * tick;
		subject->setClipEdits(edits);
		QVERIFY(!audioloop::engaged(*subject));
		edits.audioLoopStart = in + 24 * tick;  // ends 8 ticks past the out-point, inside the file
		edits.audioLoopFrames = 16 * tick;
		subject->setClipEdits(edits);
		QVERIFY(!audioloop::engaged(*subject));
		edits.audioLoopStart = in + 8 * tick;  // inside the window
		edits.audioLoopFrames = 16 * tick;
		subject->setClipEdits(edits);
		QVERIFY(audioloop::engaged(*subject));
		// Trimming the window in further, past the loop's start, takes the loop out of play.
		const auto step = static_cast<f_cnt_t>(std::llround(kStepTicks * framesPerTick()));
		subject->setSampleWindow(SampleWindow(static_cast<f_cnt_t>(3 * step), static_cast<f_cnt_t>(6 * step)));
		QVERIFY(!audioloop::engaged(*subject));
	}

	//! A rotation by INT_MIN ticks turns the content by its magnitude in frames (-INT_MIN is 2^31 ticks, widened before
	//! the sign is taken), wrapped into the clip's loop. It used to read as a rotation by nothing. The loop is 48 ticks:
	//! 2^31 is not a whole number of its turns (2^31 mod 48 = 32), so the turn is visible.
	void aRotationByIntMinTurnsByItsWidenedMagnitude()
	{
		SampleClip* subject = buildSong(48);  // a 48-tick clip over 64 ticks of audio: the loop is the whole clip
		ClipEdits after = subject->clipEdits();
		bool turned = false;
		QString message;
		QVERIFY2(audioloop::rotated(*subject, std::numeric_limits<int>::min(), &after, &turned, &message),
			qPrintable(message));
		QVERIFY(turned);
		const std::int64_t span = after.audioLoopFrames;
		const auto magnitude = static_cast<std::int64_t>(2147483648.0f * subject->clipFramesPerTick());  // -INT_MIN ticks
		// A rotation by A plays (t - A) mod loop, so A = -2^31 ticks leaves the offset at +magnitude, wrapped.
		QCOMPARE(after.audioLoopOffset, magnitude % span);
	}

	/*! cluster new-p14-440-port: the two loop bounds a project file stores as 64-bit source frames can name a range
	 *  whose END does not fit the type. `insideWindow` compared `start + frames`, a signed overflow (undefined
	 *  behaviour: on this compiler the wrapped negative end passed `<= sourceOut`), so the range counted as
	 *  "engaged" and its bounds were narrowed into the Sample's `int` frames - frames `Sample::render` reads with no
	 *  bounds check in `Loop::On`. A range no frame position can hold is not a loop: nothing engages, `fold` names
	 *  the position itself (there is no end to fold at), and the clip plays the audio it plays without a loop. */
	void aLoopRangeTheStoredFrameCountCannotHoldDoesNotPlay()
	{
		SampleClip* subject = buildSong(160);
		const QByteArray plain = render();
		QDomDocument doc;
		QDomElement parent = doc.createElement(QStringLiteral("track"));
		QDomElement element = subject->saveState(doc, parent);
		const auto lastFrame = std::numeric_limits<std::int64_t>::max();
		element.setAttribute(QStringLiteral("loopfrom"), QString::number(lastFrame - 16));
		element.setAttribute(QStringLiteral("loopframes"), QStringLiteral("64"));
		element.setAttribute(QStringLiteral("loopoffset"), QString::number(lastFrame - 32));
		subject->restoreState(element);
		// The project file's own values, loaded as they were written: the loader is not the place that bounds a loop.
		QCOMPARE(subject->clipEdits().audioLoopStart, lastFrame - 16);
		QCOMPARE(subject->clipEdits().audioLoopFrames, std::int64_t{64});
		QVERIFY(!audioloop::engaged(*subject));
		QCOMPARE(audioloop::fold(subject->clipEdits(), std::int64_t{1000}), std::int64_t{1000});
		QCOMPARE(render(), plain);
	}

	/*! cluster new-p14-440-port: the stored rotation offset is added to the in-point and to the frames a pass has
	 *  already elapsed, on the render thread. The offset is read from the project file unconstrained, so that sum can
	 *  leave the 64-bit range (undefined behaviour); the wrapped negative position folded to frame 0, the clip's
	 *  intro - outside the loop the project authored. Held at the limit it cannot pass, the pass starts on a frame of
	 *  the loop's own audio. */
	void aLoopOffsetTheStoredFrameCountCannotHoldStaysInsideTheLoop()
	{
		SampleClip* subject = buildSong(160);
		const std::int64_t step = std::llround(kStepTicks * framesPerTick());
		ClipEdits edits = subject->clipEdits();
		edits.audioLoopStart = 4 * step + step / 2;  // the loop is the middle of step 4 to the middle of step 7
		edits.audioLoopFrames = 3 * step;
		edits.audioLoopOffset = std::numeric_limits<std::int64_t>::max();
		subject->setClipEdits(edits);
		QVERIFY(audioloop::engaged(*subject));  // the range itself is playable; only the offset is absurd
		// A pass that begins 16 ticks into the clip: the frames it has elapsed are what carries the sum past 2^63.
		const auto from = static_cast<f_cnt_t>(std::llround(16 * framesPerTick()));
		SamplePlayHandle handle(subject, SampleWindow(from, static_cast<f_cnt_t>(from + 3 * step)));
		std::vector<SampleFrame> buffer(64, SampleFrame(0.f, 0.f));
		handle.play(std::span<SampleFrame>(buffer));
		QVERIFY2(buffer[2][0] >= stepLevel(4) - 0.003f && buffer[2][0] <= stepLevel(7) + 0.003f,
			qPrintable(QStringLiteral("the pass began outside its loop, at level %1").arg(buffer[2][0])));
	}

	/*! cluster new-p14-440-port, round 3: a stored rotation offset no frame position holds must still leave each pass
	 *  one frame further on. The same offset is used for three passes that begin 0, 1 and 2 source frames into the
	 *  clip, so their first frames are consecutive in the loop (0.2, 0.3, 0.1). Saturating the sum at the 64-bit
	 *  limit before folding lost that: passes 1 and 2 both folded FROM the limit and played the same frame. */
	void aStoredOffsetKeepsEachPassesPhase()
	{
		SampleClip* subject = buildCycle();
		ClipEdits edits = subject->clipEdits();
		edits.audioLoopStart = 0;
		edits.audioLoopFrames = 3;
		edits.audioLoopOffset = std::numeric_limits<std::int64_t>::max();
		subject->setClipEdits(edits);
		QVERIFY(audioloop::engaged(*subject));
		expectFirstFrame(subject, 0, 0.2f);
		expectFirstFrame(subject, 1, 0.3f);
		expectFirstFrame(subject, 2, 0.1f);
	}

	/*! cluster new-p14-440-port, round 3: the rotation path (`note.rotate`) adds the same stored offset to the clip's
	 *  in-point. Saturating there folded from the limit and turned the clip by a phase the offset chose instead of
	 *  the gesture's: 8 ticks off a 24-tick loop is 8 ticks, not the frame the limit happened to fold to. */
	void aStoredOffsetKeepsTheRotationsPhase()
	{
		SampleClip* subject = buildTrimmed();
		const auto in = static_cast<std::int64_t>(subject->sampleWindow().sourceIn);
		const std::int64_t step = std::llround(kStepTicks * framesPerTick());
		QCOMPARE(in, std::int64_t{6300});  // the in-point buildTrimmed documents, so the frame literals below hold
		ClipEdits edits = subject->clipEdits();
		edits.audioLoopStart = in;
		edits.audioLoopFrames = 3 * step;
		edits.audioLoopOffset = std::numeric_limits<std::int64_t>::max();
		subject->setClipEdits(edits);
		ClipEdits after = edits;
		bool turned = false;
		QString message;
		QVERIFY2(audioloop::rotated(*subject, kStepTicks, &after, &turned, &message), qPrintable(message));
		QVERIFY(turned);
		QCOMPARE(after.audioLoopOffset, std::int64_t{7});
		QCOMPARE(audioloop::fold(after, in + after.audioLoopOffset), std::int64_t{6307});
	}

	//! The first frame a pass of @a clip beginning @a from source frames renders, through the loop's own audio.
	float firstFrameOfPass(SampleClip* clip, int from)
	{
		SamplePlayHandle handle(clip, SampleWindow(static_cast<f_cnt_t>(from), static_cast<f_cnt_t>(from + 3)));
		std::vector<SampleFrame> buffer(8, SampleFrame(0.f, 0.f));
		handle.play(std::span<SampleFrame>(buffer));
		return buffer[0][0];
	}

	void expectFirstFrame(SampleClip* clip, int from, float expected)
	{
		const float heard = firstFrameOfPass(clip, from);
		QVERIFY2(std::abs(heard - expected) < 1e-4f,
			qPrintable(QStringLiteral("the pass beginning %1 frames in played %2, expected %3").arg(from).arg(heard).arg(expected)));
	}

private:
	static Song* song() { return Engine::getSong(); }

	//! One song: a sample track carrying one clip from tick 0 over the three-frame cycle source at the output rate.
	SampleClip* buildCycle()
	{
		song()->clearProject();
		auto* track = new SampleTrack(song());
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		clip->setSampleBuffer(cycle(Engine::audioEngine()->outputSampleRate()));
		clip->changeLength(TimePos(4));
		clip->setAutoResize(false);
		song()->updateLength();
		return clip;
	}

	//! One song: a sample track carrying one staircase clip from tick 0, @a ticks long (longer than its audio).
	SampleClip* buildSong(int ticks)
	{
		song()->clearProject();
		auto* track = new SampleTrack(song());
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		clip->setSampleBuffer(staircase());
		clip->changeLength(TimePos(ticks));
		clip->setAutoResize(false);
		song()->updateLength();
		return clip;
	}

	//! A clip trimmed to source ticks 16..48 of the 64-tick staircase (its length follows the window: 32 ticks).
	SampleClip* buildTrimmed()
	{
		SampleClip* clip = buildSong(160);
		const auto step = static_cast<f_cnt_t>(std::llround(kStepTicks * framesPerTick()));
		clip->setSampleWindow(SampleWindow(static_cast<f_cnt_t>(2 * step), static_cast<f_cnt_t>(6 * step)));
		return clip;
	}

	/*! The render's song ticks [@a from, @a to) against a clip that plays content tick (tick + @a origin) folded into
	 *  the loop @a loopStart..+@a loopLength: each tick away from a step's edge has its step's level. */
	void expectContent(const QByteArray& wav, int from, int to, int origin, int loopStart, int loopLength)
	{
		int checked = 0;
		for (int tick = from; tick < to; ++tick)
		{
			const int content = folded(tick + origin, loopStart, loopLength);
			if (content % kStepTicks < 1 || content % kStepTicks > kStepTicks - 2) { continue; }  // a step's edges
			const float expected = stepLevel(content / kStepTicks);
			const float heard = levelAtTick(wav, tick);
			QVERIFY2(std::abs(heard - expected) < 0.003f, qPrintable(QStringLiteral("tick %1 (content %2): heard %3, expected %4")
				.arg(tick).arg(content).arg(heard).arg(expected)));
			++checked;
		}
		QVERIFY(checked > (to - from) / 2);
	}

	QByteArray render()
	{
		const QString path = m_dir.filePath(QStringLiteral("loop-render.wav"));
		QFile::remove(path);
		const OutputSettings settings(kRate, 192, OutputSettings::BitDepth::Depth16Bit, OutputSettings::StereoMode::Stereo);
		ProjectRenderer renderer(settings, ProjectRenderer::ExportFileFormat::Wave, path);
		if (!renderer.isReady()) { return QByteArray(); }
		renderer.startProcessing();
		renderer.wait();
		QFile file(path);
		return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
	}

	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(AudioClipLoopTest)
#include "AudioClipLoopTest.moc"
