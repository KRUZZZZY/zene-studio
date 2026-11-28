/*
 * ControlRenderJob.cpp - a CLI render child watched from the event loop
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

#include "ControlRenderJob.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryFile>
#include <QTimer>

#include "ControlRenderStaging.h"
#include "TaskCenter.h"

namespace lmms::control
{

namespace
{

//! How much of a failed render child's own output a refusal may quote.
constexpr qint64 RenderDiagnosticBytes = 512;
//! How long the child may take to start, as before.
constexpr int RenderStartMs = 30000;
//! How long a quitting instance waits for the child it just killed to be reaped.
constexpr int QuitReapMs = 5000;

/*! One render child, from start to its one result.
 *
 *  Lives on the control surface's thread. It owns itself through `m_self` from start() until it has
 *  produced its result, so neither a caller that dropped the Deferred nor a connection that went away
 *  can destroy a QProcess that is still running: the child is always reaped and its staged file
 *  always published or removed.
 */
class CliRenderJob : public QObject
{
public:
	CliRenderJob(const CliRenderRequest& request, std::function<ControlResult(const CliRenderOutcome&)> result) :
		m_request(request),
		m_result(std::move(result)),
		m_errorLog(QDir::tempPath() + QStringLiteral("/zene-render-XXXXXX.log"))
	{
	}

	void start(const std::shared_ptr<CliRenderJob>& self)
	{
		m_self = self;
		// The child's stderr is kept, to be read back only if the render fails: it is where the CLI
		// renderer says WHY, and an exit code alone leaves the caller with nothing to act on. Its
		// stdout stays discarded - the CLI reports progress there, which is not a refusal.
		m_errorLog.setAutoRemove(true);
		if (!m_errorLog.open()) { m_errorLog.setAutoRemove(false); }
		m_renderer.setStandardOutputFile(QProcess::nullDevice());
		if (m_errorLog.isOpen())
		{
			m_errorLog.flush();
			m_renderer.setStandardErrorFile(m_errorLog.fileName());
		}
		else
		{
			m_renderer.setStandardErrorFile(QProcess::nullDevice());
		}
		const std::weak_ptr<CliRenderJob> weak = self;
		m_task = TaskCenter::instance().begin(this, 0, {QStringLiteral("render"), m_request.title,
			[weak] { if (const auto job = weak.lock()) { job->cancel(); } }, {}, false});
		// An instance that quits mid-render takes its child with it: nobody is left to publish the
		// file, and an orphan would go on rendering into a staged path nothing will ever read.
		connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [this] {
			if (m_done) { return; }
			m_quitting = true;
			m_renderer.kill();
			m_renderer.waitForFinished(QuitReapMs);
			deliver(false);
		});
		m_renderer.start(QCoreApplication::applicationFilePath(), m_request.arguments);
	}

	//! The wait every in-process caller takes: exactly what runCliRender did.
	ControlResult waitBlocking()
	{
		const bool finished = m_renderer.waitForStarted(RenderStartMs) && m_renderer.waitForFinished(renderTimeoutMs());
		return complete(finished);
	}

	//! The wait the control server takes: the child's own signals, and the same bound as a timer.
	void whenDone(Deferred::Finish finish)
	{
		m_finish = std::move(finish);
		connect(&m_renderer, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
			[this](int, QProcess::ExitStatus) { deliver(true); });
		connect(&m_renderer, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
			if (error == QProcess::FailedToStart) { deliver(false); }
		});
		QTimer::singleShot(renderTimeoutMs(), this, [this] { deliver(false); });
		// The child was started before anyone listened: one that is already gone raised its signal to nobody.
		if (m_renderer.state() == QProcess::NotRunning) { QTimer::singleShot(0, this, [this] { deliver(m_renderer.error() != QProcess::FailedToStart); }); }
	}

private:
	void cancel()
	{
		if (m_done) { return; }
		m_cancelled = true;
		m_renderer.kill();
	}

	void deliver(bool finished)
	{
		if (m_done) { return; }
		const ControlResult result = complete(finished);
		const Deferred::Finish finish = std::move(m_finish);
		m_finish = nullptr;
		if (finish) { finish(result); }
	}

	ControlResult complete(bool finished)
	{
		m_done = true;
		CliRenderOutcome outcome;
		outcome.finished = finished;
		outcome.diagnostics = finished ? renderLastWords(m_errorLog.fileName()) : QString();
		// The child names the file it was given; the caller can only act on the path it asked for.
		outcome.diagnostics.replace(m_request.staged, m_request.out);
		outcome.finished = finishCliRender(m_renderer, finished, m_request.staged, m_request.target, m_request.out,
			&outcome.exitCode, &outcome.diagnostics);
		if (m_cancelled) { outcome.diagnostics = QStringLiteral("the render was cancelled from the task list"); }
		if (m_quitting) { outcome.diagnostics = QStringLiteral("the instance quit before the render finished"); }
		const bool ok = outcome.finished && outcome.exitCode == 0;
		TaskCenter::instance().finish(m_task, m_cancelled ? TaskState::Cancelled : ok ? TaskState::Done : TaskState::Failed,
			ok ? QString() : outcome.diagnostics);
		const ControlResult result = m_result(outcome);
		// Released last, and from the event loop: the caller may be a slot of m_renderer.
		QTimer::singleShot(0, QCoreApplication::instance(), [self = std::move(m_self)] {});
		return result;
	}

	CliRenderRequest m_request;
	std::function<ControlResult(const CliRenderOutcome&)> m_result;
	QTemporaryFile m_errorLog;
	QProcess m_renderer;
	TaskToken m_task;
	Deferred::Finish m_finish;
	std::shared_ptr<CliRenderJob> m_self;
	bool m_done = false;
	bool m_cancelled = false;
	bool m_quitting = false;
};

} // namespace

std::shared_ptr<Deferred> startCliRender(const CliRenderRequest& request,
	std::function<ControlResult(const CliRenderOutcome&)> result)
{
	const auto job = std::make_shared<CliRenderJob>(request, std::move(result));
	job->start(job);
	auto deferred = std::make_shared<Deferred>();
	deferred->wait = [job] { return job->waitBlocking(); };
	deferred->whenDone = [job](Deferred::Finish finish) { job->whenDone(std::move(finish)); };
	return deferred;
}

/*! The child's own closing words, for a refusal to quote.
 *
 *  The whole tail while it fits RenderDiagnosticBytes characters, because the cause and the advice are
 *  separate lines - the CLI renderer writes "Could not open file <path> for writing." and THEN tells
 *  you to check write permission - and quoting only the last of them drops the one that names the
 *  path. A child that said more than that gets its last line alone.
 *
 *  Read from the tail of a FILE rather than a pipe: a pipe QProcess does not drain while nobody reads
 *  it can fill and block the child, and a failed render is exactly when the child has the most to say.
 */
QString renderLastWords(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return QString(); }
	const qint64 size = file.size();
	if (size <= 0) { return QString(); }
	if (!file.seek(qMax<qint64>(0, size - RenderDiagnosticBytes))) { return QString(); }
	QString text = QString::fromUtf8(file.readAll()).trimmed();
	text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
	if (text.size() <= RenderDiagnosticBytes) { return text; }
	const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
	return lines.isEmpty() ? QString() : lines.last().trimmed();
}

} // namespace lmms::control
