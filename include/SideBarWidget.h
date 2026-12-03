/*
 * SideBarWidget.h - base-class for all side-bar-widgets
 *
 * Copyright (c) 2004-2009 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_GUI_SIDE_BAR_WIDGET_H
#define LMMS_GUI_SIDE_BAR_WIDGET_H

#include <QPixmap>
#include <QVBoxLayout>
#include <QWidget>

class QPushButton;

namespace lmms::gui
{


class SideBarWidget : public QWidget
{
	Q_OBJECT
public:
	SideBarWidget( const QString & _title, const QPixmap & _icon,
							QWidget * _parent );
	~SideBarWidget() override = default;

	inline const QPixmap & icon() const
	{
		return m_icon;
	}
	inline const QString & title() const
	{
		return m_title;
	}

	//! 0.5.0 shell: drawn inside a Browser panel, which has its own header - no title band,
	//! no close button, the contents filling the widget.
	void setChromeless(bool chromeless);

signals:
	void closeButtonClicked();

protected:
	void paintEvent( QPaintEvent * _pe ) override;
	void resizeEvent( QResizeEvent * _re ) override;
	bool eventFilter(QObject* watched, QEvent* event) override;
	void contextMenuEvent( QContextMenuEvent * ) override
	{
	}

	//! gui-1201: never give the contents less height than their layout needs at their width (its rows
	//! may wrap): where the widget is shorter than that the contents' bottom is clipped, instead of
	//! the layout squeezing its rows into each other. Off by default.
	void keepContentsWhole(bool on);

	QWidget * contentParent()
	{
		return m_contents;
	}

	void addContentWidget( QWidget * _w )
	{
		m_layout->addWidget( _w );
	}

	void addContentLayout( QLayout * _l )
	{
		m_layout->addLayout( _l );
	}

private:
	//! Put the contents where the widget's chrome leaves room (and tall enough, with keepContentsWhole).
	void placeContents();

	QWidget * m_contents;
	QVBoxLayout * m_layout;
	QString m_title;
	QPixmap m_icon;
	QPushButton * m_closeBtn;
	const QSize m_buttonSize;
	bool m_chromeless = false;
	bool m_keepWhole = false;

} ;


} // namespace lmms::gui

#endif // LMMS_GUI_SIDE_BAR_WIDGET_H
