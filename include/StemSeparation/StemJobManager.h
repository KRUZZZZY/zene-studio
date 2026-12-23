/*
 * StemJobManager.h - background job manager for offline stem separation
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

#ifndef LMMS_STEM_JOB_MANAGER_H
#define LMMS_STEM_JOB_MANAGER_H

#include <atomic>
#include <functional>
#include <memory>

#include <QObject>
#include <QString>

#include "StemSeparation/StemSeparator.h"
#include "StemSeparation/StemTypes.h"
#include "TaskCenter.h"
#include "lmms_export.h"

namespace lmms
{

class SampleBuffer;

// Runs stem-separation jobs on one dedicated worker thread. Everything here is
// strictly offline: the manager never touches the audio thread, never blocks
// the GUI thread, and every job is cancellable between inference segments.
//
// The manager owns the inference backend (StemSeparator). A job moves through
//
//   Queued -> Running -> Completed
//                     -> CancelRequested -> Cancelled
//                     -> Failed
//
// and reports progress through the jobProgress() Qt signal. Signals are
// forwarded from the worker thread to the manager and delivered to the
// receiver's thread (queued for a manager living in the GUI thread). Destroying
// the manager requests cancellation and returns without joining the worker; its
// shared state keeps the backend alive until the current call ends.
class LMMS_EXPORT StemJobManager : public QObject
{
	Q_OBJECT
public:
	enum class State
	{
		Queued,
		Running,
		CancelRequested,
		Completed,
		Cancelled,
		Failed
	};
	Q_ENUM(State)

	/*! Q050-010: makes a job's mix ON THE WORKER, so decoding and resampling never run on the caller's
	 *  thread. It returns the mix, or null with the reason in its second argument, and should give up
	 *  early once its first argument turns true. */
	using MixLoader = std::function<std::shared_ptr<const SampleBuffer>(const std::atomic<bool>& cancel, QString* error)>;

	// One separation job. Progress and cancellation are atomics so that the
	// worker thread can update them without locking; everything else is only
	// touched by the worker thread and the owning thread after completion.
	struct Job
	{
		int id = -1;
		TaskToken taskToken;
		std::shared_ptr<const SampleBuffer> mix;
		//! Q050-010: a job from submitFrom() has no mix yet; the worker makes it with this first.
		MixLoader loader;
		//! The length of the mix the loader made, 0 before: written by the worker, read by the owner.
		std::atomic<int> loadedFrames{0};
		int sampleRate = StemModelSampleRate;
		int segmentFrames = HTDemucsSegmentFrames;
		//! Q050-062.1: the segment overlap the backend runs at; set once at submit.
		StemQuality quality = DefaultStemQuality;
		//! The quality the worker handed the backend, as an int; -1 until it
		//! did (atomic: the worker writes it while the owner may read it).
		std::atomic<int> inferenceQuality{-1};
		std::atomic<State> state{State::Queued};
		std::atomic<float> progress{0.0f};
		std::atomic<bool> cancelRequested{false};
		float lastEmittedProgress = -1.0f;
		//! Owner decision 14: true while the worker is fetching the model this
		//! job needs (first use), before separation starts; and how far it got.
		std::atomic<bool> fetchingModel{false};
		std::atomic<float> downloadProgress{0.0f};
		double elapsedSeconds = 0.0;
		StemSet stems{};
		QString error;
	};

	explicit StemJobManager(QObject* parent = nullptr);
	~StemJobManager() override;

	// Takes ownership of the inference backend. Must be called before the first
	// submit(); primarily used to inject the backend (and test doubles).
	void setSeparator(std::unique_ptr<StemSeparator> separator);

	// Empty string when no backend was set.
	QString backendName() const;

	/*! Owner decision 14: run before every job's separation, ON THE WORKER
	 *  THREAD, to make the model present (fetch it on first use). It returns at
	 *  once when the model is already there; it reports progress in [0, 1] and
	 *  must give up when `cancel` becomes true. A false return fails the job
	 *  with `error`. Unset (the default, and every test double): no step. */
	using ModelProvisioner = std::function<bool(const std::atomic<bool>& cancel,
		const std::function<void(float)>& progress, QString* error)>;
	void setModelProvisioner(ModelProvisioner provisioner);

	//! The first-use fetch of a job, for a caller reporting it (false/0 when
	//! the job is unknown or fetched nothing).
	bool fetchingModel(int jobId) const;
	float downloadProgress(int jobId) const;

	//! Q050-062.1: the quality \a jobId was submitted at (the default for an
	//! unknown id), and the one the worker passed to the backend's separate():
	//! false until the worker called it (or for an unknown id).
	StemQuality quality(int jobId) const;
	bool inferenceQuality(int jobId, StemQuality* quality) const;

	// Queues a job and returns its id immediately. The caller keeps ownership
	// of the mix buffer through the shared_ptr. `mix` must not be null.
	// `quality` is handed to the backend unchanged (StemTypes.h).
	int submit(std::shared_ptr<const SampleBuffer> mix,
		int sampleRate,
		int segmentFrames = HTDemucsSegmentFrames,
		StemQuality quality = DefaultStemQuality);

	// Q050-010: as submit(), for a mix the worker makes with @a loader (MixLoader) before separating.
	// A null mix fails the job with the loader's reason; a cancel while it ran ends the job cancelled.
	int submitFrom(MixLoader loader,
		int sampleRate,
		int segmentFrames = HTDemucsSegmentFrames,
		StemQuality quality = DefaultStemQuality);

	//! Q050-010: the length of the mix a submitFrom() job's loader made; 0 until it has (or for an unknown id).
	int loadedFrames(int jobId) const;

	void cancel(int jobId);
	void cancelAll();

	State state(int jobId) const;
	float progress(int jobId) const;

	/*! The four stem buffers of a finished job (shared and immutable, so a caller
	 *  can hand them straight to SampleClips).
	 *
	 *  A finished job's buffers are RETAINED ONLY WHILE THEY FIT the manager's
	 *  bounds, MaxRetainedResults and DefaultResultRetentionBytes, and the newest
	 *  result is always kept: past that, an older finished job gives its four
	 *  buffers back, so a manager that outlives many splits does not grow with each
	 *  of them. The job itself stays, and state(), progress(), error() and
	 *  quality() answer for it exactly as before; this accessor then returns an
	 *  empty StemSet, which is the same answer an unknown job id gets. A caller that
	 *  wants its result collects it when state() reports Completed, which is when
	 *  every consumer here does.
	 */
	StemSet result(int jobId) const;

	QString error(int jobId) const;

	// Number of jobs currently in Running or CancelRequested state. The manager
	// guarantees this never exceeds 1 (single worker thread).
	int runningJobCount() const;

	/*! The bounds on the finished results the manager keeps for result(): at most
	 *  MaxRetainedResults of them, holding at most DefaultResultRetentionBytes
	 *  between them. The NEWEST result is always kept (a caller is about to
	 *  collect it); older ones are kept, newest first, while both bounds hold and
	 *  give their buffers back when they no longer do.
	 *
	 *  One job's result is four interleaved stereo float buffers, so a three-minute
	 *  clip at 44.1 kHz is about 254 MB: with no bound a long-lived manager grew by
	 *  that much for every split, for ever, even after the caller had collected the
	 *  result. The byte ceiling is what bounds that case (two long clips' results,
	 *  the newest one included); the count ceiling is what stops a run of small
	 *  results from lingering, and 16 of them leaves every consumer here - the GUI's
	 *  one job at a time, and a `stem.*` transcript that starts a handful of jobs
	 *  before it materialises the first - far inside it. A job itself is never
	 *  dropped: state(), progress(), error() and quality() keep answering for it, so
	 *  a collected id does not turn into "no such job".
	 */
	static constexpr int MaxRetainedResults = 16;
	static constexpr qint64 DefaultResultRetentionBytes = 512LL * 1024 * 1024;

signals:
	void jobStarted(int jobId);
	void jobProgress(int jobId, float fraction);
	void jobFinished(int jobId, double elapsedSeconds);
	void jobCancelled(int jobId);
	void jobFailed(int jobId, const QString& error);

private:
	//! Everything the worker touches: jobs, queue, backend, provisioner and the
	//! quit flag. The worker holds it by shared_ptr, so it outlives this object.
	struct SharedState;
	static void workerLoop(const std::shared_ptr<SharedState>& state);
	//! 0.5.0 theme 24: the job signals reported to the task area (TaskCenter.h).
	void reportToTaskArea();
	static void runJob(const std::shared_ptr<SharedState>& state, const std::shared_ptr<Job>& job);
	//! Commit a backend Success result, or Cancelled when a cancel arrived during its conversion.
	static void commitSuccessfulResult(const std::shared_ptr<SharedState>& state,
		const std::shared_ptr<Job>& job, const StemSet& stems);
	//! The provisioner step of runJob: false when it ended the job (the
	//! terminal state and its signal are already published).
	static bool provisionModel(const std::shared_ptr<SharedState>& state, const std::shared_ptr<Job>& job);
	//! Everything a job needs before separating: its mix, then its model. False when it ended the job.
	static bool prepareJob(const std::shared_ptr<SharedState>& state, const std::shared_ptr<Job>& job);
	//! The loader step of runJob (submitFrom): false when it ended the job.
	static bool loadMix(const std::shared_ptr<SharedState>& state, const std::shared_ptr<Job>& job);
	//! Ends @a job as failed with @a error, on the worker.
	static void failJob(const std::shared_ptr<SharedState>& state, const std::shared_ptr<Job>& job, const QString& error);
	int enqueue(std::shared_ptr<Job> job);
	//! The worker's signals: queued to this manager, dropped once it is destroyed.
	static void emitJobStarted(const std::shared_ptr<SharedState>& state, int jobId);
	static void emitJobProgress(const std::shared_ptr<SharedState>& state, int jobId, float fraction);
	static void emitJobFinished(const std::shared_ptr<SharedState>& state, int jobId, double elapsedSeconds);
	static void emitJobCancelled(const std::shared_ptr<SharedState>& state, int jobId);
	static void emitJobFailed(const std::shared_ptr<SharedState>& state, int jobId, const QString& error);
	std::shared_ptr<Job> findJob(int jobId) const;
	TaskToken taskTokenFor(int jobId) const;

	std::shared_ptr<SharedState> m_state;
};

} // namespace lmms

#endif // LMMS_STEM_JOB_MANAGER_H
