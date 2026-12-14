/*
 * ProjectToolsTest.cpp - the render queue, batch conversion, the task list, flattening, tracks copied between projects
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
/*! 0.5.0 L12 (W3): a batch conversion runs in the render queue off the control thread and ends with a
 *  report, at the rate it was asked for (WF-040); a queued render can be cancelled and cleared, and the
 *  task list shows the queue's jobs (WF-046); track.flatten refuses a half range before rendering
 *  anything (ED-207); tracks copied to the clipboard paste into a project as new tracks, one undo step
 *  (WF-042); a project cannot be its own subproject (WF-045); an alternative is kept beside the project,
 *  undone off the list, switched to and back with the list carried, and taken off the list with its file
 *  kept (WF-032). */

#include <QtTest>

#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QClipboard>
#include <QGuiApplication>
#include <QJsonArray>
#include <QMimeData>
#include <QTemporaryDir>

#include <sndfile.h>

#include <mutex>
#include <thread>

#include "ControlRegistry.h"
#include "ControlEdit.h"
#include "ControlProjectTransplant.h"
#include "ControlVocabulary.h"
#include "EditLocks.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "RenderQueue.h"
#include "Song.h"
#include "Track.h"
#include "TrackFolder.h"
#include "TakeLaneTestSupport.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QString stateOf(int job)
{
	return run(QStringLiteral("render.queue_report"), {{QStringLiteral("job"), job}}).result.value(QStringLiteral("state")).toString();
}

int alternativeCount()
{
	return static_cast<int>(run(QStringLiteral("project.alternatives")).result.value(QStringLiteral("alternatives")).toArray().size());
}

//! Where the queue's report scan ran (RenderQueue::setReportProbeForTesting). The probe runs on whichever
//! thread reads the finished file, so it only records the thread and returns: nothing is waited for.
struct ReportProbeRecord
{
	std::mutex mutex;
	std::thread::id thread;
	int calls = 0;
};

ReportProbeRecord g_reportProbe;

void observeReportThread()
{
	const std::thread::id self = std::this_thread::get_id();
	std::lock_guard<std::mutex> lock(g_reportProbe.mutex);
	++g_reportProbe.calls;
	g_reportProbe.thread = self;
}

//! Installs the probe for the life of a slot, and takes it off again when an assertion returns early.
class ReportProbeScope
{
public:
	ReportProbeScope() { RenderQueue::setReportProbeForTesting(&observeReportThread); }
	~ReportProbeScope() { RenderQueue::setReportProbeForTesting(nullptr); }
	ReportProbeScope(const ReportProbeScope&) = delete;
	ReportProbeScope& operator=(const ReportProbeScope&) = delete;

	void reset()
	{
		std::lock_guard<std::mutex> lock(g_reportProbe.mutex);
		g_reportProbe.calls = 0;
		g_reportProbe.thread = std::thread::id{};
	}
	int calls()
	{
		std::lock_guard<std::mutex> lock(g_reportProbe.mutex);
		return g_reportProbe.calls;
	}
	std::thread::id thread()
	{
		std::lock_guard<std::mutex> lock(g_reportProbe.mutex);
		return g_reportProbe.thread;
	}
};

//! A fixed "now" for the queue's snapshot naming (RenderQueue::setSnapshotClockForTesting): every snapshot taken
//! while it is installed is taken in the same millisecond, with no timing involved.
qint64 fixedSnapshotClock() { return 1700000000123; }

//! Installs the fixed clock for the life of a slot, and puts the real one back when an assertion returns early.
class SnapshotClockScope
{
public:
	SnapshotClockScope() { RenderQueue::setSnapshotClockForTesting(&fixedSnapshotClock); }
	~SnapshotClockScope() { RenderQueue::setSnapshotClockForTesting(nullptr); }
	SnapshotClockScope(const SnapshotClockScope&) = delete;
	SnapshotClockScope& operator=(const SnapshotClockScope&) = delete;
};

QByteArray bytesOf(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

ControlResult queueSessionSnapshot(const QString& out)
{
	return run(QStringLiteral("render.queue_add"), {{QStringLiteral("out"), out}, {QStringLiteral("start"), false}});
}

} // namespace

class ProjectToolsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void aConversionEndsWithAReport()
	{
		const QString tone = taketest::writeToneWav(QDir(m_dir.path()).filePath(QStringLiteral("tone.wav")), 440.0);
		QVERIFY(!tone.isEmpty());
		const QString outDir = QDir(m_dir.path()).filePath(QStringLiteral("converted"));
		const ControlResult queued = run(QStringLiteral("render.convert"), {{QStringLiteral("files"), QJsonArray{tone}},
			{QStringLiteral("out_dir"), outDir}, {QStringLiteral("format"), QStringLiteral("flac")}, {QStringLiteral("sample_rate"), 22050},
			{QStringLiteral("bit_depth"), 16}});
		QVERIFY2(queued.ok, qPrintable(queued.errorMessage));
		const int job = queued.result.value(QStringLiteral("jobs")).toArray().first().toObject().value(QStringLiteral("job")).toInt();
		QTRY_COMPARE_WITH_TIMEOUT(stateOf(job), QStringLiteral("done"), 20000);
		const QJsonObject report = run(QStringLiteral("render.queue_report"), {{QStringLiteral("job"), job}}).result.value(QStringLiteral("report")).toObject();
		QVERIFY(!report.value(QStringLiteral("sha256")).toString().isEmpty());
		const QString out = QDir(outDir).filePath(QStringLiteral("tone.flac"));
		SF_INFO info{};
		SNDFILE* file = sf_open(out.toLocal8Bit().constData(), SFM_READ, &info);
		QVERIFY(file != nullptr);
		QCOMPARE(info.samplerate, 22050);
		QVERIFY(info.frames > 40000 && info.frames < 48000);  // two seconds at the new rate
		sf_close(file);
		QCOMPARE(run(QStringLiteral("render.convert"), {{QStringLiteral("files"), QJsonArray{QStringLiteral("/no/such.wav")}},
			{QStringLiteral("out_dir"), outDir}}).errorKind, ControlErrorKind::NotFound);
	}

	// A finished job's report is read from its output file: the whole file's SHA-256 and the loudness
	// meter's decode of it. It used to be read inside the queue's own completion callback - the control
	// thread that answers this surface and the UI - so a long conversion froze both for as long as reading
	// the file takes. The probe records the thread that ran the scan; nothing is waited for (the job is
	// driven to "done" through the event loop), so the observation is an order, not a race.
	void aConversionReportIsReadOffTheControlThread()
	{
		ReportProbeScope probe;
		probe.reset();
		const QString tone = taketest::writeToneWav(QDir(m_dir.path()).filePath(QStringLiteral("probe.wav")), 440.0);
		QVERIFY(!tone.isEmpty());
		const QString outDir = QDir(m_dir.path()).filePath(QStringLiteral("probed"));
		const ControlResult queued = run(QStringLiteral("render.convert"), {{QStringLiteral("files"), QJsonArray{tone}},
			{QStringLiteral("out_dir"), outDir}, {QStringLiteral("format"), QStringLiteral("flac")}});
		QVERIFY2(queued.ok, qPrintable(queued.errorMessage));
		const int job = queued.result.value(QStringLiteral("jobs")).toArray().first().toObject().value(QStringLiteral("job")).toInt();
		QTRY_COMPARE_WITH_TIMEOUT(stateOf(job), QStringLiteral("done"), 20000);

		// A done job always carries its report, and that report was read somewhere other than this thread.
		const QJsonObject report = run(QStringLiteral("render.queue_report"), {{QStringLiteral("job"), job}})
			.result.value(QStringLiteral("report")).toObject();
		QVERIFY(!report.value(QStringLiteral("sha256")).toString().isEmpty());
		QCOMPARE(probe.calls(), 1);
		QVERIFY2(probe.thread() != std::this_thread::get_id(),
			"the finished job's report was read on the control thread, the thread this test runs on");
	}

	void aConversionLeavesAnUnrelatedDotPartFileAlone()
	{
		const QString tone = taketest::writeToneWav(QDir(m_dir.path()).filePath(QStringLiteral("stag.wav")), 440.0);
		QVERIFY(!tone.isEmpty());
		const QString outDir = QDir(m_dir.path()).filePath(QStringLiteral("staged"));
		QVERIFY(QDir().mkpath(outDir));
		const QString bystander = QDir(outDir).filePath(QStringLiteral("stag.wav.part"));
		const QByteArray marker("not a staging file", 19);
		{
			QFile file(bystander);
			QVERIFY(file.open(QIODevice::WriteOnly));
			QCOMPARE(file.write(marker), marker.size());
		}

		const ControlResult queued = run(QStringLiteral("render.convert"), {{QStringLiteral("files"), QJsonArray{tone}},
			{QStringLiteral("out_dir"), outDir}});
		QVERIFY2(queued.ok, qPrintable(queued.errorMessage));
		const int job = queued.result.value(QStringLiteral("jobs")).toArray().first().toObject().value(QStringLiteral("job")).toInt();
		QTRY_COMPARE_WITH_TIMEOUT(stateOf(job), QStringLiteral("done"), 20000);

		QFile file(bystander);
		QVERIFY2(file.open(QIODevice::ReadOnly), "the conversion overwrote a file that was already there");
		QCOMPARE(file.readAll(), marker);
	}

	// An empty 'files' list used to walk through the pre-check without meeting a single file and come back
	// as success with an empty 'jobs' array: a caller was told a batch conversion had been queued when nothing
	// was queued at all. It is refused as invalid arguments, the queue list and its capacity refusals stay as
	// they were - an empty list is never a queue-full answer.
	void anEmptyConversionIsRefused()
	{
		const QJsonObject before = run(QStringLiteral("render.queue_list")).result;
		const ControlResult refused = run(QStringLiteral("render.convert"), {{QStringLiteral("files"), QJsonArray{}},
			{QStringLiteral("out_dir"), QDir(m_dir.path()).filePath(QStringLiteral("empty"))}});
		QVERIFY2(!refused.ok, "an empty 'files' list was accepted as a batch conversion");
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(!refused.errorMessage.isEmpty());
		const QJsonObject after = run(QStringLiteral("render.queue_list")).result;
		QCOMPARE(after.value(QStringLiteral("jobs")).toArray().size(), before.value(QStringLiteral("jobs")).toArray().size());
		QCOMPARE(after.value(QStringLiteral("capacity_refusals")).toInt(), before.value(QStringLiteral("capacity_refusals")).toInt());
	}

	// The refusal is for an empty list only: a list with files in it is queued and reported as before.
	void aConversionOfTwoFilesQueuesBoth()
	{
		const QString first = taketest::writeToneWav(QDir(m_dir.path()).filePath(QStringLiteral("pair-a.wav")), 440.0);
		const QString second = taketest::writeToneWav(QDir(m_dir.path()).filePath(QStringLiteral("pair-b.wav")), 550.0);
		QVERIFY(!first.isEmpty() && !second.isEmpty());
		const ControlResult queued = run(QStringLiteral("render.convert"), {{QStringLiteral("files"), QJsonArray{first, second}},
			{QStringLiteral("out_dir"), QDir(m_dir.path()).filePath(QStringLiteral("pair"))}});
		QVERIFY2(queued.ok, qPrintable(queued.errorMessage));
		const QJsonArray jobs = queued.result.value(QStringLiteral("jobs")).toArray();
		QCOMPARE(static_cast<int>(jobs.size()), 2);
		for (const QJsonValue& job : jobs)
		{
			QTRY_COMPARE_WITH_TIMEOUT(stateOf(job.toObject().value(QStringLiteral("job")).toInt()), QStringLiteral("done"), 20000);
		}
	}

	void aQueuedRenderIsCancelledAndListed()
	{
		const QString project = QDir(m_dir.path()).filePath(QStringLiteral("other.mmp"));
		Track::create(Track::Type::Instrument, Engine::getSong());
		QVERIFY(Engine::getSong()->saveProjectFile(project));
		const ControlResult queued = run(QStringLiteral("render.queue_add"), {{QStringLiteral("out"), QDir(m_dir.path()).filePath(QStringLiteral("r.wav"))},
			{QStringLiteral("project"), project}, {QStringLiteral("start"), false}});
		QVERIFY2(queued.ok, qPrintable(queued.errorMessage));
		const int job = queued.result.value(QStringLiteral("job")).toInt();
		QCOMPARE(queued.result.value(QStringLiteral("state")).toString(), QStringLiteral("queued"));
		bool listed = false;
		for (const QJsonValue& task : run(QStringLiteral("app.tasks"), {{QStringLiteral("active_only"), true}}).result.value(QStringLiteral("tasks")).toArray())
		{
			listed = listed || task.toObject().value(QStringLiteral("id")).toString() == QStringLiteral("render-%1").arg(job);
		}
		QVERIFY(listed);
		QVERIFY(run(QStringLiteral("app.task_cancel"), {{QStringLiteral("id"), QStringLiteral("render-%1").arg(job)}}).ok);
		QCOMPARE(stateOf(job), QStringLiteral("cancelled"));
		QVERIFY(run(QStringLiteral("render.queue_clear")).result.value(QStringLiteral("removed")).toInt() >= 1);
		QCOMPARE(run(QStringLiteral("render.queue_report"), {{QStringLiteral("job"), job}}).errorKind, ControlErrorKind::NotFound);
		QCOMPARE(run(QStringLiteral("app.task_cancel"), {{QStringLiteral("id"), QStringLiteral("mastering")}}).errorKind, ControlErrorKind::Refused);
		QCOMPARE(run(QStringLiteral("render.queue_add"), {{QStringLiteral("out"), QStringLiteral("relative.wav")}}).errorKind,
			ControlErrorKind::InvalidArgs);
	}

	void aQueuedJobIsCancelledByNumber()
	{
		const QString project = QDir(m_dir.path()).filePath(QStringLiteral("queued.mmp"));
		Track::create(Track::Type::Instrument, Engine::getSong());
		QVERIFY(Engine::getSong()->saveProjectFile(project));
		const ControlResult queued = run(QStringLiteral("render.queue_add"), {{QStringLiteral("out"), QDir(m_dir.path()).filePath(QStringLiteral("q.wav"))},
			{QStringLiteral("project"), project}, {QStringLiteral("start"), false}});
		QVERIFY2(queued.ok, qPrintable(queued.errorMessage));
		const int job = queued.result.value(QStringLiteral("job")).toInt();
		const ControlResult cancelled = run(QStringLiteral("render.queue_cancel"), {{QStringLiteral("job"), job}});
		QVERIFY2(cancelled.ok, qPrintable(cancelled.errorMessage));
		QCOMPARE(cancelled.result.value(QStringLiteral("cancelled")).toInt(), 1);
		QCOMPARE(stateOf(job), QStringLiteral("cancelled"));
		QVERIFY(!QFileInfo::exists(QDir(m_dir.path()).filePath(QStringLiteral("q.wav"))));  // dropped before it ran
		// An ended job is not open any more: cancelling it again finds nothing to cancel.
		QCOMPARE(run(QStringLiteral("render.queue_cancel"), {{QStringLiteral("job"), job}}).errorKind, ControlErrorKind::NotFound);
		QVERIFY(run(QStringLiteral("render.queue_clear")).result.value(QStringLiteral("removed")).toInt() >= 1);
	}

	// Two session renders queued in the same millisecond own independent snapshots. The snapshot name used to be
	// the process id and the millisecond clock only, so the second save overwrote the first job's file, and the
	// first job to end removed the source the other still needed. The clock is fixed (the seam), so the two
	// requests really are in the same millisecond; the session changes between them so the snapshots differ.
	void sameMillisecondSessionSnapshotsAreIndependent()
	{
		Track::create(Track::Type::Instrument, Engine::getSong())->createClip(TimePos(0));  // a session with a clip is not "empty"
		SnapshotClockScope sameMillisecond;
		const ControlResult first = queueSessionSnapshot(QDir(m_dir.path()).filePath(QStringLiteral("snap-a.wav")));
		QVERIFY2(first.ok, qPrintable(first.errorMessage));
		const QString firstSource = first.result.value(QStringLiteral("source")).toString();
		const QByteArray firstSnapshot = bytesOf(firstSource);
		QVERIFY(!firstSnapshot.isEmpty());

		Track::create(Track::Type::Instrument, Engine::getSong())->createClip(TimePos(0));
		const ControlResult second = queueSessionSnapshot(QDir(m_dir.path()).filePath(QStringLiteral("snap-b.wav")));
		QVERIFY2(second.ok, qPrintable(second.errorMessage));
		const QString secondSource = second.result.value(QStringLiteral("source")).toString();

		QVERIFY2(firstSource != secondSource, "two snapshots share one source file");
		QCOMPARE(bytesOf(firstSource), firstSnapshot);  // the second save did not overwrite the first job's snapshot
		QVERIFY(bytesOf(secondSource) != firstSnapshot);

		// The first job ending removes only the source it owns.
		const int firstJob = first.result.value(QStringLiteral("job")).toInt();
		QVERIFY(run(QStringLiteral("render.queue_cancel"), {{QStringLiteral("job"), firstJob}}).ok);
		QVERIFY(!QFileInfo::exists(firstSource));
		QVERIFY(QFileInfo::exists(secondSource));
		QVERIFY(run(QStringLiteral("render.queue_cancel"), {{QStringLiteral("all"), true}}).ok);
		QVERIFY(run(QStringLiteral("render.queue_clear")).ok);
	}

	void flattenRefusesAHalfRange()
	{
		Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
		const ControlResult refused = run(QStringLiteral("track.flatten"), {{QStringLiteral("track"), control::trackIdOf(track)},
			{QStringLiteral("start"), 0}});
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("track.flatten"), {{QStringLiteral("track"), QStringLiteral("trk-999999")}}).errorKind, ControlErrorKind::NotFound);
	}

	void tracksCopyBetweenProjects()
	{
		Track* lead = Track::create(Track::Type::Instrument, Engine::getSong());
		lead->setName(QStringLiteral("Lead"));
		QVERIFY(run(QStringLiteral("project.copy_tracks"), {{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(lead)}}}).ok);
		const std::size_t before = Engine::getSong()->tracks().size();
		const ControlResult pasted = run(QStringLiteral("project.paste_tracks"));
		QVERIFY2(pasted.ok, qPrintable(pasted.errorMessage));
		QCOMPARE(Engine::getSong()->tracks().size(), before + 1);
		Track* copy = Engine::getSong()->tracks().back();
		QCOMPARE(copy->name(), QStringLiteral("Lead"));
		QVERIFY(copy->id() != lead->id());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(Engine::getSong()->tracks().size(), before);
		QCOMPARE(run(QStringLiteral("project.copy_tracks"), {{QStringLiteral("tracks"), QJsonArray{QStringLiteral("trk-999999")}}}).errorKind,
			ControlErrorKind::NotFound);
	}

	//! Luna cluster 4770: detach() dropped the stable ids of tracks, clips and effects but not of
	//! notes, so a pasted or imported track's notes kept the ids they had in the source project
	//! and could address the wrong note here through any id-based operation.
	void pastedNotesAreGivenFreshIds()
	{
		Track* lead = Track::create(Track::Type::Instrument, Engine::getSong());
		lead->setName(QStringLiteral("Lead"));
		const QString track = control::trackIdOf(lead);
		const QString clipId = run(QStringLiteral("clip.add"), {{QStringLiteral("track"), track},
			{QStringLiteral("position"), 0}, {QStringLiteral("length"), 192}}).result.value(QStringLiteral("clip")).toString();
		QVERIFY(!clipId.isEmpty());
		QVERIFY(run(QStringLiteral("note.add"), {{QStringLiteral("clip"), clipId},
			{QStringLiteral("key"), 60}, {QStringLiteral("position"), 0}, {QStringLiteral("length"), 48},
			{QStringLiteral("velocity"), 100}}).ok);
		auto* clip = dynamic_cast<MidiClip*>(lead->getClip(0));
		QVERIFY(clip != nullptr);
		QCOMPARE(clip->notes().size(), std::size_t(1));
		const int sourceNoteId = clip->notes().front()->id();
		QVERIFY(run(QStringLiteral("project.copy_tracks"), {{QStringLiteral("tracks"), QJsonArray{track}}}).ok);
		const ControlResult pasted = run(QStringLiteral("project.paste_tracks"));
		QVERIFY2(pasted.ok, qPrintable(pasted.errorMessage));

		Track* copy = nullptr;
		for (Track* candidate : Engine::getSong()->tracks())
		{
			if (candidate->name() == QLatin1String("Lead") && candidate->id() != lead->id()) { copy = candidate; }
		}
		QVERIFY(copy != nullptr);
		auto* copied = dynamic_cast<MidiClip*>(copy->getClip(0));
		QVERIFY(copied != nullptr);
		QCOMPARE(copied->notes().size(), std::size_t(1));
		// The pasted note is a NEW note in THIS project: an id carried over from the source
		// would let an id-based note operation address a note of another project's track.
		QVERIFY2(copied->notes().front()->id() != sourceNoteId, "the pasted note kept the source project's note id");
	}

	//! Luna cluster 5647: both unsaved projects have an empty project filename, so the
	//! "same project" test said yes and the pasted track kept a folder id from the clipboard -
	//! joining whatever unrelated folder in this project happens to carry that id.
	void aPastedTrackFromAnUnsavedProjectDoesNotJoinAForeignFolder()
	{
		TrackFolder* folder = dynamic_cast<TrackFolder*>(Track::create(Track::Type::Folder, Engine::getSong()));
		QVERIFY(folder != nullptr);
		folder->setName(QStringLiteral("Unrelated"));
		Track* lead = Track::create(Track::Type::Instrument, Engine::getSong());
		lead->setName(QStringLiteral("Lead"));
		lead->setParentFolder(folder);
		QVERIFY(run(QStringLiteral("project.copy_tracks"), {{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(lead)}}}).ok);
		QVERIFY(run(QStringLiteral("project.paste_tracks")).ok);

		Track* copy = nullptr;
		for (Track* candidate : Engine::getSong()->tracks())
		{
			if (candidate->name() == QLatin1String("Lead") && candidate->id() != lead->id()) { copy = candidate; }
		}
		QVERIFY(copy != nullptr);
		// Two unsaved projects share no identity, so the folder reference must not survive:
		// the pasted track belongs at the top level, not in an unrelated folder that happens
		// to hold the same id.
		QVERIFY2(copy->parentFolder() != folder, "a track copied from another unsaved project joined a folder by id");
	}

	//! new-p21-96: a track whose mixer channel is saved as an element (the form an automated channel model takes, which
	//! the engine's loader reads before an attribute of the same name) carries that channel to the clipboard and pastes
	//! into the channel of its name here. The clipboard document is the one project.copy_tracks writes, made the same way.
	void aCopiedAutomatedChannelIsTransplantedOnPaste()
	{
		const QString name = QStringLiteral("Copied Bus");
		const int bus = Engine::mixer()->createBusChannel();
		const QString live = control::channelIdOf(Engine::mixer()->mixerChannel(bus));
		QVERIFY(run(QStringLiteral("mixer.rename_channel"), {{QStringLiteral("channel"), live}, {QStringLiteral("name"), name}}).ok);

		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("zene-tracks"));
		doc.appendChild(root);
		QDomElement track = doc.createElement(QStringLiteral("track"));
		track.setAttribute(QStringLiteral("type"), static_cast<int>(Track::Type::Instrument));
		track.setAttribute(QStringLiteral("name"), QStringLiteral("Lead"));
		root.appendChild(track);
		QDomElement settings = doc.createElement(QStringLiteral("instrumenttrack"));
		track.appendChild(settings);
		QDomElement mixch = doc.createElement(QStringLiteral("mixch"));
		mixch.setAttribute(QStringLiteral("id"), 1);  // a saved automated model carries its journal id
		mixch.setAttribute(QStringLiteral("value"), bus);
		settings.appendChild(mixch);
		QDomElement mixer = doc.createElement(QStringLiteral("zene-mixer"));
		root.appendChild(mixer);
		control::transplant::noteLiveChannel(track, mixer, QStringLiteral("source-mixch"));
		QCOMPARE(settings.attribute(QStringLiteral("source-mixch")).toInt(), bus);  // the element's number was read
		QCOMPARE(mixer.firstChildElement(QStringLiteral("mixerchannel")).attribute(QStringLiteral("name")), name);
		control::transplant::detach(track);  // what copy_tracks does once it has noted the channel

		auto* data = new QMimeData;
		data->setData(QStringLiteral("application/x-zene-tracks"), doc.toString().toUtf8());
		QGuiApplication::clipboard()->setMimeData(data);
		const ControlResult pasted = run(QStringLiteral("project.paste_tracks"));
		QVERIFY2(pasted.ok, qPrintable(pasted.errorMessage));
		Track* copy = Engine::getSong()->tracks().back();
		QCOMPARE(copy->name(), QStringLiteral("Lead"));
		// The source's number means nothing here on its own: the paste resolves the CHANNEL by its name.
		QCOMPARE(Engine::mixer()->mixerChannel(copy->mixerChannelModel()->value())->m_name, name);
	}

	void subprojectsRefuseThemselves()
	{
		const QString main = QDir(m_dir.path()).filePath(QStringLiteral("song.mmp"));
		QVERIFY(Engine::getSong()->guiSaveProjectAs(main));
		QCOMPARE(run(QStringLiteral("project.subproject_add"), {{QStringLiteral("path"), main}}).errorKind, ControlErrorKind::Refused);
		QCOMPARE(run(QStringLiteral("project.subproject_add"), {{QStringLiteral("path"), QStringLiteral("/no/such.mmp")}}).errorKind,
			ControlErrorKind::NotFound);
		QCOMPARE(run(QStringLiteral("project.subprojects")).result.value(QStringLiteral("count")).toInt(), 0);
	}

	void alternativesSwitchAndCarryTheList()
	{
		Song* song = Engine::getSong();
		QCOMPARE(run(QStringLiteral("project.alternative_save"), {{QStringLiteral("name"), QStringLiteral("main")}}).errorKind,
			ControlErrorKind::InvalidArgs);
		const ControlResult saved = run(QStringLiteral("project.alternative_save"), {{QStringLiteral("name"), QStringLiteral("radio")}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		const QString radio = saved.result.value(QStringLiteral("file")).toString();
		QVERIFY(QFileInfo::exists(radio));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(run(QStringLiteral("project.alternatives")).result.value(QStringLiteral("alternatives")).toArray().size(), 0);
		QVERIFY(run(QStringLiteral("project.alternative_save"), {{QStringLiteral("name"), QStringLiteral("radio")}}).ok);
		const ControlResult switched = run(QStringLiteral("project.alternative_switch"), {{QStringLiteral("name"), QStringLiteral("radio")}});
		QVERIFY2(switched.ok, qPrintable(switched.errorMessage));
		QCOMPARE(QFileInfo(song->projectFileName()).canonicalFilePath(), QFileInfo(radio).canonicalFilePath());
		const ControlResult listed = run(QStringLiteral("project.alternatives"));
		QCOMPARE(listed.result.value(QStringLiteral("active")).toString(), QStringLiteral("radio"));
		QCOMPARE(QFileInfo(listed.result.value(QStringLiteral("main")).toString()).fileName(), QStringLiteral("song.mmp"));
		QVERIFY(run(QStringLiteral("project.alternative_switch"), {{QStringLiteral("name"), QStringLiteral("main")}}).ok);
		QCOMPARE(QFileInfo(song->projectFileName()).fileName(), QStringLiteral("song.mmp"));
		QCOMPARE(run(QStringLiteral("project.alternatives")).result.value(QStringLiteral("alternatives")).toArray().size(), 1);
		QCOMPARE(run(QStringLiteral("project.alternative_switch"), {{QStringLiteral("name"), QStringLiteral("nope")}}).errorKind,
			ControlErrorKind::NotFound);
	}

	void anAlternativeLeavesTheListAndKeepsItsFile()
	{
		const int before = alternativeCount();
		const ControlResult saved = run(QStringLiteral("project.alternative_save"), {{QStringLiteral("name"), QStringLiteral("club")}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		QCOMPARE(alternativeCount(), before + 1);
		const ControlResult removed = run(QStringLiteral("project.alternative_remove"), {{QStringLiteral("name"), QStringLiteral("club")}});
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
		QCOMPARE(removed.result.value(QStringLiteral("removed")).toString(), QStringLiteral("club"));
		QCOMPARE(removed.result.value(QStringLiteral("file_kept")).toString(), saved.result.value(QStringLiteral("file")).toString());
		QVERIFY(QFileInfo::exists(removed.result.value(QStringLiteral("file_kept")).toString()));  // off the list, still on disk
		QCOMPARE(alternativeCount(), before);
		QVERIFY(run(QStringLiteral("control.undo")).ok);  // the removal: back on the list
		QCOMPARE(alternativeCount(), before + 1);
		QCOMPARE(run(QStringLiteral("project.alternative_remove"), {{QStringLiteral("name"), QStringLiteral("nope")}}).errorKind,
			ControlErrorKind::NotFound);
	}

	void aLockedClipRefusesTrackFlatten()
	{
		Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
		Clip* clip = track->createClip(TimePos(0));
		const QString trackId = control::trackIdOf(track);
		const QString clipId = control::clipIdOf(clip);
		QVERIFY(run(QStringLiteral("clip.set_locked"), {{QStringLiteral("clip"), clipId}}).ok);

		const ControlResult refused = run(QStringLiteral("track.flatten"), {{QStringLiteral("track"), trackId}});
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QVERIFY(refused.errorMessage.contains(QStringLiteral("locked")));
		QCOMPARE(track->numOfClips(), 1);
	}

	void anUnlockedClipAllowsTrackFlatten()
	{
		Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
		track->createClip(TimePos(0));
		QString why;
		QVERIFY(!EditLocks::refuses(QStringLiteral("track.flatten"), {{QStringLiteral("track"), control::trackIdOf(track)}}, &why));
	}

	void aLockedClipRefusesSubprojectRefresh()
	{
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		Clip* clip = track->createClip(TimePos(0));
		const QString trackId = control::trackIdOf(track);
		const QString clipId = control::clipIdOf(clip);
		QVERIFY(run(QStringLiteral("clip.set_locked"), {{QStringLiteral("clip"), clipId}}).ok);

		const ControlResult refused = run(QStringLiteral("project.subproject_refresh"), {{QStringLiteral("track"), trackId}});
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QVERIFY(refused.errorMessage.contains(QStringLiteral("locked")));
	}

	void anUnlockedClipAllowsSubprojectRefresh()
	{
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		track->createClip(TimePos(0));
		const QString trackId = control::trackIdOf(track);
		QString why;
		QVERIFY(!EditLocks::refuses(QStringLiteral("project.subproject_refresh"), {{QStringLiteral("track"), trackId}}, &why));
		QCOMPARE(run(QStringLiteral("project.subproject_refresh"), {{QStringLiteral("track"), trackId}}).errorKind,
			ControlErrorKind::NotFound);
	}

	void duplicateAlternativesAreIgnoredWhenLoading()
	{
		const QString projectPath = QDir(m_dir.path()).filePath(QStringLiteral("duplicates.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(projectPath));

		QFile file(projectPath);
		QVERIFY(file.open(QIODevice::ReadOnly));
		QDomDocument document;
		QVERIFY(document.setContent(file.readAll()));
		file.close();

		QDomElement song = document.documentElement().firstChildElement(QStringLiteral("song"));
		QVERIFY(!song.isNull());
		const QDomElement oldList = song.firstChildElement(QStringLiteral("alternatives"));
		if (!oldList.isNull()) { song.removeChild(oldList); }
		QDomElement list = document.createElement(QStringLiteral("alternatives"));
		list.setAttribute(QStringLiteral("main"), projectPath);
		for (int i = 0; i < 64; ++i)
		{
			QDomElement alternative = document.createElement(QStringLiteral("alternative"));
			alternative.setAttribute(QStringLiteral("name"), QStringLiteral("mix"));
			list.appendChild(alternative);
		}
		QDomElement next = document.createElement(QStringLiteral("alternative"));
		next.setAttribute(QStringLiteral("name"), QStringLiteral("radio"));
		list.appendChild(next);
		song.appendChild(list);

		QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
		QVERIFY(file.write(document.toByteArray(2)) > 0);
		file.close();

		const ControlResult opened = run(QStringLiteral("project.open"), {{QStringLiteral("path"), projectPath}});
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));
		const QJsonArray alternatives = run(QStringLiteral("project.alternatives")).result.value(QStringLiteral("alternatives")).toArray();
		QCOMPARE(alternatives.size(), 2);
		QCOMPARE(alternatives.at(0).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("mix"));
		QCOMPARE(alternatives.at(1).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("radio"));
	}

private:
	QTemporaryDir m_dir;
};

QTEST_MAIN(ProjectToolsTest)
#include "ProjectToolsTest.moc"
