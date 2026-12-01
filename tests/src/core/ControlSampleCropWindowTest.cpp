/*
 * ControlSampleCropWindowTest.cpp - cluster new-p22-71: the window `sample.crop` counts is the source's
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

/*! Luna's patrol reported that `sample.crop` answers `discarded` as
 *  `size - (sourceOut - sourceIn)` (src/core/ControlCommandsSampleTools.cpp:98) and that a
 *  malformed window from a project file - "a project with an out-of-range SampleWindow is
 *  cropped" - could make that unsigned subtraction wrap. It cannot: the window cannot leave the
 *  source. `SampleClip::setSampleWindow()` clamps through `SampleWindow::clamped()` and rejects an
 *  empty result (src/core/SampleClip.cpp:878-887), `replaceSample()` clamps against the new buffer
 *  (:484-486), `resetWindowToFullBuffer()` writes `full(size)` (:911-914), and those three are
 *  `installWindow()`'s only callers - so `0 <= sourceIn < sourceOut <= size` always holds and the
 *  count is always in `[0, size]`.
 *
 *  These two slots pin that invariant through the product's own save/load path (`saveSettings()`
 *  then `loadSettings()`), which is the path a project file takes, and assert the reply the finding
 *  is about. Neuter the clamp at src/core/SampleClip.cpp:879 and both fail; restore it and both
 *  pass (the negative-control logs are in the cluster report).
 */

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>
#include <QJsonObject>
#include <QString>

#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "SampleClip.h"
#include "SampleWindow.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! A tone clip on a fresh sample track, created through sample.generate itself.
QString makeToneClip()
{
	const ControlResult track = run(QStringLiteral("track.add"),
		QJsonObject{{QStringLiteral("type"), QStringLiteral("sample")}});
	if (!track.ok) { return QString(); }
	const ControlResult generated = run(QStringLiteral("sample.generate"),
		QJsonObject{{QStringLiteral("track"), track.result.value(QStringLiteral("track")).toString()},
			{QStringLiteral("position"), 0}, {QStringLiteral("length"), 480},
			{QStringLiteral("kind"), QStringLiteral("tone")},
			{QStringLiteral("frequency"), 440.0}, {QStringLiteral("amplitude"), 0.8}});
	return generated.ok ? generated.result.value(QStringLiteral("clip")).toString() : QString();
}

//! The clip `id` names and its source length; nullptr (length 0) when it is not a sample clip.
SampleClip* clipOf(const QString& id, f_cnt_t* size)
{
	control::ClipRef ref;
	ControlResult error;
	if (!control::resolveClip(id, &ref, &error)) { return nullptr; }
	auto* clip = dynamic_cast<SampleClip*>(ref.clip);
	if (clip == nullptr) { return nullptr; }
	*size = static_cast<f_cnt_t>(clip->sample().sampleSize());
	return clip;
}

/*! The clip element a project writes for @a clip, with its window replaced by one the source cannot
 *  hold: exactly the malformed file the finding describes, made through the product's own writer so
 *  every other attribute (the audio included) is the real one. */
QDomElement projectClipWithWindow(QDomDocument& doc, SampleClip* clip, f_cnt_t in, f_cnt_t out)
{
	QDomElement element = doc.createElement(SampleClip::classNodeName());
	clip->saveSettings(doc, element);
	element.setAttribute(QStringLiteral("srcin"), QString::number(in));
	element.setAttribute(QStringLiteral("srcout"), QString::number(out));
	return element;
}

} // namespace

class ControlSampleCropWindowTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! A window that ENDS past the source: the clamp makes it {size/2, size}, so crop's reply is
	//! `frames = size/2`, `discarded = size - frames` and the source really is that long. Without the
	//! clamp the window would be {size/2, 4*size} and `discarded` the wrapped ~1.8e19.
	void cropCannotReportMoreFramesThanTheSourceHolds()
	{
		const QString id = makeToneClip();
		QVERIFY(!id.isEmpty());
		f_cnt_t size = 0;
		SampleClip* clip = clipOf(id, &size);
		QVERIFY(clip != nullptr);
		QVERIFY(size > 32);

		QDomDocument doc;
		clip->loadSettings(projectClipWithWindow(doc, clip, size / 2, size * 4));
		QCOMPARE(clip->sampleWindow(), SampleWindow(size / 2, size));

		const ControlResult cropped = run(QStringLiteral("sample.crop"), QJsonObject{{QStringLiteral("clip"), id}});
		QVERIFY2(cropped.ok, qPrintable(cropped.errorMessage));
		const auto frames = static_cast<f_cnt_t>(cropped.result.value(QStringLiteral("frames")).toDouble());
		const double discarded = cropped.result.value(QStringLiteral("discarded")).toDouble();
		QCOMPARE(frames, size / 2);
		QCOMPARE(discarded, static_cast<double>(size - frames));
		QVERIFY2(discarded >= 0.0, "crop's discarded count wrapped past the source it counted");
		QCOMPARE(static_cast<f_cnt_t>(clip->sample().sampleSize()), frames);
	}

	//! The other malformed shape: a window that STARTS past the source. The clamp makes it empty and
	//! `setSampleWindow()` rejects an empty window (invariant I4), so the clip still plays its whole
	//! source and `sample.crop` refuses with the typed "nothing to crop" instead of a count it cannot
	//! derive.
	void aWindowStartingPastTheSourceLeavesTheWholeSourcePlayed()
	{
		const QString id = makeToneClip();
		QVERIFY(!id.isEmpty());
		f_cnt_t size = 0;
		SampleClip* clip = clipOf(id, &size);
		QVERIFY(clip != nullptr);
		QVERIFY(size > 32);

		QDomDocument doc;
		clip->loadSettings(projectClipWithWindow(doc, clip, size * 3, size * 4));
		QCOMPARE(clip->sampleWindow(), SampleWindow::full(size));

		const ControlResult cropped = run(QStringLiteral("sample.crop"), QJsonObject{{QStringLiteral("clip"), id}});
		QCOMPARE(cropped.ok, false);
		QCOMPARE(cropped.errorKind, ControlErrorKind::Refused);
		QVERIFY2(cropped.errorMessage.contains(QStringLiteral("nothing to crop")), qPrintable(cropped.errorMessage));
		QCOMPARE(static_cast<f_cnt_t>(clip->sample().sampleSize()), size);
	}
};

QTEST_GUILESS_MAIN(ControlSampleCropWindowTest)
#include "ControlSampleCropWindowTest.moc"
