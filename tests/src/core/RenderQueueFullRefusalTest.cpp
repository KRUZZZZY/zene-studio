/*
 * RenderQueueFullRefusalTest.cpp - a bounce refused by a full queue discards its prepared render
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation, either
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

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QTemporaryDir>

#include <memory>

#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "RenderQueue.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The staged file sits beside the destination, outside the scratch dir (BounceInPlace::prepareRenderTracks).
bool writeStagedBounceFile(const QString& path)
{
	QFile staged(path);
	const bool opened = staged.open(QIODevice::WriteOnly);
	const bool written = opened && staged.write("partial-render") == 14;
	return written && staged.flush();
}

//! A bounce job whose prepared render owns a real scratch dir and names the staged file.
RenderJob refusedBounceJob(const QString& stagedPath)
{
	RenderJob job;
	job.kind = RenderJob::Kind::Bounce;
	job.bounce.scratch = std::make_shared<QTemporaryDir>();
	job.bounce.stagedPath = stagedPath;
	return job;
}

bool clearFullQueue(RenderQueue& queue)
{
	const bool cancelled = run(QStringLiteral("render.queue_cancel"), {{QStringLiteral("all"), true}}).ok;
	return cancelled && queue.clearFinished() == RenderQueue::MaxJobs && queue.jobs().empty();
}

} // namespace

class RenderQueueFullRefusalTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_dir;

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

	void init()
	{
		run(QStringLiteral("render.queue_cancel"), {{QStringLiteral("all"), true}});
		run(QStringLiteral("render.queue_clear"));
		Engine::getSong()->clearProject();
	}

	//! new-p21-56: RenderQueue::add takes the job by value, so on a full-queue refusal the caller's
	//! post-move discard (queueBounceImpl) saw only a moved-from shell and the staged file orphaned.
	//! add() must discard the prepared render itself, before returning -1, while it still owns it.
	void fullQueueAddDiscardsStagedBounceFile()
	{
		RenderQueue& queue = RenderQueue::instance();
		QVERIFY(queue.jobs().empty());
		const quint64 refusalsBefore = queue.capacityRefusals();
		const int undoDepthBefore = Engine::projectJournal()->undoDepth();
		for (int i = 0; i < RenderQueue::MaxJobs; ++i) { QVERIFY(queue.add(RenderJob{}) > 0); }
		const QString stagedPath = QDir(m_dir.path()).filePath(QStringLiteral("refused-bounce.wav.part.test"));
		QVERIFY(writeStagedBounceFile(stagedPath));
		QVERIFY(QFileInfo::exists(stagedPath));
		RenderJob job = refusedBounceJob(stagedPath);
		QVERIFY(job.bounce.scratch->isValid());
		const QString scratchPath = job.bounce.scratch->path();
		QCOMPARE(queue.add(job), -1);
		QCOMPARE(queue.capacityRefusals(), refusalsBefore + 1);
		QCOMPARE(Engine::projectJournal()->undoDepth(), undoDepthBefore);
		QVERIFY2(!QFileInfo::exists(stagedPath), "add() must discard the refused bounce's staged file");
		QVERIFY2(!QFileInfo::exists(scratchPath), "add() must discard the refused bounce's scratch dir");
		QVERIFY(clearFullQueue(queue));
	}
};

int main(int argc, char** argv)
{
	QCoreApplication app(argc, argv);
	QTEST_SET_MAIN_SOURCE_PATH
	RenderQueueFullRefusalTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "RenderQueueFullRefusalTest.moc"
