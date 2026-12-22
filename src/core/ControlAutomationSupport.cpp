/*
 * ControlAutomationSupport.cpp - shared helpers for the automation.* command
 *                                group (SPEC A11-A16).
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

#include "ControlAutomationSupport.h"

#include "ControlVocabulary.h"

#include <memory>
#include <utility>

#include <QDomDocument>

#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "AutomationTrack.h"
#include "ControlDeviceSupport.h"
#include "ControlEdit.h"
#include "ControlReversibility.h"
#include "ControlTrackCreation.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "PatternStore.h"
#include "Song.h"
#include "Track.h"
#include "TrackContainer.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace control
{

QString AutomationParameter::id() const
{
	return pluginId + QLatin1Char('/') + QString::number(index);
}

namespace
{

bool parseParameterId(const QString& id, QString* pluginId, int* index, ControlResult* error)
{
	const int slash = id.indexOf(QLatin1Char('/'));
	bool ok = false;
	const int parsed = slash < 0 ? -1 : id.mid(slash + 1).toInt(&ok);
	if (slash <= 0 || !ok || parsed < 0)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a parameter id of the form <plugin>/<index> "
				"(automation.get_state returns them)").arg(id));
		return false;
	}
	*pluginId = id.left(slash);
	*index = parsed;
	return true;
}

QString progressionName(AutomationClip::ProgressionType type)
{
	switch (type)
	{
		case AutomationClip::ProgressionType::Discrete: return QStringLiteral("discrete");
		case AutomationClip::ProgressionType::Linear: return QStringLiteral("linear");
		case AutomationClip::ProgressionType::CubicHermite: return QStringLiteral("cubic_hermite");
	}
	return QStringLiteral("unknown");
}

//! The index of \a clip's track in the song container, or -1 (a clip on the
//! hidden global automation track, for instance, is not addressable as trk-<n>).
int songIndexOfTrack(const Track* track)
{
	const TrackContainer::TrackList& tracks = Engine::getSong()->tracks();
	for (int i = 0; i < static_cast<int>(tracks.size()); ++i)
	{
		if (tracks[i] == track) { return i; }
	}
	return -1;
}

int clipIndexInTrack(const AutomationClip* clip)
{
	const Track* track = clip->getTrack();
	if (track == nullptr) { return -1; }
	const Track::clipVector& clips = track->getClips();
	for (std::size_t i = 0; i < clips.size(); ++i)
	{
		if (clips[i] == clip) { return static_cast<int>(i); }
	}
	return -1;
}

QJsonObject pointJson(const AutomationClip::TimemapIterator& it, const AutomatableModel* model)
{
	QJsonObject point;
	point.insert(QStringLiteral("ticks"), POS(it));
	point.insert(QStringLiteral("value"), static_cast<double>(model->scaledValue(INVAL(it))));
	point.insert(QStringLiteral("raw_value"), static_cast<double>(INVAL(it)));
	point.insert(QStringLiteral("out_value"), static_cast<double>(model->scaledValue(OUTVAL(it))));
	point.insert(QStringLiteral("in_tangent"), static_cast<double>(INTAN(it)));
	point.insert(QStringLiteral("out_tangent"), static_cast<double>(OUTTAN(it)));
	point.insert(QStringLiteral("locked_tangents"), LOCKEDTAN(it));
	// Rune W2: the point's own curve to the next point and its bend, as automation.set_curve names them.
	static const QStringList curves{QStringLiteral("clip"), QStringLiteral("hold"), QStringLiteral("linear"),
		QStringLiteral("smooth"), QStringLiteral("bend")};
	point.insert(QStringLiteral("curve"), curves.value(static_cast<int>(it.value().curve())));
	point.insert(QStringLiteral("bend"), static_cast<double>(it.value().bend()));
	return point;
}

} // namespace

/*! The surface spelling of a mode. Both directions of the mode feature go
 *  through this one function: automation.mode_set parses exactly these strings
 *  and automation.get_state reports exactly these strings back, so "the mode I
 *  set is the mode I read" is a property of the code and not of two hand-kept
 *  copies of the vocabulary. */
QString automationModeName(const AutomatableModel::AutomationMode& mode)
{
	switch (mode)
	{
		case AutomatableModel::AutomationMode::Read:  return QStringLiteral("read");
		case AutomatableModel::AutomationMode::Touch: return QStringLiteral("touch");
		case AutomatableModel::AutomationMode::Latch: return QStringLiteral("latch");
		case AutomatableModel::AutomationMode::Write: return QStringLiteral("write");
		case AutomatableModel::AutomationMode::Off:   return QStringLiteral("off");
	}
	// Unreachable for every enumerator the enum has; the fallback exists so a
	// future enumerator added without a spelling is visible as "unknown" in the
	// read-back instead of being reported as some existing mode.
	return QStringLiteral("unknown");
}

namespace
{

void appendDeviceParameters(const EffectChain& chain, QList<AutomationParameter>* out)
{
	for (Effect* effect : chain.effects())
	{
		const QList<AutomatableModel*> models = controlEffectParameters(effect);
		const QString name = QString::fromUtf8(effect->descriptor()->name);
		for (int i = 0; i < models.size(); ++i) { out->append({effectIdOf(effect), name, i, models[i]}); }
	}
}

} // namespace

QList<AutomationParameter> automationParameters(const ControlTarget& target)
{
	QList<AutomationParameter> out;
	if (target.instrumentTrack != nullptr && target.instrumentTrack->instrument() != nullptr)
	{
		Instrument* instrument = target.instrumentTrack->instrument();
		const QList<AutomatableModel*> models = controlInstrumentParameters(instrument);
		const QString name = QString::fromUtf8(instrument->descriptor()->name);
		for (int i = 0; i < models.size(); ++i)
		{
			out.append({QStringLiteral("inst"), name, i, models[i]});
		}
	}
	if (target.chain == nullptr) { return out; }

	appendDeviceParameters(*target.chain, &out);
	for (const EffectChain* chain : otherDeviceChains(target)) { appendDeviceParameters(*chain, &out); }
	return out;
}

bool findAutomationParameter(const ControlTarget& target, const QString& id,
	AutomationParameter* out, ControlResult* error)
{
	QString pluginId;
	int index = 0;
	if (!parseParameterId(id, &pluginId, &index, error)) { return false; }

	const QList<AutomationParameter> parameters = automationParameters(target);
	for (const AutomationParameter& parameter : parameters)
	{
		if (parameter.pluginId == pluginId && parameter.index == index)
		{
			*out = parameter;
			return true;
		}
	}
	*error = ControlResult::failure(ControlErrorKind::NotFound,
		QStringLiteral("no parameter %1 on %2 (it exposes %3)")
			.arg(id, target.id).arg(parameters.size()));
	return false;
}

ControlResult automatableRangeRefusal(const AutomatableModel* model, double value)
{
	return ControlResult::failure(ControlErrorKind::InvalidArgs,
		QStringLiteral("value %1 is outside the range %2..%3 of parameter '%4'")
			.arg(value)
			.arg(static_cast<double>(model->minValue<float>()))
			.arg(static_cast<double>(model->maxValue<float>()))
			.arg(model->displayName()));
}

/*! Every automation track the engine plays automation from: the song's own
 *  tracks, the pattern store's, and the song's hidden global automation track. */
QList<Track*> automationTracks()
{
	QList<Track*> out;
	TrackContainer* containers[] = {Engine::getSong(), Engine::patternStore()};
	for (TrackContainer* container : containers)
	{
		if (container == nullptr) { continue; }
		for (Track* track : container->tracks())
		{
			if (track->type() == Track::Type::Automation ||
				track->type() == Track::Type::HiddenAutomation)
			{
				out.append(track);
			}
		}
	}
	if (Engine::getSong() != nullptr && Engine::getSong()->globalAutomationTrack() != nullptr)
	{
		out.append(Engine::getSong()->globalAutomationTrack());
	}
	return out;
}

AutomationClip* existingAutomationClip(AutomatableModel* model)
{
	for (Track* track : automationTracks())
	{
		for (Clip* clip : track->getClips())
		{
			AutomationClip* automation = dynamic_cast<AutomationClip*>(clip);
			if (automation == nullptr) { continue; }
			for (const QPointer<AutomatableModel>& object : automation->objects())
			{
				if (object == model) { return automation; }
			}
		}
	}
	return nullptr;
}

bool addressableParameterForModel(const AutomatableModel* model, ParameterAddress* out)
{
	if (model == nullptr) { return false; }

	/*! The targets whose parameters the surface can name, in the order the
	 *  commands themselves walk them: the song's own tracks (a track's
	 *  instrument and its device chain) and then every mixer channel's chain.
	 *  Each id goes through resolveControlTarget - the commands' own resolver -
	 *  so a track that carries no device chain is skipped for the same reason it
	 *  is not addressable, and the parameter list comes from
	 *  automationParameters(), so the index reported here is the index the
	 *  client passes back in.
	 */
	QList<QString> targets;
	const TrackContainer::TrackList* songTracks = Engine::getSong() == nullptr
		? nullptr
		: &Engine::getSong()->tracks();
	if (songTracks != nullptr)
	{
		for (Track* track : *songTracks)
		{
			targets.append(trackIdOf(track));
		}
	}
	Mixer* mixer = Engine::mixer();
	if (mixer != nullptr)
	{
		for (int i = 0; i < static_cast<int>(mixer->numChannels()); ++i)
		{
			MixerChannel* channel = mixer->mixerChannel(i);
			if (channel != nullptr) { targets.append(channelIdOf(channel)); }
		}
	}

	for (const QString& id : targets)
	{
		ControlTarget target;
		ControlResult error;
		if (!resolveControlTarget(id, &target, &error)) { continue; }
		for (const AutomationParameter& parameter : automationParameters(target))
		{
			if (parameter.model == model)
			{
				out->target = id;
				out->parameter = parameter;
				return true;
			}
		}
	}
	return false;
}

bool automationClipIsUnsaved(const AutomationClip* clip)
{
	const Track* track = clip == nullptr ? nullptr : clip->getTrack();
	return track != nullptr && track->type() == Track::Type::HiddenAutomation;
}

ControlResult unsavedAutomationClipRefusal(const QString& parameterId)
{
	return ControlResult::failure(ControlErrorKind::Refused,
		QStringLiteral("%1's automation clip is on the song's hidden global automation track, which the "
			"project file does not save, so this edit would be lost on save. Write a point with "
			"automation.add_point first: it moves the curve onto a regular automation track.")
			.arg(parameterId));
}

namespace
{

/*! Seeds \a clip (empty, on a saved track) with everything \a source holds: its points, shape and
 *  flags through the clip's own XML, and every live target it automates. The source keeps its own
 *  state, so undoing the move leaves it exactly as it was. */
void copyClipState(AutomationClip* source, AutomationClip* clip)
{
	QDomDocument doc;
	QDomElement element = doc.createElement(QStringLiteral("automationclip"));
	doc.appendChild(element);
	source->saveSettings(doc, element);
	// The targets are bound live below; a saved id would only wait to be resolved.
	for (QDomElement object = element.firstChildElement(QStringLiteral("object")); !object.isNull();
		object = element.firstChildElement(QStringLiteral("object")))
	{
		element.removeChild(object);
	}
	clip->loadSettings(element);
	for (const QPointer<AutomatableModel>& object : source->objects())
	{
		if (object != nullptr) { clip->addObject(object, true); }
	}
}

} // namespace

AutomationClip* automationClipForModel(AutomatableModel* model, bool* created, ControlResult* error)
{
	*created = false;
	AutomationClip* existing = existingAutomationClip(model);
	if (existing != nullptr && !automationClipIsUnsaved(existing)) { return existing; }

	Song* song = Engine::getSong();
	Track* track = song == nullptr ? nullptr : Track::create(Track::Type::Automation, song);
	AutomationClip* clip = track == nullptr
		? nullptr
		: dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
	if (clip == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("the engine could not create an automation track for this parameter"));
		return nullptr;
	}
	if (existing != nullptr)
	{
		// The model's curve lives on the hidden global track, which is not saved: carry it onto the
		// saved track. A clip on a regular track takes priority over a global one, so the unsaved
		// clip stays as the state an undo returns to.
		copyClipState(existing, clip);
	}
	else
	{
		// Binding the model seeds the clip with one node at tick 0 holding the
		// model's current value: the engine's own convention (AutomationClip::addObject).
		clip->addObject(model, false);
	}
	*created = true;
	return clip;
}

QJsonArray automationPointsJson(AutomationClip* clip, const AutomatableModel* model)
{
	QJsonArray points;
	const AutomationClip::timeMap& map = clip->getTimeMap();
	for (AutomationClip::TimemapIterator it = map.constBegin(); it != map.constEnd(); ++it)
	{
		points.append(pointJson(it, model));
	}
	return points;
}

QJsonObject automationJson(AutomationClip* clip, const AutomatableModel* model)
{
	const int index = songIndexOfTrack(clip->getTrack());
	QJsonArray points = automationPointsJson(clip, model);

	QJsonObject out;
	out.insert(QStringLiteral("track"),
		index >= 0 ? trackIdOf(clip->getTrack()) : QString());
	out.insert(QStringLiteral("clip_index"), clipIndexInTrack(clip));
	out.insert(QStringLiteral("clip_type"), clip->nodeName());
	out.insert(QStringLiteral("progression"), progressionName(clip->progressionType()));
	// The clip's own record flag, i.e. what automation.record_mode_set toggles:
	// reported here so the flag is observable through the socket as well as
	// settable (the set result also carries mode_before and changed).
	out.insert(QStringLiteral("recording"), clip->isRecording());
	out.insert(QStringLiteral("point_count"), points.size());
	out.insert(QStringLiteral("points"), points);
	return out;
}

QJsonObject automationParameterJson(const AutomationParameter& parameter)
{
	QJsonObject entry;
	entry.insert(QStringLiteral("id"), parameter.id());
	entry.insert(QStringLiteral("plugin"), parameter.pluginId);
	entry.insert(QStringLiteral("device_plugin"), parameter.devicePlugin);
	entry.insert(QStringLiteral("index"), parameter.index);
	entry.insert(QStringLiteral("name"), parameter.model->displayName());
	entry.insert(QStringLiteral("value"), static_cast<double>(parameter.model->value<float>()));
	entry.insert(QStringLiteral("min"), static_cast<double>(parameter.model->minValue<float>()));
	entry.insert(QStringLiteral("max"), static_cast<double>(parameter.model->maxValue<float>()));
	// The mode automation.mode_set sets, reported back so a mode change is
	// OBSERVABLE through the socket and not only driveable (the read-back the
	// acceptance contract asks for). "off" means the control ignores the curve.
	entry.insert(QStringLiteral("mode"), automationModeName(parameter.model->automationMode()));

	AutomationClip* clip = existingAutomationClip(parameter.model);
	const bool automated = clip != nullptr && clip->hasAutomation();
	entry.insert(QStringLiteral("automated"), automated);
	if (automated) { entry.insert(QStringLiteral("automation"), automationJson(clip, parameter.model)); }
	return entry;
}

QJsonObject automationTransaction(const AutomationParameter& parameter, const QJsonArray& before,
	int pointCountBefore, bool created)
{
	QJsonObject inverse;
	inverse.insert(QStringLiteral("op"), created
		? QStringLiteral("remove the automation track this command created")
		: QStringLiteral("reapply the recorded points"));
	inverse.insert(QStringLiteral("points_before"), before);

	QJsonObject beforeState;
	beforeState.insert(QStringLiteral("parameter"), parameter.id());
	beforeState.insert(QStringLiteral("point_count"), pointCountBefore);
	beforeState.insert(QStringLiteral("points"), before);

	QJsonObject transaction;
	transaction.insert(QStringLiteral("before"), beforeState);
	transaction.insert(QStringLiteral("inverse"), inverse);
	// SPEC A16 deliverable 5: even the creating call is one undoable step, so
	// both halves are reversible:true; the action step snapshots the created track
	// on undo so redo can recreate the same edit.
	transaction.insert(QStringLiteral("reversible"), true);
	transaction.insert(QStringLiteral("mechanism"), created
		? QStringLiteral("action checkpoint: undo snapshots and removes the AutomationTrack this call "
			"created; redo restores that recorded state")
		: QStringLiteral("ProjectJournal (AutomationClip checkpoint)"));
	return transaction;
}

bool resolveAutomationParameter(const QJsonObject& args, ControlTarget* target,
	AutomationParameter* parameter, ControlResult* error)
{
	if (!resolveControlTarget(args.value(QStringLiteral("track")).toString(), target, error)) { return false; }
	return findAutomationParameter(*target, args.value(QStringLiteral("parameter")).toString(), parameter, error);
}

AutomationClip* automationClipForEdit(AutomatableModel* model, bool* created, ControlResult* error)
{
	AutomationClip* clip = automationClipForModel(model, created, error);
	if (clip == nullptr) { return nullptr; }
	if (*created)
	{
		// SPEC A16 deliverable 5: a whole AutomationTrack was created, which no clip checkpoint can
		// take back (the clip lives inside it). ONE action step, recorded before the edit, captures the
		// final track state on undo and restores it on redo. The shared id is refreshed when redo builds
		// an equal track, so a later undo does not rely on the freed object's pointer or stale id.
		auto id = std::make_shared<int>(clip->getTrack()->id());
		auto state = std::make_shared<QString>();
		addUndoStep([id, state]() {
			if (Track* live = trackWithId(*id))
			{
				QDomDocument doc;
				QDomElement root = doc.createElement(QStringLiteral("root"));
				doc.appendChild(root);
				live->saveState(doc, root);
				*state = doc.toString();
				removeTrack(live);
			}
		}, [id, state]() {
			QDomDocument doc;
			doc.setContent(*state);
			if (Track* restored = Track::create(doc.documentElement().firstChildElement(), Engine::getSong()))
			{
				*id = restored->id();
				AutomationClip::resolveAllIDs();
			}
		});
	}
	else
	{
		clip->addJournalCheckPoint();
	}
	return clip;
}

} // namespace control

} // namespace lmms
