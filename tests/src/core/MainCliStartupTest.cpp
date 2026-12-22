/*
 * MainCliStartupTest.cpp - startup CLI failures and session-marker cleanup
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
 */

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QLocalServer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QUuid>

#include <cstdlib>

namespace
{

struct CliRun
{
	QProcess::ExitStatus status = QProcess::CrashExit;
	int exitCode = -1;
	QByteArray standardOutput;
	QByteArray standardError;
};

QString zeneBinary()
{
#ifdef ZENE_APP_BINARY
	return QStringLiteral(ZENE_APP_BINARY);
#else
	QString path = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(
		QStringLiteral("../zene"));
#ifdef Q_OS_WIN
	path += QStringLiteral(".exe");
#endif
	return path;
#endif
}

QProcessEnvironment cliEnvironment(const QString& home)
{
	QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
	environment.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
	environment.insert(QStringLiteral("HOME"), home);
	environment.insert(QStringLiteral("XDG_CONFIG_HOME"), QDir(home).filePath(QStringLiteral("config")));
	environment.insert(QStringLiteral("XDG_DATA_HOME"), QDir(home).filePath(QStringLiteral("data")));
	environment.remove(QStringLiteral("QT_SCALE_FACTOR"));
	return environment;
}

CliRun runCli(const QString& home, const QStringList& arguments, bool forceConsoleMessages = false)
{
	QProcessEnvironment environment = cliEnvironment(home);
	// Qt writes qCritical()/qWarning() lines only when it believes stderr is a
	// console, and under ctest stderr is a pipe or a file. The CLI's refusals go
	// through usageError() -> qCritical(), so without this switch the test could
	// not read the sentence it is checking.
	if (forceConsoleMessages)
	{
		environment.insert(QStringLiteral("QT_ASSUME_STDERR_HAS_CONSOLE"), QStringLiteral("1"));
	}
	else
	{
		environment.remove(QStringLiteral("QT_ASSUME_STDERR_HAS_CONSOLE"));
	}
	QProcess process;
	process.setProcessEnvironment(environment);
	process.start(zeneBinary(), arguments);
	if (!process.waitForStarted(30000))
	{
		CliRun failed;
		failed.standardError = process.errorString().toUtf8();
		return failed;
	}
	if (!process.waitForFinished(120000))
	{
		process.kill();
		process.waitForFinished();
	}
	return {process.exitStatus(), process.exitCode(), process.readAllStandardOutput(),
		process.readAllStandardError()};
}

bool writeFile(const QString& path, const QByteArray& contents)
{
	QFile file(path);
	return file.open(QIODevice::WriteOnly | QIODevice::Truncate)
		&& file.write(contents) == contents.size();
}

bool copyFile(const QString& from, const QString& to)
{
	QFile source(from);
	if (!source.open(QIODevice::ReadOnly))
	{
		return false;
	}
	return writeFile(to, source.readAll());
}

QString projectFixturePath()
{
#ifdef ZENE_SOURCE_DIR
	return QDir(QStringLiteral(ZENE_SOURCE_DIR)).filePath(QStringLiteral("tests/emptyproject.mmp"));
#else
	return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../../tests/emptyproject.mmp"));
#endif
}

QStringList entriesIn(const QString& directory)
{
	QStringList entries = QDir(directory).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
	entries.sort();
	return entries;
}

QString configForWorkingDirectory(const QString& root)
{
	const QString workingDirectory = QDir(root).filePath(QStringLiteral("working"));
	QDir().mkpath(workingDirectory);
	const QString path = QDir(root).filePath(QStringLiteral("alternate.xml"));
	return writeFile(path, QStringLiteral("<lmms><paths workingdir=\"%1/\"/></lmms>")
		.arg(workingDirectory.toHtmlEscaped()).toUtf8()) ? path : QString();
}

} // namespace

class MainCliStartupTest : public QObject
{
	Q_OBJECT

private slots:
	void dumpRejectsMissingAndInvalidInputs()
	{
		QTemporaryDir home;
		QVERIFY(home.isValid());
		const CliRun missing = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("dump"),
			QDir(home.path()).filePath(QStringLiteral("missing.mmpz"))});
		QCOMPARE(missing.status, QProcess::NormalExit);
		QCOMPARE(missing.exitCode, EXIT_FAILURE);
		QVERIFY(missing.standardError.contains("dump:"));

		const QString invalidPath = QDir(home.path()).filePath(QStringLiteral("invalid.mmpz"));
		QVERIFY(writeFile(invalidPath, QByteArrayLiteral("not compressed")));
		const CliRun invalid = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("dump"), invalidPath});
		QCOMPARE(invalid.status, QProcess::NormalExit);
		QCOMPARE(invalid.exitCode, EXIT_FAILURE);
		QVERIFY(invalid.standardError.contains("not a compressed project document"));
	}

	void compressRejectsMissingInputAndRoundTripsValidBytes()
	{
		QTemporaryDir home;
		QVERIFY(home.isValid());
		const CliRun missing = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("compress"),
			QDir(home.path()).filePath(QStringLiteral("missing.mmp"))});
		QCOMPARE(missing.status, QProcess::NormalExit);
		QCOMPARE(missing.exitCode, EXIT_FAILURE);
		QVERIFY(missing.standardError.contains("compress:"));

		const QByteArray source = QByteArrayLiteral("<multimedia-project version=\"1.0\"/>\n");
		const QString sourcePath = QDir(home.path()).filePath(QStringLiteral("valid.mmp"));
		QVERIFY(writeFile(sourcePath, source));
		const CliRun compressed = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("compress"), sourcePath});
		QCOMPARE(compressed.status, QProcess::NormalExit);
		QCOMPARE(compressed.exitCode, EXIT_SUCCESS);
		QVERIFY(!compressed.standardOutput.isEmpty());
		const QString compressedPath = QDir(home.path()).filePath(QStringLiteral("valid.mmpz"));
		QVERIFY(writeFile(compressedPath, compressed.standardOutput));
		const CliRun dumped = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("dump"), compressedPath});
		QCOMPARE(dumped.status, QProcess::NormalExit);
		QCOMPARE(dumped.exitCode, EXIT_SUCCESS);
		// A v1 round trip is the identity (src/core/main.cpp:149-157): the dump of
		// a compressed document is the bytes --compress was handed, nothing added.
		QCOMPARE(dumped.standardOutput, source);
	}

	// `--dump` is a byte transport: its stdout is the document, so a v1 round trip
	// (compress then dump) has to return exactly the bytes it was given. The dump
	// path printed the document with printf("%s\n"), which appended a byte of its
	// own - visible only on a source that does not already end in '\n', which is
	// why the round-trip case above (its source ends in '\n') never showed it.
	void dumpReturnsADocumentWithoutATrailingNewlineByteForByte()
	{
		QTemporaryDir home;
		QVERIFY(home.isValid());
		const QByteArray source = QByteArrayLiteral("<multimedia-project version=\"1.0\"/>");
		QVERIFY(!source.endsWith('\n'));
		const QString sourcePath = QDir(home.path()).filePath(QStringLiteral("no-final-newline.mmp"));
		QVERIFY(writeFile(sourcePath, source));
		const CliRun compressed = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("compress"), sourcePath});
		QCOMPARE(compressed.status, QProcess::NormalExit);
		QCOMPARE(compressed.exitCode, EXIT_SUCCESS);
		QVERIFY(!compressed.standardOutput.isEmpty());
		const QString compressedPath = QDir(home.path()).filePath(QStringLiteral("no-final-newline.mmpz"));
		QVERIFY(writeFile(compressedPath, compressed.standardOutput));
		const CliRun dumped = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("dump"), compressedPath});
		QCOMPARE(dumped.status, QProcess::NormalExit);
		QCOMPARE(dumped.exitCode, EXIT_SUCCESS);
		QCOMPARE(dumped.standardOutput.size(), source.size());
		QCOMPARE(dumped.standardOutput, source);
	}

	void dumpPreservesNonUtf8DocumentBytes()
	{
		QTemporaryDir home;
		QVERIFY(home.isValid());
		const QByteArray source = QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><project name=\"caf\xe9\"/>");
		// The fixture has to BE non-UTF-8, or this case would pass while the dump
		// path still converted the bytes: 0xE9 alone is not a valid UTF-8
		// sequence, so a QString round trip replaces it with EF BF BD.
		QVERIFY(source.contains('\xE9'));
		QVERIFY(QString::fromUtf8(source).toUtf8() != source);
		const QString input = QDir(home.path()).filePath(QStringLiteral("latin1.mmp"));
		QVERIFY(writeFile(input, source));
		const CliRun compressed = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("compress"), input});
		QCOMPARE(compressed.status, QProcess::NormalExit);
		QCOMPARE(compressed.exitCode, EXIT_SUCCESS);
		QVERIFY(!compressed.standardOutput.isEmpty());
		const QString frame = QDir(home.path()).filePath(QStringLiteral("latin1.mmpz"));
		QVERIFY(writeFile(frame, compressed.standardOutput));
		const CliRun dumped = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("dump"), frame});
		QCOMPARE(dumped.status, QProcess::NormalExit);
		QCOMPARE(dumped.exitCode, EXIT_SUCCESS);
		QCOMPARE(dumped.standardOutput, source);
	}

	//! cluster new-p12-123. `--compress` framed a zero-byte input into the
	//! four-byte qCompress() header and returned success, which is a stream its
	//! own sibling `--dump` refuses: an empty document is not a document, and the
	//! reader cannot tell one from a payload qUncompress() failed to decode. The
	//! writer refuses it instead, and the reader's refusal is pinned unchanged.
	void compressRejectsEmptyInputTheDumpVerbWouldRefuse()
	{
		QTemporaryDir home;
		QVERIFY(home.isValid());
		const QString emptyPath = QDir(home.path()).filePath(QStringLiteral("empty.mmp"));
		QVERIFY(writeFile(emptyPath, QByteArray()));
		const CliRun compressed = runCli(home.path(), {QStringLiteral("--allowroot"),
			QStringLiteral("compress"), emptyPath});
		QCOMPARE(compressed.status, QProcess::NormalExit);
		QCOMPARE(compressed.exitCode, EXIT_FAILURE);
		QVERIFY2(compressed.standardError.contains("compress:"), compressed.standardError.constData());
		QVERIFY2(compressed.standardError.contains("empty.mmp"), compressed.standardError.constData());
		QVERIFY2(compressed.standardOutput.isEmpty(),
			"a refused compress still framed the empty input on stdout");

		// The frame such a run wrote - qCompress() of zero bytes, the four-byte
		// length header alone - is still refused by dump, exactly as before.
		const QString framePath = QDir(home.path()).filePath(QStringLiteral("empty.mmpz"));
		QVERIFY(writeFile(framePath, QByteArray(4, '\0')));
		const CliRun dumped = runCli(home.path(), {QStringLiteral("--allowroot"),
			QStringLiteral("dump"), framePath});
		QCOMPARE(dumped.status, QProcess::NormalExit);
		QCOMPARE(dumped.exitCode, EXIT_FAILURE);
		QVERIFY(dumped.standardError.contains("not a compressed project document"));
		QVERIFY(dumped.standardOutput.isEmpty());
	}

	void failedControlSocketStartupClearsBothSessionMarkers()
	{
		QTemporaryDir home;
		QVERIFY(home.isValid());
		const QString config = configForWorkingDirectory(home.path());
		QVERIFY(!config.isEmpty());
		const QString workingDirectory = QDir(home.path()).filePath(QStringLiteral("working"));
		const QString socketName = QStringLiteral("zene-qwen-5110-")
			+ QUuid::createUuid().toString(QUuid::WithoutBraces);
		QLocalServer occupyingServer;
		QVERIFY2(occupyingServer.listen(socketName), qPrintable(occupyingServer.errorString()));

		const CliRun failed = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("--config"), config,
			QStringLiteral("--run-script"), QStringLiteral("never-run.lua"), QStringLiteral("--control-socket"), socketName});
		QCOMPARE(failed.status, QProcess::NormalExit);
		QCOMPARE(failed.exitCode, EXIT_FAILURE);
		QVERIFY(failed.standardError.contains("control socket:"));
		QVERIFY2(!QFile::exists(QDir(workingDirectory).filePath(QStringLiteral("zene-session-open.marker"))),
			"a failed socket listen left the crash session marker armed");
		QVERIFY2(!QFile::exists(QDir(workingDirectory).filePath(QStringLiteral("zene-safe-start.marker"))),
			"a failed socket listen left the safe-start marker armed");
	}

	void missingStemOutputIsRejectedBeforeSessionStartup()
	{
		QTemporaryDir home;
		QVERIFY(home.isValid());
		const QString config = configForWorkingDirectory(home.path());
		QVERIFY(!config.isEmpty());
		const QString workingDirectory = QDir(home.path()).filePath(QStringLiteral("working"));
#ifdef ZENE_SOURCE_DIR
		const QString project = QDir(QStringLiteral(ZENE_SOURCE_DIR)).filePath(QStringLiteral("tests/emptyproject.mmp"));
#else
		const QString project = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../../tests/emptyproject.mmp"));
#endif

		const CliRun missingOutput = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("--config"), config,
			QStringLiteral("exportstems"), project});
		QVERIFY2(!missingOutput.standardOutput.contains("Loading project..."),
			"the missing-output refusal ran after project loading");
		QCOMPARE(missingOutput.status, QProcess::NormalExit);
		QCOMPARE(missingOutput.exitCode, EXIT_FAILURE);
		QVERIFY(!QFile::exists(QDir(workingDirectory).filePath(QStringLiteral("zene-session-open.marker"))));
		QVERIFY(!QFile::exists(QDir(workingDirectory).filePath(QStringLiteral("zene-safe-start.marker"))));
	}

	void uncreatableStemOutputIsRejectedBeforeSessionStartup()
	{
		QTemporaryDir home;
		QVERIFY(home.isValid());
		const QString config = configForWorkingDirectory(home.path());
		QVERIFY(!config.isEmpty());
		const QString workingDirectory = QDir(home.path()).filePath(QStringLiteral("working"));
#ifdef ZENE_SOURCE_DIR
		const QString project = QDir(QStringLiteral(ZENE_SOURCE_DIR)).filePath(QStringLiteral("tests/emptyproject.mmp"));
#else
		const QString project = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../../tests/emptyproject.mmp"));
#endif
		QTemporaryDir failedOutput;
		QVERIFY(failedOutput.isValid());
		const QString outputFile = QDir(failedOutput.path()).filePath(QStringLiteral("is-a-file"));
		QVERIFY(writeFile(outputFile, QByteArrayLiteral("occupied")));
		const CliRun mkdirFailure = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("--config"), config,
			QStringLiteral("exportstems"), project, QStringLiteral("-o"), outputFile});
		QVERIFY2(!mkdirFailure.standardOutput.contains("Loading project..."),
			"the output-directory refusal ran after project loading");
		QCOMPARE(mkdirFailure.status, QProcess::NormalExit);
		QCOMPARE(mkdirFailure.exitCode, EXIT_FAILURE);
		QVERIFY(!QFile::exists(QDir(workingDirectory).filePath(QStringLiteral("zene-session-open.marker"))));
		QVERIFY(!QFile::exists(QDir(workingDirectory).filePath(QStringLiteral("zene-safe-start.marker"))));
	}

	//! `rendertracks` writes one file per track INTO a directory, so the project
	//! path is not a destination. Without -o the render used the project's own
	//! file as that directory, failed on "<project>.mmp/<n>_<track>.wav" and died
	//! on the write error (exit 139 here) instead of refusing the command. The
	//! refusal belongs where "master" and "exportstems" already make theirs:
	//! before a project is loaded and before any session marker is armed.
	//!
	//! What is asserted is the process: a refusal is visible here as a clean
	//! EXIT_FAILURE with no project loaded and nothing written - before the fix
	//! the same command CRASHED instead. The sentence is checked twice: once with
	//! QT_ASSUME_STDERR_HAS_CONSOLE (stderr is a console) and once on the plain
	//! run whose stderr is redirected, which is the invocation a script sees and
	//! the one that was silent while the refusal went through Qt logging.
	void missingTrackOutputIsRejectedBeforeSessionStartup()
	{
		QTemporaryDir home;
		QVERIFY(home.isValid());
		const QString config = configForWorkingDirectory(home.path());
		QVERIFY(!config.isEmpty());
		const QString workingDirectory = QDir(home.path()).filePath(QStringLiteral("working"));
		const QString project = QDir(home.path()).filePath(QStringLiteral("song.mmp"));
		QVERIFY(copyFile(projectFixturePath(), project));
		const QStringList before = entriesIn(home.path());

		const CliRun missingOutput = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("--config"), config,
			QStringLiteral("rendertracks"), project}, true);
		QVERIFY2(!missingOutput.standardOutput.contains("Loading project..."),
			"the missing-output refusal ran after project loading");
		QCOMPARE(missingOutput.status, QProcess::NormalExit);
		QCOMPARE(missingOutput.exitCode, EXIT_FAILURE);
		QVERIFY2(missingOutput.standardError.contains("No output directory specified for rendertracks (use -o)"),
			missingOutput.standardError.constData());
		// The refusal wrote nothing beside the project: no track file and no
		// "<project>.mmp" directory that the render would have written into.
		QCOMPARE(entriesIn(home.path()), before);
		QVERIFY(!QFile::exists(QDir(workingDirectory).filePath(QStringLiteral("zene-session-open.marker"))));
		QVERIFY(!QFile::exists(QDir(workingDirectory).filePath(QStringLiteral("zene-safe-start.marker"))));
		const CliRun redirected = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("--config"), config,
			QStringLiteral("rendertracks"), project});
		QCOMPARE(redirected.status, QProcess::NormalExit);
		QCOMPARE(redirected.exitCode, EXIT_FAILURE);
		QVERIFY2(redirected.standardError.contains("No output directory specified for rendertracks (use -o)"),
			redirected.standardError.constData());
	}

	//! The refusal above must not take the destination away from a caller that
	//! gives one: `rendertracks <project> -o <dir>` still renders every track of
	//! the project into that directory.
	void trackRenderWritesIntoTheGivenDirectory()
	{
		QTemporaryDir home;
		QVERIFY(home.isValid());
		const QString config = configForWorkingDirectory(home.path());
		QVERIFY(!config.isEmpty());
		QTemporaryDir output;
		QVERIFY(output.isValid());

		const CliRun rendered = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("--config"), config,
			QStringLiteral("rendertracks"), projectFixturePath(), QStringLiteral("-o"), output.path()});
		QVERIFY2(rendered.status == QProcess::NormalExit, rendered.standardError.constData());
		QCOMPARE(rendered.exitCode, EXIT_SUCCESS);
		const QStringList written = QDir(output.path()).entryList({QStringLiteral("*.wav")}, QDir::Files);
		QVERIFY2(written.size() >= 2, qPrintable(written.join(QLatin1Char(' '))));
	}

	//! cluster 5114-port: the render branch loads the project AFTER the
	//! control server is already listening (src/core/main.cpp:1530-1545),
	//! then refuses three ways with exit(EXIT_FAILURE): an empty project
	//! (Song::isEmpty() - TrackContainer::isEmpty(), src/core/main.cpp:1560),
	//! an unknown --capture-channel, and a refused surround export. exit()
	//! runs no destructors, so the stack unique_ptr<ControlServer> never
	//! reached ControlServer::close() (src/core/ControlServerSocket.cpp:472)
	//! and the socket file it bound was left behind - the next start meets
	//! its own stale file. Each refusal must still print its sentence and
	//! exit EXIT_FAILURE, clear both session markers, and now also remove
	//! the socket it created. The socket path lives under the temporary
	//! home, so no platform socket limit is involved.
	void emptyProjectRenderExitRemovesTheControlSocket()
	{
		QTemporaryDir home;
		QVERIFY(home.isValid());
		const QString config = configForWorkingDirectory(home.path());
		QVERIFY(!config.isEmpty());
		const QString workingDirectory = QDir(home.path()).filePath(QStringLiteral("working"));
		// A project whose tracks hold no clips: TrackContainer::isEmpty()
		// is true, which is exactly the refusal below (the shared fixture
		// has clips and renders normally - see the control case).
		const QString project = QDir(home.path()).filePath(QStringLiteral("clippless.mmp"));
		QVERIFY(writeFile(project, QByteArrayLiteral(
			"<?xml version=\"1.0\"?>\n"
			"<!DOCTYPE multimedia-project>\n"
			"<multimedia-project version=\"1.0\" creator=\"Linux MultiMedia Studio (LMMS)\" creatorversion=\"1.0\" type=\"song\">\n"
			"<head timesig_numerator=\"4\" mastervol=\"100\" timesig_denominator=\"4\" bpm=\"140\" masterpitch=\"0\" />\n"
			"<song><trackcontainer width=\"600\" x=\"5\" y=\"5\" maximized=\"0\" height=\"300\" visible=\"1\" type=\"song\" minimized=\"0\" /></song>\n"
			"</multimedia-project>\n")));
		const QString socketPath = QDir(home.path()).filePath(QStringLiteral("control.sock"));

		const CliRun refused = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("--config"), config,
			QStringLiteral("--control-socket"), socketPath,
			QStringLiteral("render"), project, QStringLiteral("-o"),
			QDir(home.path()).filePath(QStringLiteral("out.wav"))});
		QCOMPARE(refused.status, QProcess::NormalExit);
		QCOMPARE(refused.exitCode, EXIT_FAILURE);
		QVERIFY2(refused.standardOutput.contains("is empty, aborting!"),
			refused.standardOutput.constData());
		QVERIFY2(!QFile::exists(socketPath),
			"the empty-project exit() left the control socket file behind");
		QVERIFY(!QFile::exists(QDir(workingDirectory).filePath(QStringLiteral("zene-session-open.marker"))));
		QVERIFY(!QFile::exists(QDir(workingDirectory).filePath(QStringLiteral("zene-safe-start.marker"))));
	}

	//! The two sibling refusals take the same exit(EXIT_FAILURE) after the
	//! server is listening; they must remove the socket the same way, and
	//! print the same refusal sentence as before.
	void refusedRenderExitsRemoveTheControlSocket()
	{
		QTemporaryDir home;
		QVERIFY(home.isValid());
		const QString config = configForWorkingDirectory(home.path());
		QVERIFY(!config.isEmpty());
		const QString workingDirectory = QDir(home.path()).filePath(QStringLiteral("working"));
		const QString project = projectFixturePath();

		const QString captureSocket = QDir(home.path()).filePath(QStringLiteral("capture.sock"));
		const CliRun capture = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("--config"), config,
			QStringLiteral("--control-socket"), captureSocket,
			QStringLiteral("render"), project, QStringLiteral("-o"),
			QDir(home.path()).filePath(QStringLiteral("capture.wav")),
			QStringLiteral("--capture-channel"), QStringLiteral("424242")});
		QCOMPARE(capture.status, QProcess::NormalExit);
		QCOMPARE(capture.exitCode, EXIT_FAILURE);
		QVERIFY2(capture.standardError.contains("no mixer channel ch-424242 to capture"),
			capture.standardError.constData());
		QVERIFY2(!QFile::exists(captureSocket),
			"the capture-channel refusal left the control socket file behind");
		QVERIFY(!QFile::exists(QDir(workingDirectory).filePath(QStringLiteral("zene-session-open.marker"))));
		QVERIFY(!QFile::exists(QDir(workingDirectory).filePath(QStringLiteral("zene-safe-start.marker"))));

		const QString surroundSocket = QDir(home.path()).filePath(QStringLiteral("surround.sock"));
		const CliRun surround = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("--config"), config,
			QStringLiteral("--control-socket"), surroundSocket,
			QStringLiteral("render"), project, QStringLiteral("-o"),
			QDir(home.path()).filePath(QStringLiteral("surround.wav")),
			QStringLiteral("--channels"), QStringLiteral("surround")});
		QCOMPARE(surround.status, QProcess::NormalExit);
		QCOMPARE(surround.exitCode, EXIT_FAILURE);
		QVERIFY2(surround.standardError.contains("a surround export needs a surround master bus"),
			surround.standardError.constData());
		QVERIFY2(!QFile::exists(surroundSocket),
			"the surround refusal left the control socket file behind");
	}

	//! The fix must not change the paths that never bound a socket or that
	//! already shut down normally: the same empty project without
	//! --control-socket still exits EXIT_FAILURE with its sentence, and an
	//! ordinary render with a socket still succeeds and removes it through
	//! main()'s own close() (src/core/main.cpp:2061-2064).
	void emptyProjectWithoutSocketAndNormalRenderStillWork()
	{
		QTemporaryDir home;
		QVERIFY(home.isValid());
		const QString config = configForWorkingDirectory(home.path());
		QVERIFY(!config.isEmpty());
		const QString project = QDir(home.path()).filePath(QStringLiteral("clippless.mmp"));
		QVERIFY(writeFile(project, QByteArrayLiteral(
			"<?xml version=\"1.0\"?>\n"
			"<!DOCTYPE multimedia-project>\n"
			"<multimedia-project version=\"1.0\" creator=\"Linux MultiMedia Studio (LMMS)\" creatorversion=\"1.0\" type=\"song\">\n"
			"<head timesig_numerator=\"4\" mastervol=\"100\" timesig_denominator=\"4\" bpm=\"140\" masterpitch=\"0\" />\n"
			"<song><trackcontainer width=\"600\" x=\"5\" y=\"5\" maximized=\"0\" height=\"300\" visible=\"1\" type=\"song\" minimized=\"0\" /></song>\n"
			"</multimedia-project>\n")));

		const CliRun bare = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("--config"), config,
			QStringLiteral("render"), project, QStringLiteral("-o"),
			QDir(home.path()).filePath(QStringLiteral("bare.wav"))});
		QCOMPARE(bare.status, QProcess::NormalExit);
		QCOMPARE(bare.exitCode, EXIT_FAILURE);
		QVERIFY2(bare.standardOutput.contains("is empty, aborting!"),
			bare.standardOutput.constData());

		const QString socketPath = QDir(home.path()).filePath(QStringLiteral("normal.sock"));
		const QString rendered = QDir(home.path()).filePath(QStringLiteral("normal.wav"));
		const CliRun normal = runCli(home.path(), {QStringLiteral("--allowroot"), QStringLiteral("--config"), config,
			QStringLiteral("--control-socket"), socketPath,
			QStringLiteral("render"), projectFixturePath(), QStringLiteral("-o"), rendered});
		QCOMPARE(normal.status, QProcess::NormalExit);
		QCOMPARE(normal.exitCode, EXIT_SUCCESS);
		QVERIFY2(!QFile::exists(socketPath),
			"a normal render left the control socket file behind");
		QVERIFY2(QFile::exists(rendered), "a normal render wrote no output file");
	}
};

QTEST_GUILESS_MAIN(MainCliStartupTest)
#include "MainCliStartupTest.moc"
