#include <limits>
#include <memory>
#include <vector>

#include <cmath>

#include <QFile>
#include <QJsonObject>
#include <QString>
#include <QTemporaryDir>
#include <QTest>

#include "ClipEdits.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "ReversibilityTestSupport.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleFrame.h"
#include "SampleWindow.h"

using namespace lmms;
using namespace revtest;

namespace
{

//! A copy of the clip's source frames, read from the MODEL.
struct Capture
{
	std::vector<SampleFrame> frames;
	int rate = 0;
};

Capture captureOf(const QString& id)
{
	control::ClipRef ref;
	ControlResult error;
	Capture out;
	if (!control::resolveClip(id, &ref, &error)) { return out; }
	auto* clip = dynamic_cast<SampleClip*>(ref.clip);
	if (clip == nullptr) { return out; }
	const Sample& source = clip->sample();
	out.frames.assign(source.data(), source.data() + source.sampleSize());
	out.rate = static_cast<int>(source.sampleRate());
	return out;
}

//! Bit-exact frame equality: a refused call must leave the source untouched.
bool sameFrames(const Capture& a, const Capture& b)
{
	if (a.frames.size() != b.frames.size()) { return false; }
	for (size_t i = 0; i < a.frames.size(); ++i)
	{
		if (a.frames[i].left() != b.frames[i].left()) { return false; }
		if (a.frames[i].right() != b.frames[i].right()) { return false; }
	}
	return true;
}

//! A tone clip on a fresh sample track, created through sample.generate.
QString makeGeneratedClip()
{
	const QString track = addTrack(QStringLiteral("sample"));
	if (track.isEmpty()) { return QString(); }
	const ControlResult generated = run(QStringLiteral("sample.generate"),
		QJsonObject{{QStringLiteral("track"), track},
			{QStringLiteral("position"), 0}, {QStringLiteral("length"), 480},
			{QStringLiteral("kind"), QStringLiteral("tone")},
			{QStringLiteral("frequency"), 440.0},
			{QStringLiteral("amplitude"), 0.8}});
	if (!generated.ok) { return QString(); }
	return generated.result.value(QStringLiteral("clip")).toString();
}

//! Replace the clip's source with \a frames, the way a bake would, but without a
//! checkpoint: this is fixture setup, not a command under test.
void setSource(const QString& id, std::vector<SampleFrame> frames, int rate)
{
	control::ClipRef ref;
	ControlResult error;
	QVERIFY(control::resolveClip(id, &ref, &error));
	auto* sampleClip = dynamic_cast<SampleClip*>(ref.clip);
	QVERIFY(sampleClip != nullptr);
	const auto count = static_cast<f_cnt_t>(frames.size());
	sampleClip->replaceSample(std::make_shared<SampleBuffer>(std::move(frames), rate),
		SampleWindow::full(count));
}

//! The engine's undo depth, read through the command surface (cluster new-p12-57).
int undoDepth()
{
	return run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt();
}

//! A real 16-bit mono WAV on disk, for the FILE-BACKED half of this guard: a clip
//! whose source is a path (`SampleClip::loadSettings` accepts a `src` only when the
//! file exists). The path carries no size bound, which is the point.
QString writeToneWav(const QString& path)
{
	constexpr int rate = 44100;
	constexpr int frames = 8820;  // 0.2 s
	constexpr double pi = 3.14159265358979323846;
	QByteArray pcm;
	pcm.reserve(frames * 2);
	for (int i = 0; i < frames; ++i)
	{
		const auto value = static_cast<qint16>(0.5 * 32767.0 * std::sin(2.0 * pi * 440.0 * i / rate));
		pcm.append(static_cast<char>(value & 0xff));
		pcm.append(static_cast<char>((value >> 8) & 0xff));
	}
	QByteArray out;
	const auto put = [&out](quint32 value, int bytes) {
		for (int byte = 0; byte < bytes; ++byte)
		{
			out.append(static_cast<char>((value >> (8 * byte)) & 0xff));
		}
	};
	out.append("RIFF", 4);
	put(static_cast<quint32>(36 + pcm.size()), 4);
	out.append("WAVEfmt ", 8);
	put(16, 4);                              // fmt chunk size
	put(1, 2);                               // PCM
	put(1, 2);                               // mono
	put(static_cast<quint32>(rate), 4);
	put(static_cast<quint32>(rate * 2), 4);  // byte rate
	put(2, 2);                               // block align
	put(16, 2);                              // bits per sample
	out.append("data", 4);
	put(static_cast<quint32>(pcm.size()), 4);
	out.append(pcm);
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly)) { return QString(); }
	if (file.write(out) != out.size()) { return QString(); }
	file.close();
	return path;
}

/*! Cluster new-p12-57's seam, SCOPED: a QVERIFY returns from the test function on
 *  the first failure, so the seam is cleared by this destructor rather than by the
 *  next statement - a leak here would refuse edits for every later test. */
struct SeamOn
{
	SeamOn() { control::setSourceCheckpointCaptureFailsForTest(true); }
	~SeamOn() { control::setSourceCheckpointCaptureFailsForTest(false); }
	SeamOn(const SeamOn&) = delete;
	SeamOn& operator=(const SeamOn&) = delete;
};

//! One command that REPLACES a sample clip's source: the id and the arguments the test drives it with.
struct SourceEdit
{
	QString id;
	QJsonObject args;
};

/*! Every command that replaces a sample clip's source and keeps the old audio ONLY
 *  in the Clip checkpoint: the group's four bakers (one shared resolveBakeTarget ->
 *  commitBake path), both halves of sample.edit_range, and sample.make_unique (the
 *  SampleTools swap). Each has to refuse when that checkpoint could not carry the
 *  source, so each is driven here rather than one standing in for the rest. */
std::vector<SourceEdit> sourceReplacingEdits(const QString& clip, int frames)
{
	return {
		{QStringLiteral("sample.amplify"),
			QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("gain_db"), 6.0}}},
		{QStringLiteral("sample.normalize"),
			QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("target_db"), -6.0}}},
		{QStringLiteral("sample.reverse"),
			QJsonObject{{QStringLiteral("clip"), clip}}},
		{QStringLiteral("sample.fade"),
			QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("direction"), QStringLiteral("in")}}},
		{QStringLiteral("sample.edit_range"),
			QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("from"), 0},
				{QStringLiteral("to"), frames}, {QStringLiteral("op"), QStringLiteral("gain")},
				{QStringLiteral("gain_db"), -3.0}}},
		{QStringLiteral("sample.edit_range"),
			QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("from"), 0},
				{QStringLiteral("to"), frames}, {QStringLiteral("op"), QStringLiteral("mono")}}},
		{QStringLiteral("sample.make_unique"),
			QJsonObject{{QStringLiteral("clip"), clip}}},
	};
}

/*! The first thing wrong with \a edit's refusal, or empty when it refused the way
 *  the contract asks: typed Refused, saying which checkpoint it could not take,
 *  having written nothing (the frames are the ones that were there), pushing no
 *  undo step and recording no transaction of its own. A QString rather than
 *  QVERIFYs because QTest's macros return from the function that holds them. */
QString refusalProblem(const SourceEdit& edit, const Capture& before, int depth)
{
	const ControlResult result = run(edit.id, edit.args);
	if (result.ok) { return QStringLiteral("was not refused"); }
	if (result.errorKind != ControlErrorKind::Refused)
	{
		return QStringLiteral("refused as error kind %1, not Refused")
			.arg(static_cast<int>(result.errorKind));
	}
	if (!result.errorMessage.contains(QStringLiteral("checkpoint")))
	{
		return QStringLiteral("does not say which checkpoint it could not take: %1")
			.arg(result.errorMessage);
	}
	if (!sameFrames(captureOf(edit.args.value(QStringLiteral("clip")).toString()), before))
	{
		return QStringLiteral("changed the source frames");
	}
	if (undoDepth() != depth) { return QStringLiteral("pushed an undo step"); }
	const ControlRegistry::Transaction* tx = ControlRegistry::instance()->lastTransaction();
	if (tx != nullptr && tx->command == edit.id)
	{
		return QStringLiteral("recorded a transaction for the refused call");
	}
	return QString();
}

} // namespace

class ControlSampleBakeGuardTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! A NON-FINITE level is refused before anything is checkpointed. NaN passes
	//! every range test (`x < lo || x > hi` is false for NaN), so the range check
	//! alone let a NaN gain or target through and baked a NaN buffer. A finite
	//! target can reach the same place: a subnormal peak makes the scale 1/peak
	//! overflow float, and an infinite sample makes the peak itself non-finite.
	//! Each refusal writes nothing and pushes no undo step.
	void nonFiniteLevelsAreRefusedAndWriteNothing()
	{
		const QString clip = makeGeneratedClip();
		QVERIFY(!clip.isEmpty());
		const Capture before = captureOf(clip);
		QVERIFY(before.frames.size() > 32);

		const double nan = std::numeric_limits<double>::quiet_NaN();
		const ControlResult nanGain = run(QStringLiteral("sample.amplify"),
			QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("gain_db"), nan}});
		QCOMPARE(nanGain.ok, false);
		QCOMPARE(nanGain.errorKind, ControlErrorKind::InvalidArgs);
		const ControlResult nanTarget = run(QStringLiteral("sample.normalize"),
			QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("target_db"), nan}});
		QCOMPARE(nanTarget.ok, false);
		QCOMPARE(nanTarget.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(sameFrames(captureOf(clip), before));

		// A source whose only audible frame is subnormal (1e-39): 1/peak is
		// about 1e39, past float max, so the scale would be infinite.
		const auto count = before.frames.size();
		std::vector<SampleFrame> quiet(count, SampleFrame(0.0f, 0.0f));
		quiet.front() = SampleFrame(1.0e-39f, 0.0f);
		setSource(clip, std::move(quiet), before.rate);
		const Capture quietBefore = captureOf(clip);
		QVERIFY(quietBefore.frames.size() == count);
		const ControlResult overflow = run(QStringLiteral("sample.normalize"),
			QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("target_db"), 0.0}});
		QCOMPARE(overflow.ok, false);
		QCOMPARE(overflow.errorKind, ControlErrorKind::Refused);
		QVERIFY(overflow.errorMessage.contains(QStringLiteral("finite")));
		QVERIFY(sameFrames(captureOf(clip), quietBefore));

		// An infinite source sample: the peak is inf and the scale 0, and inf * 0 is NaN.
		std::vector<SampleFrame> infinite(count, SampleFrame(0.0f, 0.0f));
		infinite.front() = SampleFrame(std::numeric_limits<float>::infinity(), 0.0f);
		setSource(clip, std::move(infinite), before.rate);
		const Capture infiniteBefore = captureOf(clip);
		const ControlResult infiniteSource = run(QStringLiteral("sample.normalize"),
			QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("target_db"), 0.0}});
		QCOMPARE(infiniteSource.ok, false);
		QCOMPARE(infiniteSource.errorKind, ControlErrorKind::Refused);
		QVERIFY(infiniteSource.errorMessage.contains(QStringLiteral("finite")));
		QVERIFY(sameFrames(captureOf(clip), infiniteBefore));

		// The non-baking sibling declares the same -60..24 dB range, so it refuses NaN too.
		const ControlResult nanClipGain = run(QStringLiteral("clip.set_gain"),
			QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("gain_db"), nan}});
		QCOMPARE(nanClipGain.ok, false);
		QCOMPARE(nanClipGain.errorKind, ControlErrorKind::InvalidArgs);

		// The selected-range gain op declares the same range, so it refuses NaN too,
		// and the source frames it would have written are left as they were.
		const Capture beforeRange = captureOf(clip);
		const ControlResult nanRangeGain = run(QStringLiteral("sample.edit_range"),
			QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("from"), 0},
				{QStringLiteral("to"), static_cast<int>(count)},
				{QStringLiteral("op"), QStringLiteral("gain")}, {QStringLiteral("gain_db"), nan}});
		QCOMPARE(nanRangeGain.ok, false);
		QCOMPARE(nanRangeGain.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(sameFrames(captureOf(clip), beforeRange));

		// No refusal pushed an undo step: this undo removes the GENERATE.
		REV_UNDO_OR_FAIL();
		control::ClipRef ref;
		ControlResult error;
		QVERIFY(!control::resolveClip(clip, &ref, &error));
	}

	//! Reversing mirrors which audio sits at each source frame, so a warp marker
	//! inside the reversed span would pin the mirrored audio. cluster new-p14-52:
	//! sample.edit_range reverse and sample.reverse refuse it (writing nothing); a
	//! reverse of a span holding no marker is unaffected.
	void reverseRefusedWhereItWouldMirrorAWarpMarker()
	{
		const QString clip = makeGeneratedClip();
		QVERIFY(!clip.isEmpty());
		const Capture before = captureOf(clip);
		QVERIFY(before.frames.size() > 4000);
		const int last = static_cast<int>(before.frames.size()) - 100;
		// The engine wants both source frames and timeline offsets strictly increasing.
		for (const int frame : {100, last})
		{
			QVERIFY(run(QStringLiteral("warp.add"), QJsonObject{{QStringLiteral("clip"), clip},
				{QStringLiteral("source_frame"), frame}, {QStringLiteral("offset_ticks"), frame == 100 ? 10 : 90}}).ok);
		}
		const auto markerCount = [&clip] {
			return run(QStringLiteral("warp.list"), QJsonObject{{QStringLiteral("clip"), clip}})
				.result.value(QStringLiteral("marker_count")).toInt();
		};
		QCOMPARE(markerCount(), 2);

		const auto rangeReverse = [&clip](int from, int to) {
			return run(QStringLiteral("sample.edit_range"), QJsonObject{{QStringLiteral("clip"), clip},
				{QStringLiteral("from"), from}, {QStringLiteral("to"), to},
				{QStringLiteral("op"), QStringLiteral("reverse")}});
		};
		// A marker inside the span: refused, source untouched.
		const ControlResult inside = rangeReverse(0, 1000);
		QCOMPARE(inside.ok, false);
		QCOMPARE(inside.errorKind, ControlErrorKind::Refused);
		QVERIFY(sameFrames(captureOf(clip), before));
		// The whole source (the full-source command): refused too.
		const ControlResult whole = run(QStringLiteral("sample.reverse"), QJsonObject{{QStringLiteral("clip"), clip}});
		QCOMPARE(whole.ok, false);
		QCOMPARE(whole.errorKind, ControlErrorKind::Refused);
		QVERIFY(sameFrames(captureOf(clip), before));
		// A span between the markers holds none: the reverse still applies, and the markers stay.
		QVERIFY(rangeReverse(1000, 2000).ok);
		QVERIFY(!sameFrames(captureOf(clip), before));
		QCOMPARE(markerCount(), 2);
		// The end of a span is exclusive: a marker exactly at 'to' is not inside it.
		QVERIFY(rangeReverse(2000, last).ok);
		// With the markers gone the full-source reverse applies.
		for (const int frame : {100, last})
		{
			QVERIFY(run(QStringLiteral("warp.remove"), QJsonObject{{QStringLiteral("clip"), clip},
				{QStringLiteral("source_frame"), frame}}).ok);
		}
		QVERIFY(run(QStringLiteral("sample.reverse"), QJsonObject{{QStringLiteral("clip"), clip}}).ok);
	}

	/*! Cluster new-p12-57: a source-replacing edit keeps the old audio ONLY in the
	 *  Clip checkpoint it takes, and an EMBEDDED source the clip's `data` attribute
	 *  cannot carry serialises to an empty string - so the checkpoint would restore a
	 *  silent clip while the command reported itself reversible (a compressed file
	 *  imported from the temporary folder becomes such an embedded clip). The guard
	 *  refuses before any checkpoint. The seam drives that branch, because the real
	 *  bound needs a buffer no test build can allocate: Qt 5's INT_MAX / 4 * 3 bytes
	 *  is near 1.6 GiB of stereo float, Qt 6's is past qsizetype. */
	void anUnretainableEmbeddedSourceIsRefusedBeforeAnyCheckpoint()
	{
		const QString clip = makeGeneratedClip();
		QVERIFY(!clip.isEmpty());
		control::ClipRef ref;
		ControlResult error;
		QVERIFY(control::resolveClip(clip, &ref, &error));
		const auto* sampleClip = dynamic_cast<SampleClip*>(ref.clip);
		QVERIFY(sampleClip != nullptr);
		QVERIFY2(sampleClip->sampleFile().isEmpty(), "the fixture must be an EMBEDDED source");
		const Capture before = captureOf(clip);
		QVERIFY(before.frames.size() > 32);
		const int depth = undoDepth();

		{
			const SeamOn seam;
			for (const SourceEdit& edit : sourceReplacingEdits(clip, static_cast<int>(before.frames.size())))
			{
				const QString problem = refusalProblem(edit, before, depth);
				QVERIFY2(problem.isEmpty(), qPrintable(edit.id + QStringLiteral(": ") + problem));
			}
		}

		// The seam off again: the SAME clip bakes and one undo brings the exact
		// frames back, so the guard keys on the source's size, not on the seam.
		const ControlResult baked = run(QStringLiteral("sample.amplify"),
			QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("gain_db"), 6.0}});
		QVERIFY2(baked.ok, qPrintable(baked.errorMessage));
		QVERIFY2(!sameFrames(captureOf(clip), before), "the bake changed nothing");
		REV_UNDO_OR_FAIL();
		QVERIFY2(sameFrames(captureOf(clip), before), "one undo did not restore the source");
		REV_UNDO_OR_FAIL();
		QVERIFY(!control::resolveClip(clip, &ref, &error));
	}

	/*! A file-backed clip is restored from its `src` path, which carries no size
	 *  bound, so the guard must NEVER refuse it - the same seam that refuses an
	 *  embedded source leaves this one baking, and one undo re-reads the file and
	 *  brings the exact frames back. */
	void aFileBackedSourceIsNotRefusedByTheCheckpointGuard()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString wav = writeToneWav(dir.filePath(QStringLiteral("tone.wav")));
		QVERIFY2(!wav.isEmpty(), "could not write the WAV fixture");
		const QString clip = makeGeneratedClip();
		QVERIFY(!clip.isEmpty());
		control::ClipRef ref;
		ControlResult error;
		QVERIFY(control::resolveClip(clip, &ref, &error));
		auto* sampleClip = dynamic_cast<SampleClip*>(ref.clip);
		QVERIFY(sampleClip != nullptr);
		sampleClip->setSampleFile(wav);
		QVERIFY2(!sampleClip->sampleFile().isEmpty(), "the fixture must be FILE-BACKED");
		const Capture before = captureOf(clip);
		QVERIFY(before.frames.size() > 32);
		const int depth = undoDepth();

		{
			const SeamOn seam;
			const ControlResult baked = run(QStringLiteral("sample.reverse"),
				QJsonObject{{QStringLiteral("clip"), clip}});
			QVERIFY2(baked.ok, qPrintable(baked.errorMessage));
			QCOMPARE(undoDepth(), depth + 1);
		}

		QVERIFY2(!sameFrames(captureOf(clip), before), "the bake changed nothing");
		REV_UNDO_OR_FAIL();
		QVERIFY2(sameFrames(captureOf(clip), before), "one undo did not re-read the file source");
		REV_UNDO_OR_FAIL();
		QVERIFY(!control::resolveClip(clip, &ref, &error));
	}
};

QTEST_GUILESS_MAIN(ControlSampleBakeGuardTest)
#include "ControlSampleBakeGuardTest.moc"
