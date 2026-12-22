/*
 * StemModelDownloadTaskTest.cpp - stem.model_download runs its transfer as a background task (cluster new-p11-65)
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

#include <QtTest>

#include <memory>
#include <vector>

#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QProcess>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslError>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "Engine.h"
#include "StemSeparation/StemModelStore.h"
#include "TaskCenter.h"

using namespace lmms;

namespace
{

// SHA-256 of the ASCII string "abc" (FIPS 180-2 test vector).
constexpr const char* Sha256OfAbc = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

enum class Mode
{
	ServeAbc,  //!< the pinned bytes
	ServeAbd,  //!< three bytes that are not the pinned ones
	Hold       //!< read the request, then send nothing until the connection is closed
};

/*! A local HTTPS server whose answer is selectable per test.
 *
 *  Determinism trick: the test sets commandAnswered to false before it invokes stem.model_download and to true
 *  right after invoke() returns. This handler runs on the main thread, so with a transfer on a worker it can only
 *  run once the command has answered. A handler that finds commandAnswered still false is therefore running INSIDE
 *  the command - the transfer is synchronous on the control thread, which is the bug. It then answers at once
 *  with the full "abc" response whatever the mode, so the unfixed build fails fast on the assertions instead of
 *  hanging in a held connection. */
class HttpsFixture : public QTcpServer
{
public:
	HttpsFixture(const QByteArray& certPem, const QByteArray& keyPem) : m_certPem(certPem), m_keyPem(keyPem) {}

	void setMode(Mode mode) { m_mode = mode; }
	void setCommandAnswered(bool answered) { m_commandAnswered = answered; }
	int requests() const { return m_requests; }

	//! Closes every connection the server holds and stops listening.
	void shutDown()
	{
		close();
		for (QSslSocket* socket : std::as_const(m_held)) { socket->abort(); }
		m_held.clear();
	}

protected:
	void incomingConnection(qintptr handle) override
	{
		auto* socket = new QSslSocket(this);
		socket->setSocketDescriptor(handle);
		socket->setLocalCertificate(QSslCertificate(m_certPem));
		socket->setPrivateKey(QSslKey(m_keyPem, QSsl::Rsa));
		addPendingConnection(socket);
		connect(socket, QOverload<const QList<QSslError>&>::of(&QSslSocket::sslErrors), socket,
			[socket](const QList<QSslError>&) { socket->ignoreSslErrors(); });
		connect(socket, &QSslSocket::readyRead, this, [this, socket] { onRequest(socket); });
		connect(socket, &QObject::destroyed, this, [this, socket] { m_held.removeAll(socket); });
		socket->startServerEncryption();
	}

private:
	void onRequest(QSslSocket* socket)
	{
		socket->readAll();
		++m_requests;
		const bool insideCommand = !m_commandAnswered;
		if (m_mode == Mode::Hold && !insideCommand)
		{
			m_held.append(socket);
			return;
		}
		respond(socket, m_mode == Mode::ServeAbd && !insideCommand ? QByteArrayLiteral("abd") : QByteArrayLiteral("abc"));
	}

	static void respond(QSslSocket* socket, const QByteArray& body)
	{
		QByteArray response = QByteArrayLiteral("HTTP/1.1 200 OK\r\nContent-Length: ")
			+ QByteArray::number(body.size()) + QByteArrayLiteral("\r\nConnection: close\r\n\r\n");
		socket->write(response + body);
		socket->flush();
		socket->disconnectFromHost();
	}

	QByteArray m_certPem;
	QByteArray m_keyPem;
	Mode m_mode = Mode::ServeAbc;
	bool m_commandAnswered = true;
	int m_requests = 0;
	QList<QSslSocket*> m_held;
};

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The app.tasks row called @a id; empty when it is not listed.
QJsonObject row(const QString& id)
{
	for (const QJsonValue& value : run(QStringLiteral("app.tasks")).result.value(QStringLiteral("tasks")).toArray())
	{
		if (value.toObject().value(QStringLiteral("id")).toString() == id) { return value.toObject(); }
	}
	return {};
}

QString stateOf(const QString& id)
{
	return row(id).value(QStringLiteral("state")).toString();
}

bool anyModelDownloadRow()
{
	for (const QJsonValue& value : run(QStringLiteral("app.tasks")).result.value(QStringLiteral("tasks")).toArray())
	{
		if (value.toObject().value(QStringLiteral("kind")).toString() == QLatin1String("model_download")) { return true; }
	}
	return false;
}

bool noDownloadTaskActive()
{
	for (const TaskInfo& info : TaskCenter::instance().tasks())
	{
		if (info.kind == QLatin1String("model_download") && info.active()) { return false; }
	}
	return true;
}

void cancelActiveDownloads()
{
	for (const TaskInfo& info : TaskCenter::instance().tasks())
	{
		if (info.kind == QLatin1String("model_download") && info.active()) { TaskCenter::instance().cancel(info.id); }
	}
}

QByteArray readAll(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeAll(const QString& path, const QByteArray& contents)
{
	QFile file(path);
	return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

} // namespace

class StemModelDownloadTaskTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_certDir;
	QByteArray m_certPem;
	QByteArray m_keyPem;
	QSslConfiguration m_previousSsl;
	QNetworkProxy m_previousProxy;
	QByteArray m_previousOffline;
	bool m_hadOffline = false;
	std::unique_ptr<HttpsFixture> m_server;
	std::unique_ptr<QTemporaryDir> m_dest;
	QString m_name;

	bool makeCertificate()
	{
		QProcess proc;
		proc.start(QStringLiteral("openssl"), {QStringLiteral("req"), QStringLiteral("-x509"), QStringLiteral("-newkey"),
			QStringLiteral("rsa:2048"), QStringLiteral("-keyout"), m_certDir.filePath(QStringLiteral("key.pem")),
			QStringLiteral("-out"), m_certDir.filePath(QStringLiteral("cert.pem")), QStringLiteral("-days"),
			QStringLiteral("1"), QStringLiteral("-nodes"), QStringLiteral("-subj"), QStringLiteral("/CN=127.0.0.1")});
		if (!proc.waitForFinished(20000) || proc.exitCode() != 0) { return false; }
		m_certPem = readAll(m_certDir.filePath(QStringLiteral("cert.pem")));
		m_keyPem = readAll(m_certDir.filePath(QStringLiteral("key.pem")));
		return !m_certPem.isEmpty() && !m_keyPem.isEmpty();
	}

	QString modelPath() const { return QDir(m_dest->path()).filePath(m_name + QStringLiteral(".onnx")); }

	QStringList partials() const
	{
		return QDir(m_dest->path()).entryList({m_name + QStringLiteral(".onnx.part*")}, QDir::Files);
	}

	QJsonObject args() const
	{
		return {{QStringLiteral("url"), QStringLiteral("https://127.0.0.1:%1/%2.onnx").arg(m_server->serverPort()).arg(m_name)},
			{QStringLiteral("sha256"), QString::fromLatin1(Sha256OfAbc)}, {QStringLiteral("size_bytes"), 3},
			{QStringLiteral("name"), m_name}, {QStringLiteral("dest_dir"), m_dest->path()}};
	}

	//! Invokes stem.model_download with the server told whether the command has answered yet.
	ControlResult download()
	{
		m_server->setCommandAnswered(false);
		const ControlResult result = run(QStringLiteral("stem.model_download"), args());
		m_server->setCommandAnswered(true);
		return result;
	}

	//! The "task" id of a performing call's reply; empty (with a failure recorded) when there is none.
	QString taskOf(const ControlResult& reply)
	{
		if (!reply.ok) { QTest::qFail(qPrintable(reply.errorMessage), __FILE__, __LINE__); return {}; }
		const QString task = reply.result.value(QStringLiteral("task")).toString();
		if (!task.startsWith(QLatin1String("model-download-")))
		{
			QTest::qFail("the reply carries no 'task' (model-download-<id>): the transfer ran inside the command", __FILE__, __LINE__);
			return {};
		}
		return task;
	}

	void verifyNoModelAndNoPartials()
	{
		QVERIFY2(!QFileInfo::exists(modelPath()), "a final model file exists");
		QVERIFY2(partials().isEmpty(), qPrintable(QStringLiteral("partial files remain: ") + partials().join(QLatin1Char(','))));
	}

	void verifyActiveListedRow(const QString& task)
	{
		const QJsonObject listed = row(task);
		QCOMPARE(listed.value(QStringLiteral("kind")).toString(), QStringLiteral("model_download"));
		const QString state = listed.value(QStringLiteral("state")).toString();
		QVERIFY2(state == QLatin1String("queued") || state == QLatin1String("running"), qPrintable(state));
	}

private slots:
	void initTestCase()
	{
		QVERIFY(m_certDir.isValid());
		QVERIFY2(makeCertificate(), "openssl could not make the test certificate");
		m_hadOffline = qEnvironmentVariableIsSet("LMMS_STEM_OFFLINE");
		m_previousOffline = qgetenv("LMMS_STEM_OFFLINE");
		qunsetenv("LMMS_STEM_OFFLINE");
		m_previousSsl = QSslConfiguration::defaultConfiguration();
		QSslConfiguration verifyNone = m_previousSsl;
		verifyNone.setPeerVerifyMode(QSslSocket::VerifyNone);
		QSslConfiguration::setDefaultConfiguration(verifyNone);
		m_previousProxy = QNetworkProxy::applicationProxy();
		QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
		QNetworkProxy::setApplicationProxy(m_previousProxy);
		QSslConfiguration::setDefaultConfiguration(m_previousSsl);
		if (m_hadOffline) { qputenv("LMMS_STEM_OFFLINE", m_previousOffline); }
	}

	void init()
	{
		TaskCenter::instance().clearFinished();
		m_name = QStringLiteral("t-") + QString::fromLatin1(QTest::currentTestFunction()).toLower();
		m_dest = std::make_unique<QTemporaryDir>();
		QVERIFY(m_dest->isValid());
		m_server = std::make_unique<HttpsFixture>(m_certPem, m_keyPem);
		QVERIFY(m_server->listen(QHostAddress::LocalHost));
	}

	void cleanup()
	{
		// A failed assertion leaves a transfer running: stop it and let its worker finish before the files go.
		m_server->setCommandAnswered(true);
		cancelActiveDownloads();
		m_server->shutDown();
		QTRY_VERIFY_WITH_TIMEOUT(noDownloadTaskActive(), 30000);
		m_server.reset();
		m_dest.reset();
		qunsetenv("LMMS_STEM_OFFLINE");
	}

	void aPerformingDownloadAnswersAtOnceWithATask()
	{
		const ControlResult reply = download();
		const QString task = taskOf(reply);
		QVERIFY(!task.isEmpty());
		verifyActiveListedRow(task);
		QVERIFY2(run(QStringLiteral("control.ping")).ok, "control.ping did not answer while the transfer ran");
		QVERIFY2(!QFileInfo::exists(modelPath()), "the model file exists before the transfer could have run");

		QTRY_COMPARE_WITH_TIMEOUT(stateOf(task), QStringLiteral("done"), 30000);
		QVERIFY(StemModelStore::verify(modelPath(), QString::fromLatin1(Sha256OfAbc), 3));
		QVERIFY2(partials().isEmpty(), qPrintable(partials().join(QLatin1Char(','))));
	}

	void aFailedTransferEndsTheTaskFailedAndLeavesNoFile()
	{
		m_server->setMode(Mode::ServeAbd);
		const QString task = taskOf(download());
		QVERIFY(!task.isEmpty());

		QTRY_COMPARE_WITH_TIMEOUT(stateOf(task), QStringLiteral("failed"), 30000);
		QVERIFY2(!row(task).value(QStringLiteral("status")).toString().isEmpty(), "a failed task carries no reason");
		verifyNoModelAndNoPartials();
	}

	void cancellingThroughAppTasksStopsTheTransfer()
	{
		m_server->setMode(Mode::Hold);
		const QString task = taskOf(download());
		QVERIFY(!task.isEmpty());

		const ControlResult cancelled = run(QStringLiteral("app.task_cancel"), {{QStringLiteral("id"), task}});
		QVERIFY2(cancelled.ok, qPrintable(cancelled.errorMessage));
		QTRY_COMPARE_WITH_TIMEOUT(stateOf(task), QStringLiteral("cancelled"), 30000);
		verifyNoModelAndNoPartials();
	}

	void aFileAlreadyInPlaceStillAnswersSynchronously()
	{
		QVERIFY(writeAll(modelPath(), QByteArrayLiteral("abc")));
		const ControlResult reply = download();
		QVERIFY2(reply.ok, qPrintable(reply.errorMessage));
		QCOMPARE(reply.result.value(QStringLiteral("fetched")).toBool(true), false);
		QCOMPARE(reply.result.value(QStringLiteral("verified")).toBool(false), true);
		QVERIFY2(!reply.result.contains(QStringLiteral("task")), "a file already in place needs no task");
		QCOMPARE(m_server->requests(), 0);
	}

	void anOfflineCallIsStillRefusedSynchronously()
	{
		qputenv("LMMS_STEM_OFFLINE", "1");
		const ControlResult reply = download();
		QVERIFY2(!reply.ok, "an offline call must be refused");
		QVERIFY2(reply.errorMessage.contains(QStringLiteral("offline"), Qt::CaseInsensitive), qPrintable(reply.errorMessage));
		QVERIFY2(!anyModelDownloadRow(), "a refused offline call created a task row");
	}

	//! cluster new-p12-64: a call supplying only a different `name` must not report
	//! success. Without a caller url/sha256/size_bytes the pinned default spec is
	//! fetched, but a renamed spec installs as <dest_dir>/<name>.onnx while stem jobs
	//! resolve the default spec's own name (StemModelStore::defaultModelPath), so the
	//! downloaded file would never be used. The override is refused instead.
	void aDefaultSpecWithOnlyARenameIsRefused()
	{
		qunsetenv("LMMS_STEM_OFFLINE");
		const QJsonObject args{{QStringLiteral("name"), QStringLiteral("renamed-model")},
			{QStringLiteral("dest_dir"), m_dest->path()}};
		const ControlResult reply = run(QStringLiteral("stem.model_download"), args);
		QVERIFY2(!reply.ok, "renaming the default model reported success");
		QVERIFY2(reply.errorMessage.contains(QStringLiteral("name")), qPrintable(reply.errorMessage));
		QVERIFY2(!reply.result.contains(QStringLiteral("task")), "a refused rename started a transfer");
		const QString installed = QDir(m_dest->path()).filePath(QStringLiteral("renamed-model.onnx"));
		QVERIFY2(!QFileInfo::exists(installed), "a renamed default model was installed where no stem job looks");
	}

	//! Restating the default model's own name is not a rename: the call keeps the
	//! default spec and reaches the ordinary policy path (here: the offline refusal),
	//! rather than being refused for the name.
	void aDefaultSpecRestatingItsNameIsNotRefusedForTheName()
	{
		qputenv("LMMS_STEM_OFFLINE", "1");
		const QJsonObject args{{QStringLiteral("name"), StemModelStore::defaultModelSpec().name},
			{QStringLiteral("dest_dir"), m_dest->path()}};
		const ControlResult reply = run(QStringLiteral("stem.model_download"), args);
		QVERIFY2(!reply.ok, "an offline call must be refused");
		QVERIFY2(reply.errorMessage.contains(QStringLiteral("offline"), Qt::CaseInsensitive), qPrintable(reply.errorMessage));
		QVERIFY2(!reply.errorMessage.contains(QStringLiteral("'name'")), qPrintable(reply.errorMessage));
	}
};

QTEST_GUILESS_MAIN(StemModelDownloadTaskTest)
#include "StemModelDownloadTaskTest.moc"
