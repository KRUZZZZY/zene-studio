/*
 * PluginBrowser.h - include file for PluginBrowser
 *
 * Copyright (c) 2005-2009 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_GUI_PLUGIN_BROWSER_H
#define LMMS_GUI_PLUGIN_BROWSER_H

#include <QPixmap>
#include <QPoint>

#include "SideBarWidget.h"
#include "Plugin.h"

class QTreeWidget;

namespace lmms::gui
{

class PluginBrowser : public SideBarWidget
{
	Q_OBJECT
public:
	PluginBrowser( QWidget * _parent );
	~PluginBrowser() override = default;

protected:
	/*!
	 * The plugin tree is built the first time the tab is actually shown, not
	 * when it is constructed: a session that never opens the browser never
	 * pays for plugin discovery. See docs/PLUGIN-SCAN-CACHE.md.
	 */
	void showEvent( QShowEvent * event ) override;

private slots:
	void onFilterChanged( const QString & filter );

private:
	void addPlugins();
	//! addPlugins() again after an organiser change, keeping the search, the roots' expansion, the scroll position and the current row.
	void rebuildKeepingView();
	//! Rebuild on the next event-loop turn, or after the active row context menu closes (see m_contextMenusActive).
	void scheduleRebuild();
	void contextMenuOpened();
	void contextMenuClosed();
	void updateRootVisibility( int index );
	void updateRootVisibilities();

	QWidget * m_view;
	QTreeWidget * m_descTree;
	bool m_pluginsAdded = false;
	QString m_filter;  //!< the search text, applied again when the tree is rebuilt
	//! Row context menus currently inside QMenu::exec() (a nested event loop): a rebuild would clear the
	//! tree and delete the row - and the stack menu it owns - under its own contextMenuEvent(), so it waits.
	int m_contextMenusActive = 0;
	bool m_rebuildPending = false;  //!< an organiser change arrived while a menu was active
	bool m_rebuildScheduled = false;  //!< a zero-delay rebuild timer is already posted
};


class PluginDescWidget : public QWidget
{
	Q_OBJECT
public:
	using PluginKey = Plugin::Descriptor::SubPluginFeatures::Key;
	PluginDescWidget( const PluginKey & _pk, QWidget * _parent );
	QString name() const;
	//! The row's stable organiser key (cluster new-p8-187: the browser rebuild restores the current row by it).
	QString organiserKey() const;
	//! 0.5.0 theme 12: what the row says beside the name, in words - "Instrument · LV2", "· Favourite" for a favourite.
	QString details() const { return m_details; }
	void openInNewInstrumentTrack(QString value);
	//! 0.5.0 theme 3: what Enter on the row does - the instrument (with its sub-plugin key) on a new track.
	void openInNewTrack();
	//! 0.5.0 theme 3: the row is the tree's current one (the one Enter loads), drawn highlighted.
	void setCurrent(bool current);

signals:
	//! 0.5.0 L10 (MX-166): the plug-in was marked a favourite, hidden or filed (the browser redraws).
	void organised();
	//! The row's context menu is about to run in its nested exec() loop...
	//! ...and has returned. The browser defers its rebuild between the two (see PluginBrowser).
	void contextMenuOpened();
	void contextMenuClosed();

protected:
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	void enterEvent(QEnterEvent* event) override;
#else
	void enterEvent(QEvent* event) override;
#endif
	void leaveEvent( QEvent * _e ) override;
	void mousePressEvent( QMouseEvent * _me ) override;
	void mouseMoveEvent( QMouseEvent * _me ) override;
	void mouseReleaseEvent( QMouseEvent * _me ) override;
	//! A double click on the row loads its instrument on a new track, as Enter on the tree's current row does.
	void mouseDoubleClickEvent( QMouseEvent * _me ) override;
	void paintEvent( QPaintEvent * _pe ) override;
	void contextMenuEvent(QContextMenuEvent* e) override;

private:
	constexpr static int DEFAULT_HEIGHT{24};

	PluginKey m_pluginKey;
	QPixmap m_logo;
	QString m_details;
	QPoint m_pressPos;  //!< where the left press landed: the point the drag must move away from
	bool m_leftPressed = false;

	bool m_mouseOver;
	bool m_current = false;
};


} // namespace lmms::gui

#endif // LMMS_GUI_PLUGIN_BROWSER_H
