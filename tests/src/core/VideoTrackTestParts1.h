/*
 * VideoTrackTest.cpp - the project's video: attach, place, decode on a worker, save and load, extract its sound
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

void VideoTrackTest::initTestCase() {
	QVERIFY(m_dir.isValid());
	Engine::init(true);
	ControlRegistry::setReady(true);
}
void VideoTrackTest::cleanupTestCase() {
	ControlRegistry::setReady(false);
	Engine::destroy();
}
void VideoTrackTest::timecodeIsHoursMinutesSecondsFrames() {
	QCOMPARE(VideoReference::timecode(0.0, 25.0), QStringLiteral("00:00:00:00"));
	QCOMPARE(VideoReference::timecode(3725.5, 24.0), QStringLiteral("01:02:05:12"));
	QCOMPARE(VideoReference::timecode(1.04, 25.0), QStringLiteral("00:00:01:01"));
	QCOMPARE(VideoReference::timecode(-2.5, 30.0), QStringLiteral("-00:00:02:15"));
	QCOMPARE(VideoReference::timecode(0.5, 0.0), QStringLiteral("00:00:00:12"));  // unknown rate: 25
	QCOMPARE(VideoReference::timecode(59.999, 29.97), QStringLiteral("00:00:59:29"));
}
void VideoTrackTest::wildFrameRatesDoNotOverflowTimecode() {
	// A rate no video can have reads as unknown (25), instead of overflowing the int conversions of the frame.
	for (const double fps : {1e300, std::numeric_limits<double>::infinity()})
	{
		QCOMPARE(VideoReference::timecode(0.5, fps), QStringLiteral("00:00:00:12"));
	}
	QCOMPARE(VideoReference::timecode(0.5, 60.0), QStringLiteral("00:00:00:30"));  // a real rate is unchanged
}
void VideoTrackTest::invalidSavedDurationIsReprobed() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
	for (const QString& duration : {QStringLiteral("-1"), QStringLiteral("nan"), QStringLiteral("inf")})
	{
		QDomDocument document;
		QDomElement element = document.createElement(QStringLiteral("video"));
		element.setAttribute(QStringLiteral("path"), m_clip);
		element.setAttribute(QStringLiteral("offset"), 192);
		element.setAttribute(QStringLiteral("duration"), duration);
		VideoReference::instance().load(element);
		const VideoAttachment loaded = VideoReference::instance().attachment();
		const tick_t end = VideoReference::instance().endTick();
		VideoReference::instance().clear();
		QVERIFY2(qAbs(loaded.duration - 2.0) < 0.1, qPrintable(duration));
		QVERIFY2(end > loaded.offset, qPrintable(duration));
	}
}
void VideoTrackTest::invalidSavedFrameRateIsNotUsed() {
	// fps is project metadata like duration: text no video can have becomes unknown (0), never stored.
	for (const QString& fps : {QStringLiteral("1e300"), QStringLiteral("inf"), QStringLiteral("nan"), QStringLiteral("-5")})
	{
		QDomDocument document;
		QDomElement element = document.createElement(QStringLiteral("video"));
		element.setAttribute(QStringLiteral("path"), QStringLiteral("nowhere.mkv"));
		element.setAttribute(QStringLiteral("duration"), QStringLiteral("2"));
		element.setAttribute(QStringLiteral("fps"), fps);
		VideoReference::instance().load(element);
		const VideoAttachment loaded = VideoReference::instance().attachment();
		VideoReference::instance().clear();
		QVERIFY2(loaded.fps == 0.0, qPrintable(QStringLiteral("fps '%1' loaded as %2").arg(fps).arg(loaded.fps)));
		QCOMPARE(VideoReference::timecode(0.5, loaded.fps), QStringLiteral("00:00:00:12"));
	}
	// a real rate loads exactly as before
	QDomDocument document;
	QDomElement element = document.createElement(QStringLiteral("video"));
	element.setAttribute(QStringLiteral("path"), QStringLiteral("nowhere.mkv"));
	element.setAttribute(QStringLiteral("duration"), QStringLiteral("2"));
	element.setAttribute(QStringLiteral("fps"), QStringLiteral("29.97"));
	VideoReference::instance().load(element);
	QVERIFY(qAbs(VideoReference::instance().attachment().fps - 29.97) < 1e-9);
	VideoReference::instance().clear();
}
void VideoTrackTest::negativeSubFrameTimecodeKeepsItsSign() {
	// a time before the video's start that rounds to frame zero still shows the minus sign
	QCOMPARE(VideoReference::timecode(-0.01, 25.0), QStringLiteral("-00:00:00:00"));
}
void VideoTrackTest::withoutFfmpegEveryCommandIsUnavailable() {
	if (VideoDecoder::available()) { QSKIP("this build has FFmpeg"); }
	for (const char* id : {"video.attach", "video.detach", "video.get_state", "video.set_offset", "video.extract_audio",
			 "video.window_show"})
	{
		const QJsonObject args = QLatin1String(id) == QLatin1String("video.attach")
			? QJsonObject{{QStringLiteral("path"), QStringLiteral("/nowhere.mkv")}}
			: QLatin1String(id) == QLatin1String("video.set_offset") ? QJsonObject{{QStringLiteral("offset"), 0}} : QJsonObject();
		const ControlResult answer = run(QLatin1String(id), args);
		QVERIFY2(!answer.ok, id);
		QCOMPARE(answer.errorKind, ControlErrorKind::Requires);
		QVERIFY2(answer.errorMessage.contains(QStringLiteral("unavailable")), qPrintable(answer.errorMessage));
	}
}
void VideoTrackTest::failedOpenAcceptsNullErrorOutput() {
#ifdef ZENE_HAVE_FFMPEG
	lmms::video::MediaStream stream;
	QVERIFY(!stream.open(m_dir.filePath(QStringLiteral("missing.mkv")), AVMEDIA_TYPE_VIDEO, nullptr));
	QVERIFY(!stream.isOpen());
#else
	QSKIP("this build has no FFmpeg");
#endif
}
void VideoTrackTest::attachReadsTheFileAndEachEditIsOneUndoStep() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
	Engine::getSong()->clearProject();
	const ControlResult attached = run(QStringLiteral("video.attach"), {{QStringLiteral("path"), m_clip}, {QStringLiteral("offset"), 192}});
	QVERIFY2(attached.ok, qPrintable(attached.errorMessage));
	QCOMPARE(attached.result.value(QStringLiteral("width")).toInt(), videotest::Width);
	QCOMPARE(attached.result.value(QStringLiteral("height")).toInt(), videotest::Height);
	QVERIFY(qAbs(attached.result.value(QStringLiteral("fps")).toDouble() - videotest::Fps) < 0.01);
	QVERIFY(qAbs(attached.result.value(QStringLiteral("duration")).toDouble() - 2.0) < 0.1);
	QVERIFY(attached.result.value(QStringLiteral("has_audio")).toBool());
	QCOMPARE(attached.result.value(QStringLiteral("offset")).toInt(), 192);
	QVERIFY(attached.result.value(QStringLiteral("end")).toInt() > 192);

	QVERIFY(run(QStringLiteral("video.set_offset"), {{QStringLiteral("offset"), 384}}).ok);
	QCOMPARE(VideoReference::instance().attachment().offset, 384);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(VideoReference::instance().attachment().offset, 192);

	QVERIFY(run(QStringLiteral("video.detach")).ok);
	QVERIFY(!VideoReference::instance().attachment().attached());
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(VideoReference::instance().attachment().path, QFileInfo(m_clip).absoluteFilePath());
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the attach itself
	QVERIFY(!VideoReference::instance().attachment().attached());
}
void VideoTrackTest::junkIsRefusedTyped() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
	Engine::getSong()->clearProject();
	const QString text = m_dir.filePath(QStringLiteral("not-a-video.mkv"));
	QFile junk(text);
	QVERIFY(junk.open(QIODevice::WriteOnly));
	junk.write("this is not a video");
	junk.close();
	QCOMPARE(run(QStringLiteral("video.attach"), {{QStringLiteral("path"), text}}).errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(run(QStringLiteral("video.attach"), {{QStringLiteral("path"), m_dir.filePath(QStringLiteral("missing.mkv"))}}).errorKind,
		ControlErrorKind::NotFound);
	QCOMPARE(run(QStringLiteral("video.detach")).errorKind, ControlErrorKind::NotFound);
	QCOMPARE(run(QStringLiteral("video.set_offset"), {{QStringLiteral("offset"), 0}}).errorKind, ControlErrorKind::NotFound);
	QCOMPARE(run(QStringLiteral("video.extract_audio")).errorKind, ControlErrorKind::NotFound);
	QVERIFY(!VideoReference::instance().attachment().attached());
}
void VideoTrackTest::theVideoRoundTripsThroughTheProjectFile() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
	Song* song = Engine::getSong();
	const QString bare = m_dir.filePath(QStringLiteral("bare.mmp"));
	song->clearProject();
	QVERIFY(song->saveProjectFile(bare));
	QVERIFY2(!fileText(bare).contains(QStringLiteral("<video")), "a project with no video wrote a <video> element");

	QVERIFY(run(QStringLiteral("video.attach"), {{QStringLiteral("path"), m_clip}, {QStringLiteral("offset"), 96}}).ok);
	const VideoAttachment saved = VideoReference::instance().attachment();
	const QString withVideo = m_dir.filePath(QStringLiteral("video.mmp"));
	QVERIFY(song->saveProjectFile(withVideo));

	song->loadProject(bare);
	QVERIFY2(!VideoReference::instance().attachment().attached(), "loading a project without a video kept the previous one");
	song->loadProject(withVideo);
	const VideoAttachment& loaded = VideoReference::instance().attachment();
	QCOMPARE(loaded.path, saved.path);
	QCOMPARE(loaded.offset, 96);
	QCOMPARE(loaded.width, saved.width);
	QCOMPARE(loaded.height, saved.height);
	QVERIFY(qAbs(loaded.fps - saved.fps) < 1e-6);
	QVERIFY(qAbs(loaded.duration - saved.duration) < 1e-6);
	QCOMPARE(loaded.hasAudio, saved.hasAudio);
	song->clearProject();
}
void VideoTrackTest::theDecoderLandsOnTheRightSecondForwardAndBack() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
	VideoDecoder decoder;
	QString why;
	QVERIFY2(decoder.open(m_clip, &why), qPrintable(why));
	const QImage late = decoder.frameAt(1.5, QSize(80, 80));
	QCOMPARE(late.size(), QSize(80, 45));  // fitted into the box with the clip's 16:9 kept
	QVERIFY(bluish(late));
	QVERIFY(qAbs(decoder.shownSeconds() - 1.48) < 0.03);  // the frame showing at 1.5 s starts at frame 37
	const QImage early = decoder.frameAt(0.3, QSize());  // backwards: a seek
	QCOMPARE(early.size(), QSize(videotest::Width, videotest::Height));
	QVERIFY(reddish(early));
	QVERIFY(qAbs(decoder.shownSeconds() - 0.28) < 0.03);
	QVERIFY(bluish(decoder.frameAt(1.2, QSize(40, 40))));  // forward across the cut without a seek
	QVERIFY(bluish(decoder.frameAt(99.0, QSize(40, 40))));  // past the end: the last frame
}
void VideoTrackTest::anUnrepresentableSeekKeepsDecoderProgress() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
#ifdef ZENE_HAVE_FFMPEG
	video::MediaStream media;
	QString why;
	QVERIFY2(media.open(m_clip, AVMEDIA_TYPE_VIDEO, &why), qPrintable(why));
	AVFrame* frame = av_frame_alloc();
	AVPacket* packet = av_packet_alloc();
	QVERIFY(frame != nullptr);
	QVERIFY(packet != nullptr);

	for (int i = 0; i < 30; ++i) { QVERIFY(media.receive(frame, packet)); }
	const auto timestamp = [](const AVFrame* decoded) {
		return decoded->best_effort_timestamp != AV_NOPTS_VALUE ? decoded->best_effort_timestamp : decoded->pts;
	};
	const int64_t previous = timestamp(frame);
	QVERIFY(previous != AV_NOPTS_VALUE);

	media.seek(std::numeric_limits<double>::max());
	QVERIFY(media.receive(frame, packet));
	const int64_t next = timestamp(frame);
	QVERIFY2(next > previous, "an unrepresentable seek rewound or discarded decoded video progress");

	av_frame_free(&frame);
	av_packet_free(&packet);
#endif
}
void VideoTrackTest::aNonFiniteTimeIsRefusedWithoutDecodingOn() {
	VideoDecoder decoder;
	const QSize box(40, 40);
	// Nothing is open, so every request is refused - a NaN time among them. This is the answer of a build without
	// FFmpeg too, where no video opens at all.
	QVERIFY(decoder.frameAt(std::numeric_limits<double>::quiet_NaN(), box).isNull());
	QCOMPARE(decoder.shownSeconds(), -1.0);
#ifdef ZENE_HAVE_FFMPEG
	// A failed fixture is a failure, not a pass: the cases below have no meaning without the clip.
	QVERIFY2(needClip(), "the test clip could not be made");
	QString why;
	QVERIFY2(decoder.open(m_clip, &why), qPrintable(why));

	// cluster new-p16-255: a time that is not a number has no frame. Left as it is, std::clamp keeps the NaN (every
	// comparison with it is false), so no seek is asked for and advanceTo's "past the time asked for" test never
	// holds: the decode runs to the end of the file and the last frame of the video comes back.
	const QImage nanFrame = decoder.frameAt(std::numeric_limits<double>::quiet_NaN(), QSize(40, 40));
	QVERIFY2(nanFrame.isNull(), qPrintable(QStringLiteral("a NaN time returned a %1x%2 frame, leaving the decoder at %3 s")
		.arg(nanFrame.width()).arg(nanFrame.height()).arg(decoder.shownSeconds())));
	QCOMPARE(decoder.shownSeconds(), -1.0);  // nothing was decoded for it

	// The same once a frame is shown: the decode position it reached is kept.
	QVERIFY(reddish(decoder.frameAt(0.3, QSize(40, 40))));
	const double shown = decoder.shownSeconds();
	QVERIFY(qAbs(shown - 0.28) < 0.03);
	QVERIFY2(decoder.frameAt(std::numeric_limits<double>::quiet_NaN(), QSize(40, 40)).isNull(),
		"a NaN time returned a frame");
	QCOMPARE(decoder.shownSeconds(), shown);

	// An infinite time is refused too: no frame lies there, and with an unknown duration an infinite request is the
	// only thing the clamp could not bound.
	const double infinity = std::numeric_limits<double>::infinity();
	QVERIFY2(decoder.frameAt(infinity, QSize(40, 40)).isNull(), "an infinite time returned a frame");
	QVERIFY2(decoder.frameAt(-infinity, QSize(40, 40)).isNull(), "a negative infinite time returned a frame");
	QCOMPARE(decoder.shownSeconds(), shown);

	// A finite time past the end still lands on the last frame, exactly as before - however large the request is.
	QVERIFY(bluish(decoder.frameAt(99.0, QSize(40, 40))));
	QVERIFY(bluish(decoder.frameAt(std::numeric_limits<double>::max(), QSize(40, 40))));
#endif // ZENE_HAVE_FFMPEG
}
void VideoTrackTest::thePumpAnswersOnTheInterfaceThread() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
	VideoFramePump pump;
	QImage got;
	int tag = -1;
	bool onInterfaceThread = false;
	QObject receiver;  // lives on this thread: the answer is queued to it
	connect(&pump, &VideoFramePump::frameReady, &receiver, [&](const QImage& image, double, int t) {
		got = image;
		tag = t;
		onInterfaceThread = QThread::currentThread() == receiver.thread();
	});
	pump.request(m_clip, 0.5, QSize(32, 18), 7);
	QTRY_COMPARE_WITH_TIMEOUT(tag, 7, 10000);
	QVERIFY(onInterfaceThread);
	QVERIFY(reddish(got));
	pump.request(QString(), 0.0, QSize(), 8);  // an empty path closes the file: a null answer
	QTRY_COMPARE_WITH_TIMEOUT(tag, 8, 10000);
	QVERIFY(got.isNull());
}
void VideoTrackTest::thePumpRetriesAPathAfterItsFirstOpenFails() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
	const QString lateClip = m_dir.filePath(QStringLiteral("late-clip.mkv"));
	VideoFramePump pump;
	QImage got;
	int tag = -1;
	QObject receiver;
	connect(&pump, &VideoFramePump::frameReady, &receiver, [&](const QImage& image, double, int t) {
		got = image;
		tag = t;
	});

	pump.request(lateClip, 0.5, QSize(32, 18), 1);
	QTRY_COMPARE_WITH_TIMEOUT(tag, 1, 10000);
	QVERIFY(got.isNull());
#ifdef ZENE_HAVE_FFMPEG
	QVERIFY(videotest::makeClip(lateClip));
#else
	QSKIP("this build has no FFmpeg");
#endif

	pump.request(lateClip, 0.5, QSize(32, 18), 2);
	QTRY_COMPARE_WITH_TIMEOUT(tag, 2, 10000);
	QVERIFY2(!got.isNull() && reddish(got), "same-path request should retry after the file becomes readable");
}
void VideoTrackTest::theArrangerLaneClosesItsDecoderOnDetach() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
	Song* song = Engine::getSong();
	song->clearProject();
	QVERIFY(run(QStringLiteral("video.attach"), {{QStringLiteral("path"), m_clip}}).ok);
	{
		gui::SongEditor editor(song);
		gui::VideoLane lane(&editor);
		auto* pump = lane.findChild<VideoFramePump*>();
		QVERIFY(pump != nullptr);
		QTRY_COMPARE_WITH_TIMEOUT(lane.thumbnailsReady(), gui::VideoLane::Thumbnails, 10000);
		QSignalSpy answers(pump, &VideoFramePump::frameReady);
		QVERIFY(answers.isValid());
		QVERIFY(run(QStringLiteral("video.detach")).ok);
		QTRY_COMPARE_WITH_TIMEOUT(answers.count(), 1, 10000);
		QVERIFY(qvariant_cast<QImage>(answers.takeFirst().at(0)).isNull());
		QVERIFY(lane.isHidden());
	}
	song->clearProject();
}
void VideoTrackTest::theWindowFollowsTheTransport() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
	Engine::getSong()->clearProject();
	QVERIFY(run(QStringLiteral("video.attach"), {{QStringLiteral("path"), m_clip}, {QStringLiteral("offset"), 192}}).ok);
	gui::VideoWindow window(nullptr);
	window.resize(320, 202);
	const tick_t into = VideoReference::instance().tickAt(1.5);  // 1.5 s into the video: its blue second
	// The arrangement's play head, as the arranger's ruler moves it. (transport.seek while stopped moves
	// the stopped mode's timeline, not the song's - logged for 0.5.x, not this test's concern.)
	Engine::getSong()->setPlayPos(into, Song::PlayMode::Song);
	window.follow();
	QTRY_VERIFY_WITH_TIMEOUT(window.frameSeconds() >= 0.0, 10000);
	QVERIFY(qAbs(window.frameSeconds() - 1.5) < 0.05);
	QVERIFY2(window.timecode().startsWith(QStringLiteral("00:00:01:")), qPrintable(window.timecode()));
	QVERIFY(window.status().isEmpty());

	Engine::getSong()->setPlayPos(0, Song::PlayMode::Song);  // before the video's offset
	window.follow();
	QVERIFY2(window.timecode().startsWith(QLatin1Char('-')), qPrintable(window.timecode()));
	QVERIFY(!window.status().isEmpty());
	QVERIFY(run(QStringLiteral("video.detach")).ok);  // the window follows the detach at once (VideoReference::changed)
	QVERIFY(window.timecode().isEmpty());
	Engine::getSong()->clearProject();
}
void VideoTrackTest::aStoppedSeekSynchronizesTransportAndArranger() {
	Song* song = Engine::getSong();
	song->clearProject();
	constexpr int target = 777;
	const ControlResult seek = run(QStringLiteral("transport.seek"), {{QStringLiteral("ticks"), target}});
	QVERIFY2(seek.ok, qPrintable(seek.errorMessage));
	const ControlResult state = run(QStringLiteral("transport.get_state"));
	QVERIFY2(state.ok, qPrintable(state.errorMessage));
	QCOMPARE(state.result.value(QStringLiteral("position_ticks")).toInt(), target);
	QCOMPARE(song->getPlayPos(Song::PlayMode::Song).getTicks(), target);
}
void VideoTrackTest::theFirstFrameAfterPlaybackUsesTheStoppedSeek() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
	Song* song = Engine::getSong();
	song->clearProject();
	QVERIFY(run(QStringLiteral("video.attach"), {{QStringLiteral("path"), m_clip}}).ok);
	const tick_t target = VideoReference::instance().tickAt(1.5);
	const ControlResult seek = run(QStringLiteral("transport.seek"), {{QStringLiteral("ticks"), target}});
	QVERIFY2(seek.ok, qPrintable(seek.errorMessage));

	gui::VideoWindow window(nullptr);
	window.resize(320, 202);
	song->playSong();
	song->togglePause();  // Hold the first playing position while its frame decodes.
	QCOMPARE(song->playMode(), Song::PlayMode::Song);
	QVERIFY(qAbs(song->getPlayPos(Song::PlayMode::Song).getTicks() - target) < 8);
	window.show();
	window.follow();
	QTRY_VERIFY_WITH_TIMEOUT(window.frameSeconds() >= 0.0, 10000);
	QVERIFY(qAbs(window.frameSeconds() - 1.5) < 0.05);
	QVERIFY2(bluish(window.grab().toImage()), "the first frame after playback was not the sought blue frame");

	song->stop();
	song->clearProject();
}
void VideoTrackTest::extractAudioLandsTheSoundOnANewTrackInOneStep() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
	Song* song = Engine::getSong();
	song->clearProject();
	QVERIFY(run(QStringLiteral("video.attach"), {{QStringLiteral("path"), m_clip}, {QStringLiteral("offset"), 192}}).ok);
	const auto tracksBefore = song->tracks().size();
	const QString out = m_dir.filePath(QStringLiteral("extracted.wav"));
	const ControlResult extracted = run(QStringLiteral("video.extract_audio"), {{QStringLiteral("out"), out}});
	QVERIFY2(extracted.ok, qPrintable(extracted.errorMessage));
	QVERIFY(QFileInfo(out).size() > 0);
	QCOMPARE(extracted.result.value(QStringLiteral("sample_rate")).toInt(), videotest::Rate);
	QVERIFY(qAbs(extracted.result.value(QStringLiteral("frames")).toDouble() - 2.0 * videotest::Rate) < 0.05 * videotest::Rate);
	QCOMPARE(song->tracks().size(), tracksBefore + 1);
	const Track* landed = song->tracks().back();
	QCOMPARE(landed->type(), Track::Type::Sample);
	QCOMPARE(landed->getClips().size(), std::size_t{1});
	const auto* clip = dynamic_cast<const SampleClip*>(landed->getClips().front());
	QVERIFY(clip != nullptr);
	QCOMPARE(clip->startPosition().getTicks(), 192);
	QCOMPARE(QFileInfo(clip->sampleFile()).fileName(), QStringLiteral("extracted.wav"));

	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(song->tracks().size(), tracksBefore);
	QVERIFY2(QFileInfo::exists(out), "the undo removed the WAV, which it documents it keeps");
	song->clearProject();
}
void VideoTrackTest::aPartialWavWriteFailsAndRemovesTheFile() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
#if defined(Q_OS_UNIX)
	const QString out = m_dir.filePath(QStringLiteral("partial.wav"));
	VideoAudio audio;
	QString error;
	bool extracted = false;
	{
		ScopedFileSizeLimit limit(4096);
		if (!limit.active()) { QSKIP("could not set a temporary file-size limit"); }
		extracted = extractVideoAudio(m_clip, out, &audio, &error);
	}
	if (extracted)
	{
		QVERIFY(QFileInfo(out).size() > 44);
		QVERIFY(QFileInfo(out).size() <= 4096);
	}
	QVERIFY2(!extracted, "a short WAV write was reported as a successful extraction");
	QVERIFY(!error.isEmpty());
	QVERIFY(!QFileInfo::exists(out));
#else
	QSKIP("file-size limits are unavailable on this platform");
#endif
}
void VideoTrackTest::cancelledDirectExtractionPreservesExistingDestination() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
	const QString out = m_dir.filePath(QStringLiteral("existing.wav"));
	const QByteArray original = "keep this existing file";
	QFile existing(out);
	QVERIFY(existing.open(QIODevice::WriteOnly));
	QCOMPARE(existing.write(original), qint64(original.size()));
	existing.close();

	VideoAudio audio;
	QString error;
	VideoExtractControl control;
	control.cancel.store(true);
	QVERIFY(!extractVideoAudio(m_clip, out, &audio, &error, &control));
	QVERIFY(error.contains(QStringLiteral("cancelled")));

	QFile preserved(out);
	QVERIFY(preserved.open(QIODevice::ReadOnly));
	QCOMPARE(preserved.readAll(), original);

	QVERIFY2(extractVideoAudio(m_clip, out, &audio, &error), qPrintable(error));
	QCOMPARE(audio.path, out);
	QVERIFY(audio.frames > 0);
	QFile completed(out);
	QVERIFY(completed.open(QIODevice::ReadOnly));
	QCOMPARE(completed.read(4), QByteArray("RIFF", 4));
}
void VideoTrackTest::aCancelAfterTheLastFrameCheckStillStopsBeforeTheWavCommits() {
	if (!needClip()) { return; }  // no FFmpeg in this build (the seam never runs), or the clip could not be made
	// cluster new-p15-235: the cancel arrives once every per-frame check has passed (the seam runs after the decode, before the commit)
	const QString out = m_dir.filePath(QStringLiteral("late-cancel.wav"));
	const QByteArray original = "keep this existing file";
	QFile existing(out);
	QVERIFY(existing.open(QIODevice::WriteOnly));
	QCOMPARE(existing.write(original), qint64(original.size()));
	existing.close();
	const QStringList before = QDir(m_dir.path()).entryList(QDir::Files | QDir::NoDotAndDotDot);

	VideoAudio audio;
	QString error;
	VideoExtractControl control;
	control.afterDecode = [&control] { control.cancel.store(true); };
	QVERIFY2(!extractVideoAudio(m_clip, out, &audio, &error, &control), "a cancel before the commit published the WAV");
	QVERIFY2(error.contains(QStringLiteral("cancelled")), qPrintable(error));

	QFile preserved(out);
	QVERIFY(preserved.open(QIODevice::ReadOnly));
	QCOMPARE(preserved.readAll(), original);
	QCOMPARE(QDir(m_dir.path()).entryList(QDir::Files | QDir::NoDotAndDotDot), before);  // no temporary output is left behind
}
void VideoTrackTest::extractAudioInTheBackgroundLandsWhenItCompletes() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
	Song* song = Engine::getSong();
	song->clearProject();
	QVERIFY(run(QStringLiteral("video.attach"), {{QStringLiteral("path"), m_clip}, {QStringLiteral("offset"), 96}}).ok);
	const auto tracksBefore = song->tracks().size();
	const QString out = m_dir.filePath(QStringLiteral("background.wav"));
	const ControlResult started = run(QStringLiteral("video.extract_audio"), {{QStringLiteral("out"), out},
		{QStringLiteral("background"), true}});
	QVERIFY2(started.ok, qPrintable(started.errorMessage));
	QVERIFY(started.result.value(QStringLiteral("background")).toBool());
	const int task = started.result.value(QStringLiteral("task")).toInt(-1);
	QVERIFY(task > 0);
	const auto stateOf = [task] { return taskState(task); };
	QTRY_VERIFY_WITH_TIMEOUT(stateOf() != TaskState::Running, 20000);
	QCOMPARE(stateOf(), TaskState::Done);
	QCOMPARE(song->tracks().size(), tracksBefore + 1);
	const auto* clip = dynamic_cast<const SampleClip*>(song->tracks().back()->getClips().front());
	QVERIFY(clip != nullptr);
	QCOMPARE(clip->startPosition().getTicks(), 96);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(song->tracks().size(), tracksBefore);
	song->clearProject();
}
void VideoTrackTest::completedBackgroundExtractionDisconnectsItsShutdownHook() {
	if (!needClip()) { QSKIP("no FFmpeg in this build, or the test clip could not be made"); }
	auto* app = static_cast<VideoTrackTestApplication*>(QCoreApplication::instance());
	const int receiversBefore = app->aboutToQuitReceivers();
	Song* song = Engine::getSong();
	song->clearProject();
	QVERIFY(run(QStringLiteral("video.attach"), {{QStringLiteral("path"), m_clip}}).ok);
	const QString out = m_dir.filePath(QStringLiteral("quit-hook.wav"));
	const ControlResult started = run(QStringLiteral("video.extract_audio"), {{QStringLiteral("out"), out},
		{QStringLiteral("background"), true}});
	QVERIFY2(started.ok, qPrintable(started.errorMessage));
	const int task = started.result.value(QStringLiteral("task")).toInt(-1);
	QVERIFY(task > 0);
	const auto stateOf = [task] { return taskState(task); };
	QTRY_VERIFY_WITH_TIMEOUT(stateOf() != TaskState::Running, 20000);
	QCOMPARE(stateOf(), TaskState::Done);
	const int receiversAfter = app->aboutToQuitReceivers();
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	song->clearProject();
	QCOMPARE(receiversAfter, receiversBefore);
}
