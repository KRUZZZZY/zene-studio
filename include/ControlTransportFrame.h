/*
 * ControlTransportFrame.h - the play head as one frame of telemetry reads it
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
 */

#ifndef LMMS_CONTROL_TRANSPORT_FRAME_H
#define LMMS_CONTROL_TRANSPORT_FRAME_H

#include <QJsonObject>

#include "lmms_export.h"

namespace lmms
{

//! Q050-519: playing, paused, position_ticks, the sub-tick `position` and tempo - the transport fields
//! transport.get_state and mixer.meters both report, read once so the two cannot disagree in shape.
LMMS_EXPORT QJsonObject controlTransportFrame();

//! The play head between ticks: \p ticks plus the part of the current tick already played, from the
//! frames into it (\p frameOffset) and the frames a tick lasts. Always in [ticks, ticks + 1): the two
//! inputs are read from the audio thread's state without a lock, so an offset caught mid-update is
//! clamped rather than allowed to put the play head in the next tick or behind this one.
LMMS_EXPORT double controlSubTickPosition(qint64 ticks, double frameOffset, double framesPerTick);

} // namespace lmms

#endif // LMMS_CONTROL_TRANSPORT_FRAME_H
