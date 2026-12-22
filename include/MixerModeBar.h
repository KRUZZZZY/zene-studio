/*
 * MixerModeBar.h - the bar across the mixer that shows and sets its view, density, filter and modes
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
#ifndef LMMS_GUI_MIXER_MODE_BAR_H
#define LMMS_GUI_MIXER_MODE_BAR_H

#include <QHash>
#include <QJsonValue>
#include <QWidget>

#include "MixerStripInfo.h"
#include "lmms_export.h"

class QButtonGroup;
class QComboBox;
class QMenu;
class QPushButton;
class QSlider;
class QToolButton;

namespace lmms::gui
{

class MixerModeBarLayout;  // MixerModeBarLayout.h: the bar's rows, which wrap when the panel is narrow (gui-1030)

/*! 0.5.0 theme 16 (the mixer reworked around clear modes). One bar across the top of the mixer, always
 *  shown, that says - in words - how the mixer is set and sets it:
 *  - View: Mix | Routing, and Density: Compact | Expanded (independent of each other), and Show: the
 *    channel filter - all through window.mixer_view; and (MX-005) Pick..., the channels its Selected filter shows;
 *  - the modes, each a button naming its state that opens a menu to change it: what the faders drive
 *    (window.mixer_view's sends_on_faders - the banner under the bar says it loudly while they drive
 *    sends), the solo mode (mixer.solo_mode), the listen bus (mixer.listen_mode) and the master's
 *    hardware output and speaker format (the wave 2 Hardware I/O and Surround menus, MixerHardwareMenu.h,
 *    not a copy of them);
 *  - Routing Matrix... (MixerRoutingMatrix.h).
 *  A mode that changes what you hear (sends on the faders, a channel listening) is drawn in the accent
 *  colour as well as named. MixerView::syncWithMixer refreshes it with the strips; a change made here asks
 *  the view to follow at once (changed()). */
class LMMS_EXPORT MixerModeBar : public QWidget
{
	Q_OBJECT
public:
	explicit MixerModeBar(QWidget* parent);

	void refresh(const mixerstripinfo::Context& context);

	//! "mix" / "routing", "compact" / "expanded".
	QPushButton* viewButton(const QString& view) const { return m_viewButtons.value(view); }
	QPushButton* densityButton(const QString& density) const { return m_densityButtons.value(density); }
	QComboBox* filterBox() const { return m_filter; }
	QPushButton* followButton() const { return m_follow; }
	//! Q050-341-port: the crossfader slider (mixer.crossfader's position); moves the channels put
	//! on its sides, and follows a change made elsewhere. nullptr never - built with the bar.
	QSlider* crossfaderSlider() const { return m_crossfader; }
	QToolButton* fadersButton() const { return m_faders; }
	QToolButton* soloButton() const { return m_solo; }
	QToolButton* listenButton() const { return m_listen; }
	QToolButton* masterButton() const { return m_master; }
	//! Q050-227.1: the button naming the mixer's dock layout, whose menu docks and un-docks its regions
	//! through window.mixer_zones.
	QToolButton* zonesButton() const { return m_zones; }
	//! Q050-227.1: fill @a menu with the mixer's dock layout - one submenu per side region with its two
	//! supported sides (the one in force checked), then Reset the Layout. Every entry runs
	//! window.mixer_zones, so the menu and an agent take the same path.
	void fillZones(QMenu* menu);

signals:
	void changed();

private:
	//! A labelled row of exclusive buttons, one per value of window.mixer_view's @a key.
	QHash<QString, QPushButton*> addSegment(MixerModeBarLayout* layout, const QString& label, const char* key,
		const QStringList& values, const QStringList& captions);
	//! A button naming a mode's state (@a hint says what it is) whose menu @a fill builds each time it opens.
	QToolButton* addChip(MixerModeBarLayout* layout, const QString& objectName, const QString& hint, void (MixerModeBar::*fill)(QMenu*));
	void setOption(const QString& key, const QJsonValue& value);
	void fillFaders(QMenu* menu);
	void fillSolo(QMenu* menu);
	void fillListen(QMenu* menu);
	void fillMaster(QMenu* menu);

	void pickSelected();  //!< MX-005
	void refreshChips(const mixerstripinfo::Context& context);

	QHash<QString, QPushButton*> m_viewButtons;
	QHash<QString, QPushButton*> m_densityButtons;
	QComboBox* m_filter = nullptr;
	QPushButton* m_follow = nullptr;  // MX-021: the Selected filter follows the arranger selection
	QToolButton* m_faders = nullptr;
	QToolButton* m_solo = nullptr;
	QToolButton* m_listen = nullptr;
	QToolButton* m_master = nullptr;
	QToolButton* m_zones = nullptr;  //!< Q050-227.1: the dock layout
	QSlider* m_crossfader = nullptr;  //!< Q050-341-port: the crossfader position
	//! Q050-341-port (QA round 3): a drag is in progress, from sliderPressed to sliderReleased.
	//! refresh() must not follow the store while this is set: the view's half-second sync would
	//! snap the handle back mid-drag and the release would commit the stale value. Set from the
	//! slider's own signals, not polled from isSliderDown(), whose state offscreen Qt clears
	//! without a mouse grab - a held drag must survive a refresh regardless of the platform.
	bool m_crossfaderHeld = false;
};

} // namespace lmms::gui

#endif // LMMS_GUI_MIXER_MODE_BAR_H
