/*
 * LadspaBase.h - basic declarations concerning LADSPA
 *
 * Copyright (c) 2006-2007 Danny McRae <khjklujn/at/users.sourceforge.net>
 * Copyright (c) 2006-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_LADSPA_BASE_H
#define LMMS_LADSPA_BASE_H

#include <cmath>
#include <limits>

#include <QRegularExpression>

#include "LadspaManager.h"
#include "Plugin.h"

namespace lmms
{


class LadspaControl;

enum class BufferRate {
	ChannelIn,
	ChannelOut,
	AudioRateInput,
	AudioRateOutput,
	ControlRateInput,
	ControlRateOutput
};

enum class BufferDataType { Toggled, Enum, Integer, Floating, Time, None };

//! Number of control ports summed over every processor. Not ch_cnt_t: a plugin with
//! 65536 control ports would otherwise read back as 0.
using control_count_t = int;

//! Port count to control count, without narrowing the value on the way.
inline control_count_t controlCountOf( qsizetype _portCount )
{
	return static_cast<control_count_t>( _portCount );
}

//! LADSPA integer-port datum to int, without undefined behaviour: a plugin
//! hint (or a setValue caller) may supply NaN or a magnitude outside the int
//! range, and a float-to-int conversion of either is UB. NaN becomes 0 and
//! out-of-range values (+/-infinity included) clamp to the int ends; the
//! model then clamps the result into the port's own range as before.
inline int ladspaDataToInt( LADSPA_Data _value )
{
	if( std::isnan( _value ) )
	{
		return 0;
	}
	if( _value >= 2147483648.0f )
	{
		return std::numeric_limits<int>::max();
	}
	if( _value <= -2147483648.0f )
	{
		return std::numeric_limits<int>::min();
	}
	return static_cast<int>( _value );
}

//! This struct is used to hold port descriptions internally
//! which where received from the ladspa plugin
struct port_desc_t
{
	QString name;
	ch_cnt_t proc;
	uint16_t port_id;
	uint16_t control_id;
	BufferRate rate;
	BufferDataType data_type;
	float scale;
	LADSPA_Data max;
	LADSPA_Data min;
	LADSPA_Data def;
	LADSPA_Data value;
	//! This is true iff ladspa suggests logscale
	//! Note however that the model can still decide to use a linear scale
	bool suggests_logscale;
	LADSPA_Data* buffer;
	LadspaControl* control;
};

inline Plugin::Descriptor::SubPluginFeatures::Key ladspaKeyToSubPluginKey(
						const Plugin::Descriptor * _desc,
						const QString & _name,
						const ladspa_key_t & _key )
{
	Plugin::Descriptor::SubPluginFeatures::Key::AttributeMap m;
	QString file = _key.first;
	m["file"] = file.remove(QRegularExpression("\\.so$")).remove(QRegularExpression("\\.dll$"));
	m["plugin"] = _key.second;
	return Plugin::Descriptor::SubPluginFeatures::Key( _desc, _name, m );
}


} // namespace lmms

#endif // LMMS_LADSPA_BASE_H
