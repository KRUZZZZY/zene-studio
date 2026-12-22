/*
 * LinkedModelGroupViewLifetimeTest.cpp - detached control layout item lifetime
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

#include <QtTest>

#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>

#include "AutomatableModel.h"
#include "ControlLayout.h"
#include "Controls.h"
#include "Engine.h"
#include "LinkedModelGroupViews.h"
#include "LinkedModelGroups.h"

namespace allocation_probe
{

constexpr std::size_t freedCapacity = 4096;
std::array<std::atomic<std::uintptr_t>, freedCapacity> freedAddresses{};
std::atomic<std::size_t> freedCount{0};
std::atomic<bool> tracking{false};

void recordFreedAddress(void* address) noexcept
{
	if (tracking.load(std::memory_order_relaxed))
	{
		const auto index = freedCount.fetch_add(1, std::memory_order_relaxed) % freedCapacity;
		freedAddresses[index].store(reinterpret_cast<std::uintptr_t>(address),
			std::memory_order_relaxed);
	}
}

void beginTracking() noexcept
{
	tracking.store(false, std::memory_order_relaxed);
	for (auto& address : freedAddresses) { address.store(0, std::memory_order_relaxed); }
	freedCount.store(0, std::memory_order_relaxed);
	tracking.store(true, std::memory_order_relaxed);
}

void endTracking() noexcept
{
	tracking.store(false, std::memory_order_relaxed);
}

bool wasFreed(std::uintptr_t address) noexcept
{
	for (const auto& freedAddress : freedAddresses)
	{
		if (freedAddress.load(std::memory_order_relaxed) == address) { return true; }
	}
	return false;
}

} // namespace allocation_probe

void* operator new(std::size_t size)
{
	if (void* address = std::malloc(size)) { return address; }
	throw std::bad_alloc();
}

void* operator new[](std::size_t size)
{
	return ::operator new(size);
}

void operator delete(void* address) noexcept
{
	allocation_probe::recordFreedAddress(address);
	std::free(address);
}

void operator delete[](void* address) noexcept
{
	allocation_probe::recordFreedAddress(address);
	std::free(address);
}

void operator delete(void* address, std::size_t) noexcept
{
	::operator delete(address);
}

void operator delete[](void* address, std::size_t) noexcept
{
	::operator delete[](address);
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
	return std::malloc(size);
}

void* operator new[](std::size_t size, const std::nothrow_t& tag) noexcept
{
	return ::operator new(size, tag);
}

void operator delete(void* address, const std::nothrow_t&) noexcept
{
	::operator delete(address);
}

void operator delete[](void* address, const std::nothrow_t&) noexcept
{
	::operator delete[](address);
}

namespace lmms::gui
{

namespace
{

class TestControl final : public Control
{
public:
	QWidget* topWidget() override
	{
		// Sized, labelled stand-in for a real control's widget, so the
		// fixture window renders under the offscreen platform.
		auto* widget = new QWidget;
		widget->setMinimumSize(220, 48);
		auto* layout = new QVBoxLayout(widget);
		auto* label = new QLabel(QStringLiteral("Level (removable)"), widget);
		label->setMinimumSize(220, 24);
		layout->addWidget(label);
		return widget;
	}
	void setText(const QString&) override {}
	void setModel(AutomatableModel*) override {}
	AutomatableModel* model() override { return m_model; }
	AutomatableModelView* modelView() override { return nullptr; }

	AutomatableModel* m_model = nullptr;
};

class TestLinkedModelGroupView final : public LinkedModelGroupView
{
public:
	explicit TestLinkedModelGroupView(LinkedModelGroup* model = nullptr)
		: LinkedModelGroupView(nullptr, model, 1) {}
	using LinkedModelGroupView::addControl;
	using LinkedModelGroupView::removeControl;
};

} // namespace

class LinkedModelGroupViewLifetimeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		lmms::Engine::init(true);
	}

	void cleanupTestCase()
	{
		lmms::Engine::destroy();
	}

	void removingAControlFreesItsDetachedLayoutItem()
	{
		TestLinkedModelGroupView view;
		view.addControl(new TestControl, "control", "control", false);
		auto* layout = static_cast<ControlLayout*>(view.layout());
		QVERIFY(layout != nullptr);
		QLayoutItem* item = layout->itemByString(QStringLiteral("control"));
		QVERIFY(item != nullptr);
		const auto itemAddress = reinterpret_cast<std::uintptr_t>(item);

		allocation_probe::beginTracking();
		view.removeControl(QStringLiteral("control"));
		allocation_probe::endTracking();

		QVERIFY2(allocation_probe::wasFreed(itemAddress),
			"removeControl must delete the detached layout item");
		QVERIFY(layout->itemByString(QStringLiteral("control")) == nullptr);
	}

	void removingAControlWhoseIdDiffersFromItsDisplayNameFreesItsLayoutItem()
	{
		TestLinkedModelGroupView view;
		view.addControl(new TestControl, "control-id", "Control Display", false);
		view.addControl(new TestControl, "other-id", "Other Display", false);
		auto* layout = static_cast<ControlLayout*>(view.layout());
		QVERIFY(layout != nullptr);
		QLayoutItem* item = layout->itemByString(QStringLiteral("Control Display"));
		QVERIFY(item != nullptr);
		const auto itemAddress = reinterpret_cast<std::uintptr_t>(item);

		allocation_probe::beginTracking();
		view.removeControl(QStringLiteral("control-id"));
		allocation_probe::endTracking();

		QVERIFY2(allocation_probe::wasFreed(itemAddress),
			"removeControl must find the layout item by its display name");
		QVERIFY(layout->itemByString(QStringLiteral("Control Display")) == nullptr);
		QVERIFY(layout->itemByString(QStringLiteral("Other Display")) != nullptr);
	}

	void removingAnUnknownControlLeavesTheLayoutAlone()
	{
		TestLinkedModelGroupView view;
		view.addControl(new TestControl, "control-id", "Control Display", false);
		auto* layout = static_cast<ControlLayout*>(view.layout());
		QVERIFY(layout != nullptr);

		view.removeControl(QStringLiteral("missing-id"));
		view.removeControl(QStringLiteral("Control Display"));

		QVERIFY(layout->itemByString(QStringLiteral("Control Display")) != nullptr);
	}

	// new-p9-225: the remove button must not destroy (or remove the model
	// behind) its own widget while its clicked signal / mouse event is
	// still on the stack. A subscriber that removes the view row in
	// response to modelRemoved must run only after the click unwinds.
	void clickingRemoveDoesNotDestroyTheButtonDuringTheClick()
	{
		LinkedModelGroup group(nullptr);
		// Fixture window: the real view plus a title the captures show.
		QWidget window;
		window.setWindowTitle(QStringLiteral("new-p9-225 removable control"));
		window.setMinimumSize(640, 220);
		window.resize(640, 220);
		auto* windowLayout = new QVBoxLayout(&window);
		windowLayout->addWidget(new QLabel(
			QStringLiteral("Removable linked control — click the discard button"), &window));
		TestLinkedModelGroupView view(&group);
		windowLayout->addWidget(&view);
		window.show();
		QVERIFY(QTest::qWaitForWindowExposed(&window));

		auto* model = new FloatModel(0.f, 0.f, 1.f, 0.1f);
		group.addModel(model, QStringLiteral("control"));
		QPointer<FloatModel> watchedModel(model);
		auto* control = new TestControl;
		control->m_model = model;
		view.addControl(control, "control", "Control Display", true);

		// The view row removal a real subscriber would do on modelRemoved.
		QObject::connect(&group, &LinkedModelGroup::modelRemoved, &view,
			[&view](AutomatableModel*) { view.removeControl(QStringLiteral("control")); });

		auto* layout = static_cast<ControlLayout*>(view.layout());
		QVERIFY(layout != nullptr);
		auto* button = view.findChild<QPushButton*>();
		QVERIFY(button != nullptr);
		QPointer<QPushButton> watchedButton(button);

		// Driven interaction, captured: the removable row with its button.
		QCoreApplication::processEvents();
		grabFixture(window, QStringLiteral("new-p9-225-remove-before.png"));

		button->click();

		// Still inside the caller's click(): nothing may be gone yet.
		QVERIFY2(!watchedButton.isNull(),
			"remove button destroyed during its own clicked signal");
		QVERIFY2(!watchedModel.isNull(),
			"control model deleted during the button's clicked signal");
		QCOMPARE(group.modelNum(), std::size_t{1});
		QVERIFY(layout->itemByString(QStringLiteral("Control Display")) != nullptr);

		// Once the event loop turns, the deferred removal runs to completion.
		QCoreApplication::processEvents();
		QVERIFY(watchedButton.isNull());
		QVERIFY(watchedModel.isNull());
		QCOMPARE(group.modelNum(), std::size_t{0});
		QVERIFY(layout->itemByString(QStringLiteral("Control Display")) == nullptr);

		// Resulting state, captured: the row (and its button) are gone.
		QCoreApplication::processEvents();
		grabFixture(window, QStringLiteral("new-p9-225-remove-after.png"));
	}

	// Renders the fixture window to a PNG named in the evidence directory
	// (ZENE_GUI_EVIDENCE_DIR); a no-op in normal test runs.
	static void grabFixture(QWidget& window, const QString& fileName)
	{
		const QByteArray dir = qgetenv("ZENE_GUI_EVIDENCE_DIR");
		if (dir.isEmpty()) { return; }
		const QString path = QString::fromUtf8(dir) + QLatin1Char('/') + fileName;
		QVERIFY(window.grab().save(path, "PNG"));
		qInfo().noquote() << "captured removable-control fixture:" << path;
	}
};

} // namespace lmms::gui

QTEST_MAIN(lmms::gui::LinkedModelGroupViewLifetimeTest)
#include "LinkedModelGroupViewLifetimeTest.moc"
