/*
 * EnvelopeGraphTest.cpp - the envelope graph toggles a negative amount off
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

#include <QDir>
#include <QImage>
#include <QPainter>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "Engine.h"
#include "EnvelopeAndLfoParameters.h"
#include "EnvelopeAndLfoView.h"
#include "EnvelopeGraph.h"
#include "Graph.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! Convolves {1, 2, 3, 4} with the kernel {2, 0} at the given centre offset, then checks
//! every slot against the expected values (BUG new-p9-162). Each slot is a doubled copy of
//! the input rotated by the offset; a slot that is never written keeps its input value,
//! so a missed write shows up as a mismatch.
void expectConvolve(int centerOffset, const std::array<float, 4>& expected)
{
	constexpr std::array<float, 4> input{1.0f, 2.0f, 3.0f, 4.0f};
	constexpr std::array<float, 2> kernel{2.0f, 0.0f};

	graphModel graph(-1.0f, 1.0f, static_cast<int>(input.size()), nullptr);
	graph.setSamples(input.data());
	graph.convolve(kernel.data(), static_cast<int>(kernel.size()), centerOffset);

	for (std::size_t i = 0; i < expected.size(); i++)
	{
		QCOMPARE(graph.samples()[i], expected[i]);
	}
}

} // namespace

//! The view as it renders now, doubled so the amount indication is readable.
QImage doubledRender(QWidget& widget)
{
	const QImage render = widget.grab().toImage();
	return render.scaled(render.size() * 2, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

//! Saves the view before and after a click side by side, each captioned with the amount its model
//! held at capture time, for the visual record of that click sequence. Only a driver that names a
//! directory in ZENE_ENVELOPE_GRAPH_SHOTS writes a file; a plain ctest run writes nothing, and
//! nothing here depends on the time, on a display or on an event loop.
bool saveAmountPair(const QImage& before, const QString& beforeCaption, const QImage& after,
	const QString& afterCaption, const char* fileName)
{
	const QByteArray directory = qgetenv("ZENE_ENVELOPE_GRAPH_SHOTS");
	if (directory.isEmpty()) { return true; }
	constexpr int captionHeight = 24;
	constexpr int divider = 8;
	QImage pair{before.width() + divider + after.width(),
		std::max(before.height(), after.height()) + captionHeight, QImage::Format_ARGB32};
	pair.fill(QColor{32, 32, 32});
	QPainter painter{&pair};
	painter.drawImage(0, captionHeight, before);
	painter.drawImage(before.width() + divider, captionHeight, after);
	painter.setPen(Qt::white);
	painter.drawText(QRect{6, 0, before.width() - 12, captionHeight}, Qt::AlignLeft | Qt::AlignVCenter,
		beforeCaption);
	painter.drawText(QRect{before.width() + divider + 6, 0, after.width() - 12, captionHeight},
		Qt::AlignLeft | Qt::AlignVCenter, afterCaption);
	painter.end();
	QDir dir{QString::fromLocal8Bit(directory)};
	if (!dir.mkpath(QStringLiteral("."))) { return false; }
	const QString path = dir.filePath(QString::fromLatin1(fileName));
	const bool saved = pair.save(path);
	if (saved) { qInfo("pair saved: %s", qPrintable(path)); }
	return saved;
}

class EnvelopeGraphTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	void leftClickTurnsOffNegativeAmount()
	{
		EnvelopeAndLfoParameters params(0.0f, nullptr);
		EnvelopeGraph graph(nullptr);
		graph.setModel(&params);
		graph.resize(100, 100);
		graph.show();

		params.getAmountModel().setValue(-0.5f);
		QTest::mouseClick(&graph, Qt::LeftButton);
		QCOMPARE(params.getAmountModel().value(), 0.0f);

		QTest::mouseClick(&graph, Qt::LeftButton);
		QCOMPARE(params.getAmountModel().value(), 1.0f);
	}

	// graphModel range: a partially set amount is an enabled amount, so a click turns it
	// full instead of dropping the user's value to zero (BUG new-p21-151). The click is driven
	// on the graph inside the view that hosts it, beside the AMT knob it writes to.
	void leftClickTurnsPartialAmountOnFully()
	{
		EnvelopeAndLfoParameters params(0.0f, nullptr);
		EnvelopeAndLfoView view(nullptr);
		view.setModel(&params);
		view.resize(420, 320);
		view.show();

		auto* graph = view.findChild<EnvelopeGraph*>();
		QVERIFY(graph != nullptr);

		params.getAmountModel().setValue(0.5f);
		const QImage before = doubledRender(view);

		QTest::mouseClick(graph, Qt::LeftButton);
		QCOMPARE(params.getAmountModel().value(), 1.0f);
		const QImage after = doubledRender(view);
		// The view shows the amount: the click has to change what is drawn, not only the model.
		QVERIFY(before != after);
		QVERIFY(saveAmountPair(before, QStringLiteral("Env mod amount = 0.50, before the click"),
			after, QStringLiteral("Env mod amount = 1.00, after the click"),
			"envelope-amount-click.png"));

		// Full is the enabled state, so the next click switches the envelope off again.
		QTest::mouseClick(graph, Qt::LeftButton);
		QCOMPARE(params.getAmountModel().value(), 0.0f);
	}

	// graphModel::convolve: every centre offset, negative ones included, lands inside the samples.
	void convolveZeroOffsetKeepsSamples()
	{
		expectConvolve(0, {2.0f, 4.0f, 6.0f, 8.0f});
	}

	void convolvePositiveOffsetRotatesRight()
	{
		expectConvolve(1, {8.0f, 2.0f, 4.0f, 6.0f});
	}

	void convolveNegativeOffsetRotatesLeft()
	{
		// Slot i moves to (i - 1) mod 4, so the first sample wraps to the end.
		expectConvolve(-1, {4.0f, 6.0f, 8.0f, 2.0f});
	}

	void convolveNegativeOffsetEqualToLengthIsZeroShift()
	{
		expectConvolve(-4, {2.0f, 4.0f, 6.0f, 8.0f});
	}

	void convolveNegativeOffsetBeyondLengthWraps()
	{
		// -5 mod 4 is -1, so this is the same rotation as -1.
		expectConvolve(-5, {4.0f, 6.0f, 8.0f, 2.0f});
	}

	// graphModel range: a reversed pair names the same interval, so the model stores it
	// ordered (BUG new-p9-163). Storing it reversed made std::clamp's precondition fail when
	// setRange trimmed the samples.
	void setRangeStoresReversedBoundsInOrder()
	{
		graphModel graph(-1.0f, 1.0f, 4, nullptr);
		graph.setRange(1.0f, -1.0f);
		QCOMPARE(graph.minValue(), -1.0f);
		QCOMPARE(graph.maxValue(), 1.0f);
	}

	void setRangeTrimsSamplesIntoOrderedRange()
	{
		// The samples start inside [-2, 2]; narrowing to [-1, 1] must trim the two outer ones.
		constexpr std::array<float, 4> input{-2.0f, -0.5f, 0.5f, 2.0f};
		graphModel graph(-2.0f, 2.0f, 4, nullptr);
		graph.setSamples(input.data());
		graph.setRange(1.0f, -1.0f);
		QCOMPARE(graph.samples()[0], -1.0f);
		QCOMPARE(graph.samples()[1], -0.5f);
		QCOMPARE(graph.samples()[2], 0.5f);
		QCOMPARE(graph.samples()[3], 1.0f);
	}

	void constructorStoresReversedBoundsInOrder()
	{
		graphModel graph(1.0f, -1.0f, 4, nullptr);
		QCOMPARE(graph.minValue(), -1.0f);
		QCOMPARE(graph.maxValue(), 1.0f);
	}

	void constructorPreservesOrderedNaNBound()
	{
		const float nan = std::numeric_limits<float>::quiet_NaN();
		graphModel graph(nan, 1.0f, 4, nullptr);
		QVERIFY(std::isnan(graph.minValue()));
		QCOMPARE(graph.maxValue(), 1.0f);
	}

	void setRangeEmitsOnlyForAChangedInterval()
	{
		graphModel graph(-1.0f, 1.0f, 4, nullptr);
		QSignalSpy changes(&graph, &graphModel::rangeChanged);
		graph.setRange(-1.0f, 1.0f);
		graph.setRange(1.0f, -1.0f);  // the same interval, reversed
		QCOMPARE(changes.count(), 0);
		graph.setRange(-2.0f, 2.0f);
		QCOMPARE(changes.count(), 1);
	}

	void setRangeWithOrderedBoundsTrimsSamples()
	{
		constexpr std::array<float, 4> input{-2.0f, -0.5f, 0.5f, 2.0f};
		graphModel graph(-1.0f, 1.0f, 4, nullptr);
		graph.setSamples(input.data());
		graph.setRange(-0.5f, 0.5f);
		QCOMPARE(graph.minValue(), -0.5f);
		QCOMPARE(graph.maxValue(), 0.5f);
		QCOMPARE(graph.samples()[0], -0.5f);
		QCOMPARE(graph.samples()[1], -0.5f);
		QCOMPARE(graph.samples()[2], 0.5f);
		QCOMPARE(graph.samples()[3], 0.5f);
	}

	// graphModel::setLength: a shrink keeps the old tail in storage, so a regrow must zero the
	// re-exposed slots instead of resurfacing stale values (BUG new-p23-104).
	void regrowAfterShrinkZeroesStaleSamples()
	{
		constexpr std::array<float, 4> input{0.25f, -0.5f, 0.75f, -1.0f};
		graphModel graph(-1.0f, 1.0f, 4, nullptr);
		graph.setSamples(input.data());
		graph.setLength(2);
		QCOMPARE(graph.length(), 2);
		QCOMPARE(graph.samples()[0], 0.25f);
		QCOMPARE(graph.samples()[1], -0.5f);
		// Regrow within the old capacity: the slots must not show the stale 0.75f and -1.0f.
		graph.setLength(4);
		QCOMPARE(graph.samples()[2], 0.0f);
		QCOMPARE(graph.samples()[3], 0.0f);
		// Grow beyond the old capacity: the new slots must also be zero.
		graph.setLength(6);
		QCOMPARE(graph.samples()[4], 0.0f);
		QCOMPARE(graph.samples()[5], 0.0f);
	}
};

QTEST_MAIN(EnvelopeGraphTest)
#include "EnvelopeGraphTest.moc"
