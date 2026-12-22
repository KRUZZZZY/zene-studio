/*
 * RecordToolsTest.cpp - comp edges and comp groups, metronome options, punch here, remaining record time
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
 *
 */

// Complete fixture method definitions; included once after the fixture declaration.

void RecordToolsTest::armedRoutesOnIndependentMountsDoNotShare() {
	const QString tmpPath = QStringLiteral("/tmp");
	const QString shmPath = QStringLiteral("/dev/shm");
	struct stat stTmp, stShm;
	if (::stat(tmpPath.toUtf8().constData(), &stTmp) != 0
		|| ::stat(shmPath.toUtf8().constData(), &stShm) != 0)
	{
		QSKIP("required mount points are not available on this host");
	}
	const QStorageInfo tmpStorage(tmpPath);
	const QStorageInfo shmStorage(shmPath);
	if (!tmpStorage.isValid() || !shmStorage.isValid())
	{
		QSKIP("required volumes cannot be measured on this host");
	}
	if (stTmp.st_dev == stShm.st_dev)
	{
		QSKIP("host does not provide two independent mounts sharing a device label");
	}
	// The two mounts are expected to advertise the same device label for this test's premise.
	if (tmpStorage.device() != shmStorage.device())
	{
		QSKIP("host mounts do not share a device label");
	}

	QTemporaryDir tmpTakes(QStringLiteral("/tmp/zt-XXXXXX"));
	if (!tmpTakes.isValid()) { QSKIP("cannot make a take directory under /tmp"); }
	QVERIFY(QDir().mkpath(tmpTakes.filePath(QStringLiteral("d"))));
	QTemporaryDir shmTakes(shmPath + QStringLiteral("/zene-takes-XXXXXX"));
	if (!shmTakes.isValid()) { QSKIP("cannot make a take directory under /dev/shm"); }
	QVERIFY(QDir().mkpath(shmTakes.filePath(QStringLiteral("d"))));

	QVERIFY2(run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), 0},
		{QStringLiteral("file"), tmpTakes.filePath(QStringLiteral("d/route0.wav"))}}).ok, "arm 0 refused");
	QVERIFY2(run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), 1},
		{QStringLiteral("file"), shmTakes.filePath(QStringLiteral("d/route1.wav"))}}).ok, "arm 1 refused");

	const ControlResult left = run(QStringLiteral("record.remaining"));
	QVERIFY2(left.ok, qPrintable(left.errorMessage));
	QCOMPARE(left.result.value(QStringLiteral("armed_routes")).toInt(), 2);
	const QString dir = left.result.value(QStringLiteral("directory")).toString();
	QVERIFY2(dir.startsWith(tmpTakes.path()) || dir.startsWith(shmTakes.path()),
		qPrintable(QStringLiteral("directory %1 is neither of the two take directories").arg(dir)));
	// The free bytes the answer quotes are the ones of the volume it names.
	const double free = left.result.value(QStringLiteral("free_bytes")).toDouble();
	const double measured = static_cast<double>(QStorageInfo(dir).bytesAvailable());
	QVERIFY2(qAbs(free - measured) <= qMax(1048576.0, measured * 0.05),
		qPrintable(QStringLiteral("free_bytes %1, measured %2 on %3").arg(free).arg(measured).arg(dir)));
	// Each mount has a route of its own, so the winning volume's free bytes last ONE route's
	// writing rate; pooling the two mounts into one budget would halve the answer.
	const double rate = static_cast<double>(Engine::audioEngine()->outputSampleRate());
	const double expected = free / (rate * 3.0);
	const double seconds = left.result.value(QStringLiteral("seconds")).toDouble();
	QVERIFY2(qAbs(seconds - expected) <= 1e-9 * qMax(1.0, expected),
		qPrintable(QStringLiteral("seconds %1, expected %2 for one route a mount").arg(seconds).arg(expected)));

	QVERIFY(run(QStringLiteral("record.disarm_track"), {{QStringLiteral("route"), 0}}).ok);
	QVERIFY(run(QStringLiteral("record.disarm_track"), {{QStringLiteral("route"), 1}}).ok);
}
void RecordToolsTest::armedRoutesOnSameFilesystemCoalesce() {
	QTemporaryDir takes;
	QVERIFY2(takes.isValid(), "could not make a take directory");
	QVERIFY(QDir().mkpath(takes.filePath(QStringLiteral("d"))));

	const QString linkPath = takes.path() + QStringLiteral("/link");
	QVERIFY2(QFile::link(takes.path(), linkPath), "could not create a link to the take directory");

	struct stat stReal, stLink;
	QVERIFY2(::stat(takes.path().toUtf8().constData(), &stReal) == 0, "stat(real) failed");
	QVERIFY2(::stat(linkPath.toUtf8().constData(), &stLink) == 0, "stat(link) failed");
	QVERIFY2(stReal.st_dev == stLink.st_dev, "link does not share the underlying filesystem");

	QVERIFY2(run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), 0},
		{QStringLiteral("file"), takes.filePath(QStringLiteral("d/route0.wav"))}}).ok, "arm 0 refused");
	QVERIFY2(run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), 1},
		{QStringLiteral("file"), linkPath + QStringLiteral("/d/route1.wav")}}).ok, "arm 1 refused");

	const ControlResult left = run(QStringLiteral("record.remaining"));
	QVERIFY2(left.ok, qPrintable(left.errorMessage));
	QCOMPARE(left.result.value(QStringLiteral("armed_routes")).toInt(), 2);
	// One filesystem, two routes: its free bytes last two routes' writing rate.
	const double free = left.result.value(QStringLiteral("free_bytes")).toDouble();
	const double measured = static_cast<double>(QStorageInfo(takes.path()).bytesAvailable());
	QVERIFY2(qAbs(free - measured) <= qMax(1048576.0, measured * 0.05),
		qPrintable(QStringLiteral("free_bytes %1, measured %2").arg(free).arg(measured)));
	const double rate = static_cast<double>(Engine::audioEngine()->outputSampleRate());
	const double expected = free / (rate * 3.0 * 2.0);
	const double seconds = left.result.value(QStringLiteral("seconds")).toDouble();
	QVERIFY2(qAbs(seconds - expected) <= 1e-9 * qMax(1.0, expected),
		qPrintable(QStringLiteral("seconds %1, expected %2 for two routes on one filesystem").arg(seconds).arg(expected)));

	QVERIFY(run(QStringLiteral("record.disarm_track"), {{QStringLiteral("route"), 0}}).ok);
	QVERIFY(run(QStringLiteral("record.disarm_track"), {{QStringLiteral("route"), 1}}).ok);
}

//! comp.select_group must check, on EVERY track and before changing any, that the lane's takes cover all of
//! [begin, end). `TakeLaneModel` gets no clip list, so only the command can ask: without the check a track
//! whose lane starts later, or has a gap in the range, is comped 'unresolved' (silent) and the caller is told
//! the edit succeeded. comp.move_edge asks the same question with the same helper (takeReaches).
void RecordToolsTest::aGroupedChoiceRefusesWhereATrackHasNoTakeCover() {
	SampleTrack* kick = twoTakeTrack();
	SampleTrack* snare = twoTakeTrack();
	const int depth = run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt();
	addTake(kick, 1, 0, 192);  // kick's lane 1 now covers [0, 384); snare's lane 1 still starts at 192
	const QJsonArray tracks{control::trackIdOf(kick), control::trackIdOf(snare)};
	const auto select = [&](int begin, int end) {
		return run(QStringLiteral("comp.select_group"), {{QStringLiteral("tracks"), tracks}, {QStringLiteral("begin"), begin},
			{QStringLiteral("end"), end}, {QStringLiteral("lane"), 1}});
	};
	// Snare's lane 1 has no take over [0, 192): refused, no undo step, and kick (which could take it) is left alone.
	QCOMPARE(select(0, 384).errorKind, ControlErrorKind::Refused);
	QCOMPARE(kick->takeLanes().segments().size(), std::size_t{2});
	QCOMPARE(snare->takeLanes().segments().size(), std::size_t{2});
	QCOMPARE(run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt(), depth);
	// A gap inside the range is refused too, though both ends are covered.
	addTake(snare, 1, 0, 100);
	QCOMPARE(select(0, 384).errorKind, ControlErrorKind::Refused);
	QCOMPARE(kick->takeLanes().segments().size(), std::size_t{2});
	QCOMPARE(snare->takeLanes().segments().size(), std::size_t{2});
	QCOMPARE(run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt(), depth);
	// Covered on both tracks, the choice is still accepted - as ONE step for both.
	addTake(snare, 1, 100, 92);
	QVERIFY(select(0, 384).ok);
	QCOMPARE(kick->takeLanes().segments().size(), std::size_t{1});
	QCOMPARE(snare->takeLanes().segments().size(), std::size_t{1});
	QCOMPARE(run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt(), depth + 1);
}

void RecordToolsTest::armedRoutesOnOneFilesystemUnderTwoMountPointsShareItsFreeSpace() {
#ifdef __linux__
	QTemporaryDir pool;
	QVERIFY2(pool.isValid(), "could not make a pool directory");
	QVERIFY(QDir().mkpath(pool.filePath(QStringLiteral("a"))));
	QVERIFY(QDir().mkpath(pool.filePath(QStringLiteral("b"))));
	const QString first = pool.filePath(QStringLiteral("a"));
	const QString second = pool.filePath(QStringLiteral("b"));
	// One filesystem under two mount points: the bind mount is made in the mount namespace
	// this process entered before it started any thread.
	if (!testsupport::bindMountForTest(first, second))
	{
		QSKIP("this host cannot give one filesystem two mount points (no unprivileged mount namespace)");
	}
	// The bind mount comes down again when the slot ends, so the pool can be removed.
	const auto unbind = qScopeGuard([&second]() { testsupport::unbindMountForTest(second); });
	const QString takeFirst = first + QStringLiteral("/take0");
	const QString takeSecond = second + QStringLiteral("/take1");
	QVERIFY(QDir().mkpath(takeFirst));
	QVERIFY(QDir().mkpath(takeSecond));

	// The case's premises, checked at the take directories themselves: one filesystem (the
	// kernel's st_dev) and one pool of free bytes, under two mount points.
	QCOMPARE(testsupport::filesystemDevice(takeFirst), testsupport::filesystemDevice(takeSecond));
	const QStorageInfo firstStorage(takeFirst);
	const QStorageInfo secondStorage(takeSecond);
	QVERIFY2(firstStorage.rootPath() != secondStorage.rootPath(),
		qPrintable(QStringLiteral("both take directories are under the mount point %1").arg(firstStorage.rootPath())));

	QVERIFY2(run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), 0},
		{QStringLiteral("file"), takeFirst + QStringLiteral("/route0.wav")}}).ok, "arm 0 refused");
	QVERIFY2(run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), 1},
		{QStringLiteral("file"), takeSecond + QStringLiteral("/route1.wav")}}).ok, "arm 1 refused");

	const ControlResult left = run(QStringLiteral("record.remaining"));
	QVERIFY2(left.ok, qPrintable(left.errorMessage));
	QCOMPARE(left.result.value(QStringLiteral("armed_routes")).toInt(), 2);
	// The free bytes the answer quotes are the ones of the pool the take directories are on.
	const double free = left.result.value(QStringLiteral("free_bytes")).toDouble();
	const double measured = static_cast<double>(firstStorage.bytesAvailable());
	QVERIFY2(qAbs(free - measured) <= qMax(1048576.0, measured * 0.05),
		qPrintable(QStringLiteral("free_bytes %1, measured %2").arg(free).arg(measured)));
	// One pool of free bytes for two routes: it lasts two routes' writing rate.
	const double rate = static_cast<double>(Engine::audioEngine()->outputSampleRate());
	const double expected = free / (rate * 3.0 * 2.0);
	const double seconds = left.result.value(QStringLiteral("seconds")).toDouble();
	QVERIFY2(qAbs(seconds - expected) <= 1e-9 * qMax(1.0, expected),
		qPrintable(QStringLiteral("seconds %1, expected %2 for two routes on one filesystem under two mount points")
			.arg(seconds).arg(expected)));

	QVERIFY(run(QStringLiteral("record.disarm_track"), {{QStringLiteral("route"), 0}}).ok);
	QVERIFY(run(QStringLiteral("record.disarm_track"), {{QStringLiteral("route"), 1}}).ok);
#else
	QSKIP("one filesystem under two mount points needs a mount namespace, which this platform has not");
#endif
}
void RecordToolsTest::theBudgetKeyIsTheFilesystemIdentity() {
	const QString volumeId = QStringLiteral("volume-one");
	const QString firstMount = QStringLiteral("/mnt/first");
	const QString secondMount = QStringLiteral("/mnt/second");
	const control::VolumeNaming windows = control::VolumeNaming::VolumeId;
	// One volume under two mount points: ONE key, so both routes share the pool of free bytes.
	QCOMPARE(control::filesystemIdentityKey(firstMount, windows, volumeId, firstMount),
		control::filesystemIdentityKey(secondMount, windows, volumeId, secondMount));
	// The mount point is the fallback only: it names no volume, so it names neither of these.
	QVERIFY(control::filesystemIdentityKey(firstMount, windows, QString(), firstMount)
		!= control::filesystemIdentityKey(firstMount, windows, volumeId, firstMount));
	QVERIFY(control::filesystemIdentityKey(firstMount, windows, QString(), firstMount)
		!= control::filesystemIdentityKey(secondMount, windows, QString(), secondMount));
	// POSIX: the device the kernel mounts the filesystem from is the identity - two paths onto
	// one filesystem share it, whatever the device label says.
	QTemporaryDir takes;
	QVERIFY2(takes.isValid(), "could not make a take directory");
	QVERIFY(QDir().mkpath(takes.filePath(QStringLiteral("a"))));
	QVERIFY(QDir().mkpath(takes.filePath(QStringLiteral("b"))));
	const control::VolumeNaming posix = control::VolumeNaming::KernelDevice;
	QCOMPARE(control::filesystemIdentityKey(takes.filePath(QStringLiteral("a")), posix,
		QStringLiteral("tmpfs"), takes.path()),
		control::filesystemIdentityKey(takes.filePath(QStringLiteral("b")), posix,
			QStringLiteral("tmpfs"), takes.path()));
	// The naming this platform uses for itself.
#ifdef _WIN32
	QCOMPARE(control::platformVolumeNaming(), control::VolumeNaming::VolumeId);
#else
	QCOMPARE(control::platformVolumeNaming(), control::VolumeNaming::KernelDevice);
#endif
}

void RecordToolsTest::theTapTableAtomicsAreAlwaysLockFree() {
	using recordertaps::Source;
	Mixer* const mixer = Engine::mixer();
	const int index = mixer->createChannel();
	const int channelId = mixer->mixerChannel(index)->id();
	const auto restore = qScopeGuard([mixer, index] {
		recordertaps::set(0, {});
		mixer->deleteChannel(index);
	});
	// State 1: the default route takes the input.
	QCOMPARE(recordertaps::get(0).source, Source::Input);
	QVERIFY(!recordertaps::tapped(0));
	// State 2: the master's right side.
	recordertaps::set(0, {Source::Master, -1, 0, 1});
	QCOMPARE(recordertaps::get(0).source, Source::Master);
	QCOMPARE(recordertaps::get(0).side, 1);
	QVERIFY(recordertaps::tapped(0));
	// State 3: a channel at a tap point, every field kept by the one-word table.
	recordertaps::set(0, {Source::Channel, channelId, 2, 0});
	const recordertaps::Tap channel = recordertaps::get(0);
	QCOMPARE(channel.source, Source::Channel);
	QCOMPARE(channel.channelId, channelId);
	QCOMPARE(channel.point, 2);
	QCOMPARE(channel.side, 0);
	// State 4: back on the input.
	recordertaps::set(0, {});
	QCOMPARE(recordertaps::get(0).source, Source::Input);
	QVERIFY(!recordertaps::tapped(0));

	QVERIFY2(std::atomic<std::uint64_t>::is_always_lock_free, "the tap table is not lock-free on this target");
	QVERIFY2(std::atomic<int>::is_always_lock_free, "the tapped-route count is not lock-free on this target");
	// The build guard: a target whose atomics would lock must fail to compile RecorderTaps.cpp.
	const std::filesystem::path source
		= std::filesystem::path(__FILE__).parent_path().parent_path().parent_path().parent_path() / "src/core/RecorderTaps.cpp";
	std::ifstream file(source);
	QVERIFY2(file.good(), qPrintable(QString::fromStdString(source.string())));
	std::stringstream text;
	text << file.rdbuf();
	for (const char* guard : {"static_assert(std::atomic<std::uint64_t>::is_always_lock_free",
			 "static_assert(std::atomic<int>::is_always_lock_free"})
	{
		QVERIFY2(text.str().find(guard) != std::string::npos, guard);
	}
}

void RecordToolsTest::theTapTablePutsAGoneChannelBackOnTheInput() {
	using recordertaps::Source;
	Mixer* const mixer = Engine::mixer();
	QVERIFY(mixer != nullptr);
	const auto restore = qScopeGuard([] { recordertaps::set(0, {}); });
	// RecorderTaps.cpp:123: a Source::Channel tap naming a channel the mixer no longer has is stored as
	// the input. The channel here is a real one, created and then deleted through the mixer, so the id is
	// one the mixer handed out and took back - not an id no channel ever had.
	const int doomed = mixer->createChannel();
	const int gone = mixer->mixerChannel(doomed)->id();
	mixer->deleteChannel(doomed);
	recordertaps::set(0, {Source::Channel, gone, 2, 0});
	QCOMPARE(recordertaps::get(0).source, Source::Input);
	QCOMPARE(recordertaps::get(0).channelId, -1);
	QCOMPARE(recordertaps::get(0).point, 0);
	QVERIFY(!recordertaps::tapped(0));
	// Selective, not a blanket refusal: a channel that is still there is still a channel tap, and when
	// that channel goes the mixer puts the route back on the input itself (Mixer.cpp:1457 ->
	// recordertaps::channelDeleted), the other path into the same contract.
	const int live = mixer->createChannel();
	const int liveId = mixer->mixerChannel(live)->id();
	recordertaps::set(0, {Source::Channel, liveId, 2, 0});
	QCOMPARE(recordertaps::get(0).source, Source::Channel);
	QCOMPARE(recordertaps::get(0).channelId, liveId);
	mixer->deleteChannel(live);
	QCOMPARE(recordertaps::get(0).source, Source::Input);
	QVERIFY(!recordertaps::tapped(0));
}
