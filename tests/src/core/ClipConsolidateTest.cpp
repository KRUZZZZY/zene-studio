/*
 * ClipConsolidateTest.cpp - R3.2: clip.consolidate, a region's clips become one clip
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

/*! Every claim clip.consolidate's description makes, held against the audio the new clip
 *  actually carries (its SampleBuffer, loaded back from the rendered file):
 *    * two clips with a gap between them become one clip of their extent whose audio is
 *      each clip's level where it was and silence in the gap; one undo brings both back;
 *    * a muted TRACK still consolidates its audio (the handle ignores the track mute);
 *    * clip gain is baked in (the clips' own audio), the composite's lane gate is honoured
 *      and the composite then names the one clip, and undo restores the composite;
 *    * a clip crossing the region's edge, an instrument track and an empty region are
 *      refused and change nothing; a default path is never reused;
 *    * a range too large to render (a whole-song range at a slow tempo, or a tick range
 *      near the full width of tick_t) is refused before its mix is allocated, and no file
 *      is written.
 */

#include <QtTest>

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include <cmath>
#include <limits>
#include <memory>
#include <new>
#include <vector>

#if defined(Q_OS_UNIX)
#include <csignal>
#include <sys/resource.h>
#endif

#include <sndfile.h>

#if defined(__linux__)
#include <fcntl.h>
#include <unistd.h>
#endif

#include "AudioEngine.h"
#include "ClipConsolidate.h"
#include "ClipEdits.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "ReversibilityTestSupport.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TakeLane.h"

using namespace lmms;
using namespace revtest;

namespace
{

SampleClip* addTake(Track* track, tick_t position, float level, int lane = 0)
{
	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(position)));
	Q_ASSERT(clip != nullptr);
	const int rate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
	std::vector<SampleFrame> data(static_cast<std::size_t>(rate / 2), SampleFrame(level, level));
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(data.data(), data.size(), rate));
	clip->movePosition(TimePos(position));
	clip->setLaneIndex(lane);
	return clip;
}

std::vector<SampleClip*> clipsOf(Track* track)
{
	std::vector<SampleClip*> out;
	for (Clip* clip : track->getClips()) { out.push_back(dynamic_cast<SampleClip*>(clip)); }
	return out;
}

//! Mean |left| of \a clip's audio over the ticks [from, to), relative to the clip's start.
double levelAt(SampleClip* clip, tick_t from, tick_t to)
{
	const auto buffer = clip->sample().buffer();
	const double fpt = Engine::framesPerTick(buffer->sampleRate());
	const auto a = static_cast<std::size_t>(from * fpt);
	const auto b = std::min(buffer->size(), static_cast<std::size_t>(to * fpt));
	double sum = 0.0;
	for (std::size_t i = a; i < b; ++i) { sum += std::fabs(buffer->data()[i][0]); }
	return b > a ? sum / static_cast<double>(b - a) : -1.0;
}

#if defined(Q_OS_UNIX)
//! Caps the size any file may grow to for the scope, so a write past it is cut short by the kernel
//! (write returns fewer bytes than asked). The old limit and SIGXFSZ come back when it leaves scope.
class ScopedFileSizeLimit
{
	struct rlimit m_original{};
	void (*m_originalHandler)(int) = SIG_DFL;
	bool m_active = false;

public:
	explicit ScopedFileSizeLimit(rlim_t bytes)
	{
		if (getrlimit(RLIMIT_FSIZE, &m_original) != 0) { return; }
		m_originalHandler = std::signal(SIGXFSZ, SIG_IGN);
		if (m_originalHandler == SIG_ERR) { return; }
		rlimit limited = m_original;
		limited.rlim_cur = bytes;
		m_active = setrlimit(RLIMIT_FSIZE, &limited) == 0;
		if (!m_active) { std::signal(SIGXFSZ, m_originalHandler); }
	}

	~ScopedFileSizeLimit()
	{
		if (m_active)
		{
			setrlimit(RLIMIT_FSIZE, &m_original);
			std::signal(SIGXFSZ, m_originalHandler);
		}
	}

	bool active() const { return m_active; }
};
#endif

/*! A platform whose narrow (char*) file-name API cannot carry the destination's name: Windows,
 *  where toLocal8Bit() is the ANSI code page and libsndfile's sf_open() reads its argument as
 *  UTF-8, so a non-ASCII name reaches the file system mangled. On Linux both are UTF-8 and the
 *  failure cannot happen by itself, so for this scope the test's own sf_open() (below; ELF lets the
 *  executable's definition stand in for libsndfile's) refuses any non-ASCII narrow path the way
 *  that platform does. Elsewhere this is a no-op and the real narrow API is the one under test. */
bool s_narrowPathsAsciiOnly = false;

class NarrowPathsAsciiOnly
{
public:
	NarrowPathsAsciiOnly() { s_narrowPathsAsciiOnly = true; }
	~NarrowPathsAsciiOnly() { s_narrowPathsAsciiOnly = false; }
	NarrowPathsAsciiOnly(const NarrowPathsAsciiOnly&) = delete;
	NarrowPathsAsciiOnly& operator=(const NarrowPathsAsciiOnly&) = delete;
};

#if defined(__linux__)
bool isAscii(const char* path)
{
	for (const char* c = path; *c != '\0'; ++c)
	{
		if (static_cast<unsigned char>(*c) >= 0x80) { return false; }
	}
	return true;
}

int openFlagsFor(int mode)
{
	if (mode == SFM_READ) { return O_RDONLY | O_CLOEXEC; }
	if (mode == SFM_WRITE) { return O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC; }
	return O_RDWR | O_CREAT | O_CLOEXEC;
}
#endif

} // namespace

#if defined(__linux__)
//! Stands in for libsndfile's sf_open() in this test binary: libsndfile's own behaviour (open the
//! path, hand the descriptor over with close-on-sf_close) unless NarrowPathsAsciiOnly is in scope.
extern "C" SNDFILE* sf_open(const char* path, int mode, SF_INFO* info)
{
	if (s_narrowPathsAsciiOnly && !isAscii(path)) { return nullptr; }
	const int fd = ::open(path, openFlagsFor(mode), 0644);
	if (fd < 0) { return nullptr; }
	SNDFILE* file = sf_open_fd(fd, mode, info, SF_TRUE);
	if (file == nullptr) { ::close(fd); }
	return file;
}
#endif

namespace
{

} // namespace

class ClipConsolidateTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY(m_dir.isValid());
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void twoClipsAndAGapBecomeOneClipAndUndoBringsThemBack()
	{
		Track* track = newSampleTrack();
		SampleClip* first = addTake(track, 0, 0.5f);
		const tick_t length = first->length().getTicks();
		addTake(track, 2 * length, 0.25f);

		const ControlResult done = run(QStringLiteral("clip.consolidate"), args(track, {}));
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		QCOMPARE(done.result.value(QStringLiteral("consolidated")).toArray().size(), 2);
		QCOMPARE(done.result.value(QStringLiteral("end")).toInt(), 3 * length);
		QVERIFY(QFileInfo::exists(done.result.value(QStringLiteral("path")).toString()));
		const auto after = clipsOf(track);
		QCOMPARE(after.size(), std::size_t{1});
		QCOMPARE(after[0]->startPosition().getTicks(), 0);
		QCOMPARE(after[0]->length().getTicks(), 3 * length);
		const tick_t pad = length / 8;
		std::printf("CONSOLIDATE_EVIDENCE first %.4f gap %.4f second %.4f\n",
			levelAt(after[0], pad, length - pad), levelAt(after[0], length + pad, 2 * length - pad),
			levelAt(after[0], 2 * length + pad, 3 * length - pad));
		QVERIFY(std::fabs(levelAt(after[0], pad, length - pad) - 0.5) < 1e-4);
		QCOMPARE(levelAt(after[0], length + pad, 2 * length - pad), 0.0);
		QVERIFY(std::fabs(levelAt(after[0], 2 * length + pad, 3 * length - pad) - 0.25) < 1e-4);

		REV_UNDO_OR_FAIL();
		const auto undone = clipsOf(track);
		QCOMPARE(undone.size(), std::size_t{2});
		QCOMPARE(undone[1]->startPosition().getTicks(), 2 * length);
	}

	void aMutedTrackStillConsolidatesItsAudioAndClipGainIsBakedIn()
	{
		Track* track = newSampleTrack();
		SampleClip* clip = addTake(track, 0, 0.5f);
		ClipEdits edits = clip->clipEdits();
		edits.gain = 0.5f;
		clip->setClipEdits(edits);
		track->setMuted(true);
		const ControlResult done = run(QStringLiteral("clip.consolidate"), args(track, {}));
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		const auto after = clipsOf(track);
		const tick_t length = after[0]->length().getTicks();
		QVERIFY2(std::fabs(levelAt(after[0], length / 8, length - length / 8) - 0.25) < 1e-4,
			"the muted track's clip was not rendered at its clip gain");
	}

	/*! The consolidated file is the clips' own audio, not the track's output
	 *  (include/ClipConsolidate.h:42-47): the track's fader is NOT baked in, because the
	 *  replacement clip is put back on the SAME track (src/core/ControlCommandsConsolidate.cpp:191)
	 *  and the fader applies once on playback, in the track's AudioBusHandle
	 *  (src/core/AudioBusHandle.cpp:199-215, called at :245). Baking it in here would make
	 *  playback apply it twice. This pins that contract against the finding that asked for
	 *  consolidation to render through the track's fader and devices. */
	void theTracksFaderIsNotBakedInAndTheReplacementStaysOnTheTrack()
	{
		Track* track = newSampleTrack();
		addTake(track, 0, 0.5f);
		auto* sampleTrack = dynamic_cast<SampleTrack*>(track);
		QVERIFY(sampleTrack != nullptr);
		sampleTrack->volumeModel()->setValue(25.0f);
		QCOMPARE(sampleTrack->volumeModel()->value(), 25.0f);

		const ControlResult done = run(QStringLiteral("clip.consolidate"), args(track, {}));
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		QCOMPARE(done.result.value(QStringLiteral("track")).toString(), control::trackIdOf(track));
		const auto after = clipsOf(track);
		QCOMPARE(after.size(), std::size_t{1});
		const tick_t length = after[0]->length().getTicks();
		const tick_t pad = length / 8;
		QVERIFY2(std::fabs(levelAt(after[0], pad, length - pad) - 0.5) < 1e-4,
			"the track's fader was baked into the consolidated file; the clip is put back on the "
			"same track, so playback would then apply the fader twice");
		// The fader still lives on the track whose clip carries the file, so playback applies it.
		QCOMPARE(sampleTrack->volumeModel()->value(), 25.0f);
	}

	void theCompositeIsHonouredThenNamesTheOneClip()
	{
		Track* track = newSampleTrack();
		SampleClip* first = addTake(track, 0, 0.5f, 0);
		addTake(track, 0, 0.25f, 1);
		const int length = first->length().getTicks();
		TakeLaneModel& comp = track->takeLanes();
		comp.addLane();
		comp.addLane();
		QVERIFY(comp.selectSegment(0, length / 2, 0));
		QVERIFY(comp.selectSegment(length / 2, length, 1));

		const ControlResult done = run(QStringLiteral("clip.consolidate"), args(track, {}));
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		QVERIFY(done.result.value(QStringLiteral("recomped")).toBool());
		const auto after = clipsOf(track);
		QCOMPARE(after.size(), std::size_t{1});
		const int pad = length / 8;
		QVERIFY(std::fabs(levelAt(after[0], pad, length / 2 - pad) - 0.5) < 1e-4);
		QVERIFY(std::fabs(levelAt(after[0], length / 2 + pad, length - pad) - 0.25) < 1e-4);
		QCOMPARE(comp.segments().size(), std::size_t{1});
		QCOMPARE(comp.segments()[0].laneIndex, comp.baseLane());

		REV_UNDO_OR_FAIL();
		QCOMPARE(track->takeLanes().segments().size(), std::size_t{2});
		QCOMPARE(clipsOf(track).size(), std::size_t{2});
	}

	void aClipOverlappingTheRangeStartIsRenderedFromWhereTheRangeBegins()
	{
		Track* track = newSampleTrack();
		SampleClip* clip = addTake(track, 0, 0.5f);
		const tick_t length = clip->length().getTicks();
		// render() is exported and takes the range separately: a clip whose audio starts before
		// the range must contribute from the range's start, not vanish. (clip.consolidate refuses
		// a clip crossing a region edge; this is the library underneath it.)
		const QString out = m_dir.filePath(QStringLiteral("overlapping.wav"));
		const ClipConsolidate::Result rendered = ClipConsolidate::render({clip}, length / 2, length,
			out);
		QVERIFY2(rendered.ok, qPrintable(rendered.error));
		auto* fresh = dynamic_cast<SampleClip*>(track->createClip(TimePos(length / 2)));
		fresh->setSampleFile(out);
		fresh->changeLength(TimePos(length / 2));
		fresh->setAutoResize(false);
		const tick_t pad = length / 16;
		QVERIFY2(std::fabs(levelAt(fresh, pad, length / 2 - pad) - 0.5) < 1e-4,
			"the part of the clip inside the range is missing from the rendered file");
	}

	void refusalsChangeNothing()
	{
		Track* track = newSampleTrack();
		SampleClip* clip = addTake(track, 0, 0.5f);
		const int length = clip->length().getTicks();
		const QString out = m_dir.filePath(QStringLiteral("refused.wav"));
		const ControlResult crossing = run(QStringLiteral("clip.consolidate"), args(track,
			{{QStringLiteral("start"), length / 2}, {QStringLiteral("end"), length * 2},
				{QStringLiteral("out"), out}}));
		QCOMPARE(crossing.errorKind, ControlErrorKind::InvalidArgs);
		// The refusal names the split step in the musician's words: the command key and the raw
		// clip id stay out of the text the GUI shows (TakeLanesPanelTest holds that line).
		QVERIFY(crossing.errorMessage.contains(QStringLiteral("split")));
		const ControlResult empty = run(QStringLiteral("clip.consolidate"), args(track,
			{{QStringLiteral("start"), length * 4}, {QStringLiteral("end"), length * 5},
				{QStringLiteral("out"), out}}));
		QCOMPARE(empty.errorKind, ControlErrorKind::Refused);
		QVERIFY(!QFileInfo::exists(out));
		QCOMPARE(clipsOf(track).size(), std::size_t{1});
		QCOMPARE(clipsOf(track)[0], clip);

		const ControlResult instrument = run(QStringLiteral("clip.consolidate"),
			{{QStringLiteral("track"), addTrack(QStringLiteral("instrument"))}});
		QCOMPARE(instrument.errorKind, ControlErrorKind::InvalidArgs);
	}

	void aDefaultPathIsNeverReused()
	{
		Track* track = newSampleTrack();
		addTake(track, 0, 0.5f);
		const QJsonObject whole{{QStringLiteral("track"), control::trackIdOf(track)}};
		const ControlResult once = run(QStringLiteral("clip.consolidate"), whole);
		QVERIFY2(once.ok, qPrintable(once.errorMessage));
		const ControlResult twice = run(QStringLiteral("clip.consolidate"), whole);
		QVERIFY2(twice.ok, qPrintable(twice.errorMessage));
		const QString a = once.result.value(QStringLiteral("path")).toString();
		const QString b = twice.result.value(QStringLiteral("path")).toString();
		QVERIFY2(a != b, qPrintable(a));
		QVERIFY(QFileInfo::exists(a) && QFileInfo::exists(b));
		QFile::remove(a);
		QFile::remove(b);
	}

	//! A region whose replacement would push the base lane past its span budget is refused
	//! before the render and the checkpoint: no file, no clip removed, composite unchanged.
	void aReplacementTheCompositeCannotCarryIsRefusedBeforeAnythingChanges()
	{
		Track* track = newSampleTrack();
		TakeLaneModel& comp = track->takeLanes();
		const int base = comp.addLane();
		const int other = comp.addLane();
		QVERIFY(base != other);
		SampleClip* clip = addTake(track, 0, 0.5f, other);
		const int length = clip->length().getTicks();
		QVERIFY(comp.selectSegment(0, length, other));
		// The base lane sits at its budget, all of it past the clip's region with a tick to spare:
		// a span that touched the region would merge into the replacement and cost nothing.
		for (int i = 0; i < TakeLaneModel::MaxCompositeSpansPerLane; ++i)
		{
			QVERIFY(comp.selectSegment(length + 1 + 2 * i, length + 2 + 2 * i, base));
		}
		const auto segmentsBefore = comp.segments();
		const QString out = m_dir.filePath(QStringLiteral("refused-budget.wav"));

		const ControlResult done = run(QStringLiteral("clip.consolidate"),
			args(track, {{QStringLiteral("out"), out}}));
		QCOMPARE(done.errorKind, ControlErrorKind::Refused);
		QVERIFY2(done.errorMessage.contains(QStringLiteral("spans")), qPrintable(done.errorMessage));
		QVERIFY(!QFileInfo::exists(out));
		QCOMPARE(clipsOf(track).size(), std::size_t{1});
		QCOMPARE(clipsOf(track)[0], clip);
		QCOMPARE(comp.segments().size(), segmentsBefore.size());
		QCOMPARE(comp.segments().front().laneIndex, other);
		QCOMPARE(comp.segments().front().endTick, length);
	}

	//! One span short of the budget, the same replacement fits: the composite is repainted onto
	//! the base lane, and the clip it names plays the region.
	void aReplacementThatFitsTheBudgetRepaintsTheComposite()
	{
		Track* track = newSampleTrack();
		TakeLaneModel& comp = track->takeLanes();
		const int base = comp.addLane();
		const int other = comp.addLane();
		SampleClip* clip = addTake(track, 0, 0.5f, other);
		const int length = clip->length().getTicks();
		QVERIFY(comp.selectSegment(0, length, other));
		for (int i = 0; i < TakeLaneModel::MaxCompositeSpansPerLane - 1; ++i)
		{
			QVERIFY(comp.selectSegment(length + 1 + 2 * i, length + 2 + 2 * i, base));
		}

		const ControlResult done = run(QStringLiteral("clip.consolidate"), args(track, {}));
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		QVERIFY(done.result.value(QStringLiteral("recomped")).toBool());
		const auto after = clipsOf(track);
		QCOMPARE(after.size(), std::size_t{1});
		QCOMPARE(comp.segments().front().beginTick, 0);
		QCOMPARE(comp.segments().front().laneIndex, base);
		QVERIFY(comp.segments().front().endTick >= length);
	}

	void aClipEndingPastTheLargestTickIsRenderedUpToIt()
	{
		// Clip end = start + length is a tick sum: here it passes the largest tick and wraps
		// negative in tick_t, which dropped the whole clip. The part before the largest tick
		// is still audible and must reach the file.
		Track* track = newSampleTrack();
		const tick_t largest = std::numeric_limits<tick_t>::max();
		SampleClip* clip = addTake(track, largest - 20, 0.5f);
		QVERIFY(clip->length().getTicks() > 20);
		const QString out = m_dir.filePath(QStringLiteral("nearLargestTick.wav"));
		const ClipConsolidate::Result rendered = ClipConsolidate::render({clip}, largest - 20, largest,
			out);
		QVERIFY2(rendered.ok, qPrintable(rendered.error));
		auto* fresh = dynamic_cast<SampleClip*>(track->createClip(TimePos(largest - 20)));
		fresh->setSampleFile(out);
		fresh->changeLength(TimePos(20));
		fresh->setAutoResize(false);
		QVERIFY2(std::fabs(levelAt(fresh, 2, 18) - 0.5) < 1e-4,
			"the clip's audio before the largest tick is missing from the rendered file");
	}

	void aClipOffsetPastTheLargestTickContributesNothing()
	{
		// The offset carries the clip's audio past the largest tick, where no tick of the mix
		// can hold it. start + offset wraps in tick_t; the clip must still contribute nothing.
		Track* track = newSampleTrack();
		SampleClip* clip = addTake(track, 1, 0.5f);
		// Set the timeline offset directly. SampleClip's override also converts ticks to an int
		// frame cache, which is a separate out-of-range conversion for this deliberately huge value.
		clip->Clip::setStartTimeOffset(TimePos(std::numeric_limits<tick_t>::max()));
		const tick_t length = clip->length().getTicks();
		const QString out = m_dir.filePath(QStringLiteral("offsetPastLargestTick.wav"));
		const ClipConsolidate::Result rendered = ClipConsolidate::render({clip}, 0, 2 * length, out);
		QVERIFY2(rendered.ok, qPrintable(rendered.error));
		auto* fresh = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		fresh->setSampleFile(out);
		fresh->changeLength(TimePos(2 * length));
		fresh->setAutoResize(false);
		QCOMPARE(levelAt(fresh, 0, 2 * length), 0.0);
	}

	// Both tests run under an address-space cap (see the step that records the RED run): an
	// unfixed render asks for terabytes, fails at the allocation, and is caught below as a
	// failure rather than an out-of-memory kill of the host.
	void aRangeTooLargeToRenderIsRefusedBeforeItIsAllocated()
	{
		const QString out = m_dir.filePath(QStringLiteral("huge.wav"));
		try
		{
			// The whole tick_t width: about 2^32 ticks of mix at any tempo.
			const ClipConsolidate::Result rendered = ClipConsolidate::render({},
				std::numeric_limits<tick_t>::min() + 1, std::numeric_limits<tick_t>::max(), out);
			QVERIFY(!rendered.ok);
			QVERIFY2(rendered.error.contains(QStringLiteral("limit")), qPrintable(rendered.error));
		}
		catch (const std::bad_alloc&)
		{
			QFAIL("render() allocated the whole tick range instead of refusing it");
		}
		QVERIFY(!QFileInfo::exists(out));
	}

	void theWholeSongRangeOfACommandIsRefusedAndChangesNothing()
	{
		Track* track = newSampleTrack();
		SampleClip* clip = addTake(track, 0, 0.5f);
		const QString out = m_dir.filePath(QStringLiteral("whole.wav"));
		try
		{
			// Every tick a song can hold: about 9999 bars, several hundred million frames at 140 BPM.
			const ControlResult refused = run(QStringLiteral("clip.consolidate"), args(track,
				{{QStringLiteral("start"), 0}, {QStringLiteral("end"), MaxSongLength},
					{QStringLiteral("out"), out}}));
			QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
			QVERIFY2(refused.errorMessage.contains(QStringLiteral("limit")), qPrintable(refused.errorMessage));
		}
		catch (const std::bad_alloc&)
		{
			QFAIL("clip.consolidate allocated the whole song range instead of refusing it");
		}
		QVERIFY(!QFileInfo::exists(out));
		QCOMPARE(clipsOf(track).size(), std::size_t{1});
		QCOMPARE(clipsOf(track)[0], clip);
	}

	/*! A render the kernel cuts short must not take the file that was already at the destination
	 *  with it. sf_open(SFM_WRITE) empties the path before the write can fail (the finding), so the
	 *  output has to be written beside the destination and moved over it only after a close that
	 *  succeeded. RLIMIT_FSIZE is the full disk / failed device the failure mode describes, made
	 *  deterministic: no timing, no race. */
	void aFailedWriteKeepsTheFileThatWasAtTheDestination()
	{
#if !defined(Q_OS_UNIX)
		QSKIP("RLIMIT_FSIZE is a POSIX facility");
#else
		Track* track = newSampleTrack();
		SampleClip* clip = addTake(track, 0, 0.5f);
		const tick_t length = clip->length().getTicks();
		const QString destination = m_dir.filePath(QStringLiteral("destination.wav"));
		const ClipConsolidate::Result first = ClipConsolidate::render({clip}, 0, length, destination);
		QVERIFY2(first.ok, qPrintable(first.error));
		QFile original(destination);
		QVERIFY(original.open(QIODevice::ReadOnly));
		const QByteArray before = original.readAll();
		original.close();
		QVERIFY(!before.isEmpty());

		{
			ScopedFileSizeLimit limit(1024);
			QVERIFY2(limit.active(), "RLIMIT_FSIZE must be enforceable for this test to mean anything");
			const ClipConsolidate::Result cut = ClipConsolidate::render({clip}, 0, length, destination);
			QVERIFY2(!cut.ok, "a write the kernel cuts short must be reported as a failure");
			QVERIFY2(cut.error.contains(QStringLiteral("writing")), qPrintable(cut.error));
		}

		QFile kept(destination);
		QVERIFY2(kept.exists(), "the failed render removed the file that was at the destination");
		QVERIFY(kept.open(QIODevice::ReadOnly));
		const QByteArray after = kept.readAll();
		kept.close();
		QVERIFY2(after == before, "the failed render truncated the file that was at the destination");
		QCOMPARE(QDir(m_dir.path()).entryList({QStringLiteral("*.part.*")}, QDir::Files), QStringList());

		// The install still replaces the destination wholly once a render succeeds: the shorter
		// range's file is what plays, not the previous longer one with its head overwritten.
		const ClipConsolidate::Result shorter = ClipConsolidate::render({clip}, 0, length / 4, destination);
		QVERIFY2(shorter.ok, qPrintable(shorter.error));
		QFile replaced(destination);
		QVERIFY(replaced.exists());
		QVERIFY(replaced.open(QIODevice::ReadOnly));
		QVERIFY(replaced.readAll() != before);
		replaced.close();
		QCOMPARE(QDir(m_dir.path()).entryList(
			{QStringLiteral("*.part.*"), QStringLiteral("*.backup.*")}, QDir::Files), QStringList());
#endif
	}

	/*! A destination whose name is not ASCII is written at exactly that name and plays back, even
	 *  where the platform's narrow file-name API cannot carry it (the finding: the path was
	 *  converted with toLocal8Bit() for sf_open() while Qt, which created the directory, used the
	 *  wide one). NarrowPathsAsciiOnly makes that platform deterministic on Linux. */
	void aNonAsciiDestinationIsWrittenWhereTheNarrowPathApiCannotNameIt()
	{
		Track* track = newSampleTrack();
		SampleClip* clip = addTake(track, 0, 0.5f);
		const tick_t length = clip->length().getTicks();
		const QString out = m_dir.filePath(QStringLiteral("Ünïcødé 日本語/été 音.wav"));
		ClipConsolidate::Result rendered;
		{
			NarrowPathsAsciiOnly narrowApi;
			rendered = ClipConsolidate::render({clip}, 0, length, out);
		}
		QVERIFY2(rendered.ok, qPrintable(rendered.error));
		QVERIFY(QFileInfo(out).isFile());
		QCOMPARE(QDir(QFileInfo(out).absolutePath()).entryList({QStringLiteral("*.part.*")}, QDir::Files),
			QStringList());
		auto* fresh = dynamic_cast<SampleClip*>(track->createClip(TimePos(2 * length)));
		fresh->setSampleFile(out);
		fresh->changeLength(TimePos(length));
		fresh->setAutoResize(false);
		QVERIFY(std::fabs(levelAt(fresh, length / 8, length - length / 8) - 0.5) < 1e-4);
	}

private:
	Track* newSampleTrack()
	{
		ControlResult error;
		return control::resolveTrack(addTrack(QStringLiteral("sample")), &error);
	}

	QJsonObject args(Track* track, QJsonObject extra)
	{
		extra.insert(QStringLiteral("track"), control::trackIdOf(track));
		if (!extra.contains(QStringLiteral("out")))
		{
			extra.insert(QStringLiteral("out"), m_dir.filePath(QStringLiteral("c%1.wav").arg(++m_files)));
		}
		return extra;
	}

	QTemporaryDir m_dir;
	int m_files = 0;
};

QTEST_GUILESS_MAIN(ClipConsolidateTest)
#include "ClipConsolidateTest.moc"
