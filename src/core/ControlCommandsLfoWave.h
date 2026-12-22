/*
 * ControlCommandsLfoWave.h - the file of an LFO's user wave, for the rows that show its wave knob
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

#ifndef LMMS_CONTROL_COMMANDS_LFO_WAVE_H
#define LMMS_CONTROL_COMMANDS_LFO_WAVE_H

#include <QString>

namespace lmms
{

class AutomatableModel;

//! The absolute path of the user wave of the LFO that @a wave, a wave-shape knob, belongs to; empty when none is chosen.
QString lfoWaveFile(const AutomatableModel* wave);

} // namespace lmms

#endif // LMMS_CONTROL_COMMANDS_LFO_WAVE_H
