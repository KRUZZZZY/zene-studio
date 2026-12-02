/*
 * EffectView.cpp - view-component for an effect
 *
 * Copyright (c) 2006-2007 Danny McRae <khjklujn/at/users.sourceforge.net>
 * Copyright (c) 2007-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include <QGraphicsOpacityEffect>
#include <QLayout>
#include <QMouseEvent>
#include <QPushButton>
#include <QPainter>

#include <algorithm>

#include "EffectView.h"
#include "DummyEffect.h"
#include "EffectDeviceMenu.h"
#include "EffectHostingMenu.h"
#include "CaptionMenu.h"
#include "embed.h"
#include "GuiApplication.h"
#include "FontHelper.h"
#include "Knob.h"
#include "LedCheckBox.h"
#include "MainWindow.h"
#include "SubWindow.h"
#include "TempoSyncKnob.h"


namespace lmms::gui
{

namespace
{

// The inherited card draws the effect's name on the strip under its knobs: with the knob it was drawn around
// (the 27 px brightness-26 artwork plus its 10 px label strip) at y 5, the knobs end 42 px down and the name's
// baseline is 54, 12 px under them. The card itself ends 6 px under that baseline, at 60.
constexpr int TITLE_GAP_UNDER_KNOBS = 12;
constexpr int CARD_BELOW_TITLE = 6;

//! The name's baseline: the inherited 54, or lower when the tile's knobs reach further down than the ones the
//! card was drawn for. Accessible mode gives a knob a 44 px target, so its bounds end at 49 and the name has
//! to move down with them instead of being painted across the knobs' own labels.
int titleBaselineFor( int knobBottom )
{
	return std::max( 54, knobBottom + TITLE_GAP_UNDER_KNOBS );
}

//! The card's height: the inherited 60 px, or as tall as the strip the name needs under the knobs.
int cardHeightFor( int knobBottom )
{
	return std::max( EffectView::DEFAULT_HEIGHT, titleBaselineFor( knobBottom ) + CARD_BELOW_TITLE );
}

//! Where this tile's knob bounds end. The W/D and DECAY knobs sit at y 5; how tall they are is the knob's
//! business (font size, label, and in accessible mode the larger target it enforces for itself).
int knobBottomOf( const QWidget* wetDry, const QWidget* autoQuit )
{
	return std::max( wetDry->geometry().bottom(), autoQuit->geometry().bottom() ) + 1;
}

} // namespace


EffectView::EffectView( Effect * _model, QWidget * _parent ) :
	PluginView( _model, _parent ),
	m_bg( embed::getIconPixmap( "effect_plugin" ) ),
	m_subWindow( nullptr ),
	m_controlView(nullptr),
	m_dragging(false)
{
	setFocusPolicy(Qt::StrongFocus);

	// Disable effects that are of type "DummyEffect"
	bool isEnabled = !dynamic_cast<DummyEffect *>( effect() );
	m_bypass = new LedCheckBox( this, "", isEnabled ? LedCheckBox::LedColor::Green : LedCheckBox::LedColor::Red );
	m_bypass->move( 3, 3 );
	m_bypass->setEnabled( isEnabled );
	m_bypass->setToolTip(tr("On/Off"));

	connect(getGUI()->mainWindow(), &MainWindow::periodicUpdate, this, &EffectView::corruptStateUpdate);

	m_wetDry = new Knob(KnobType::Bright26, tr("W/D"), this, Knob::LabelRendering::LegacyFixedFontSize);
	m_wetDry->move( 40 - m_wetDry->width() / 2, 5 );
	m_wetDry->setEnabled( isEnabled );
	m_wetDry->setHintText( tr( "Wet Level:" ), "" );


	m_autoQuit = new TempoSyncKnob(KnobType::Bright26, tr("DECAY"), this, Knob::LabelRendering::LegacyFixedFontSize);
	m_autoQuit->move( 78 - m_autoQuit->width() / 2, 5 );
	m_autoQuit->setEnabled(isEnabled && effect()->autoQuitEnabled());
	m_autoQuit->setHintText( tr( "Time:" ), "ms" );

	// Sized after the knobs above: the name gets the strip under their bounds, and accessible mode's taller
	// targets make that strip (and so the card) taller than the inherited 215 x 60 (paintEvent draws it).
	setFixedSize( EffectView::DEFAULT_WIDTH, cardHeightFor( knobBottomOf( m_wetDry, m_autoQuit ) ) );

	setModel( _model );

	if( effect()->controls()->controlCount() > 0 )
	{
		auto ctls_btn = new QPushButton(tr("Controls"), this);
		QFont f = ctls_btn->font();
		ctls_btn->setFont(adjustedToPixelSize(f, DEFAULT_FONT_SIZE));
		ctls_btn->setGeometry( 150, 14, 50, 20 );
		ctls_btn->setFocusPolicy(Qt::NoFocus);
		connect( ctls_btn, SIGNAL(clicked()),
					this, SLOT(editControls()));

		m_controlView = effect()->controls()->createView();
		if (m_controlView)
		{
			m_subWindow = getGUI()->mainWindow()->addWindowedWidget(m_controlView);
			m_subWindow->setWindowFlag(Qt::WindowMaximizeButtonHint, false);
			m_subWindow->hide();
		}
	}

	m_opacityEffect = new QGraphicsOpacityEffect(this);
	m_opacityEffect->setOpacity(1);
	setGraphicsEffect(m_opacityEffect);

	//move above vst effect view creation
	//setModel( _model );
}




EffectView::~EffectView()
{
	delete m_subWindow;
}




void EffectView::editControls()
{
	if( m_subWindow )
	{
		if (!m_controlView->isVisible())
		{
			m_subWindow->show();
			m_subWindow->raise();
			effect()->controls()->setViewVisible(true); // TODO is this even needed?
		}
		else
		{
			m_subWindow->hide();
			effect()->controls()->setViewVisible( false );
		}
	}
}




void EffectView::moveUp()
{
	emit movedUp(this);
}




void EffectView::moveDown()
{
	emit movedDown(this);
}



void EffectView::deletePlugin()
{
	emit deletedPlugin(this);
}




void EffectView::contextMenuEvent( QContextMenuEvent * )
{
	QPointer<CaptionMenu> contextMenu = new CaptionMenu( model()->displayName(), this );
	contextMenu->addAction( embed::getIconPixmap( "arp_up" ),
						tr( "Move &up" ),
						this, SLOT(moveUp()));
	contextMenu->addAction( embed::getIconPixmap( "arp_down" ),
						tr( "Move &down" ),
						this, SLOT(moveDown()));
	contextMenu->addSeparator();
	contextMenu->addAction( embed::getIconPixmap( "cancel" ),
						tr( "&Remove this plugin" ),
						this, SLOT(deletePlugin()));
	contextMenu->addSeparator();
	// In-process or a separate process, and restart (oop.set_mode / oop.restart).
	addEffectHostingMenu(contextMenu, effect());
	// 0.5.0 L10: insert beside it, copy it or its chain, A/B (EffectDeviceMenu.cpp).
	contextMenu->addSeparator();
	addEffectDeviceMenus(contextMenu, effect());
	contextMenu->exec( QCursor::pos() );
	delete contextMenu;
}



void EffectView::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		m_dragging = true;
		m_opacityEffect->setOpacity(0.3);
		QCursor c(Qt::SizeVerCursor);
		QApplication::setOverrideCursor(c);
		update();
	}
}

void EffectView::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		m_dragging = false;
		m_opacityEffect->setOpacity(1);
		QApplication::restoreOverrideCursor();
		update();
	}
}

void EffectView::mouseMoveEvent(QMouseEvent* event)
{
	if (!m_dragging) { return; }
	if (event->pos().y() < 0)
	{
		moveUp();
	}
	else if (event->pos().y() > height())
	{
		moveDown();
	}
}



void EffectView::paintEvent( QPaintEvent * )
{
	QPainter p( this );
	// The artwork is the inherited 214 x 57 card. The tile is taller than its inherited 60 only when accessible
	// mode's knob targets need the room, and then the card is drawn over the strip the name sits on.
	if( height() == DEFAULT_HEIGHT )
	{
		p.drawPixmap( 0, 0, m_bg );
	}
	else
	{
		p.setRenderHint( QPainter::SmoothPixmapTransform );
		p.drawPixmap( rect(), m_bg );
	}

	QFont f = adjustedToPixelSize(font(), DEFAULT_FONT_SIZE);
	f.setBold( true );
	p.setFont( f );

	const int titleBaseline = titleBaselineFor( knobBottomOf( m_wetDry, m_autoQuit ) );
	QString elidedText = p.fontMetrics().elidedText( model()->displayName(), Qt::ElideRight, width() - 22 );

	p.setPen( palette().shadow().color() );
	p.drawText( 6, titleBaseline + 1, elidedText );
	p.setPen( palette().text().color() );
	p.drawText( 5, titleBaseline, elidedText );
}




void EffectView::modelChanged()
{
	m_bypass->setModel( &effect()->m_enabledModel );
	m_wetDry->setModel( &effect()->m_wetDryModel );
	m_autoQuit->setModel( &effect()->m_autoQuitModel );
}

void EffectView::corruptStateUpdate()
{
	if (dynamic_cast<DummyEffect*>(effect())) { return; }

	if (effect()->isCorrupted())
	{
		m_bypass->setLedColor(LedCheckBox::LedColor::Red);
		m_bypass->setToolTip(tr("Corrupted audio detected: muting affected channels"));
	}
	else
	{
		m_bypass->setLedColor(LedCheckBox::LedColor::Green);
		m_bypass->setToolTip(tr("On/Off"));
	}
}

} // namespace lmms::gui
