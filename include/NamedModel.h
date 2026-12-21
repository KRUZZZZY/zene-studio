/*
 * NamedModel.h - one automatable model with the name the control surface gives it
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio, derived from LMMS (https://lmms.io)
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

#ifndef LMMS_NAMED_MODEL_H
#define LMMS_NAMED_MODEL_H

#include <QString>
#include <QVector>

namespace lmms
{

class AutomatableModel;

/*! A model and the name track.param_* knows it by. The class that owns the models spells the names out, so they are
 *  part of the surface's contract and do not follow a member's order, its display name or the translation. */
struct NamedModel
{
	QString name;
	AutomatableModel* model = nullptr;
};

using NamedModels = QVector<NamedModel>;

//! \a from appended to \a to, each name behind \a prefix ("arp." + "gate").
inline void appendNamedModels(NamedModels* to, const QString& prefix, const NamedModels& from)
{
	for (const NamedModel& named : from) { to->append({prefix + named.name, named.model}); }
}

} // namespace lmms

#endif // LMMS_NAMED_MODEL_H
