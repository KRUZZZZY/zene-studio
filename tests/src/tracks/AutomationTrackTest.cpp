/*
 * AutomationTrackTest.cpp
 *
 * Copyright (c) 2017 Lukas W <lukaswhl/at/gmail.com>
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

#include <QtTest>
#include <QDir>
#include <QFile>
#include <QDomDocument>
#include <QScopeGuard>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>

#include "AutomationClip.h"
#include "AutomationTrack.h"
#include "DetuningHelper.h"
#include "InlineAutomation.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "PatternClip.h"
#include "PatternTrack.h"
#include "PatternStore.h"

#include "Engine.h"
#include "Song.h"

namespace
{

struct ArrayAllocationStats
{
	std::size_t cap;
	std::size_t count = 0;
	std::size_t largest = 0;
	std::size_t rejected = 0;
};

thread_local ArrayAllocationStats* activeArrayAllocationStats = nullptr;

class ScopedArrayAllocationCap
{
public:
	explicit ScopedArrayAllocationCap(std::size_t cap) : m_previous(activeArrayAllocationStats), m_stats{cap}
	{
		activeArrayAllocationStats = &m_stats;
	}

	~ScopedArrayAllocationCap() { stop(); }

	void stop()
	{
		if (activeArrayAllocationStats == &m_stats)
		{
			activeArrayAllocationStats = m_previous;
		}
	}

	std::size_t count() const { return m_stats.count; }
	std::size_t largest() const { return m_stats.largest; }
	std::size_t rejected() const { return m_stats.rejected; }

private:
	ArrayAllocationStats* m_previous;
	ArrayAllocationStats m_stats;
};

template<typename Clip>
float* visibleAutomationSamples(Clip& clip, const lmms::TimePos& segmentStart,
	std::int64_t firstOffset, std::size_t count)
{
	if constexpr (requires { clip.valuesAfter(segmentStart, firstOffset, count); })
	{
		return clip.valuesAfter(segmentStart, firstOffset, count);
	}
	else
	{
		return clip.valuesAfter(segmentStart);
	}
}

//! Whether @a T names the value that means "no track", rather than leaving callers a bare -1.
template<typename T>
concept NamesNoTrackId = requires { T::NoTrackId; };

//! include/AutomationTrack.h as the compiler sees it - the regression reads the public contract it states.
QString automationTrackHeader()
{
	const QString path = QDir(QCoreApplication::applicationDirPath())
		.filePath(QStringLiteral("../../include/AutomationTrack.h"));
	QFile header(path);
	return header.open(QIODevice::ReadOnly) ? QString::fromUtf8(header.readAll()) : QString();
}

//! The public doc comment directly above followsTrack()'s declaration.
QString followsTrackDocComment(const QString& header)
{
	const int declaration = header.indexOf(QStringLiteral("int followsTrack()"));
	const int comment = declaration < 0 ? -1 : header.lastIndexOf(QStringLiteral("/*!"), declaration);
	return comment < 0 ? QString() : header.mid(comment, declaration - comment);
}

/*! The sentinel's public contract, compiled only when the class names it: NoTrackId is -1, a lane at
 *  NoTrackId saves no `follows` attribute, and 0 - a REAL track id - is written as one. A template,
 *  so a tree without the name still builds and the test fails on the QVERIFY below rather than at
 *  compile time. */
template<typename Lane>
void checkNoTrackSentinel()
{
	QVERIFY2(NamesNoTrackId<Lane>, "AutomationTrack must name its no-track value instead of documenting 0 as none");
	if constexpr (NamesNoTrackId<Lane>)
	{
		QCOMPARE(Lane::NoTrackId, -1);

		Lane lane(lmms::Engine::getSong());
		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("automationtrack"));
		lane.setFollowsTrack(Lane::NoTrackId);
		lane.saveTrackSpecificSettings(doc, element, false);
		QVERIFY2(!element.hasAttribute(QStringLiteral("follows")), "NoTrackId must save no follows attribute");

		lane.setFollowsTrack(0);  // ids start at 0, so 0 is track 0 and must be written, not dropped
		lane.saveTrackSpecificSettings(doc, element, false);
		QCOMPARE(element.attribute(QStringLiteral("follows")), QStringLiteral("0"));
	}
}

} // namespace

void* operator new[](std::size_t size)
{
	if (activeArrayAllocationStats != nullptr)
	{
		++activeArrayAllocationStats->count;
		activeArrayAllocationStats->largest = std::max(activeArrayAllocationStats->largest, size);
		if (size > activeArrayAllocationStats->cap)
		{
			++activeArrayAllocationStats->rejected;
			throw std::bad_alloc();
		}
	}
	if (void* memory = std::malloc(size == 0 ? 1 : size)) { return memory; }
	throw std::bad_alloc();
}

void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

class AutomationTrackTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		using namespace lmms;
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		using namespace lmms;
		Engine::destroy();
	}

	void testClipLinear()
	{
		using namespace lmms;

		AutomationClip c(nullptr);
		c.setProgressionType(AutomationClip::ProgressionType::Linear);
		c.putValue(0, 0.0, false);
		c.putValue(100, 1.0, false);

		QCOMPARE(c.valueAt(0), 0.0f);
		QCOMPARE(c.valueAt(25), 0.25f);
		QCOMPARE(c.valueAt(50), 0.5f);
		QCOMPARE(c.valueAt(75), 0.75f);
		QCOMPARE(c.valueAt(100), 1.0f);
		QCOMPARE(c.valueAt(150), 1.0f);
	}

	void testClipDiscrete()
	{
		using namespace lmms;

		AutomationClip c(nullptr);
		c.setProgressionType(AutomationClip::ProgressionType::Discrete);
		c.putValue(0, 0.0, false);
		c.putValue(100, 1.0, false);

		QCOMPARE(c.valueAt(0), 0.0f);
		QCOMPARE(c.valueAt(50), 0.0f);
		QCOMPARE(c.valueAt(100), 1.0f);
		QCOMPARE(c.valueAt(150), 1.0f);
	}

	void testValuesAfterPastEnd()
	{
		using namespace lmms;

		AutomationClip c(nullptr);
		c.putValue(0, 0.0, false);
		c.putValue(100, 1.0, false);

		QVERIFY(visibleAutomationSamples(c, TimePos(150), 0, 1) == nullptr);
	}

	void testLargeGapViewportSamples()
	{
		using namespace lmms;

		AutomationClip clip(nullptr);
		clip.setProgressionType(AutomationClip::ProgressionType::Linear);
		clip.putValue(TimePos(0), 0.0f, false);
		clip.putValue(TimePos(1'000'000), 1.0f, false);

		constexpr std::int64_t firstOffset = 499'998;
		constexpr std::size_t visibleCount = 5;
		std::unique_ptr<float[]> values;
		ScopedArrayAllocationCap allocationCap(4096);
		try
		{
			values.reset(visibleAutomationSamples(clip, TimePos(0), firstOffset, visibleCount));
		}
		catch (const std::bad_alloc&)
		{
			// The capped allocator records the oversized request without reserving it.
		}
		allocationCap.stop();

		QCOMPARE(allocationCap.rejected(), std::size_t(0));
		QVERIFY(values);
		QCOMPARE(allocationCap.count(), std::size_t(1));
		QVERIFY(allocationCap.largest() <= std::size_t(4096));
		for (std::size_t i = 0; i < visibleCount; ++i)
		{
			const TimePos tick(static_cast<tick_t>(firstOffset + static_cast<std::int64_t>(i)));
			QCOMPARE(values[i], clip.valueAt(tick));
		}
	}

	void testExtremeHermiteTickSpan()
	{
		using namespace lmms;

		AutomationClip clip(nullptr);
		QDomDocument document;
		QVERIFY(document.setContent(QStringLiteral(
			"<automationclip pos='0' prog='2' tens='1' autoresize='0'>"
			"<time pos='-2147483648' value='0' outValue='0' inTan='0' outTan='0' lockedTan='1'/>"
			"<time pos='2147483647' value='1' outValue='1' inTan='0' outTan='0' lockedTan='1'/>"
			"</automationclip>")));
		clip.loadSettings(document.documentElement());

		QCOMPARE(clip.valueAt(TimePos(0)), 0.5f);
	}

	void testValuesAfterChecksEndBeforeIncrement()
	{
		const auto sourcePath = QDir(QCoreApplication::applicationDirPath())
			.filePath("../../src/core/AutomationClip.cpp");
		QFile source(sourcePath);
		QVERIFY2(source.open(QIODevice::ReadOnly), qPrintable(sourcePath));

		const QByteArray contents = source.readAll();
		const int functionStart = contents.indexOf("float *AutomationClip::valuesAfter");
		QVERIFY(functionStart >= 0);

		const int functionEnd = contents.indexOf("\n}\n", functionStart);
		QVERIFY(functionEnd >= 0);
		const QByteArray function = contents.mid(functionStart, functionEnd - functionStart);
		const int endCheck = function.indexOf("if (v == m_timeMap.end()");
		const int increment = function.indexOf("std::next(v)");
		QVERIFY2(endCheck >= 0 && increment >= 0 && endCheck < increment,
			"valuesAfter must check for end() before advancing the iterator");
	}

	void testClips()
	{
		using namespace lmms;

		FloatModel model;

		auto song = Engine::getSong();
		AutomationTrack track(song);

		AutomationClip c1(&track);
		c1.setProgressionType(AutomationClip::ProgressionType::Linear);
		c1.putValue(0, 0.0, false);
		c1.putValue(10, 1.0, false);
		c1.movePosition(0);
		c1.addObject(&model);

		AutomationClip c2(&track);
		c2.setProgressionType(AutomationClip::ProgressionType::Linear);
		c2.putValue(0, 0.0, false);
		c2.putValue(100, 1.0, false);
		c2.movePosition(100);
		c2.addObject(&model);

		AutomationClip c3(&track);
		c3.addObject(&model);
		//XXX: Why is this even necessary?
		c3.clear();

		QCOMPARE(song->automatedValuesAt(  0)[&model], 0.0f);
		QCOMPARE(song->automatedValuesAt(  5)[&model], 0.5f);
		QCOMPARE(song->automatedValuesAt( 10)[&model], 1.0f);
		QCOMPARE(song->automatedValuesAt( 50)[&model], 1.0f);
		QCOMPARE(song->automatedValuesAt(100)[&model], 0.0f);
		QCOMPARE(song->automatedValuesAt(150)[&model], 0.5f);
	}

	void testLengthRespected()
	{
		using namespace lmms;

		FloatModel model;

		auto song = Engine::getSong();
		AutomationTrack track(song);

		AutomationClip c(&track);
		c.setProgressionType(AutomationClip::ProgressionType::Linear);
		c.addObject(&model);

		c.putValue(0, 0.0, false);
		c.putValue(100, 1.0, false);

		c.changeLength(100);
		QCOMPARE(song->automatedValuesAt(  0)[&model], 0.0f);
		QCOMPARE(song->automatedValuesAt( 50)[&model], 0.5f);
		QCOMPARE(song->automatedValuesAt(100)[&model], 1.0f);

		c.changeLength(50);
		QCOMPARE(song->automatedValuesAt(  0)[&model], 0.0f);
		QCOMPARE(song->automatedValuesAt( 50)[&model], 0.5f);
		QCOMPARE(song->automatedValuesAt(100)[&model], 0.5f);
	}

	void testInlineAutomation()
	{
		using namespace lmms;

		auto song = Engine::getSong();

		InstrumentTrack instrumentTrack(song);

		MidiClip midiClip(&instrumentTrack);
		midiClip.changeLength(TimePos(4, 0));
		Note* note = midiClip.addNote(Note(TimePos(4, 0)), false);
		note->createDetuning();

		auto clip = note->detuning()->automationClip();
		clip->setProgressionType( AutomationClip::ProgressionType::Linear );
		clip->putValue(TimePos(0, 0), 0.0);
		clip->putValue(TimePos(4, 0), 1.0);

		QCOMPARE(clip->valueAt(TimePos(0, 0)), 0.0f);
		QCOMPARE(clip->valueAt(TimePos(1, 0)), 0.25f);
		QCOMPARE(clip->valueAt(TimePos(2, 0)), 0.5f);
		QCOMPARE(clip->valueAt(TimePos(4, 0)), 1.0f);
	}

	void testCopyUnautomatedInlineAutomation()
	{
		using namespace lmms;

		DetuningHelper original;
		original.setValue(0.75f);

		DetuningHelper copied(original);

		QCOMPARE(copied.value(), original.value());
		QVERIFY(!copied.hasAutomation());
	}

	//! Cluster new-p9-183: an inline automation model loaded from an element that carries no
	//! <automationclip> must DROP the curve it had (reset on absence). The clip object itself is
	//! kept - an editor or a play handle holds it - and the model stays its registered target, so
	//! the load leaves no automation behind and a re-save writes none.
	void testLoadAbsentAutomationClearsInlineAutomation()
	{
		using namespace lmms;

		DetuningHelper helper;
		AutomationClip* clip = helper.automationClip();
		clip->putValue(TimePos(0), 0.0, false);
		clip->putValue(TimePos(48), 1.0, false);
		QVERIFY(helper.hasAutomation());
		QCOMPARE(clip->objects().size(), std::size_t{1});

		// The element of a control without inline automation: its own attributes, no child.
		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("note"));
		doc.appendChild(element);
		helper.loadSettings(element);

		QVERIFY2(!helper.hasAutomation(), "the load kept automation the element does not carry");
		QVERIFY(clip->getTimeMap().isEmpty());
		QCOMPARE(helper.automationClip(), clip);                              // the clip object is kept
		QCOMPARE(clip->objects().size(), std::size_t{1});                     // and still targets this model
		QCOMPARE(clip->objects().front().data(), static_cast<AutomatableModel*>(&helper));

		QDomElement saved = doc.createElement(QStringLiteral("note"));
		doc.appendChild(saved);
		helper.saveSettings(doc, saved);
		QVERIFY2(!doc.toString().contains(QStringLiteral("automationclip")), "the stale curve was saved again");
	}

	//! The other path is unchanged: an element that DOES carry the curve still loads it, and a model
	//! that never had a clip gains none from a load that carries no automation.
	void testLoadPresentAutomationKeepsInlineAutomation()
	{
		using namespace lmms;

		DetuningHelper helper;
		helper.automationClip()->putValue(TimePos(0), 0.0, false);
		helper.automationClip()->putValue(TimePos(48), 1.0, false);
		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("note"));
		doc.appendChild(element);
		helper.saveSettings(doc, element);

		DetuningHelper loaded;
		loaded.loadSettings(element);
		QVERIFY(loaded.hasAutomation());
		QCOMPARE(loaded.automationClip()->getTimeMap().size(), 2);

		DetuningHelper plain;
		QDomElement empty = doc.createElement(QStringLiteral("note"));
		doc.appendChild(empty);
		plain.loadSettings(empty);
		QVERIFY(!plain.hasAutomation());
	}

	void testPatternTrack()
	{
		using namespace lmms;

		auto song = Engine::getSong();
		auto patternStore = Engine::patternStore();
		PatternTrack patternTrack(song);
		AutomationTrack automationTrack(patternStore);
		automationTrack.createClipsForPattern(patternStore->numOfPatterns() - 1);

		QVERIFY(automationTrack.numOfClips());
		auto c1 = dynamic_cast<AutomationClip*>(automationTrack.getClip(0));
		QVERIFY(c1);

		FloatModel model;

		c1->setProgressionType(AutomationClip::ProgressionType::Linear);
		c1->putValue(0, 0.0, false);
		c1->putValue(10, 1.0, false);
		c1->addObject(&model);

		QCOMPARE(patternStore->automatedValuesAt( 0, patternTrack.patternIndex())[&model], 0.0f);
		QCOMPARE(patternStore->automatedValuesAt( 5, patternTrack.patternIndex())[&model], 0.5f);
		QCOMPARE(patternStore->automatedValuesAt(10, patternTrack.patternIndex())[&model], 1.0f);
		QCOMPARE(patternStore->automatedValuesAt(50, patternTrack.patternIndex())[&model], 1.0f);

		PatternTrack patternTrack2(song);

		QCOMPARE(patternStore->automatedValuesAt(5, patternTrack.patternIndex())[&model], 0.5f);
		QVERIFY(! patternStore->automatedValuesAt(5, patternTrack2.patternIndex()).size());

		PatternClip clip(&patternTrack);
		clip.changeLength(TimePos::ticksPerBar() * 2);
		clip.movePosition(0);

		QCOMPARE(song->automatedValuesAt(0)[&model], 0.0f);
		QCOMPARE(song->automatedValuesAt(5)[&model], 0.5f);
		QCOMPARE(song->automatedValuesAt(TimePos::ticksPerBar() + 5)[&model], 0.5f);
	}

	// PatternTrack::play() takes `startTimeOffset() % patternLength`, so the divisor must
	// stay positive for a playable clip. lengthOfPattern() starts from one bar and only
	// grows, and a bar is never below 6 ticks (192 * 1 / 32, the thinnest time signature),
	// so the divisor is at least 6 here. This pins that invariant; it passes on the
	// unchanged code and is not a red-green regression for a fix.
	void testPatternTrackPlaybackDivisorStaysPositive()
	{
		using namespace lmms;

		auto song = Engine::getSong();
		auto patternStore = Engine::patternStore();
		auto& meter = song->getTimeSigModel();
		meter.numeratorModel().setValue(1);
		meter.denominatorModel().setValue(32);
		auto restoreMeter = qScopeGuard([&meter] {
			meter.numeratorModel().setValue(4);
			meter.denominatorModel().setValue(4);
		});
		QCOMPARE(TimePos::ticksPerBar(), tick_t{6});

		PatternTrack patternTrack(song);
		PatternClip clip(&patternTrack);
		clip.changeLength(TimePos::ticksPerBar());
		clip.movePosition(0);

		const bar_t patternBars = patternStore->lengthOfPattern(patternTrack.patternIndex());
		QVERIFY(patternBars >= 1);
		QVERIFY(static_cast<tick_t>(patternBars) * TimePos::ticksPerBar() > 0);

		patternTrack.play(TimePos(0), 4410, 0, -1);
	}

	// BUG new-p15-268 (ported as new-p15-268-port): the public comment said `0` means no track,
	// while 0 is a real track id and -1 is the sentinel the code uses
	// (saveTrackSpecificSettings writes `follows` only for a non-negative id;
	// automation.get_state reports no owner for a negative one). A caller who
	// followed the comment and called setFollowsTrack(0) to clear the association
	// instead made the lane follow track 0.
	void testFollowsTrackDocumentsTheNoTrackSentinel()
	{
		using namespace lmms;

		checkNoTrackSentinel<AutomationTrack>();

		const QString header = automationTrackHeader();
		QVERIFY2(!header.isEmpty(), "include/AutomationTrack.h must be readable from the test binary");
		const QString documented = followsTrackDocComment(header);
		QVERIFY2(!documented.isEmpty(), "followsTrack() must state its public contract in a doc comment");
		QVERIFY2(!documented.contains(QStringLiteral("0 for none")),
			qPrintable(QStringLiteral("followsTrack() still documents 0 as no track, but 0 is track 0: ") + documented));
		QVERIFY2(documented.contains(QStringLiteral("NoTrackId")) && documented.contains(QStringLiteral("-1")),
			qPrintable(QStringLiteral("followsTrack() must document NoTrackId (-1) as the no-track value: ") + documented));
	}

	// A `follows` attribute that is not a number is not a track id: track ids start at
	// 0, so a failed conversion must not become track 0 (QString::toInt() returns 0
	// and only sets `ok`).
	void testMalformedFollowsIdIsNoTrack()
	{
		using namespace lmms;

		auto song = Engine::getSong();
		AutomationTrack track(song);

		QDomDocument doc;
		QDomElement elem = doc.createElement("automationtrack");
		doc.appendChild(elem);

		elem.setAttribute("follows", "bad");
		track.loadTrackSpecificSettings(elem);
		QCOMPARE(track.followsTrack(), -1);

		// A well-formed id still loads, and a lane that follows nothing stays -1.
		elem.setAttribute("follows", "3");
		track.loadTrackSpecificSettings(elem);
		QCOMPARE(track.followsTrack(), 3);

		QDomElement bare = doc.createElement("automationtrack");
		doc.appendChild(bare);
		track.loadTrackSpecificSettings(bare);
		QCOMPARE(track.followsTrack(), -1);
	}

	// Track ids start at 0 and -1 is the no-track sentinel, so a NEGATIVE `follows`
	// is not a track id either. It used to load verbatim (-2), but saveTrackSpecificSettings
	// only writes non-negative ids, so the value vanished on save and the lane came back
	// as -1: the same project meant two different things before and after a save.
	void testNegativeFollowsIdIsNoTrack()
	{
		using namespace lmms;

		auto song = Engine::getSong();
		AutomationTrack track(song);

		QDomDocument doc;
		QDomElement elem = doc.createElement("automationtrack");
		doc.appendChild(elem);

		// The reported case and the negative extremes: all below the sentinel.
		elem.setAttribute("follows", "-2");
		track.loadTrackSpecificSettings(elem);
		QCOMPARE(track.followsTrack(), -1);

		elem.setAttribute("follows", "-1");
		track.loadTrackSpecificSettings(elem);
		QCOMPARE(track.followsTrack(), -1);

		elem.setAttribute("follows", "-2147483648");
		track.loadTrackSpecificSettings(elem);
		QCOMPARE(track.followsTrack(), -1);

		// Track 0 is a real track, not the sentinel, so the check must keep it.
		elem.setAttribute("follows", "0");
		track.loadTrackSpecificSettings(elem);
		QCOMPARE(track.followsTrack(), 0);

		// A numeric value that does not fit an int is not an id either.
		elem.setAttribute("follows", "2147483648");
		track.loadTrackSpecificSettings(elem);
		QCOMPARE(track.followsTrack(), -1);

		// Save/reload must not change what the load decided: the saver omits negative
		// ids, so reloading the saved element has to agree with the loaded value.
		elem.setAttribute("follows", "-2");
		track.loadTrackSpecificSettings(elem);
		QDomElement saved = doc.createElement("automationtrack");
		doc.appendChild(saved);
		track.saveTrackSpecificSettings(doc, saved, false);
		QVERIFY(!saved.hasAttribute("follows"));
		AutomationTrack reloaded(song);
		reloaded.loadTrackSpecificSettings(saved);
		QCOMPARE(reloaded.followsTrack(), track.followsTrack());
	}

	void testGlobalAutomation()
	{
		using namespace lmms;

		// Global automation should not have priority, see https://github.com/LMMS/lmms/issues/4268
		// Tests regression caused by 75077f6200a5aee3a5821aae48a3b8466ed8714a
		auto song = Engine::getSong();

		auto globalTrack = song->globalAutomationTrack();
		AutomationClip globalClip(globalTrack);

		AutomationTrack localTrack(song);
		AutomationClip localClip(&localTrack);

		FloatModel model;
		globalClip.setProgressionType(AutomationClip::ProgressionType::Discrete);
		localClip.setProgressionType(AutomationClip::ProgressionType::Discrete);
		globalClip.addObject(&model);
		localClip.addObject(&model);
		globalClip.putValue(0, 100.0f, false);
		localClip.putValue(0, 50.0f, false);

		QCOMPARE(song->automatedValuesAt(0)[&model], 50.0f);
	}

};

QTEST_GUILESS_MAIN(AutomationTrackTest)
#include "AutomationTrackTest.moc"
