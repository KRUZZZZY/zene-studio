/*
 * InstrumentLayerZoneRemap.h - rename saved layer-zone chains to the slots the layers loaded into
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

#ifndef LMMS_INSTRUMENT_LAYER_ZONE_REMAP_H
#define LMMS_INSTRUMENT_LAYER_ZONE_REMAP_H

#include <vector>

#include <QDomDocument>
#include <QDomElement>

#include "lmms_export.h"

namespace lmms
{

//! The saved <zone> elements of @a layers, copied into a new document's <layers> element with each chain renamed to
//! the slot its layer was loaded into. @a slotOf holds, for each saved <layer> entry in order, the slot it got (0 when
//! the entry was skipped): a zone that names a skipped entry goes with it. Chain 0 (the base instrument) and values
//! that are not numbers are kept as saved, for the zone validation to judge.
LMMS_EXPORT QDomDocument zonesWithLoadedChains(const QDomElement& layers, const std::vector<int>& slotOf);

} // namespace lmms

#endif // LMMS_INSTRUMENT_LAYER_ZONE_REMAP_H
