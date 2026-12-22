/*
 * ComboBoxMenuLifetimeTest.cpp - the combo box is not used after its menu has deleted it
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

/*! cluster new-p9-13: ComboBox::showMenu() ran the item menu with QMenu::exec(), a nested event loop, and
 *  then cleared its pressed state and repainted on `this`. Choosing an item writes the model, and a panel
 *  that rebuilds itself on that value deletes the combo box - and, with it, the child menu that is running
 *  the loop - before exec() returns, so the work after the menu ran on a destroyed widget.
 *
 *  Held here with the panel that rebuilds itself: an entry chosen on the combo box's real popup deletes the
 *  panel from the model's own valueChanged slot, and showMenu() must come back with the box gone and nothing
 *  to do. The use-after-free is made a fault on the first read of the freed box rather than a lucky crash:
 *  every block this test frees is filled with a byte pattern the moment it is freed (one of the two
 *  sanitizer's jobs, done by hand because the address sanitizer is not available on every lane's box), so
 *  the paint request the old code sent to the dead box dereferences 0x5a5a5a5a5a5a5a5a and the run fails.
 *  The normal path - an entry that only changes the value - is held beside it, so the fix cannot be a menu
 *  that never runs. */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QMenu>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>

#include "ComboBox.h"
#include "ComboBoxModel.h"
#include "Engine.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The byte every freed block is filled with, and how much of it is written: enough to cover the block's
//! own pointers (a QObject's d-pointer is its second word), never more than the block was asked to hold.
constexpr unsigned char freedByte = 0x5A;
constexpr std::size_t freedBytes = 64;

void* allocate(std::size_t size)
{
	if (void* block = std::malloc(size)) { return block; }
	throw std::bad_alloc();
}

} // namespace

void* operator new(std::size_t size)
{
	return allocate(size);
}

void* operator new[](std::size_t size)
{
	return allocate(size);
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
	return std::malloc(size);
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept
{
	return std::malloc(size);
}

//! Poison before release: a read of a freed object lands on 0x5a5a5a5a5a5a5a5a instead of a stale, still
//! mapped pointer - the use-after-free this file exists for is then a fault on every run, not on some.
void operator delete(void* block, std::size_t size) noexcept
{
	if (block != nullptr) { std::memset(block, freedByte, std::min(size, freedBytes)); }
	std::free(block);
}

void operator delete[](void* block, std::size_t size) noexcept
{
	::operator delete(block, size);
}

void operator delete(void* block) noexcept
{
	std::free(block);
}

void operator delete[](void* block) noexcept
{
	std::free(block);
}

void operator delete(void* block, const std::nothrow_t&) noexcept
{
	std::free(block);
}

void operator delete[](void* block, const std::nothrow_t&) noexcept
{
	std::free(block);
}

namespace
{

//! Triggers the entry at @a index on the popup the next showMenu() opens, from inside the nested event loop
//! that popup runs: a zero timer, so it fires on the loop's first turn - the hook is the event loop, not a
//! delay, and the run is the same every time.
void triggerNextMenuEntry(int index)
{
	QTimer::singleShot(0, qApp, [index] {
		auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
		if (menu == nullptr || index >= menu->actions().size()) { return; }
		menu->actions().at(index)->trigger();
		if (QApplication::activePopupWidget() == menu) { menu->close(); }  // a hang would hide the verdict
	});
}

ComboBoxModel* shapeModel()
{
	auto* model = new ComboBoxModel(nullptr, QStringLiteral("Shape"));
	for (const char* item : {"Sine", "Square", "Saw"}) { model->addItem(QString::fromLatin1(item)); }
	return model;
}

} // namespace

class ComboBoxMenuLifetimeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);  // a model needs the engine
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! The normal path: an entry that only changes the value is applied, and the menu closes on its own.
	void choosingAnItemAppliesItAndClosesTheMenu()
	{
		std::unique_ptr<ComboBoxModel> model(shapeModel());
		QWidget host;
		auto* combo = new ComboBox(&host);
		combo->setModel(model.get());
		host.show();

		triggerNextMenuEntry(2);
		combo->showMenu();

		QCOMPARE(model->value(), 2);
		QCOMPARE(model->currentText(), QStringLiteral("Saw"));
		QVERIFY(QApplication::activePopupWidget() == nullptr);
		QVERIFY(combo->isVisible());
	}

	//! The regression: the value that the chosen entry writes deletes the panel, and with it the combo box
	//! and the menu it is running. showMenu() must come back with nothing to do - the old code repainted a
	//! freed widget here.
	void anItemThatDeletesTheComboBoxLeavesShowMenuNothingToTouch()
	{
		std::unique_ptr<ComboBoxModel> model(shapeModel());
		QWidget host;
		auto* panel = new QWidget(&host);
		auto* combo = new ComboBox(panel);
		combo->setModel(model.get());
		host.show();

		bool rebuilt = false;
		QPointer<QWidget> panelGone(panel);
		QObject::connect(model.get(), &ComboBoxModel::dataChanged, panel, [&rebuilt, panel] {
			rebuilt = true;
			delete panel;  // the panel rebuilds itself: the box goes, and the menu running its loop with it
		});

		triggerNextMenuEntry(1);
		combo->showMenu();

		QVERIFY(rebuilt);
		QVERIFY(panelGone.isNull());
		QCOMPARE(model->value(), 1);  // the chosen entry was applied before the panel went
		QVERIFY(QApplication::activePopupWidget() == nullptr);  // and its menu did not outlive it
	}
};

QTEST_MAIN(ComboBoxMenuLifetimeTest)
#include "ComboBoxMenuLifetimeTest.moc"
