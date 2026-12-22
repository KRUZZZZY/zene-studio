/*
 * ControlStemSupport.cpp - the socket-facing half of the offline stem-separation
 *                          engine (`stem.*`). See include/ControlStemSupport.h
 *                          for what this layer owns and why.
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

#include "ControlStemSupport.h"
#include "ControlStemSource.h"
#include "SampleBufferResample.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <limits>
#include <memory>

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QStringList>

#include "lmmsconfig.h"

#include "SampleBuffer.h"
#include "StemSeparation/StemJobManager.h"
#include "StemSeparation/StemModelStore.h"
#include "StemSeparation/StemTypes.h"

#ifdef LMMS_HAVE_ONNXRUNTIME
#include "StemSeparation/OnnxRuntimeStemSeparator.h"
#else
#include "StemSeparation/ExternalProcessStemSeparator.h"
#endif

namespace lmms
{
namespace control
{

namespace
{

//! The fixed stem order of the model contract, as wire names
//! (include/StemSeparation/StemTypes.h:35-46).
QStringList stemOrder()
{
	QStringList names;
	for (int i = 0; i < NumStems; ++i)
	{
		names << QString::fromLatin1(stemName(static_cast<Stem>(i)));
	}
	return names;
}

QString stateName(StemJobManager::State state)
{
	switch (state)
	{
	case StemJobManager::State::Queued: return QStringLiteral("queued");
	case StemJobManager::State::Running: return QStringLiteral("running");
	case StemJobManager::State::CancelRequested: return QStringLiteral("cancel_requested");
	case StemJobManager::State::Completed: return QStringLiteral("completed");
	case StemJobManager::State::Cancelled: return QStringLiteral("cancelled");
	case StemJobManager::State::Failed: return QStringLiteral("failed");
	}
	return QStringLiteral("unknown");
}

bool isTerminal(StemJobManager::State state)
{
	return state == StemJobManager::State::Completed
		|| state == StemJobManager::State::Cancelled
		|| state == StemJobManager::State::Failed;
}

/*! The answer for a job that completed but whose buffers the engine has given back
 *  to stay inside its retention bounds (StemJobManager.h; cluster 5399). */
QString releasedResultText(int jobId)
{
	return QStringLiteral("stem job %1 completed, but its stem buffers have since been released to keep the "
		"engine's retained results bounded: split the source again to get its four stems").arg(jobId);
}

/*! Writes \a buffer as float32 RIFF/WAVE. The buffer IS the interleaved stereo
 *  stream: SampleFrame is two sample_t (float) with no padding
 *  (include/SampleFrame.h:50-53, include/LmmsTypes.h:39), which the static
 *  assertion below pins so a future frame layout cannot silently corrupt a stem.
 */
//! One job this surface issued. The manager holds the job itself; this is what
//! only the surface knows: where the mix came from and when it was submitted.
struct JobRecord
{
	QString source;
	int sampleRate = StemModelSampleRate;
	int frames = 0;
	int segmentFrames = HTDemucsSegmentFrames;
	qint64 submittedMs = 0;
};

/*! The instance's ONE job manager and its ledger.
 *
 *  Created on first use and never destroyed, for the reason
 *  gui::StemSplitController's singleton is (src/gui/StemSplitController.cpp:71-85):
 *  the manager owns a worker thread, and joining it during static destruction
 *  is not safe. It is created from a command handler, so QCoreApplication
 *  exists by then.
 */
class StemSurface
{
public:
	StemSurface()
	{
		// The backend travels with the build option, not with the caller: the
		// in-process runtime is used when it was compiled in, otherwise the
		// external-process backend (python + onnxruntime), which needs no C++
		// ORT SDK and cannot take this process down with a crashing model.
#ifdef LMMS_HAVE_ONNXRUNTIME
		m_manager.setSeparator(std::make_unique<OnnxRuntimeStemSeparator>());
#else
		m_manager.setSeparator(std::make_unique<ExternalProcessStemSeparator>());
		ExternalProcessStemSeparator::requestPythonDiscovery(); // in the background, now
#endif
		m_backend = m_manager.backendName();
		// Owner decision 14: the first job fetches the pinned model on the
		// manager's worker. Present already: nothing to do and no network.
		m_manager.setModelProvisioner(&StemModelStore::fetchDefaultModelIfMissing);
	}

	const QString& backend() const { return m_backend; }

	/*! True when the backend can run right now. The probe is re-run on EVERY
	 *  call: its inputs (the model file, the interpreter, the CLI script) can
	 *  all change under a long-lived process, and a cached success would keep
	 *  reporting `available: true` after the model disappeared - beside a
	 *  fresh `model_present: false` - while `stem.job_start` skipped the
	 *  availability gate. The probe is also cheap: model presence is a stat,
	 *  and interpreter discovery is itself cached (and key-invalidated) by
	 *  the external backend, so a caller polling `stem.get_state` pays
	 *  filesystem stats, not a process spawn per call.
	 */
	bool available(QString* error)
	{
		QString local;
		if (!probe(&local))
		{
			if (error != nullptr) { *error = local; }
			return false;
		}
		return true;
	}

	QJsonObject stateObject()
	{
		QString reason;
		const bool ok = available(&reason);
		const QString modelPath = StemModelStore::defaultModelPath();
		const QFileInfo modelInfo(modelPath);

		QJsonObject out;
		out.insert(QStringLiteral("backend"), m_backend);
		out.insert(QStringLiteral("available"), ok);
		out.insert(QStringLiteral("error"), ok ? QString() : reason);
		out.insert(QStringLiteral("model_path"), modelPath);
		out.insert(QStringLiteral("model_dir"), StemModelStore::defaultModelDir());
		out.insert(QStringLiteral("model_present"), StemModelStore::isModelPresent(modelPath));
		out.insert(QStringLiteral("model_bytes"), static_cast<double>(modelInfo.size()));
		out.insert(QStringLiteral("sample_rate"), StemModelSampleRate);
		out.insert(QStringLiteral("segment_frames"), HTDemucsSegmentFrames);
		out.insert(QStringLiteral("lookahead_seconds"),
			static_cast<double>(HTDemucsSegmentFrames) / StemModelSampleRate);
		out.insert(QStringLiteral("realtime"), false);
		out.insert(QStringLiteral("realtime_reason"), QStringLiteral(
			"HTDemucs needs the whole %1-frame segment (%2 s) as context, so no chunk fits an "
			"audio block: separation is an offline job only")
			.arg(HTDemucsSegmentFrames)
			.arg(static_cast<double>(HTDemucsSegmentFrames) / StemModelSampleRate, 0, 'f', 1));
		QJsonArray order;
		for (const QString& name : stemOrder()) { order.append(name); }
		out.insert(QStringLiteral("stem_order"), order);
		QJsonArray qualities;
		for (const QString& name : stemQualityNames()) { qualities.append(name); }
		out.insert(QStringLiteral("qualities"), qualities);
		out.insert(QStringLiteral("default_quality"), QString::fromLatin1(stemQualityName(DefaultStemQuality)));
		out.insert(QStringLiteral("jobs"), jobCounts());
		out.insert(QStringLiteral("fetch_on_first_use"), fetchable(nullptr));
		return out;
	}

	bool start(const QString& source,
		int segmentFrames,
		StemQuality quality,
		int* jobId,
		QJsonObject* job,
		QString* error)
	{
		QString reason;
		// Owner decision 14: an absent model that the job can fetch itself is
		// not a refusal - the provisioner fetches it on the worker first.
		if (!available(&reason) && !fetchable(nullptr))
		{
			// The engine's own sentence, not a paraphrase: it names what is
			// missing (the interpreter with onnxruntime, the CLI, the model).
			*error = reason;
			return false;
		}
		const QFileInfo info(source);
		if (!info.exists() || !info.isFile())
		{
			*error = QStringLiteral("there is no source file at '%1'").arg(source);
			return false;
		}
		// Q050-010: only the source's length is read here, for the refusals and the reply; the worker decodes and resamples.
		qint64 sourceFrames = 0;
		int sourceRate = StemModelSampleRate;
		if (!stemSourceLength(source, &sourceFrames, &sourceRate, error)) { return false; }
		JobRecord record;
		record.source = source;
		record.sampleRate = StemModelSampleRate;
		record.frames = stemFramesAtModelRate(sourceFrames, sourceRate);
		record.segmentFrames = segmentFrames > 0 ? segmentFrames : HTDemucsSegmentFrames;
		record.submittedMs = QDateTime::currentMSecsSinceEpoch();

		const int id = m_manager.submitFrom([source](const std::atomic<bool>& cancel, QString* why) {
			return stemDecodeAtModelRate(source, cancel, why);
		}, record.sampleRate, record.segmentFrames, quality);
		if (id < 0)
		{
			*error = QStringLiteral("the stem engine refused the job");
			return false;
		}
		m_jobs.insert(id, record);
		*jobId = id;
		*job = jobObject(id, record, m_manager.state(id));
		return true;
	}

	bool has(int jobId) const { return m_jobs.contains(jobId); }

	QJsonObject jobs(int jobId, bool anyJob, bool* found)
	{
		QJsonArray array;
		*found = true;
		if (anyJob)
		{
			if (!m_jobs.contains(jobId))
			{
				*found = false;
				return QJsonObject();
			}
			array.append(jobObject(jobId, m_jobs.value(jobId), m_manager.state(jobId)));
		}
		else
		{
			QList<int> ids = m_jobs.keys();
			std::sort(ids.begin(), ids.end());
			for (const int id : ids)
			{
				array.append(jobObject(id, m_jobs.value(id), m_manager.state(id)));
			}
		}
		QJsonObject out;
		out.insert(QStringLiteral("count"), array.size());
		out.insert(QStringLiteral("running"), m_manager.runningJobCount());
		out.insert(QStringLiteral("jobs"), array);
		return out;
	}

	bool cancel(int jobId, QJsonObject* job, QString* error)
	{
		if (!requireJob(jobId, error)) { return false; }
		const auto state = m_manager.state(jobId);
		if (isTerminal(state))
		{
			*error = QStringLiteral("stem job %1 is already %2: there is nothing to cancel")
				.arg(jobId).arg(stateName(state));
			return false;
		}
		m_manager.cancel(jobId);
		*job = jobObject(jobId, m_jobs.value(jobId), m_manager.state(jobId));
		return true;
	}

	/*! The four buffers of a COMPLETED job, for the track materialiser. The same
	 *  instance ledger and the same completed-only rule as writeResult() - the
	 *  only difference is that the caller wants the audio, not files. */
	bool takeResult(int jobId, StemSet* stems, QString* error)
	{
		if (!requireJob(jobId, error)) { return false; }
		const auto state = m_manager.state(jobId);
		if (state != StemJobManager::State::Completed)
		{
			*error = QStringLiteral("stem job %1 is %2, not completed: only a completed job has "
				"four stems to materialise (stem.job_status reports the state, and the job's own "
				"error is in it when it failed)").arg(jobId).arg(stateName(state));
			return false;
		}
		const StemSet stored = m_manager.result(jobId);
		if (stored[0] == nullptr) { *error = releasedResultText(jobId); return false; }
		*stems = stored;
		return true;
	}

	bool writeResult(int jobId, const QString& directory, QJsonObject* result, QString* error)
	{
		if (!requireJob(jobId, error)) { return false; }
		const auto state = m_manager.state(jobId);
		if (state != StemJobManager::State::Completed)
		{
			*error = QStringLiteral("stem job %1 is %2, not completed: only a completed job has "
				"four stems to write (stem.job_status reports the state, and the job's own error "
				"is in it when it failed)").arg(jobId).arg(stateName(state));
			return false;
		}
		const StemSet stems = m_manager.result(jobId);
		// cluster 5399: a COMPLETED job can have no buffers left; say that, not a missing stem.
		if (stems[0] == nullptr) { *error = releasedResultText(jobId); return false; }
		QDir().mkpath(directory);
		if (!QFileInfo(directory).isDir())
		{
			*error = QStringLiteral("cannot create the output directory '%1'").arg(directory);
			return false;
		}

		const JobRecord record = m_jobs.value(jobId);
		for (int i = 0; i < NumStems; ++i)
		{
			if (stems[static_cast<size_t>(i)] == nullptr)
			{
				*error = QStringLiteral("stem job %1 has no '%2' stem")
					.arg(jobId).arg(QString::fromLatin1(stemName(static_cast<Stem>(i))));
				return false;
			}
		}
		// All four files are published as one set (stemWriteStemSet), never one by one.
		if (!stemWriteStemSet(stems, record.sampleRate, directory, error))
		{
			return false;
		}
		QJsonArray files;
		for (int i = 0; i < NumStems; ++i)
		{
			const QString name = QString::fromLatin1(stemName(static_cast<Stem>(i)));
			const QString path = QDir(directory).filePath(name + QStringLiteral(".wav"));
			QJsonObject entry;
			entry.insert(QStringLiteral("name"), QFileInfo(path).fileName());
			entry.insert(QStringLiteral("stem"), name);
			entry.insert(QStringLiteral("frames"),
				static_cast<double>(stems[static_cast<size_t>(i)]->size()));
			entry.insert(QStringLiteral("seconds"),
				static_cast<double>(stems[static_cast<size_t>(i)]->size()) / record.sampleRate);
			entry.insert(QStringLiteral("bytes"), static_cast<double>(QFileInfo(path).size()));
			entry.insert(QStringLiteral("sha256"), stemSha256OfFile(path));
			files.append(entry);
		}

		QJsonObject out;
		out.insert(QStringLiteral("job_id"), jobId);
		out.insert(QStringLiteral("directory"), directory);
		out.insert(QStringLiteral("format"), QStringLiteral("wav"));
		out.insert(QStringLiteral("sample_format"), QStringLiteral("float32"));
		out.insert(QStringLiteral("sample_rate"), record.sampleRate);
		out.insert(QStringLiteral("count"), files.size());
		out.insert(QStringLiteral("stems"), files);
		out.insert(QStringLiteral("source"), record.source);
		*result = out;
		return true;
	}

private:
	bool requireJob(int jobId, QString* error) const
	{
		if (has(jobId)) { return true; }
		*error = QStringLiteral("no stem job with id %1 was issued by this instance "
			"(stem.job_status lists the ones that were)").arg(jobId);
		return false;
	}

	/*! True when the only thing between the backend and a run is the default
	 *  model, and a job may fetch it: the model is absent, the default spec is
	 *  pinned, LMMS_STEM_MODEL does not name its own file (an explicit path is
	 *  the operator's, never overwritten by a fetch), offline mode is off, and
	 *  the backend itself can run. */
	bool fetchable(QString* error) const
	{
		if (!StemModelStore::canFetchDefaultModel()) { return false; }
#ifdef LMMS_HAVE_ONNXRUNTIME
		(void) error;
		return true;
#else
		// discoveredPython() waits at most one bounded run, never for a hanging probe.
		return !ExternalProcessStemSeparator::discoveredPython(error).isEmpty()
			&& !ExternalProcessStemSeparator::locateCli(error).isEmpty();
#endif
	}

	bool probe(QString* error) const
	{
#ifdef LMMS_HAVE_ONNXRUNTIME
		// The in-process backend needs the model and nothing else (no
		// interpreter, no CLI script).
		if (!StemModelStore::isModelPresent(StemModelStore::defaultModelPath(), error))
		{
			*error += QStringLiteral(" (the in-process ONNX Runtime backend was compiled in; "
				"set LMMS_STEM_MODEL or drop the model into the model directory)");
			return false;
		}
		return true;
#else
		const auto python = ExternalProcessStemSeparator::discoveredPython(error);
		return !python.isEmpty() && ExternalProcessStemSeparator(python).isAvailable(error);
#endif
	}

	QJsonObject jobCounts() const
	{
		QJsonObject counts;
		int completed = 0;
		int failed = 0;
		int cancelled = 0;
		for (auto it = m_jobs.cbegin(); it != m_jobs.cend(); ++it)
		{
			switch (m_manager.state(it.key()))
			{
			case StemJobManager::State::Completed: ++completed; break;
			case StemJobManager::State::Failed: ++failed; break;
			case StemJobManager::State::Cancelled: ++cancelled; break;
			default: break;
			}
		}
		counts.insert(QStringLiteral("known"), m_jobs.size());
		counts.insert(QStringLiteral("running"), m_manager.runningJobCount());
		counts.insert(QStringLiteral("completed"), completed);
		counts.insert(QStringLiteral("failed"), failed);
		counts.insert(QStringLiteral("cancelled"), cancelled);
		return counts;
	}

	QJsonObject jobObject(int jobId, const JobRecord& record, StemJobManager::State state) const
	{
		QJsonObject out;
		out.insert(QStringLiteral("job_id"), jobId);
		out.insert(QStringLiteral("task"), QStringLiteral("stem-%1").arg(jobId));
		out.insert(QStringLiteral("state"), stateName(state));
		out.insert(QStringLiteral("progress"), static_cast<double>(m_manager.progress(jobId)));
		out.insert(QStringLiteral("source"), record.source);
		out.insert(QStringLiteral("sample_rate"), record.sampleRate);
		// A source whose header gave no length (.ds, .ogg) has one once the worker decoded it.
		const int frames = record.frames > 0 ? record.frames : m_manager.loadedFrames(jobId);
		out.insert(QStringLiteral("frames"), frames);
		out.insert(QStringLiteral("seconds"), static_cast<double>(frames) / record.sampleRate);
		out.insert(QStringLiteral("segment_frames"), record.segmentFrames);
		// Q050-062.1: the setting the backend was handed, and the overlap and hop
		// it derives from it (the one formula every backend uses, StemTypes.h).
		// The ENGINE's answers, not this surface's record of the request: the
		// quality the manager holds for the job, and the one its worker handed
		// the backend (empty until the job started inference).
		const StemQuality quality = m_manager.quality(jobId);
		out.insert(QStringLiteral("quality"), QString::fromLatin1(stemQualityName(quality)));
		out.insert(QStringLiteral("overlap"), stemOverlapFraction(quality));
		out.insert(QStringLiteral("hop_frames"), stemHopFrames(record.segmentFrames, quality));
		StemQuality ran = DefaultStemQuality;
		out.insert(QStringLiteral("inference_quality"), m_manager.inferenceQuality(jobId, &ran)
			? QString::fromLatin1(stemQualityName(ran)) : QString());
		// The SURFACE's clock, named as such: the engine keeps its own elapsed
		// time on the job and publishes none of it through an accessor, so this
		// is the wall time since submit and never a claim about inference time.
		out.insert(QStringLiteral("since_submit_seconds"),
			(QDateTime::currentMSecsSinceEpoch() - record.submittedMs) / 1000.0);
		out.insert(QStringLiteral("backend"), m_backend);
		out.insert(QStringLiteral("error"), m_manager.error(jobId));
		out.insert(QStringLiteral("fetching_model"), m_manager.fetchingModel(jobId));
		out.insert(QStringLiteral("download_progress"), static_cast<double>(m_manager.downloadProgress(jobId)));
		return out;
	}

	StemJobManager m_manager;
	QHash<int, JobRecord> m_jobs;
	QString m_backend;
};

//! The process-wide surface. Created on first use, never destroyed (see the
//! class comment).
StemSurface* surface()
{
	static StemSurface* s_surface = new StemSurface();
	return s_surface;
}

} // namespace


static bool isPathSeparator(QChar c)
{
	return c == QLatin1Char('\\') || c == QLatin1Char('/');
}

//! Whether the leading separator pair is a UNC prefix on this host.
static bool hasUncPrefixForHost(const QString& value)
{
#if defined(Q_OS_WIN)
	return value.size() >= 2 && isPathSeparator(value.at(0)) && isPathSeparator(value.at(1));
#else
	return value.startsWith(QStringLiteral("\\\\"));
#endif
}

//! The index of the first separator at or after \a from, or the size when none.
static int nextSeparator(const QString& value, int from)
{
	while (from < value.size() && !isPathSeparator(value.at(from))) { ++from; }
	return from;
}

//! Whether \a value opens with two separators, then a non-empty server, a
//! separator and a non-empty share (any trailing path is not checked).
static bool isCompleteUncPath(const QString& value)
{
	if (!isPathSeparator(value.at(0)) || !isPathSeparator(value.at(1))) { return false; }
	const int serverEnd = nextSeparator(value, 2);
	const int shareEnd = nextSeparator(value, serverEnd + 1);
	return serverEnd > 2 && serverEnd < value.size() && shareEnd > serverEnd + 1;
}

/*! Whether \a value is a Windows absolute path, whatever this host is: a drive
 *  path (`C:\…` or `C:/…`, but NOT `C:…`, which is drive-relative) or a UNC
 *  share (`\\server\share…` / `//server/share…`: a non-empty server AND a
 *  non-empty share, so `\\server` alone is NOT one). `stemRequireAbsolutePath`
 *  consults this for every drive-prefixed value BEFORE `QDir::isAbsolutePath`,
 *  which on Qt 5 Windows answers any `X:` prefix as absolute and would let the
 *  drive-relative `C:relative.wav` through; for every other form QDir answers
 *  on Windows, and this helper's UNC arm accepts a Windows share on a Unix host
 *  where the GUI that hands it over cannot be run to prove it.
 */
static bool isWindowsAbsolutePath(const QString& value)
{
	if (value.size() < 3) { return false; }
	if (isPathSeparator(value.at(0))) { return isCompleteUncPath(value); }
	return value.at(0).isLetter() && value.at(1) == QLatin1Char(':') && isPathSeparator(value.at(2));
}

QString stemRequireAbsolutePath(const QString& value, const QString& name)
{
	if (value.isEmpty())
	{
		return QStringLiteral("'%1' is required").arg(name);
	}
	/* A drive-prefixed path is decided here, before the generic QDir check:
	 * Qt 5's `QDir::isAbsolutePath` answers any `X:` prefix as absolute on
	 * Windows, which would let the drive-relative `C:relative.wav` through.
	 * Only `X:\…` or `X:/…` is drive-absolute; `X:…` is drive-relative and
	 * refused. A backslash pair is a Windows UNC form on every host, and either
	 * separator pair is one on Windows, so neither can fall through to QDir
	 * unless it names a complete server+share. On Unix, `//...` keeps QDir's
	 * absolute-path meaning. */
	const bool hasDrive = value.size() >= 2
		&& value.at(0).isLetter() && value.at(1) == QLatin1Char(':');
	const bool uncPrefix = hasUncPrefixForHost(value);
	const bool absolute = hasDrive
		? isWindowsAbsolutePath(value)
		: (isWindowsAbsolutePath(value) || (!uncPrefix && QDir::isAbsolutePath(value)));
	if (absolute)
	{
		return QString();
	}
	return QStringLiteral("'%1' must be an absolute path, and '%2' is not").arg(name, value);
}


QJsonObject stemState()
{
	return surface()->stateObject();
}

bool stemStartJob(const QString& source,
	int segmentFrames,
	StemQuality quality,
	int* jobId,
	QJsonObject* job,
	QString* error)
{
	return surface()->start(source, segmentFrames, quality, jobId, job, error);
}

QStringList stemQualityNames()
{
	QStringList names;
	for (int q = 0; q < NumStemQualities; ++q)
	{
		names << QString::fromLatin1(stemQualityName(static_cast<StemQuality>(q)));
	}
	return names;
}

bool stemQualityFromName(const QString& name, StemQuality* quality)
{
	for (int q = 0; q < NumStemQualities; ++q)
	{
		if (name == QLatin1String(stemQualityName(static_cast<StemQuality>(q))))
		{
			*quality = static_cast<StemQuality>(q);
			return true;
		}
	}
	return false;
}

bool stemHasJob(int jobId)
{
	return surface()->has(jobId);
}

QJsonObject stemJobs(int jobId, bool anyJob, bool* found)
{
	return surface()->jobs(jobId, anyJob, found);
}

bool stemCancelJob(int jobId, QJsonObject* job, QString* error)
{
	return surface()->cancel(jobId, job, error);
}

bool stemWriteResult(int jobId, const QString& directory, QJsonObject* result, QString* error)
{
	return surface()->writeResult(jobId, directory, result, error);
}

bool stemTakeResult(int jobId, StemSet* stems, QString* error)
{
	return surface()->takeResult(jobId, stems, error);
}

} // namespace control
} // namespace lmms
