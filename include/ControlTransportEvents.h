/*
 * ControlTransportEvents.h - a subscribed connection is told when the transport starts, stops or pauses
 *                            (the `transport` event), instead of polling transport.get_state (Rune W1).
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
 */

#ifndef LMMS_CONTROL_TRANSPORT_EVENTS_H
#define LMMS_CONTROL_TRANSPORT_EVENTS_H

#include "lmms_export.h"

namespace lmms::control
{

/*! Starts the transport watch, once, on the UI thread: a 50 ms timer compares the song's playing / paused /
 *  recording state and play mode with the last one it saw and, on a change, publishes the interface event
 *  {"event":"transport","state":"playing"|"paused"|"stopped","recording","mode","ticks"} to every subscriber.
 *  The audio thread is never involved: the state is read on the UI thread from the song's own flags, so no
 *  allocation or lock is added to the audio path. Called by events.subscribe. */
LMMS_EXPORT void ensureTransportEvents();

} // namespace lmms::control

#endif // LMMS_CONTROL_TRANSPORT_EVENTS_H
