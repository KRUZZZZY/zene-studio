/*
 * ControllerSurface.cpp - mapping templates and controller-surface state.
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
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include "ControllerSurface.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include "AutomatableModel.h"
#include "ConfigManager.h"
#include "ControllerConnection.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiController.h"
#include "MidiLearn.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "Song.h"

namespace lmms
{

QJsonObject ControllerTemplateBinding::toJson() const
{
	QJsonObject obj;
	obj.insert(QStringLiteral("channel"), channel);
	obj.insert(QStringLiteral("controller"), controller);
	obj.insert(QStringLiteral("target"), targetName);
	// The surface flags travel with the binding: a template that restored only
	// the addresses would leave every fader hard-taking-over the value it
	// happens to sit on, which is the half of a controller surface a user
	// notices immediately.
	obj.insert(QStringLiteral("soft_takeover"), softTakeover);
	obj.insert(QStringLiteral("feedback"), feedback);
	return obj;
}

ControllerTemplateBinding ControllerTemplateBinding::fromJson(const QJsonObject& obj)
{
	ControllerTemplateBinding b;
	b.channel = obj.value(QStringLiteral("channel")).toInt(1);
	b.controller = obj.value(QStringLiteral("controller")).toInt(0);
	b.targetName = obj.value(QStringLiteral("target")).toString();
	b.softTakeover = obj.value(QStringLiteral("soft_takeover")).toBool();
	b.feedback = obj.value(QStringLiteral("feedback")).toBool();
	return b;
}

QJsonObject ControllerTemplate::toJson() const
{
	QJsonObject obj;
	obj.insert(QStringLiteral("name"), name);
	QJsonArray arr;
	for (const auto& b : bindings)
	{
		arr.append(b.toJson());
	}
	obj.insert(QStringLiteral("bindings"), arr);
	return obj;
}

ControllerTemplate ControllerTemplate::fromJson(const QJsonObject& obj)
{
	ControllerTemplate t;
	t.name = obj.value(QStringLiteral("name")).toString();
	const QJsonArray arr = obj.value(QStringLiteral("bindings")).toArray();
	for (const auto& v : arr)
	{
		t.bindings.append(ControllerTemplateBinding::fromJson(v.toObject()));
	}
	return t;
}

ControllerSurface& ControllerSurface::instance()
{
	static ControllerSurface s_instance;
	return s_instance;
}

QString ControllerSurface::templateDirectory()
{
	// The user PRESET tree, like the chain presets (ControlChainPresetSupport.cpp)
	// and the render presets (ControlExportPresetSupport.cpp): a mapping template
	// is a user artefact that outlives a project, and it belongs beside the other
	// ones. One directory per kind, with the trailing separator an agent copies
	// into a path.
	return ConfigManager::inst()->userPresetsDir() + QStringLiteral("controller-templates")
		+ QDir::separator();
}

QString ControllerSurface::templatePathFor(const QString& name) const
{
	return templateDirectory() + name + QStringLiteral(".json");
}

bool ControllerSurface::saveTemplate(const QString& name)
{
	QDir dir(templateDirectory());
	if (!dir.exists())
	{
		dir.mkpath(QStringLiteral("."));
	}

	ControllerTemplate t;
	t.name = name;
	t.bindings = currentBindings();

	// QSaveFile: the old template is replaced only once the whole new one is on
	// disk, so a full disk or a short write reports failure and keeps the old file.
	QSaveFile file(templatePathFor(name));
	if (!file.open(QIODevice::WriteOnly))
	{
		return false;
	}
	const QByteArray bytes = QJsonDocument(t.toJson()).toJson(QJsonDocument::Compact);
	return file.write(bytes) == bytes.size() && file.commit();
}

QStringList ControllerSurface::listTemplates() const
{
	QDir dir(templateDirectory());
	if (!dir.exists())
	{
		return QStringList();
	}
	QStringList result;
	for (const QString& f : dir.entryList(QStringList() << QStringLiteral("*.json"), QDir::Files))
	{
		result.append(f.left(f.length() - 5)); // strip .json
	}
	result.sort();
	return result;
}

ControllerTemplate ControllerSurface::loadTemplate(const QString& name) const
{
	QFile file(templatePathFor(name));
	if (!file.open(QIODevice::ReadOnly))
	{
		return ControllerTemplate();
	}
	QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
	return ControllerTemplate::fromJson(doc.object());
}

int ControllerSurface::applyTemplate(const QString& name)
{
	const ControllerTemplate t = loadTemplate(name);
	if (t.name.isEmpty())
	{
		return 0;
	}

	int created = 0;
	for (const auto& b : t.bindings)
	{
		AutomatableModel* target = resolveTarget(b.targetName);
		if (target == nullptr)
		{
			continue;
		}

		MidiController* controller = bindMidiController(target, b.channel, b.controller);

		// The two surface flags, in the order that matters: soft-takeover first,
		// because setSoftTakeoverTarget() derives its target from the model the
		// binding now drives, and enabling feedback last, because enabling it
		// writes the value the model holds straight back to the hardware.
		if (b.softTakeover)
		{
			controller->setSoftTakeoverEnabled(true);
			// The value accessors on AutomatableModel are templates (value<T>(),
			// minValue<T>(), maxValue<T>()); the takeover point is a float.
			const float span = target->maxValue<float>() - target->minValue<float>();
			controller->setSoftTakeoverTarget(span > 0.0f
				? (target->value<float>() - target->minValue<float>()) / span : 0.0f);
		}
		if (b.feedback)
		{
			controller->setFeedbackEnabled(true);
		}

		++created;
	}

	if (created > 0 && Engine::getSong() != nullptr)
	{
		Engine::getSong()->setModified();
	}
	return created;
}

bool ControllerSurface::removeTemplate(const QString& name)
{
	return QFile::remove(templatePathFor(name));
}

AutomatableModel* ControllerSurface::modelOfConnection(const ControllerConnection* connection)
{
	return ControllerSurface::findModel([connection](const AutomatableModel& model) { return model.controllerConnection() == connection; });
}

QVector<ControllerTemplateBinding> ControllerSurface::currentBindings() const
{
	QVector<ControllerTemplateBinding> result;
	for (ControllerConnection* conn : ControllerConnection::connections())
	{
		auto* mc = dynamic_cast<MidiController*>(conn->getController());
		if (mc == nullptr) { continue; }

		// The target name is read from the MODEL the connection drives, not
		// from the port's display name: the model is the thing a template has to
		// resolve on the next project, and a connection whose model is gone is
		// not a binding a template can restore.
		AutomatableModel* target = modelOfConnection(conn);
		if (target == nullptr) { continue; }

		ControllerTemplateBinding b;
		b.channel = mc->midiPort().inputChannel();
		b.controller = mc->midiPort().inputController();
		b.targetName = target->fullDisplayName();
		b.softTakeover = mc->softTakeoverEnabled();
		b.feedback = mc->feedbackEnabled();
		result.append(b);
	}
	return result;
}

AutomatableModel* ControllerSurface::findModel(const std::function<bool(const AutomatableModel&)>& wanted)
{
	Song* song = Engine::getSong();
	if (song == nullptr) { return nullptr; }

	// Breadth-first search over the QObject tree starting at the song.
	QList<QObject*> queue;
	queue.append(song);
	while (!queue.isEmpty())
	{
		QObject* obj = queue.takeFirst();
		auto* model = dynamic_cast<AutomatableModel*>(obj);
		if (model != nullptr && wanted(*model)) { return model; }
		queue.append(obj->findChildren<QObject*>(QString(), Qt::FindDirectChildrenOnly));
	}
	// A model outside the song's QObject tree - an instrument's parameter - is a journalled object like every other.
	for (JournallingObject* object : Engine::projectJournal()->journallingObjects())
	{
		auto* model = dynamic_cast<AutomatableModel*>(object);
		if (model != nullptr && wanted(*model)) { return model; }
	}
	return nullptr;
}

namespace
{

//! Whether @a model is the song's, the Pattern Editor's or an instrument's on a track of theirs. A name alone does not say so:
//! the preset preview's hidden track, for one, has a "Volume" too.
bool belongsToProject(const AutomatableModel& model)
{
	const QObject* root = &model;
	while (root->parent() != nullptr) { root = root->parent(); }
	const auto ofProject = [](const QObject* owner) { return owner == Engine::getSong() || owner == Engine::patternStore(); };
	if (ofProject(root)) { return true; }
	const auto* instrument = dynamic_cast<const Instrument*>(root);  // an instrument has no QObject parent, only its track
	const InstrumentTrack* track = instrument != nullptr ? instrument->instrumentTrack() : nullptr;
	return track != nullptr && ofProject(track->trackContainer());
}

} // namespace

AutomatableModel* ControllerSurface::resolveTarget(const QString& targetName) const
{
	if (targetName.isEmpty()) { return nullptr; }
	return findModel([&targetName](const AutomatableModel& model) {
		return model.fullDisplayName() == targetName && belongsToProject(model);
	});
}

} // namespace lmms
