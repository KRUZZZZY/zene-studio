/*
 * Test slot definitions split from the main fixture.
 * Copyright (c) 2026 Zene Studio contributors
 * This program is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License, version 2 or later. See COPYING.
 */

void ProjectToolsTest::aConversionReportIsReadOffTheControlThread()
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
