/*
 * carlapatchbay.cpp - Carla for LMMS (Patchbay)
 *
 * Copyright (C) 2014-2018 Filipe Coelho <falktx@falktx.com>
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

#include "Carla.h"

#include "embed.h"
#include "plugin_export.h"
#include "InstrumentTrack.h"

namespace lmms
{


extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT carlapatchbay_plugin_descriptor =
{
    LMMS_STRINGIFY( PLUGIN_NAME ),
    "Carla Patchbay",
    QT_TRANSLATE_NOOP( "PluginBrowser",
                       "Carla Patchbay Instrument" ),
    "falkTX <falktx/at/falktx.com>",
    CARLA_VERSION_HEX,
    Plugin::Type::Instrument,
    new PluginPixmapLoader( "logo" ),
    nullptr,
    nullptr,
} ;

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* m, void*)
{
    // No Carla runtime: the build's weak stand-in library answers nullptr for the native plug-in, and the
    // constructor called through it (a null dereference - the engine died, exit -11). Plugin::instantiate
    // turns nullptr into the placeholder instrument, as plugins/CarlaVst2 relies on.
    if (carla_get_native_patchbay_plugin() == nullptr)
    {
        qWarning("%s: the Carla runtime is not installed, so there is nothing to host", carlapatchbay_plugin_descriptor.displayName);
        return nullptr;
    }
    return new CarlaInstrument(static_cast<InstrumentTrack*>(m), &carlapatchbay_plugin_descriptor, true);
}

}


} // namespace lmms