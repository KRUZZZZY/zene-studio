/*
 * ControlStemModel.cpp - the model-store half of the stem.* surface.
 *
 * Split out of ControlStemSupport.cpp because the file-length ratchet reads a
 * file as a unit: what lives here is the model store's own policy exposed to a
 * client - where the model file is, whether it is present, what the store WOULD
 * download (and whether that spec is pinned enough to be worth attempting), and
 * the one download entry point, which refuses an unpinned spec rather than
 * guessing a URL. A download that has to transfer runs on a worker and reports
 * through the task area (cluster new-p11-65); one that needs no transfer answers
 * on the calling thread.
 *
 * The store's own rules are not repeated here: include/StemSeparation/
 * StemModelStore.h holds them ("Models are NEVER bundled with LMMS: they are
 * optional downloads, HTTPS-only, with a pinned SHA-256 checksum"), and this
 * file only reports them and drives them. doc/STEM-SPLIT.md, "Model handling",
 * is the engine-side document.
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

#include <algorithm>
#include <atomic>
#include <memory>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QString>
#include <QThreadPool>

#include "StemSeparation/StemModelStore.h"
#include "TaskCenter.h"

namespace lmms
{
namespace control
{

QJsonObject stemModelState(bool withHash)
{
	const StemModelSpec spec = StemModelStore::defaultModelSpec();
	const QString path = StemModelStore::defaultModelPath();
	const QFileInfo info(path);

	QJsonObject specJson;
	specJson.insert(QStringLiteral("name"), spec.name);
	specJson.insert(QStringLiteral("url"), spec.url);
	specJson.insert(QStringLiteral("sha256"), spec.sha256);
	specJson.insert(QStringLiteral("size_bytes"), static_cast<double>(spec.sizeBytes));
	specJson.insert(QStringLiteral("license"), spec.license);
	specJson.insert(QStringLiteral("license_url"), spec.licenseUrl);
	specJson.insert(QStringLiteral("model_card_url"), spec.modelCardUrl);
	const bool pinned = !spec.sha256.trimmed().isEmpty() && spec.sizeBytes > 0
		&& StemModelStore::isDownloadUrlAllowed(spec.url);
	specJson.insert(QStringLiteral("pinned"), pinned);

	QJsonObject out;
	out.insert(QStringLiteral("dir"), StemModelStore::defaultModelDir());
	out.insert(QStringLiteral("path"), path);
	out.insert(QStringLiteral("present"), StemModelStore::isModelPresent(path));
	out.insert(QStringLiteral("bytes"), static_cast<double>(info.size()));
	out.insert(QStringLiteral("spec"), specJson);
	// The policy, in the store's own terms: an unpinned spec is never fetched,
	// and this is what makes the "never bundled, always verified" rule
	// enforceable rather than aspirational. Offline mode refuses every fetch.
	const bool offline = StemModelStore::isOffline();
	out.insert(QStringLiteral("download_allowed"), pinned && !offline);
	out.insert(QStringLiteral("download_reason"), !pinned
		? QStringLiteral("the default spec is not pinned: take the URL and the SHA-256 from the "
			"model card (%1) and pass them to stem.model_download, or place the file at 'path' "
			"by hand").arg(spec.modelCardUrl)
		: offline
		? QStringLiteral("offline mode (LMMS_STEM_OFFLINE is set): nothing is fetched; place the "
			"file from the model card (%1) at 'path' by hand").arg(spec.modelCardUrl)
		: QStringLiteral("the spec is pinned (HTTPS URL, SHA-256 and size present); a stem job "
			"fetches it on first use, from the model card's repository (%1)").arg(spec.modelCardUrl));
	QJsonObject env;
	env.insert(QStringLiteral("LMMS_STEM_MODEL"), qEnvironmentVariable("LMMS_STEM_MODEL"));
	env.insert(QStringLiteral("LMMS_STEM_MODEL_DIR"), qEnvironmentVariable("LMMS_STEM_MODEL_DIR"));
	out.insert(QStringLiteral("env"), env);

	if (withHash)
	{
		QString error;
		const QString hash = StemModelStore::sha256OfFile(path, &error);
		out.insert(QStringLiteral("sha256"), hash);
		out.insert(QStringLiteral("hash_error"), hash.isEmpty() ? error : QString());
		// null when there is nothing to compare against - never a bare "true"
		// that a caller could read as "this file is the model".
		out.insert(QStringLiteral("matches_spec"), pinned
			? QJsonValue(hash.compare(spec.sha256.trimmed(), Qt::CaseInsensitive) == 0)
			: QJsonValue(QJsonValue::Null));
	}
	return out;
}

namespace
{

QString modelFilePath(const StemModelSpec& spec, const QString& directory)
{
	return QDir(directory).filePath(spec.name + QStringLiteral(".onnx"));
}

//! One background transfer. The worker and the main thread share it through a shared_ptr; the atomics are the only
//! state either side writes after start().
struct DownloadJob
{
	StemModelSpec spec;
	QString dir;
	TaskToken token;
	std::atomic<bool> cancel{false};
	std::atomic<double> progress{-1.0};
};

int g_downloadOwner = 0;                 //!< its address owns every model-download task in TaskCenter
std::atomic<int> g_nextDownloadLocal{0}; //!< the TaskCenter local id of the next transfer
//! Every transfer not known to have ended; touched on the main thread only, expired entries pruned on start.
std::vector<std::weak_ptr<DownloadJob>> g_liveDownloads;

void stopAllDownloads()
{
	for (const std::weak_ptr<DownloadJob>& weak : g_liveDownloads)
	{
		if (const std::shared_ptr<DownloadJob> job = weak.lock()) { job->cancel.store(true); }
	}
}

//! The transfers' pool. Never destroyed, like the peak-job pool: joining a worker during static destruction is not
//! safe. On quit every live transfer is told to stop and the pool is drained, so no worker outlives the event loop.
QThreadPool& downloadPool()
{
	static QThreadPool* pool = [] {
		auto* created = new QThreadPool();
		created->setMaxThreadCount(2);
		if (QCoreApplication* app = QCoreApplication::instance())
		{
			QObject::connect(app, &QCoreApplication::aboutToQuit, app, [created] {
				stopAllDownloads();
				created->waitForDone();
			});
		}
		return created;
	}();
	return *pool;
}

void finishDownload(const std::shared_ptr<DownloadJob>& job, bool ok, const QString& error)
{
	TaskCenter& center = TaskCenter::instance();
	if (ok) { center.finish(job->token, TaskState::Done); }
	else if (job->cancel.load()) { center.finish(job->token, TaskState::Cancelled); }
	else { center.finish(job->token, TaskState::Failed, error); }
}

void runDownload(const std::shared_ptr<DownloadJob>& job)
{
	if (job->cancel.load())
	{
		TaskCenter::instance().finish(job->token, TaskState::Cancelled);
		return;
	}
	TaskCenter::instance().progress(job->token, 0.0);
	const auto report = [job](qint64 received, qint64 total) {
		const qint64 whole = total > 0 ? total : job->spec.sizeBytes;
		if (whole > 0) { job->progress.store(std::min(1.0, static_cast<double>(received) / static_cast<double>(whole))); }
	};
	QString error;
	const bool ok = StemModelStore::download(job->spec, job->dir, report, &error, &job->cancel);
	finishDownload(job, ok, error);
}

//! Registers the transfer with the task area and queues it; returns the TaskCenter id, the number app.tasks shows.
int beginDownloadTask(const std::shared_ptr<DownloadJob>& job)
{
	const int local = ++g_nextDownloadLocal;
	job->token = TaskCenter::instance().begin(&g_downloadOwner, local, {QStringLiteral("model_download"),
		QObject::tr("Download %1").arg(job->spec.name),
		[job] { job->cancel.store(true); },
		[job] { return job->progress.load(); }, true});
	return TaskCenter::instance().idOf(&g_downloadOwner, local);
}

QJsonObject startBackgroundDownload(const StemModelSpec& spec, const QString& directory)
{
	auto job = std::make_shared<DownloadJob>();
	job->spec = spec;
	job->dir = directory;
	const int id = beginDownloadTask(job);
	std::erase_if(g_liveDownloads, [](const std::weak_ptr<DownloadJob>& weak) { return weak.expired(); });
	g_liveDownloads.push_back(job);
	QThreadPool& pool = downloadPool();
	pool.start([job] { runDownload(job); });

	// The transfer has not happened: nothing here says it did ("fetched" and "bytes" arrive with the file).
	QJsonObject out;
	out.insert(QStringLiteral("name"), spec.name);
	out.insert(QStringLiteral("path"), modelFilePath(spec, directory));
	out.insert(QStringLiteral("sha256"), spec.sha256);
	out.insert(QStringLiteral("verified"), false);
	out.insert(QStringLiteral("model_card_url"), spec.modelCardUrl);
	out.insert(QStringLiteral("task"), QStringLiteral("model-download-%1").arg(id));
	out.insert(QStringLiteral("task_id"), id);
	return out;
}

//! The spec a call names: the store's own pinned spec when no url/sha256/size_bytes is given (owner decision 14),
//! otherwise the caller's, which must then be pinned in full - a url is never paired with the default's hash.
StemModelSpec downloadSpecFor(const QString& url, const QString& sha256, qint64 sizeBytes, const QString& name)
{
	StemModelSpec spec = StemModelStore::defaultModelSpec();
	const bool defaultSpec = sha256.isEmpty() && sizeBytes <= 0 && url.isEmpty();
	if (!defaultSpec)
	{
		spec.url = url;
		spec.sha256 = sha256;
		spec.sizeBytes = sizeBytes;
	}
	if (!name.isEmpty()) { spec.name = name; }
	return spec;
}

//! Why a default-spec call may not be renamed, or empty when it may. A name override on the
//! pinned default spec installs the model as <dest>/<name>.onnx while stem jobs resolve it by
//! the default spec's own name (StemModelStore::defaultModelSpec()/defaultModelPath()), so a
//! successful call would leave the engine unable to find the file it just fetched.
QString downloadRenameRefusal(const QString& url, const QString& sha256, qint64 sizeBytes, const QString& name)
{
	const bool defaultSpec = sha256.isEmpty() && sizeBytes <= 0 && url.isEmpty();
	if (!defaultSpec || name.isEmpty()) { return QString(); }
	const QString defaultName = StemModelStore::defaultModelSpec().name;
	if (name == defaultName) { return QString(); }
	return QStringLiteral("refusing to download the default model as '%1': 'name' overrides the "
		"default model's name ('%2'), and a stem job resolves the default model by that name - "
		"pass 'url', 'sha256' and 'size_bytes' to fetch a caller spec under a different name, or "
		"omit 'name' to fetch the default model")
		.arg(name, defaultName);
}

//! Why @a spec may not be fetched, or empty when it may; both refusals are synchronous and need no network.
QString downloadRefusal(const StemModelSpec& spec)
{
	if (!StemModelStore::isDownloadUrlAllowed(spec.url))
	{
		return QStringLiteral("refusing '%1': the model store downloads over HTTPS only, from a "
			"URL with a host (http://, file:// and relative paths are rejected)")
			.arg(spec.url);
	}
	if (spec.sha256.trimmed().isEmpty() || spec.sizeBytes <= 0)
	{
		return QStringLiteral("refusing '%1': a download must be pinned with both 'sha256' and "
			"'size_bytes' - the store verifies the file before it is moved into place")
			.arg(spec.name);
	}
	return QString();
}

//! The transfer-free path, on the calling thread: a file already in place (verified, nothing fetched) or the
//! store's own offline refusal.
bool downloadNow(const StemModelSpec& spec, const QString& directory, bool alreadyInPlace, QJsonObject* result, QString* error)
{
	QString storeError;
	if (!StemModelStore::download(spec, directory, StemModelStore::DownloadProgressFn(), &storeError))
	{
		*error = storeError;
		return false;
	}
	const QString path = modelFilePath(spec, directory);
	QJsonObject out;
	out.insert(QStringLiteral("name"), spec.name);
	out.insert(QStringLiteral("path"), path);
	out.insert(QStringLiteral("bytes"), static_cast<double>(QFileInfo(path).size()));
	out.insert(QStringLiteral("sha256"), spec.sha256);
	out.insert(QStringLiteral("verified"), true);
	// false: the file was already in place and verified, so nothing was transferred.
	out.insert(QStringLiteral("fetched"), !alreadyInPlace);
	out.insert(QStringLiteral("model_card_url"), spec.modelCardUrl);
	*result = out;
	return true;
}

} // namespace

bool stemModelDownload(const QString& url,
	const QString& sha256,
	qint64 sizeBytes,
	const QString& name,
	const QString& destDir,
	QJsonObject* result,
	QString* error)
{
	const QString renameRefusal = downloadRenameRefusal(url, sha256, sizeBytes, name);
	if (!renameRefusal.isEmpty())
	{
		*error = renameRefusal;
		return false;
	}
	const StemModelSpec spec = downloadSpecFor(url, sha256, sizeBytes, name);
	const QString refusal = downloadRefusal(spec);
	if (!refusal.isEmpty())
	{
		*error = refusal;
		return false;
	}

	const QString directory = destDir.isEmpty() ? StemModelStore::defaultModelDir() : destDir;
	const bool alreadyInPlace = StemModelStore::verify(modelFilePath(spec, directory), spec.sha256, spec.sizeBytes);
	// No transfer can happen when the verified file is there or the store is offline (it refuses at once),
	// so those answer synchronously, exactly as they always did. Anything else transfers on a worker.
	if (alreadyInPlace || StemModelStore::isOffline())
	{
		return downloadNow(spec, directory, alreadyInPlace, result, error);
	}
	*result = startBackgroundDownload(spec, directory);
	return true;
}

} // namespace control
} // namespace lmms
