/*
 * CarlaKnobCleanupTest.cpp - Carla parameter view cleanup on plug-ins with very many parameters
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

// cluster new-p16-314: CarlaParamsView::clearKnobs() walked the knob vector with a uint16_t index and the
// layouts with int16_t, so a plug-in with 65,536 parameters made the loop never end and one with more than
// 32,767 layout items skipped the spacer removal. clearKnobs() runs the two helpers under test; the stand-in
// types below have the members the helpers use (size()/operator[]/close(), count()/takeAt()/widget()).

#include <QtTest>

#include <cstddef>
#include <stdexcept>
#include <vector>

#include "CarlaKnobCleanup.h"

namespace
{

//! A knob stand-in. A close() count past what one pass over the vector allows means the loop wrapped.
struct FakeKnob
{
	std::size_t* closeCalls;
	std::size_t limit;

	void close()
	{
		if (++*closeCalls > limit) { throw std::runtime_error("close loop did not terminate"); }
	}
};

struct FakeItem
{
	bool isWidget;
	std::size_t* deleted;

	//! Non-null for widget items; never dereferenced by the helper.
	auto widget() -> const void* { return isWidget ? this : nullptr; }

	~FakeItem() { ++*deleted; }
};

struct FakeLayout
{
	std::vector<FakeItem*> items;
	std::vector<FakeItem*> removed;
	std::vector<FakeItem*> removedWidgets; //!< the removed items the helper must leave alive

	auto count() const -> int { return static_cast<int>(items.size()); }

	auto takeAt(int index) -> FakeItem*
	{
		auto* item = items.at(static_cast<std::size_t>(index));
		items.erase(items.begin() + index);
		removed.push_back(item);
		if (item->isWidget) { removedWidgets.push_back(item); }
		return item;
	}
};

} // namespace

class CarlaKnobCleanupTest final : public QObject
{
	Q_OBJECT

private:
	static void closeCount(std::size_t knobCount)
	{
		std::size_t calls = 0;
		std::vector<FakeKnob> storage(knobCount, FakeKnob{&calls, knobCount});
		std::vector<FakeKnob*> knobs;
		knobs.reserve(knobCount);
		for (auto& k : storage) { knobs.push_back(&k); }

		bool threw = false;
		try { lmms::closeAllKnobs(knobs); }
		catch (const std::runtime_error&) { threw = true; }

		QVERIFY2(!threw, "closeAllKnobs looped past the end of the knob vector");
		QCOMPARE(calls, knobCount);
	}

	static void spacersCount(std::size_t itemCount)
	{
		std::size_t deleted = 0;
		FakeLayout layout;
		layout.items.reserve(itemCount);
		// Item 0 stays; the rest alternate widget, spacer so both branches run.
		for (std::size_t i = 0; i < itemCount; ++i) { layout.items.push_back(new FakeItem{i % 2 == 0, &deleted}); }
		const auto spacers = (itemCount - 1) / 2;
		std::size_t widgets = 0;
		for (std::size_t i = 1; i < itemCount; ++i) { widgets += layout.items[i]->isWidget ? 1 : 0; }

		lmms::removeLayoutSpacers(layout);

		QCOMPARE(layout.removed.size(), itemCount - 1);
		QCOMPARE(layout.items.size(), std::size_t{1});
		QCOMPARE(deleted, itemCount - 1 - widgets);
		QCOMPARE(deleted, spacers);

		// Widget items taken out of the layout are owned elsewhere in production; free ours here.
		for (auto* item : layout.removedWidgets) { delete item; }
		for (auto* item : layout.items) { delete item; }
	}

private slots:
	void closesEveryKnobOfAnOrdinaryPlugin() { closeCount(300); }

	void closesEveryKnobOfAPluginWithOneMoreThanUint16Range() { closeCount(65536); }

	void closesEveryKnobBeyondUint16Range() { closeCount(65536 + 17); }

	void removesSpacersOfASmallLayout() { spacersCount(9); }

	void removesSpacersOfALayoutBeyondInt16Range() { spacersCount(40001); }
};

QTEST_GUILESS_MAIN(CarlaKnobCleanupTest)

#include "CarlaKnobCleanupTest.moc"
