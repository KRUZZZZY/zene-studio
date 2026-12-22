/*
 * StemSplitController.cpp - GUI glue for the "Split to stems" action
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

#include "StemSplitController.h"

#include <QActionGroup>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QProgressDialog>
#include <QCoreApplication>
#include <QFile>
#include <QMetaObject>
#include <QTemporaryFile>
#include <QThreadPool>
#include <QTimer>

#include "ControlRegistry.h"
#include "ControlStemSupport.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "Song.h"
#include "Track.h"

#include "StemSeparation/StemTypes.h"

namespace lmms::gui
{

namespace
{
//! The poll interval of the progress dialog. The job runs on the surface's own
//! worker; this reads its atomics, so it is cheap and answers in milliseconds.
constexpr int PollIntervalMs = 150;

//! Where pollJob reads a job's status from. Empty means stem.job_status through
//! the registry; the pipeline test replaces it with a scripted reader.
StemSplitController::StatusReader s_statusReader;
//! Runs on the worker before an in-memory clip's WAV is written; a test holds the write there.
std::function<void()> s_preparationHook;
} // namespace

StemSplitController::StemSplitController(QWidget* parent) :
	QObject(parent),
	m_parent(parent),
	m_lastQuality(QString::fromLatin1(stemQualityName(DefaultStemQuality)))
{
}




StemSplitController::~StemSplitController()
{
	// The one progress dialog is parented to a window, not to this
	// controller, so destroying the controller would leave it visible
	// with nothing to update or close it - and its job running. Tear
	// both down here, as every other exit path does through closeDialog().
	if (m_jobId >= 0)
	{
		// The same invoke the dialog's canceled lambda makes (:441).
		// The registry may be gone at app shutdown; the result is
		// ignored either way, exactly as there.
		if (auto* registry = ControlRegistry::instance())
		{
			registry->invoke(QStringLiteral("stem.job_cancel"),
				QJsonObject{{QStringLiteral("job_id"), m_jobId}});
		}
	}
	if (m_preparation)
	{
		// Its worker, or its report, removes the file; the task row must
		// not stay running - finish it as cancelPreparation() does.
		m_preparation->cancel.store(true);
		TaskCenter::instance().finish(m_preparation->token, TaskState::Cancelled);
		m_preparation.reset();
	}
	TaskCenter::instance().forget(this);
	if (m_dialog != nullptr)
	{
		// Both canceled lambdas capture this; disconnect so deleting the
		// dialog cannot run one against the dying controller. Synchronous
		// delete: a deferred one (deleteLater) would keep the window
		// visible past this destructor.
		disconnect(m_dialog, &QProgressDialog::canceled, this, nullptr);
		m_dialog->close();
		delete m_dialog;
		m_dialog = nullptr;
	}
	releaseTemp();
	if (s_instance == this) { s_instance = nullptr; }
}




//! Process-wide singleton; cleared by the destructor so instance() can
//! never hand back a pointer to a destroyed controller.
StemSplitController* StemSplitController::s_instance = nullptr;

StemSplitController* StemSplitController::instance()
{
	if (s_instance == nullptr)
	{
		QWidget* parent = nullptr;
		if (auto* app = GuiApplication::instance())
		{
			parent = app->mainWindow();
		}
		s_instance = new StemSplitController(parent);
	}
	return s_instance;
}




void StemSplitController::addSplitToStemsMenu(QMenu* menu, SampleClip* clip)
{
	if (menu == nullptr || clip == nullptr) { return; }
	QMenu* sub = menu->addMenu(tr("Split to stems"));
	// One item per quality stem.job_start accepts (Q050-062.1), in its order.
	// The item hands the NAME to the registered command, which validates it -
	// the menu has no quality logic of its own beyond the label.
	const std::pair<StemQuality, QString> items[] = {
		{StemQuality::Fast, tr("Fast (25% overlap)")},
		{StemQuality::Standard, tr("Standard (50% overlap)")},
		{StemQuality::High, tr("High quality (75% overlap, about 2x the time)")}};
	const QString last = instance()->lastQuality();
	auto* group = new QActionGroup(sub);
	QPointer<SampleClip> target(clip);
	for (const auto& [quality, text] : items)
	{
		const QString name = QString::fromLatin1(stemQualityName(quality));
		QAction* action = sub->addAction(text);
		action->setCheckable(true);
		action->setChecked(name == last);
		action->setData(name);
		group->addAction(action);
		QObject::connect(action, &QAction::triggered, sub, [target, name] {
			if (!target.isNull()) { instance()->splitClipToStems(target.data(), name); }
		});
	}
}




QString StemSplitController::qualityText(const QJsonObject& job)
{
	QString name = job.value(QStringLiteral("inference_quality")).toString();
	if (name.isEmpty()) { name = job.value(QStringLiteral("quality")).toString(); }
	StemQuality quality = DefaultStemQuality;
	if (!control::stemQualityFromName(name, &quality)) { return QString(); }
	return tr("%1 quality, %2% overlap")
		.arg(name)
		.arg(qRound(stemOverlapFraction(quality) * 100.0));
}




QString StemSplitController::progressLabel(const QJsonObject& job) const
{
	const QString quality = qualityText(job);
	if (job.value(QStringLiteral("fetching_model")).toBool(false))
	{
		return quality.isEmpty()
			? tr("Downloading the stem model, then separating (offline job)...")
			: tr("Downloading the stem model, then separating at %1 (offline job)...").arg(quality);
	}
	return quality.isEmpty()
		? tr("Separating stems (offline job)...")
		: tr("Separating stems at %1 (offline job)...").arg(quality);
}




QString StemSplitController::availabilityError()
{
	const ControlResult result = ControlRegistry::instance()->invoke(QStringLiteral("stem.get_state"));
	if (!result.ok) { return result.errorMessage; }
	if (result.result.value(QStringLiteral("available")).toBool()) { return QString(); }
	return result.result.value(QStringLiteral("error")).toString();
}




bool StemSplitController::ensureBackendReady(bool* fetching)
{
	*fetching = false;
	const ControlResult state = ControlRegistry::instance()->invoke(QStringLiteral("stem.get_state"));
	if (state.ok && state.result.value(QStringLiteral("available")).toBool()) { return true; }

	// Owner decision 14: an absent model that the job can fetch itself is not a
	// refusal - but a 166 MB download is the user's decision, not a side effect
	// of a click, so ask once.
	const bool fetchable = state.ok && state.result.value(QStringLiteral("fetch_on_first_use")).toBool();
	if (fetchable)
	{
		const ControlResult model = ControlRegistry::instance()->invoke(QStringLiteral("stem.model_get_state"));
		const QJsonObject spec = model.result.value(QStringLiteral("spec")).toObject();
		const QString name = spec.value(QStringLiteral("name")).toString(QStringLiteral("the stem model"));
		const qint64 sizeBytes = static_cast<qint64>(spec.value(QStringLiteral("size_bytes")).toDouble());
		const QString license = spec.value(QStringLiteral("license")).toString();
		const QString card = spec.value(QStringLiteral("model_card_url")).toString();
		const QString dir = model.result.value(QStringLiteral("dir")).toString();
		const auto answer = QMessageBox::question(m_parent, tr("Split to stems"),
			tr("Stem separation needs the %1 model (%2 MB, %3 licence), which is not on this "
				"computer yet.\n\nDownload it now from %4? It is verified by SHA-256 before use "
				"and kept in %5.")
				.arg(name).arg(sizeBytes / 1000000).arg(license, card, dir));
		*fetching = answer == QMessageBox::Yes;
		return *fetching;
	}

	QMessageBox::warning(m_parent, tr("Split to stems"),
		tr("Stem separation is not ready.\n\n%1")
			.arg(state.ok ? state.result.value(QStringLiteral("error")).toString()
				: state.errorMessage));
	return false;
}




void StemSplitController::splitClipToStems(SampleClip* clip, const QString& quality)
{
	if (clip == nullptr)
	{
		return;
	}
	if (m_jobId >= 0 || m_preparation)
	{
		QMessageBox::information(m_parent, tr("Split to stems"),
			tr("A stem separation job is already running."));
		return;
	}
	ClipSnapshot snapshot;
	if (!captureClipSnapshot(clip, &snapshot))
	{
		return;
	}

	bool fetching = false;
	if (!ensureBackendReady(&fetching)) { return; }
	if (!targetStillAvailable(snapshot))
	{
		return;
	}
	QString source;
	QString error;
	if (!resolveSourceFile(snapshot, &source, &error))
	{
		QMessageBox::warning(m_parent, tr("Split to stems"), error);
		return;
	}
	if (source.isEmpty())
	{
		beginPreparation(snapshot, quality);
		return;
	}
	startJob(snapshot, source, quality);
}




bool StemSplitController::captureClipSnapshot(SampleClip* clip, ClipSnapshot* snapshot) const
{
	Song* song = Engine::getSong();
	Track* track = clip->getTrack();
	if (song == nullptr || track == nullptr || song->findTrackById(track->id()) != track)
	{
		return false;
	}
	snapshot->song = song;
	snapshot->trackId = track->id();
	snapshot->position = clip->startPosition();
	snapshot->name = clip->name();
	snapshot->source = clip->sample().buffer();
	return true;
}




bool StemSplitController::targetStillAvailable(const ClipSnapshot& snapshot) const
{
	return !snapshot.song.isNull() && snapshot.song.data() == Engine::getSong()
		&& snapshot.song->findTrackById(snapshot.trackId) != nullptr;
}




bool StemSplitController::resolveSourceFile(const ClipSnapshot& snapshot, QString* path, QString* error)
{
	const auto buffer = snapshot.source;
	if (!buffer || buffer->empty())
	{
		*error = tr("This clip has no audio.");
		return false;
	}
	// The split must separate the audio the clip holds now. The buffer's audioFile() is only where it was
	// loaded from: the file may since have been replaced or the buffer edited, so its path is never handed to
	// the job. An empty path sends every clip, file-backed or in-memory, to beginPreparation(), which writes
	// the captured buffer on a pool worker.
	path->clear();
	return true;
}




/*! Q050-010: an in-memory clip's WAV is written on a pool worker, so a long clip cannot hold the window before its job
 *  exists; the job then travels through the same registered stem.job_start. The writing is listed in the task area
 *  (stem_prepare) and in the split's progress dialog, and either Cancel stops it and removes the file. */
void StemSplitController::beginPreparation(const ClipSnapshot& snapshot, const QString& quality)
{
	QTemporaryFile temp(QDir(QDir::tempPath()).filePath(QStringLiteral("zene-stem-XXXXXX.wav")));
	temp.setAutoRemove(false);
	if (!temp.open())
	{
		QMessageBox::warning(m_parent, tr("Split to stems"), tr("Could not create a temporary file for this clip."));
		return;
	}
	auto preparation = std::make_shared<Preparation>();
	preparation->path = temp.fileName();
	preparation->quality = quality;
	preparation->snapshot = snapshot;
	temp.close();
	m_preparation = preparation;

	preparation->token = TaskCenter::instance().begin(this, ++m_preparationLocal, {QStringLiteral("stem_prepare"),
		tr("Prepare %1 for stems").arg(snapshot.name), [this, preparation] { cancelPreparation(preparation); }, {}, false});
	showProgress(tr("Preparing the clip's audio..."), 0);
	connect(m_dialog, &QProgressDialog::canceled, this, [this, preparation] { cancelPreparation(preparation); });

	// The worker holds the buffer by shared_ptr and the path by value; only its report touches this object.
	QThreadPool::globalInstance()->start([controller = QPointer<StemSplitController>(this), preparation, hook = s_preparationHook] {
		if (hook) { hook(); }
		QString error;
		const SampleBuffer& buffer = *preparation->snapshot.source;
		const bool ok = !preparation->cancel.load()
			&& control::stemWriteWavFile(preparation->path, buffer, buffer.sampleRate(), &error);
		if (preparation->cancel.load()) { QFile::remove(preparation->path); }
		QMetaObject::invokeMethod(QCoreApplication::instance(), [controller, preparation, ok, error] {
			if (controller == nullptr) { QFile::remove(preparation->path); return; }  // nobody left to use it
			controller->preparationEnded(preparation, ok, error);
		}, Qt::QueuedConnection);
	});
}




void StemSplitController::cancelPreparation(const std::shared_ptr<Preparation>& preparation)
{
	if (m_preparation != preparation) { return; }
	preparation->cancel.store(true);
	m_preparation.reset();
	TaskCenter::instance().finish(preparation->token, TaskState::Cancelled);
	closeDialog();
}




void StemSplitController::preparationEnded(const std::shared_ptr<Preparation>& preparation, bool ok, const QString& error)
{
	if (m_preparation != preparation)  // cancelled: whatever the worker wrote goes
	{
		QFile::remove(preparation->path);
		return;
	}
	m_preparation.reset();
	if (!ok || !targetStillAvailable(preparation->snapshot))
	{
		closeDialog();
		QFile::remove(preparation->path);
		TaskCenter::instance().finish(preparation->token, ok ? TaskState::Cancelled : TaskState::Failed, error);
		if (!ok) { QMessageBox::warning(m_parent, tr("Split to stems"), error); }
		return;
	}
	TaskCenter::instance().finish(preparation->token, TaskState::Done);
	m_tempPath = preparation->path;
	startJob(preparation->snapshot, m_tempPath, preparation->quality);
}




void StemSplitController::setPreparationHookForTest(std::function<void()> hook)
{
	s_preparationHook = std::move(hook);
}




//! The one progress dialog of a split: its preparation, then its job, so the window does not flash between them.
void StemSplitController::showProgress(const QString& label, int maximum)
{
	if (m_dialog == nullptr)
	{
		m_dialog = new QProgressDialog(label, tr("Cancel"), 0, maximum, m_parent);
		m_dialog->setWindowTitle(tr("Split to stems"));
		m_dialog->setWindowModality(Qt::WindowModal);
		m_dialog->setMinimumDuration(0);
		m_dialog->setAutoClose(false);
		m_dialog->setAutoReset(false);
	}
	disconnect(m_dialog, &QProgressDialog::canceled, this, nullptr);
	m_dialog->setLabelText(label);
	m_dialog->setRange(0, maximum);
	m_dialog->show();
}




bool StemSplitController::startJob(const ClipSnapshot& snapshot, const QString& source, const QString& quality)
{
	QJsonObject args{{QStringLiteral("source"), source}};
	if (!quality.isEmpty()) { args.insert(QStringLiteral("quality"), quality); }
	const ControlResult started = ControlRegistry::instance()->invoke(QStringLiteral("stem.job_start"), args);
	if (!started.ok)
	{
		closeDialog();
		releaseTemp();
		QMessageBox::warning(m_parent, tr("Split to stems"),
			tr("Stem separation could not start:\n\n%1").arg(started.errorMessage));
		return false;
	}

	m_jobId = started.result.value(QStringLiteral("job_id")).toInt();
	// The setting the command says it took, not the one asked for.
	const QString effective = started.result.value(QStringLiteral("quality")).toString();
	if (!effective.isEmpty()) { m_lastQuality = effective; }
	m_song = snapshot.song;
	m_trackId = snapshot.trackId;
	m_clipPosition = snapshot.position;
	m_clipName = snapshot.name;

	showProgress(progressLabel(started.result), 100);
	connect(m_dialog, &QProgressDialog::canceled, this, [this] {
		if (m_jobId >= 0)
		{
			ControlRegistry::instance()->invoke(QStringLiteral("stem.job_cancel"),
				QJsonObject{{QStringLiteral("job_id"), m_jobId}});
		}
	});
	m_dialog->show();

	m_poll = new QTimer(this);
	m_poll->setInterval(PollIntervalMs);
	connect(m_poll, &QTimer::timeout, this, &StemSplitController::pollJob);
	m_poll->start();
	return true;
}




void StemSplitController::setStatusReaderForTest(StatusReader reader)
{
	s_statusReader = reader;
}




void StemSplitController::pollJob()
{
	if (m_jobId < 0)
	{
		stopPolling();
		return;
	}
	const ControlResult status = s_statusReader
		? s_statusReader(m_jobId)
		: ControlRegistry::instance()->invoke(
			QStringLiteral("stem.job_status"), QJsonObject{{QStringLiteral("job_id"), m_jobId}});
	if (!status.ok)
	{
		failJob(status.errorMessage);
		return;
	}
	const QJsonArray jobs = status.result.value(QStringLiteral("jobs")).toArray();
	if (jobs.isEmpty())
	{
		failJob(tr("The separation job disappeared."));
		return;
	}
	const QJsonObject job = jobs.first().toObject();
	if (m_dialog != nullptr)
	{
		m_dialog->setValue(qRound(job.value(QStringLiteral("progress")).toDouble(0.0) * 100.0));
		m_dialog->setLabelText(progressLabel(job));
	}
	const QString state = job.value(QStringLiteral("state")).toString();
	if (state == QLatin1String("completed")) { completeJob(job); }
	else if (state == QLatin1String("failed")) { failJob(job.value(QStringLiteral("error")).toString()); }
	else if (state == QLatin1String("cancelled")) { closeDialog(); resetJob(); }
}




void StemSplitController::completeJob(const QJsonObject& job)
{
	stopPolling();
	closeDialog();
	Song* song = m_song.data();
	if (song == nullptr || song != Engine::getSong() || song->findTrackById(m_trackId) == nullptr)
	{
		// The source track is gone while the job ran: drop the result, like the
		// old direct path did, rather than materialise tracks for a deleted clip.
		resetJob();
		return;
	}
	QJsonObject args;
	args.insert(QStringLiteral("job_id"), m_jobId);
	args.insert(QStringLiteral("position"), static_cast<double>(m_clipPosition.getTicks()));
	if (!m_clipName.isEmpty()) { args.insert(QStringLiteral("name"), m_clipName); }
	const ControlResult created = ControlRegistry::instance()->invoke(
		QStringLiteral("stem.tracks_create"), args);
	if (!created.ok)
	{
		QMessageBox::warning(m_parent, tr("Split to stems"),
			tr("Could not create stem tracks: %1").arg(created.errorMessage));
	}
	else
	{
		// Q050-062.2: name the setting the worker actually ran, and say where the
		// source is - stem.tracks_create adds tracks and never edits the clip.
		const QString quality = qualityText(job);
		QString text = quality.isEmpty()
			? tr("Created %1 stem tracks in %2 s.")
			: tr("Created %1 stem tracks at %3 in %2 s.");
		text = text.arg(created.result.value(QStringLiteral("track_count")).toInt())
			.arg(job.value(QStringLiteral("since_submit_seconds")).toDouble(0.0), 0, 'f', 1);
		if (!quality.isEmpty()) { text = text.arg(quality); }
		text += QLatin1Char('\n') + (m_clipName.isEmpty()
			? tr("The original clip is unchanged on its track.")
			: tr("The original clip \"%1\" is unchanged on its track.").arg(m_clipName));
		QMessageBox::information(m_parent, tr("Split to stems"), text);
	}
	resetJob();
}




void StemSplitController::failJob(const QString& error)
{
	stopPolling();
	closeDialog();
	QMessageBox::warning(m_parent, tr("Split to stems"),
		tr("Stem separation failed:\n\n%1").arg(error));
	resetJob();
}




void StemSplitController::stopPolling()
{
	if (m_poll != nullptr)
	{
		m_poll->stop();
		m_poll->deleteLater();
		m_poll = nullptr;
	}
}




void StemSplitController::closeDialog()
{
	if (m_dialog != nullptr)
	{
		m_dialog->close();
		m_dialog->deleteLater();
		m_dialog = nullptr;
	}
}




void StemSplitController::clearTarget()
{
	m_song.clear();
	m_trackId = -1;
	m_clipPosition = TimePos(0);
	m_clipName.clear();
}




void StemSplitController::resetJob()
{
	m_jobId = -1;
	clearTarget();
	releaseTemp();
}




void StemSplitController::releaseTemp()
{
	if (!m_tempPath.isEmpty())
	{
		QFile::remove(m_tempPath);
		m_tempPath.clear();
	}
}

} // namespace lmms::gui
