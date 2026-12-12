/*
 * ArrangerTimelineTest.cpp - the arranger's ruler lanes, anchored zoom, drag preview and lock badges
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

void ArrangerTimelineTest::aZoomSpanAtTheLastTickIsOneTickWide() {
	IntModel* model = m_editor->zoomingModel();
	QScrollBar* scrollbar = m_editor->horizontalScroll();
	clipAt(m_track, 40 * Bar, Bar);  // a song the arranger can scroll across
	QCoreApplication::processEvents();
	QVERIFY2(scrollbar->maximum() > 20 * Bar,
		qPrintable(QStringLiteral("nothing to scroll: the scroll bar's maximum is %1").arg(scrollbar->maximum())));

	// An empty span away from the end fills the width with one tick: the tightest zoom in, scrolled to its start.
	QVERIFY(run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("pixels_per_bar"), 4}}).ok);
	const ControlResult empty = run(QStringLiteral("arrangement.zoom"),
		{{QStringLiteral("start"), 2 * Bar}, {QStringLiteral("end"), 2 * Bar}});
	QVERIFY2(empty.ok, qPrintable(empty.errorMessage));
	QCOMPARE(model->value(), model->maxValue());
	QCOMPARE(scrollbar->value(), 2 * Bar);

	// A 20-bar span away from the end, for the same span at the end to be compared with. Both are fitted from
	// the same extent - the one init() leaves - so the width they fill is the same.
	QVERIFY(run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("pixels_per_bar"), 40}, {QStringLiteral("anchor"), QStringLiteral("start")}}).ok);
	QVERIFY(run(QStringLiteral("arrangement.scroll"), {{QStringLiteral("position"), 0}}).ok);
	const ControlResult inside = run(QStringLiteral("arrangement.zoom"),
		{{QStringLiteral("start"), 4 * Bar}, {QStringLiteral("end"), 24 * Bar}});
	QVERIFY2(inside.ok, qPrintable(inside.errorMessage));
	const int fitted = model->value();
	QVERIFY2(fitted > model->minValue(), "a 20-bar span did not zoom in at all");

	// The same span ending on the last tick is still its own width: the wider end does not collapse it.
	const tick_t last = std::numeric_limits<tick_t>::max();
	QVERIFY(run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("pixels_per_bar"), 40}, {QStringLiteral("anchor"), QStringLiteral("start")}}).ok);
	QVERIFY(run(QStringLiteral("arrangement.scroll"), {{QStringLiteral("position"), 0}}).ok);
	const ControlResult atTheEnd = run(QStringLiteral("arrangement.zoom"),
		{{QStringLiteral("start"), last - 20 * Bar}, {QStringLiteral("end"), last}});
	QVERIFY2(atTheEnd.ok, qPrintable(atTheEnd.errorMessage));
	QCOMPARE(model->value(), fitted);
	QCOMPARE(scrollbar->value(), scrollbar->maximum());

	// And an empty span right at the last tick: one tick wide as well, with its end past the last tick.
	QVERIFY(run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("pixels_per_bar"), 4}}).ok);
	QCOMPARE(model->value(), model->minValue());
	const ControlResult pastTheEnd = run(QStringLiteral("arrangement.zoom"),
		{{QStringLiteral("start"), last}, {QStringLiteral("end"), last}});
	QVERIFY2(pastTheEnd.ok, qPrintable(pastTheEnd.errorMessage));
	QCOMPARE(pastTheEnd.result.value(QStringLiteral("zoom")).toInt(), model->maxValue());
	QCOMPARE(model->value(), model->maxValue());
	QCOMPARE(scrollbar->value(), scrollbar->maximum());
}
