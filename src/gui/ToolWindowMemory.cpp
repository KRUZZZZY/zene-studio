/*
 * ToolWindowMemory.cpp - tool windows open where the user last left them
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

#include "ToolWindowMemory.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QEvent>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QPointer>
#include <QScreen>
#include <QWidget>

#include "ConfigManager.h"
#include "ControllerRackView.h"
#include "GuiApplication.h"
#include "MicrotunerConfig.h"
#include "PianoRoll.h"
#include "ProjectNotes.h"

namespace lmms::gui::toolwindows
{

namespace
{

const QString kSection = QStringLiteral("ui");
const QString kKey = QStringLiteral("tools.geometry");
const char* const kWatcherName = "zeneToolGeometry";
//! Room kept above a placed window for its title bar, which lies outside the geometry a window reports.
constexpr int kTitleRoom = 32;

void store(const QString& key, const QWidget* window)
{
	QJsonObject all = remembered();
	const QRect g = window->geometry();
	const QScreen* screen = window->screen();
	all.insert(key, QJsonObject{{QStringLiteral("screen"), screen != nullptr ? screen->name() : QString()},
		{QStringLiteral("x"), g.x()}, {QStringLiteral("y"), g.y()},
		{QStringLiteral("width"), g.width()}, {QStringLiteral("height"), g.height()}});
	ConfigManager::inst()->setValue(kSection, kKey, QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
}

//! Keeps a tool window's place: a move or a resize of the shown window, not maximised, is remembered.
//! The watcher follows the content's actual top-level window (new-p10-430): it is installed on the
//! content (for its ParentChange, so reparenting into a window wrapper moves it) and on the content's
//! current window() (for Move/Resize). Normally the content is its own window, so both are the same
//! widget and one filter does both jobs. Gating on the watched widget being a window silently stored
//! nothing once a tool lived inside a wrapper; observing window() stores the wrapper's geometry.
class Watcher : public QObject
{
public:
	Watcher(QString key, QWidget* content) : QObject(content), m_key(std::move(key)), m_content(content)
	{
		setObjectName(QLatin1String(kWatcherName));
		m_window = content->window();
		if (m_window != nullptr && m_window != content) { m_window->installEventFilter(this); }
	}

protected:
	bool eventFilter(QObject* watched, QEvent* event) override
	{
		const QEvent::Type type = event->type();
		if (type == QEvent::ParentChange && watched == m_content.data())
		{
			followWindow();
		}
		else if (type == QEvent::Move || type == QEvent::Resize)
		{
			const auto* window = static_cast<QWidget*>(watched)->window();  // m_content's window, or itself
			const bool normal = (window->windowState() & (Qt::WindowMaximized | Qt::WindowMinimized | Qt::WindowFullScreen)) == 0;
			if (window->isWindow() && window->isVisible() && normal) { store(m_key, window); }
		}
		return QObject::eventFilter(watched, event);
	}

private:
	//! Move the filter to the content's window after a reparenting: off the old window (if any),
	//! on the new one (unless it is the content itself, which already carries the filter).
	void followWindow()
	{
		if (m_window.data() != nullptr && m_window.data() != m_content.data())
		{
			m_window.data()->removeEventFilter(this);
		}
		m_window = m_content.data() != nullptr ? m_content.data()->window() : nullptr;
		if (m_window.data() != nullptr && m_window.data() != m_content.data())
		{
			m_window.data()->installEventFilter(this);
		}
	}

	QString m_key;
	QPointer<QWidget> m_content;
	QPointer<QWidget> m_window;
};

} // namespace

const QScreen* screenFor(const QString& name, const QPoint& centre)
{
	const QList<QScreen*> screens = QGuiApplication::screens();
	for (const QScreen* screen : screens)
	{
		if (screen->name() == name) { return screen; }
	}
	const QScreen* under = QGuiApplication::screenAt(centre);
	if (under != nullptr) { return under; }
	// The saved screen is gone and no screen holds the centre: the connected screen NEAREST where the window was,
	// so a tool left on a monitor that was unplugged opens beside it instead of on the primary one (the contract
	// ToolWindowMemory.h and MainWindowGeometry.h state). The primary answers only when no screen is left.
	const QScreen* nearest = nullptr;
	double nearestDistance = 0.0;
	for (const QScreen* screen : screens)
	{
		const QRect area = screen->geometry();
		// qint64: a corrupt saved coordinate at the end of int's range must not overflow the gap.
		const qint64 dx = std::max<qint64>({static_cast<qint64>(area.left()) - centre.x(),
			static_cast<qint64>(centre.x()) - area.right(), 0});
		const qint64 dy = std::max<qint64>({static_cast<qint64>(area.top()) - centre.y(),
			static_cast<qint64>(centre.y()) - area.bottom(), 0});
		const double distance = std::hypot(static_cast<double>(dx), static_cast<double>(dy));
		if (nearest == nullptr || distance < nearestDistance)
		{
			nearest = screen;
			nearestDistance = distance;
		}
	}
	return nearest != nullptr ? nearest : QGuiApplication::primaryScreen();
}

QString keyOf(const QWidget* content)
{
	GuiApplication* gui = getGUI();
	if (content == nullptr || gui == nullptr) { return {}; }
	if (content == gui->getControllerRackView()) { return QStringLiteral("controller_rack"); }
	if (content == gui->getProjectNotes()) { return QStringLiteral("project_notes"); }
	if (content == gui->getMicrotunerConfig()) { return QStringLiteral("microtuner"); }
	if (content == gui->pianoRoll()) { return QStringLiteral("classic_piano_roll"); }
	return {};
}

QJsonObject remembered()
{
	return QJsonDocument::fromJson(ConfigManager::inst()->value(kSection, kKey).toUtf8()).object();
}

QRect fitted(const QRect& saved, const QRect& area)
{
	if (area.isEmpty()) { return saved; }
	QRect out(saved.topLeft(), saved.size().boundedTo(area.size()));
	out.moveLeft(std::clamp(out.left(), area.left(), area.right() + 1 - out.width()));
	out.moveTop(std::clamp(out.top(), area.top(), area.bottom() + 1 - out.height()));
	return out;
}

bool placeRemembered(QWidget* content)
{
	const QString key = keyOf(content);
	const QJsonObject saved = key.isEmpty() ? QJsonObject() : remembered().value(key).toObject();
	const QRect rect(saved.value(QStringLiteral("x")).toInt(), saved.value(QStringLiteral("y")).toInt(),
		saved.value(QStringLiteral("width")).toInt(), saved.value(QStringLiteral("height")).toInt());
	if (saved.isEmpty() || rect.width() < 1 || rect.height() < 1) { return false; }
	const QScreen* screen = screenFor(saved.value(QStringLiteral("screen")).toString(), rect.center());
	const QRect area = screen != nullptr ? screen->availableGeometry().adjusted(0, kTitleRoom, 0, 0) : QRect();
	content->setGeometry(fitted(rect, area));
	return true;
}

void remember(QWidget* content)
{
	if (content == nullptr)
	{
		return;
	}
	const QString key = keyOf(content);
	// Once per content: the watcher is the content's direct child named kWatcherName, whether it
	// currently filters the content, its window, or both (Watcher installs itself on both).
	if (key.isEmpty()
		|| content->findChild<QObject*>(QLatin1String(kWatcherName), Qt::FindDirectChildrenOnly) != nullptr)
	{
		return;
	}
	auto* watcher = new Watcher(key, content);
	content->installEventFilter(watcher);
}

} // namespace lmms::gui::toolwindows
