/*
 * ControlParameterSlots.cpp - the stable parameter slots the indexed plugin.* / dsp.*
 *                             commands address (cluster new-p14-118).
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

#include "ControlDeviceSupport.h"

#include <QHash>
#include <QMutex>
#include <QPointer>
#include <QStringList>

#include <unordered_map>

#include "AutomatableModel.h"
#include "Instrument.h"
#include "LinkedModelGroups.h"

namespace lmms
{

namespace
{

/*! One device's parameter slots at the control layer (cluster new-p14-118).
 *
 *  plugin.param_get/param_set, dsp.get_state, plugin.param.search and automation.list address a
 *  parameter by an index that is read in one reply and used in a later one, so the index must keep
 *  naming the same model. The list used to be rebuilt per call: a parameter destroyed on the device
 *  pulled every later parameter one index down, and a parameter the device gained was inserted
 *  before the linked-model-group ports appended below, moving every port.
 *
 *  This is that list once per device and it only ever grows. A model seen for the first time - the
 *  instrument's own parameters in slot order, then the ports its LinkedModelGroups publish - is
 *  appended, so no index an earlier reply named ever moves. A destroyed parameter leaves its own
 *  slot empty (index reserved, model null, refused by index), and a parameter the device gains later
 *  takes the next free index, after the ports. Every caller is on the control or GUI thread: the
 *  accessors walk the QObject tree and allocate, so they are never audio-thread calls.
 */
struct DeviceParameterSlots
{
	QList<QPointer<AutomatableModel>> models;
	//! Slot of each live model, so re-reading the device costs one lookup per model.
	QHash<const AutomatableModel*, int> slotOf;
	//! Whether the device's destruction is already wired to erase this entry.
	bool watched = false;
};

struct ParameterSlotRegistry
{
	QMutex mutex;
	std::unordered_map<const QObject*, DeviceParameterSlots> byDevice;
};

//! Deliberately never destroyed: a device torn down during static teardown must not reach into a
//! map the runtime has already destroyed. An instrument erases its own entry when it goes.
ParameterSlotRegistry& parameterSlotRegistry()
{
	static ParameterSlotRegistry* const registry = new ParameterSlotRegistry;
	return *registry;
}

void forgetDeviceSlots(const QObject* device)
{
	ParameterSlotRegistry& registry = parameterSlotRegistry();
	QMutexLocker locker(&registry.mutex);
	registry.byDevice.erase(device);
}

//! Append every model of \a seen that has no slot yet; never reorder, never drop one. The caller
//! holds the registry mutex.
void appendFirstSeen(DeviceParameterSlots* entry, const QList<AutomatableModel*>& seen)
{
	for (AutomatableModel* model : seen)
	{
		if (model == nullptr) { continue; }
		const auto known = entry->slotOf.constFind(model);
		// A destroyed parameter's slot stays where it is; a new model reusing its address is a new
		// parameter and is appended like any other.
		if (known != entry->slotOf.constEnd() && entry->models.at(*known).data() == model) { continue; }
		entry->slotOf.insert(model, static_cast<int>(entry->models.size()));
		entry->models.append(model);
	}
}

/*! \a device's slots, extended in place with \a seen, as (index, model) pairs.
 *
 *  The instrument's destruction erases the entry: a direct connection runs on the destroying thread,
 *  which is the only thread that could otherwise hand the reused address another device's slots.
 */
QList<ControlParameter> deviceParameterSlots(const QObject* device, const QList<AutomatableModel*>& seen)
{
	ParameterSlotRegistry& registry = parameterSlotRegistry();
	QList<ControlParameter> parameters;
	bool watch = false;
	{
		QMutexLocker locker(&registry.mutex);
		DeviceParameterSlots& entry = registry.byDevice[device];
		watch = !entry.watched;
		entry.watched = true;
		appendFirstSeen(&entry, seen);
		parameters.reserve(entry.models.size());
		for (int i = 0; i < entry.models.size(); ++i)
		{
			parameters.append({i, entry.models.at(i).data()});
		}
	}
	// Connected OUTSIDE the registry mutex: the signal is emitted by the destroying thread and its
	// slot locks this same mutex, so connecting under it would invert the two locks.
	if (watch)
	{
		if (const auto* instrument = qobject_cast<const Instrument*>(device))
		{
			QObject::connect(instrument, &Instrument::aboutToBeDestroyed, instrument,
				[instrument] { forgetDeviceSlots(instrument); }, Qt::DirectConnection);
		}
	}
	return parameters;
}

} // namespace

//! Order: groups in QObject child order (one Lv2Proc for a stereo plugin, two
//! for a mono one, in construction order) and, inside a group, the order of
//! LinkedModelGroup::m_models - a std::map<std::string, ModelInfo>
//! (include/LinkedModelGroups.h:136) keyed by the model's object name, which
//! Lv2Proc::addModel() sets to the port's symbol (Lv2Ports::PortBase::uri() is
//! lilv_port_get_symbol) - i.e. ascending port symbol. Both are deterministic
//! for a binary, which is what makes the parameter index stable.
void controlAppendLinkedModelGroupParameters(QObject* device, QList<AutomatableModel*>* models)
{
	if (device == nullptr) { return; }
	for (LinkedModelGroup* group : device->findChildren<LinkedModelGroup*>(
			QString(), Qt::FindChildrenRecursively))
	{
		group->foreach_model([models](const std::string&, LinkedModelGroup::ModelInfo& info) {
			if (info.m_model != nullptr && !info.m_model->displayName().isEmpty())
			{
				models->append(info.m_model);
			}
		});
	}
}

QJsonArray controlParameterList(const QList<ControlParameter>& parameters)
{
	QJsonArray out;
	for (const ControlParameter& parameter : parameters)
	{
		// A destroyed parameter keeps its index and names nothing: it is not an entry, and the
		// entries that are keep the index they were handed out with.
		if (parameter.model == nullptr) { continue; }
		out.append(controlParameterJson(parameter.model, parameter.index));
	}
	return out;
}

QList<ControlParameter> controlInstrumentParameterSlots(Instrument* instrument)
{
	if (instrument == nullptr) { return {}; }
	QList<AutomatableModel*> seen;
	for (int i = 0; i < instrument->parameterCount(); ++i)
	{
		AutomatableModel* model = instrument->parameterModel(i);
		if (model != nullptr) { seen.append(model); }
	}
	controlAppendLinkedModelGroupParameters(instrument, &seen);
	return deviceParameterSlots(instrument, seen);
}

QList<ControlParameter> controlEffectParameterSlots(Effect* effect)
{
	const QList<AutomatableModel*> models = controlEffectParameters(effect);
	QList<ControlParameter> parameters;
	parameters.reserve(models.size());
	for (int i = 0; i < models.size(); ++i) { parameters.append({i, models.at(i)}); }
	return parameters;
}

namespace
{

QStringList parameterNames(const QList<ControlParameter>& parameters)
{
	QStringList names;
	for (const ControlParameter& parameter : parameters)
	{
		if (parameter.model != nullptr) { names.append(parameter.model->displayName()); }
	}
	return names;
}

//! The live parameter at stable \a index; a destroyed slot is a typed not_found that names it.
AutomatableModel* parameterByIndex(const QList<ControlParameter>& parameters, int index,
	ControlResult* error)
{
	for (const ControlParameter& parameter : parameters)
	{
		if (parameter.index != index) { continue; }
		if (parameter.model != nullptr) { return parameter.model; }
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("parameter index %1 was destroyed on this device: it keeps that index and "
				"is not reused by another parameter").arg(index));
		return nullptr;
	}
	*error = ControlResult::failure(ControlErrorKind::NotFound,
		QStringLiteral("no parameter index %1 on this device (it has %2 parameters)")
			.arg(index).arg(parameters.size()));
	return nullptr;
}

//! The single live parameter named \a name, answered with its stable index when ambiguous or absent.
AutomatableModel* parameterByName(const QList<ControlParameter>& parameters, const QString& name,
	ControlResult* error)
{
	if (name.isEmpty())
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("give either 'name' or 'index'"));
		return nullptr;
	}
	QList<int> matches;
	for (const ControlParameter& parameter : parameters)
	{
		if (parameter.model != nullptr && parameter.model->displayName() == name)
		{
			matches.append(parameter.index);
		}
	}
	if (matches.isEmpty())
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("'%1' is not a parameter of this device (%2 parameters: %3)")
				.arg(name).arg(parameters.size())
				.arg(parameterNames(parameters).join(QLatin1String(", "))));
		return nullptr;
	}
	if (matches.size() > 1)
	{
		QStringList indexes;
		for (int value : matches) { indexes.append(QString::number(value)); }
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("parameter name '%1' is ambiguous: %2 models carry it (indexes %3); "
				"address it with 'index'")
				.arg(name).arg(matches.size()).arg(indexes.join(QLatin1String(", "))));
		return nullptr;
	}
	for (const ControlParameter& parameter : parameters)
	{
		if (parameter.index == matches.first()) { return parameter.model; }
	}
	return nullptr;
}

} // namespace

AutomatableModel* controlResolveParameterIn(const QList<ControlParameter>& parameters,
	const QString& name, int index, bool hasIndex, ControlResult* error)
{
	if (hasIndex) { return parameterByIndex(parameters, index, error); }
	return parameterByName(parameters, name, error);
}

} // namespace lmms
