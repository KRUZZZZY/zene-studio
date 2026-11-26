/*
 * CarlaKnobCleanup.h - clearing the Carla parameter view's knobs and layout spacers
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

#ifndef LMMS_CARLA_KNOB_CLEANUP_H
#define LMMS_CARLA_KNOB_CLEANUP_H

#include <cstddef>

namespace lmms
{

//! Closes every knob of @a knobs (a vector of pointers to widgets).
/*! The index is a std::size_t: a uint16_t index wraps at 65,536 knobs and the loop never ends. */
template<typename Knobs>
void closeAllKnobs(const Knobs& knobs)
{
	for (std::size_t i = 0; i < knobs.size(); ++i)
	{
		knobs[i]->close();
	}
}

//! Takes every item except item 0 out of @a layout and deletes the ones that are not widgets (spacers).
/*! The index is an int like QLayout::count(); an int16_t wraps past 32,767 items. */
template<typename Layout>
void removeLayoutSpacers(Layout& layout)
{
	for (int i = layout.count() - 1; i > 0; i--)
	{
		auto item = layout.takeAt(i);
		if (item->widget()) { continue; }
		delete item;
	}
}

} // namespace lmms

#endif // LMMS_CARLA_KNOB_CLEANUP_H
