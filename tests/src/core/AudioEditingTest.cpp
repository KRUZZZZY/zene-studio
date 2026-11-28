/*
 * AudioEditingTest.cpp - the L05 audio edits: fade shapes, handles, automatic fades, range fades, splits, slices, beat mapping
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

/*! 0.5.0 L05: the two new fade shapes (gain, name, the clip file), the fade handles' geometry, the
 *  automatic fade rendering on an unedited clip (and only while it is on), range.fade (from the range's
 *  edges, and batch lengths; one undo step), clip.transients and clip.split_at (beats, markers,
 *  transients; one undo step), clip.slice_to_instrument (skipped without SlicerT) and
 *  transport.tempo_map_from_clip. */

#include <QtTest>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

#include <QDomDocument>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QMouseEvent>
#include <QSignalSpy>

#include "../../../plugins/SlicerT/SlicerTWaveform.h"

#include "ArrangementEdits.h"
#include "AudioBurstSupport.h"
#include "ClipEdits.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "ImportDetectionDsp.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "PluginView.h"
#include "ProjectMarkers.h"
#include "SampleClipOverlays.h"
#include "SamplePlayHandle.h"
#include "SampleWindow.h"
#include "TempoMap.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

int clipsOn(const Track* track) { return static_cast<int>(track->getClips().size()); }

//! The transient count clip.transients reports for @a clip (the onset rule the slices are cut at).
int transientCount(SampleClip* clip)
{
	return run(QStringLiteral("clip.transients"), {{QStringLiteral("clip"), control::clipIdOf(clip)}})
		.result.value(QStringLiteral("count")).toInt();
}

//! One MIDI note of a slice track: its start and end ticks in the slice clip, and its key.
struct SliceNote { int start; int end; int key; };

//! The notes of a slice track's MIDI clip, in the order they are stored.
std::vector<SliceNote> sliceNotes(const MidiClip& clip)
{
	std::vector<SliceNote> out;
	for (const Note* note : clip.notes())
	{
		out.push_back({static_cast<int>(note->pos().getTicks()), static_cast<int>(note->endPos().getTicks()), note->key()});
	}
	return out;
}

//! The boundaries SlicerT saved for @a track: slice_0 .. slice_(totalSlices - 1), normalised to the source sample.
std::vector<double> savedBoundaries(InstrumentTrack& track)
{
	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("root"));
	const QDomElement state = track.saveState(doc, root).elementsByTagName(QStringLiteral("slicert")).at(0).toElement();
	const int count = state.attribute(QStringLiteral("totalSlices")).toInt();
	std::vector<double> out;
	for (int i = 0; i < count; ++i) { out.push_back(state.attribute(QStringLiteral("slice_%1").arg(i)).toDouble()); }
	return out;
}

} // namespace

class AudioEditingTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		QDir::addSearchPath("plugins", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		run(QStringLiteral("arrangement.modes"), {{QStringLiteral("auto_fade_ms"), 0}, {QStringLiteral("show_transients"), false}});
		ControlRegistry::setReady(false);
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	void theNewFadeShapes()
	{
		QCOMPARE(fadeShapeGain(FadeShape::Logarithmic, 0.5), 0.75f);
		QCOMPARE(fadeShapeGain(FadeShape::SCurve, 0.5), 0.5f);
		QCOMPARE(fadeShapeGain(FadeShape::SCurve, 0.25), 0.15625f);
		FadeShape parsed = FadeShape::Linear;
		QVERIFY(fadeShapeFromName(QStringLiteral("s_curve"), &parsed) && parsed == FadeShape::SCurve);
		QCOMPARE(fadeShapeName(FadeShape::Logarithmic), QStringLiteral("logarithmic"));
		SampleClip* clip = test::sampleClipOf(test::burstAudio(192, {}));
		QVERIFY(run(QStringLiteral("clip.set_fade"), {{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("fade_in"), 24},
			{QStringLiteral("fade_in_shape"), QStringLiteral("s_curve")}}).ok);
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("root"));
		const QDomElement saved = clip->saveState(doc, root);
		auto* other = dynamic_cast<SampleClip*>(clip->getTrack()->createClip(TimePos(384)));
		other->restoreState(saved);
		QCOMPARE(other->clipEdits().fadeInShape, FadeShape::SCurve);
	}

	void theFadeHandlesGeometry()
	{
		ClipEdits edits;
		edits.fadeInTicks = 24;
		edits.fadeOutTicks = 48;
		const gui::ClipOverlayFrame frame{1.f, 0, 192, 2, 60};
		QCOMPARE(gui::fadeHandleAt(edits, 192, frame, QPoint(26, 4)), gui::FadeHandle::In);
		QCOMPARE(gui::fadeHandleAt(edits, 192, frame, QPoint(143, 4)), gui::FadeHandle::Out);
		QCOMPARE(gui::fadeHandleAt(edits, 192, frame, QPoint(80, 4)), gui::FadeHandle::None);
		QCOMPARE(gui::fadeHandleAt(edits, 192, frame, QPoint(24, 50)), gui::FadeHandle::None);  // below the handles
		QCOMPARE(gui::fadeTicksAt(gui::FadeHandle::In, 60, 192, frame), 60);
		QCOMPARE(gui::fadeTicksAt(gui::FadeHandle::Out, 150, 192, frame), 42);
		QCOMPARE(gui::fadeTicksAt(gui::FadeHandle::In, 500, 192, frame), 192);  // clamped to the clip
	}

	void anAutomaticFadeRampsAnUneditedClip()
	{
		const int rate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
		std::vector<SampleFrame> level(static_cast<std::size_t>(rate), SampleFrame(0.5f, 0.5f));
		SampleClip* clip = test::sampleClipOf(level);
		QVERIFY(clip->clipEdits().isNeutral());
		QVERIFY(run(QStringLiteral("arrangement.modes"), {{QStringLiteral("auto_fade_ms"), 10}}).ok);
		QCOMPARE(arrangement::autoFadeMs(), 10);
		const auto fadeFrames = static_cast<std::size_t>(rate / 100);
		// Long enough for the fade plus the frames read after it at any rate (10 ms is 1920 frames at 192 kHz).
		std::vector<SampleFrame> buffer(std::max<std::size_t>(1024, fadeFrames + 64), SampleFrame(0.f, 0.f));
		{
			SamplePlayHandle handle(clip);
			handle.play(std::span<SampleFrame>(buffer));
		}
		QVERIFY2(std::abs(buffer[0].left()) < 0.01f, "the clip starts silent");
		QVERIFY(buffer[fadeFrames / 2].left() > 0.1f && buffer[fadeFrames / 2].left() < 0.4f);
		QVERIFY(std::abs(buffer[fadeFrames + 10].left() - 0.5f) < 0.01f);
		QVERIFY(run(QStringLiteral("arrangement.modes"), {{QStringLiteral("auto_fade_ms"), 0}}).ok);
		std::fill(buffer.begin(), buffer.end(), SampleFrame(0.f, 0.f));
		{
			SamplePlayHandle handle(clip);
			handle.play(std::span<SampleFrame>(buffer));
		}
		QVERIFY2(std::abs(buffer[0].left() - 0.5f) < 0.01f, "with the automatic fade off an unedited clip is untouched");
	}

	void aRangeFadesTheClipsItTouches()
	{
		SampleClip* a = test::sampleClipOf(test::burstAudio(192, {}));
		a->changeLength(TimePos(192));
		a->setAutoResize(false);
		auto* b = dynamic_cast<SampleClip*>(a->getTrack()->createClip(TimePos(192)));
		b->changeLength(TimePos(192));
		Track* audio = a->getTrack();
		const QString track = control::trackIdOf(audio);
		QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), 144}, {QStringLiteral("end"), 240},
			{QStringLiteral("tracks"), QJsonArray{track}}}).ok);
		QVERIFY(run(QStringLiteral("range.fade"), {}).ok);
		QCOMPARE(a->clipEdits().fadeOutTicks, 48);  // its end is inside: out over 144..192
		QCOMPARE(b->clipEdits().fadeInTicks, 48);   // its start is inside: in over 192..240
		QVERIFY(run(QStringLiteral("control.undo")).ok);  // a track checkpoint: the clips are rebuilt, so read them from the track
		QCOMPARE(audio->getClips().size(), std::size_t{2});
		for (const Clip* clip : audio->getClips()) { QVERIFY(!clip->clipEdits().hasFade()); }
		// A clip wholly inside the range has no edge at it: nothing is faded (review L05-L09-L08-1 #11).
		QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), 0}, {QStringLiteral("end"), 960},
			{QStringLiteral("tracks"), QJsonArray{track}}}).ok);
		run(QStringLiteral("range.fade"), {});
		for (const Clip* clip : audio->getClips()) { QVERIFY(!clip->clipEdits().hasFade()); }
		QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), 144}, {QStringLiteral("end"), 240},
			{QStringLiteral("tracks"), QJsonArray{track}}}).ok);
		QVERIFY(run(QStringLiteral("range.fade"), {{QStringLiteral("fade_in"), 12}, {QStringLiteral("shape"), QStringLiteral("logarithmic")}}).ok);
		for (const Clip* clip : audio->getClips())
		{
			QCOMPARE(clip->clipEdits().fadeInTicks, 12);
			QCOMPARE(clip->clipEdits().fadeInShape, FadeShape::Logarithmic);
		}
		run(QStringLiteral("range.clear"));
	}

	void splittingAtBeatsMarkersAndTransients()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		clip->changeLength(TimePos(192));
		clip->setAutoResize(false);
		const QString id = control::clipIdOf(clip);
		const ControlResult beats = run(QStringLiteral("clip.split_at"), {{QStringLiteral("clip"), id}, {QStringLiteral("at"), QStringLiteral("beats")}});
		QVERIFY2(beats.ok, qPrintable(beats.errorMessage));
		QCOMPARE(clipsOn(track), 4);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(clipsOn(track), 1);
		QVERIFY(run(QStringLiteral("marker.add"), {{QStringLiteral("tick"), 100}}).ok);
		QVERIFY(run(QStringLiteral("clip.split_at"), {{QStringLiteral("clip"), control::clipIdOf(track->getClips().front())},
			{QStringLiteral("at"), QStringLiteral("markers")}}).ok);
		QCOMPARE(clipsOn(track), 2);
		QCOMPARE(run(QStringLiteral("clip.split_at"), {{QStringLiteral("clip"), control::clipIdOf(track->getClips().front())},
			{QStringLiteral("at"), QStringLiteral("transients")}}).errorKind, ControlErrorKind::Refused);  // a MIDI clip has no audio

		SampleClip* audio = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
		const QJsonArray found = run(QStringLiteral("clip.transients"), {{QStringLiteral("clip"), control::clipIdOf(audio)}})
			.result.value(QStringLiteral("transients")).toArray();
		QCOMPARE(found.size(), 4);
		QVERIFY(std::abs(found.at(1).toObject().value(QStringLiteral("tick")).toInt() - 58) <= 6);
		QVERIFY(run(QStringLiteral("clip.split_at"), {{QStringLiteral("clip"), control::clipIdOf(audio)}, {QStringLiteral("at"), QStringLiteral("transients")}}).ok);
		QCOMPARE(clipsOn(audio->getTrack()), 5);  // a cut at each of the four hits, all inside the clip (the first at tick 10)
	}

	//! `at: "positions"` takes song ticks. An entry that is not a whole number is
	//! a caller error, and it is reported as one: it used to become a silent 0
	//! that the out-of-range filter then dropped, so the command answered success
	//! having cut at the other positions only.
	void splittingAtPositionsRefusesAnEntryThatIsNotATick()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		clip->changeLength(TimePos(192));
		clip->setAutoResize(false);
		const QString id = control::clipIdOf(clip);

		const ControlResult mixed = run(QStringLiteral("clip.split_at"),
			{{QStringLiteral("clip"), id}, {QStringLiteral("at"), QStringLiteral("positions")},
				{QStringLiteral("positions"), QJsonArray{48, QStringLiteral("oops")}}});
		QVERIFY2(!mixed.ok, "a split position that is not a tick was ignored and the rest went ahead");
		QCOMPARE(mixed.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(clipsOn(track), 1);   // nothing was cut, not even at the valid 48

		// A whole number inside the clip still cuts, and one outside it is still
		// ignored (the command's own documented contract).
		QVERIFY(run(QStringLiteral("clip.split_at"), {{QStringLiteral("clip"), id},
			{QStringLiteral("at"), QStringLiteral("positions")},
			{QStringLiteral("positions"), QJsonArray{48, 100000}}}).ok);
		QCOMPARE(clipsOn(track), 2);
	}

	void slicingToASamplerTrack()
	{
		SampleClip* audio = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
		const int before = static_cast<int>(Engine::getSong()->tracks().size());
		const ControlResult sliced = run(QStringLiteral("clip.slice_to_instrument"), {{QStringLiteral("clip"), control::clipIdOf(audio)}});
		if (sliced.errorKind == ControlErrorKind::Requires) { QSKIP("this build's plug-in folder has no SlicerT"); }
		QVERIFY2(sliced.ok, qPrintable(sliced.errorMessage));
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), before + 1);
		auto* slices = dynamic_cast<InstrumentTrack*>(Engine::getSong()->tracks().back());
		QVERIFY(slices != nullptr);
		auto* notes = dynamic_cast<MidiClip*>(slices->getClips().front());
		// 5, not 4: the four bursts plus the lead-in at the in-point, which starts before the first burst and is a slice too
		QCOMPARE(notes->notes().size(), std::size_t{5});
		QCOMPARE(notes->notes().front()->key(), slices->baseNote() + 2);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), before);
	}

	void slicingTransientsKeepsTheLeadIn()
	{
		SampleClip* audio = test::sampleClipOf(test::burstAudio(200, {58, 106, 154}));
		const f_cnt_t sourceIn = audio->sampleWindow().sourceIn;
		const double sourceSize = static_cast<double>(audio->sample().sampleSize());
		QVERIFY(sourceSize > 1);
		const double inPoint = static_cast<double>(sourceIn) / sourceSize;
		const int transients = transientCount(audio);
		QCOMPARE(transients, 3);  // setup: the three bursts are all found
		const int clipTicks = static_cast<int>(audio->endPosition().getTicks() - audio->startPosition().getTicks());

		for (const bool explicitAt : {false, true})
		{
			QJsonObject args{{QStringLiteral("clip"), control::clipIdOf(audio)}};
			if (explicitAt) { args.insert(QStringLiteral("at"), QStringLiteral("transients")); }
			const ControlResult sliced = run(QStringLiteral("clip.slice_to_instrument"), args);
			if (sliced.errorKind == ControlErrorKind::Requires) { QSKIP("this build's plug-in folder has no SlicerT"); }
			QVERIFY2(sliced.ok, qPrintable(sliced.errorMessage));
			auto* slices = dynamic_cast<InstrumentTrack*>(Engine::getSong()->tracks().back());
			QVERIFY(slices != nullptr);
			auto* notes = dynamic_cast<MidiClip*>(slices->getClips().front());
			QVERIFY(notes != nullptr);

			// (1) the lead-in is the first note, at tick 0 on SlicerT's slice 1; one note per transient plus that one
			const std::vector<SliceNote> spans = sliceNotes(*notes);
			QCOMPARE(spans.size(), static_cast<std::size_t>(transients + 1));
			QCOMPARE(spans.front().start, 0);
			QCOMPARE(spans.front().key, slices->baseNote() + 2);
			// (2) each note ends where the next starts, so the notes tile the clip
			for (std::size_t i = 0; i + 1 < spans.size(); ++i) { QCOMPARE(spans[i].end, spans[i + 1].start); }
			QCOMPARE(spans.back().end, clipTicks);
			// (3) the saved slicer state: slice 1 is the in-point, slice 2 the first transient after it
			const std::vector<double> bounds = savedBoundaries(*slices);
			QVERIFY(bounds.size() >= 3);
			QVERIFY2(std::abs(bounds[1] - inPoint) < 1e-6,
				qPrintable(QStringLiteral("slice 1 %1 should be the in-point %2").arg(bounds[1]).arg(inPoint)));
			QVERIFY2(bounds[2] > bounds[1],
				qPrintable(QStringLiteral("slice 2 %1 should be after the lead-in %2").arg(bounds[2]).arg(bounds[1])));
			// (4) the result counts the lead-in: the transients plus the head and the lead-in boundary
			QCOMPARE(sliced.result.value(QStringLiteral("slices")).toInt(), transients + 2);
			QVERIFY(run(QStringLiteral("control.undo")).ok);
		}
	}

	void slicingLeadInStartsAtTheTrimmedInPoint()
	{
		SampleClip* audio = test::sampleClipOf(test::burstAudio(200, {58, 106, 154}));
		const double sourceSize = static_cast<double>(audio->sample().sampleSize());
		QVERIFY(sourceSize > 1);
		const f_cnt_t sourceIn = static_cast<f_cnt_t>(30 * Engine::framesPerTick());  // 30 ticks in, before the burst at 58
		audio->setSampleWindow(SampleWindow(sourceIn, audio->sampleWindow().sourceOut));
		QCOMPARE(audio->sampleWindow().sourceIn, sourceIn);
		QVERIFY(sourceIn > 0);
		const int transients = transientCount(audio);
		QCOMPARE(transients, 3);  // setup: the bursts after the in-point are all found
		const int clipTicks = static_cast<int>(audio->endPosition().getTicks() - audio->startPosition().getTicks());

		const ControlResult sliced = run(QStringLiteral("clip.slice_to_instrument"), {{QStringLiteral("clip"), control::clipIdOf(audio)}});
		if (sliced.errorKind == ControlErrorKind::Requires) { QSKIP("this build's plug-in folder has no SlicerT"); }
		QVERIFY2(sliced.ok, qPrintable(sliced.errorMessage));
		auto* slices = dynamic_cast<InstrumentTrack*>(Engine::getSong()->tracks().back());
		QVERIFY(slices != nullptr);
		auto* notes = dynamic_cast<MidiClip*>(slices->getClips().front());
		QVERIFY(notes != nullptr);

		// (1) the lead-in starts at the clip's start, before the first transient
		const std::vector<SliceNote> spans = sliceNotes(*notes);
		QCOMPARE(spans.size(), static_cast<std::size_t>(transients + 1));
		QCOMPARE(spans.front().start, 0);
		QCOMPARE(spans.front().key, slices->baseNote() + 2);
		// (2) the notes tile the clip
		for (std::size_t i = 0; i + 1 < spans.size(); ++i) { QCOMPARE(spans[i].end, spans[i + 1].start); }
		QCOMPARE(spans.back().end, clipTicks);
		// (3) the first boundary is the trimmed in-point
		const std::vector<double> bounds = savedBoundaries(*slices);
		QVERIFY(bounds.size() >= 3);
		const double inPoint = static_cast<double>(sourceIn) / sourceSize;
		QVERIFY2(std::abs(bounds[1] - inPoint) < 1e-6,
			qPrintable(QStringLiteral("slice 1 %1 should be the in-point %2").arg(bounds[1]).arg(inPoint)));
		QVERIFY(bounds[2] > bounds[1]);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
	}

	void slicingStopsAtTheTrimmedSourceEnd()
	{
		SampleClip* audio = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
		const f_cnt_t sourceSize = static_cast<f_cnt_t>(audio->sample().sampleSize());
		QVERIFY(sourceSize > 1);
		const f_cnt_t sourceOut = sourceSize / 2;
		audio->setSampleWindow(SampleWindow(audio->sampleWindow().sourceIn, sourceOut));
		QCOMPARE(audio->sampleWindow().sourceOut, sourceOut);

		const ControlResult sliced = run(QStringLiteral("clip.slice_to_instrument"),
			{{QStringLiteral("clip"), control::clipIdOf(audio)}});
		if (sliced.errorKind == ControlErrorKind::Requires) { QSKIP("this build's plug-in folder has no SlicerT"); }
		QVERIFY2(sliced.ok, qPrintable(sliced.errorMessage));
		auto* slices = dynamic_cast<InstrumentTrack*>(Engine::getSong()->tracks().back());
		QVERIFY(slices != nullptr);

		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("root"));
		const QDomElement saved = slices->saveState(doc, root);
		const QDomNodeList states = saved.elementsByTagName(QStringLiteral("slicert"));
		QCOMPARE(states.size(), 1);
		const QDomElement state = states.at(0).toElement();
		bool validCount = false;
		const int count = state.attribute(QStringLiteral("totalSlices")).toInt(&validCount);
		QVERIFY(validCount && count >= 2);
		bool validEnd = false;
		const QString lastSlice = QStringLiteral("slice_%1").arg(count - 1);
		const double actualEnd = state.attribute(lastSlice).toDouble(&validEnd);
		QVERIFY(validEnd);
		const double expectedEnd = static_cast<double>(sourceOut) / static_cast<double>(sourceSize);
		QVERIFY2(std::abs(actualEnd - expectedEnd) < 1e-6,
			qPrintable(QStringLiteral("last slicer boundary %1 should be the trimmed source end %2")
				.arg(actualEnd).arg(expectedEnd)));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
	}

	void slicerWaveformPlayheadDefaultsAreExplicit()
	{
		QFile header{QDir(QStringLiteral(LMMS_TEST_DATA_DIR)).absoluteFilePath(
			QStringLiteral("../../plugins/SlicerT/SlicerTWaveform.h"))};
		QVERIFY2(header.open(QIODevice::ReadOnly), qPrintable(header.fileName()));
		const QByteArray declarations = header.readAll();

		// updateUI draws these playhead positions when sample data changes, before isPlaying can set them.
		QVERIFY2(declarations.contains("float m_noteCurrent = 0.0f;"), "current playhead position must start at zero");
		QVERIFY2(declarations.contains("float m_noteStart = 0.0f;"), "playhead start must start at zero");
		QVERIFY2(declarations.contains("float m_noteEnd = 0.0f;"), "playhead end must start at zero");
	}

	void slicerWaveformEditsPublishChanges()
	{
		SampleClip* audio = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
		const ControlResult sliced = run(QStringLiteral("clip.slice_to_instrument"), {{QStringLiteral("clip"), control::clipIdOf(audio)}});
		if (sliced.errorKind == ControlErrorKind::Requires) { QSKIP("this build's plug-in folder has no SlicerT"); }
		QVERIFY2(sliced.ok, qPrintable(sliced.errorMessage));

		auto* track = dynamic_cast<InstrumentTrack*>(Engine::getSong()->tracks().back());
		QVERIFY(track != nullptr);
		Instrument* instrument = track->instrument();
		QVERIFY(instrument != nullptr);
		QSignalSpy changedSpy(instrument, &Model::dataChanged);
		QVERIFY(changedSpy.isValid());

		QWidget viewParent;
		std::unique_ptr<gui::PluginView> view(instrument->createView(&viewParent));
		QVERIFY(view != nullptr);
		view->resize(640, 480);
		QApplication::processEvents();
		QWidget* waveform = nullptr;
		for (QWidget* child : view->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
		{
			if (child->pos() == QPoint(0, 50))
			{
				waveform = child;
				break;
			}
		}
		QVERIFY(waveform != nullptr);
		waveform->resize(640, 128);
		// The view is never shown, so the waveform's pending resize event has not run and its editor width is stale;
		// deliver it now so clicks at x = fraction * width() map to the same points the widget hit-tests.
		QResizeEvent resized(waveform->size(), QSize());
		QApplication::sendEvent(waveform, &resized);
		QVERIFY(waveform->width() > 0);
		QVERIFY(waveform->height() > 50);

		auto saveSliceState = [instrument]()
		{
			QDomDocument document;
			QDomElement parent = document.createElement(QStringLiteral("state"));
			document.appendChild(parent);
			return instrument->saveState(document, parent);
		};
		auto slicePoints = [&saveSliceState]()
		{
			const QDomElement state = saveSliceState();
			const int count = state.attribute(QStringLiteral("totalSlices")).toInt();
			std::vector<float> points;
			points.reserve(static_cast<std::size_t>(count));
			for (int index = 0; index < count; ++index)
			{
				points.push_back(state.attribute(QStringLiteral("slice_%1").arg(index)).toFloat());
			}
			return points;
		};
		const int initialSliceCount = saveSliceState().attribute(QStringLiteral("totalSlices")).toInt();
		QVERIFY(initialSliceCount > 3);

		const QPoint addPoint(static_cast<int>(waveform->width() * 0.9f), 60);
		QTest::mouseDClick(waveform, Qt::LeftButton, Qt::NoModifier, addPoint);
		QCOMPARE(changedSpy.count(), 1);
		QCOMPARE(saveSliceState().attribute(QStringLiteral("totalSlices")).toInt(), initialSliceCount + 1);
		changedSpy.clear();

		const auto pointsBeforeMove = slicePoints();
		const float originalPosition = pointsBeforeMove.at(2);
		const int sourceX = static_cast<int>(originalPosition * waveform->width());
		const int targetX = sourceX + static_cast<int>(waveform->width() * 0.03f);
		const int editorY = waveform->height() / 2;
		auto sendMouse = [waveform](QEvent::Type type, int x, int y, Qt::MouseButton button, Qt::MouseButtons buttons)
		{
			const QPoint local(x, y);
			QMouseEvent event(type, QPointF(local), QPointF(waveform->mapToGlobal(local)), button, buttons, Qt::NoModifier);
			QApplication::sendEvent(waveform, &event);
		};
		sendMouse(QEvent::MouseMove, sourceX, editorY, Qt::NoButton, Qt::NoButton);
		sendMouse(QEvent::MouseButtonPress, sourceX, editorY, Qt::LeftButton, Qt::LeftButton);
		sendMouse(QEvent::MouseMove, targetX, editorY, Qt::NoButton, Qt::LeftButton);
		sendMouse(QEvent::MouseButtonRelease, targetX, editorY, Qt::LeftButton, Qt::NoButton);
		QCOMPARE(changedSpy.count(), 1);
		QVERIFY(slicePoints() != pointsBeforeMove);
		changedSpy.clear();

		const int sliceCountBeforeDelete = saveSliceState().attribute(QStringLiteral("totalSlices")).toInt();
		QTest::mouseMove(waveform, addPoint);
		QTest::mouseClick(waveform, Qt::RightButton, Qt::NoModifier, addPoint);
		QCOMPARE(changedSpy.count(), 1);
		QCOMPARE(saveSliceState().attribute(QStringLiteral("totalSlices")).toInt(), sliceCountBeforeDelete - 1);

		view.reset();
		QVERIFY(run(QStringLiteral("control.undo")).ok);
	}

	void aTempoMapFromAFreePerformance()
	{
		SampleClip* audio = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
		const ControlResult mapped = run(QStringLiteral("transport.tempo_map_from_clip"), {{QStringLiteral("clip"), control::clipIdOf(audio)}});
		QVERIFY2(mapped.ok, qPrintable(mapped.errorMessage));
		const TempoMap& map = Engine::getSong()->tempoMap().map();
		QVERIFY(map.active());
		QCOMPARE(map.size(), 3);  // one event per gap between four hits
		const int tempo = Engine::getSong()->getTempo();
		// A beat apart at the song tempo, to the onset detector's resolution: each hit is placed to one hop
		// (detection::TempoHopSize frames), so an interval is good to a hop and the tempo to tempo * hop / beat.
		const double framesPerBeat = Engine::framesPerTick() * (DefaultTicksPerBar / 4);
		const int resolution = static_cast<int>(std::ceil(tempo * detection::TempoHopSize / framesPerBeat));
		for (const TempoMapEvent& event : map.all())
		{
			QVERIFY2(std::abs(event.tempo - tempo) <= resolution, qPrintable(QStringLiteral("%1 against %2 (+-%3)").arg(event.tempo).arg(tempo).arg(resolution)));
		}
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(Engine::getSong()->tempoMap().map().size(), 0);
	}

	/*! Cluster new-p15-33: a clip's timeline position is a tick a project file chooses, and
	 *  SampleClip::loadSettings hands `pos` to Clip::movePosition, which clamps at zero only
	 *  (src/core/SampleClip.cpp:1087, src/core/Clip.cpp:286). Beat mapping adds a beat offset per
	 *  hit to that first tick, so a clip near tick_t's maximum used to wrap the sum: undefined
	 *  behaviour, and a tick the map's own validity rule then had to reject by accident. The
	 *  mapping is REFUSED by name instead, and the map is not touched. */
	void aBeatMapPastTheLastTickIsRefused()
	{
		SampleClip* audio = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
		audio->movePosition(TimePos(std::numeric_limits<tick_t>::max() - 50));
		const ControlResult mapped = run(QStringLiteral("transport.tempo_map_from_clip"),
			{{QStringLiteral("clip"), control::clipIdOf(audio)}});
		QVERIFY2(!mapped.ok, "a beat map that runs past the last tick is not written");
		QCOMPARE(mapped.errorKind, ControlErrorKind::Refused);
		QVERIFY2(mapped.errorMessage.contains(QStringLiteral("past the last tick")),
			qPrintable(mapped.errorMessage));
		QVERIFY(Engine::getSong()->tempoMap().map().empty());
		QVERIFY(!Engine::getSong()->tempoMap().map().active());
	}

	/*! The refusal above must not reach a mapping that fits: the same clip far enough back is
	 *  written, one beat per hit, and one undo takes it back. */
	void aBeatMapThatFitsTheTickRangeIsWritten()
	{
		SampleClip* audio = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
		const int beatTicks = DefaultTicksPerBar
			/ std::max(1, Engine::getSong()->getTimeSigModel().getDenominator());
		audio->movePosition(TimePos(std::numeric_limits<tick_t>::max() - 4 * beatTicks - 1000));
		const ControlResult mapped = run(QStringLiteral("transport.tempo_map_from_clip"),
			{{QStringLiteral("clip"), control::clipIdOf(audio)}});
		QVERIFY2(mapped.ok, qPrintable(mapped.errorMessage));
		const TempoMap& map = Engine::getSong()->tempoMap().map();
		QCOMPARE(map.size(), 3);
		for (int i = 0; i < map.size(); ++i)
		{
			QCOMPARE(map[i].tick, map[0].tick + i * beatTicks);
		}
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(Engine::getSong()->tempoMap().map().size(), 0);
	}
};

QTEST_MAIN(AudioEditingTest)
#include "AudioEditingTest.moc"
