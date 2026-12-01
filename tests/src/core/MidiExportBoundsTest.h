/* MIDI export bounds regressions, part of MidiExportTest. GPL-2.0-or-later. */

	/*! A position past the 32-bit file tick has no encoding (ten file ticks per LMMS tick, so
	 *  LMMS tick 429,496,729 is the last one), and a gap wider than a four-byte delta time has
	 *  none either. Both are reachable with a plain command - `transport.tempo_map_add` takes a
	 *  tick up to 0x7fffffff - so the export must be REFUSED: never written at a wrapped tick,
	 *  never as the five-byte delta the format does not have. */
void MidiExportTest::aPositionABinaryFileTickCannotCarryIsRefused()
	{
		QVERIFY2(run(QStringLiteral("project.export_midi"), {{QStringLiteral("path"), m_dir.filePath(QStringLiteral("works.mid"))}}).ok,
			"the export does not work in this process, so the refusals below would prove nothing");
		const QByteArray previous("PREVIOUS-EXPORT-BYTES");
		const QString path = m_dir.filePath(QStringLiteral("wrap.mid"));
		QFile userFile(path);
		QVERIFY(userFile.open(QIODevice::WriteOnly) && userFile.write(previous) == previous.size());
		userFile.close();
		// 500,000,000 * 10 = 5,000,000,000 wraps to file tick 705,032,704 as a uint32_t.
		QVERIFY(run(QStringLiteral("transport.tempo_map_add"), {{QStringLiteral("tick"), 500000000}, {QStringLiteral("bpm"), 120}}).ok);
		addTrack(QStringLiteral("Lead"), 1, 1, {{0, 60}});
		QString tempPath;
		control::setControlExportMidiTempPathHook([&](const QString& p) { tempPath = p; });
		const ControlResult wrapped = run(QStringLiteral("project.export_midi"), {{QStringLiteral("path"), path}});
		control::setControlExportMidiTempPathHook(nullptr);
		QVERIFY2(!wrapped.ok, "the export succeeded although an event is past the 32-bit file tick");
		QVERIFY2(!tempPath.isEmpty() && !QFileInfo::exists(tempPath), "the refused export left its partial file behind");
		QFile kept(path);
		QVERIFY(kept.open(QIODevice::ReadOnly));
		QCOMPARE(kept.readAll(), previous);

		// 30,000,000 * 10 = 300,000,000 file ticks: inside 32 bits, past 0x0FFFFFFF (four bytes).
		Engine::getSong()->clearProject();
		QVERIFY(run(QStringLiteral("transport.tempo_map_add"), {{QStringLiteral("tick"), 30000000}, {QStringLiteral("bpm"), 120}}).ok);
		addTrack(QStringLiteral("Lead"), 1, 1, {{0, 60}});
		const ControlResult wide = run(QStringLiteral("project.export_midi"), {{QStringLiteral("path"), m_dir.filePath(QStringLiteral("wide.mid"))}});
		QVERIFY2(!wide.ok, "the export succeeded although a delta is wider than four bytes can say");
	}

	//! The other side of the boundary: the widest gap a delta time CAN say is still written.
void MidiExportTest::theWidestGapTheFormatCarriesIsWritten()
	{
		// 26,843,545 * 10 = 268,435,450 file ticks, five ticks under 0x0FFFFFFF.
		QVERIFY(run(QStringLiteral("transport.tempo_map_add"), {{QStringLiteral("tick"), 26843545}, {QStringLiteral("bpm"), 90}}).ok);
		addTrack(QStringLiteral("Lead"), 1, 1, {{0, 60}});
		SmfFile file;
		QVERIFY(exportAndParse(&file));
		bool written = false;
		for (const SmfEvent& e : file.tracks[0].events) { if (e.status == 0xFF && e.type == 0x51 && e.tick == 268435450u) { written = true; QCOMPARE(tempoMicros(e), 666667); } }
		QVERIFY2(written, "the widest gap the format carries was not written at its tick");
	}
