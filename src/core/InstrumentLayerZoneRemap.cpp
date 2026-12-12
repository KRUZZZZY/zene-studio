/*
 * InstrumentLayerZoneRemap.cpp - rename saved layer-zone chains to the slots the layers loaded into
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

#include "InstrumentLayerZoneRemap.h"

namespace lmms
{

QDomDocument zonesWithLoadedChains(const QDomElement& layers, const std::vector<int>& slotOf)
{
	QDomDocument doc;
	QDomElement out = doc.createElement(QStringLiteral("layers"));
	doc.appendChild(out);
	for (QDomElement zone = layers.firstChildElement(QStringLiteral("zone")); !zone.isNull();
		zone = zone.nextSiblingElement(QStringLiteral("zone")))
	{
		QDomElement copy = doc.importNode(zone, true).toElement();
		bool isNumber = false;
		const int chain = zone.attribute(QStringLiteral("chain")).toInt(&isNumber);
		if (isNumber && chain >= 1)
		{
			const auto saved = static_cast<std::size_t>(chain);
			const int slot = saved <= slotOf.size() ? slotOf[saved - 1] : 0;
			if (slot == 0) { continue; }
			copy.setAttribute(QStringLiteral("chain"), slot);
		}
		out.appendChild(copy);
	}
	return doc;
}

} // namespace lmms
