/*
 * ControlAutomationSupport.h - shared helpers for the automation.* command
 *                              group (SPEC A11-A16).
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

#ifndef LMMS_CONTROL_AUTOMATION_SUPPORT_H
#define LMMS_CONTROL_AUTOMATION_SUPPORT_H

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>

#include "AutomatableModel.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "lmms_export.h"

namespace lmms
{

class AutomatableModel;
class AutomationClip;
class Track;
struct ControlTarget;

namespace control
{

// The JSON-schema subset (objectSchema, stringProperty, tickProperty, ...)
// lives in ControlVocabulary.h - one definition for the whole surface.

// ---------------------------------------------------------------------------
// parameter addressing
// ---------------------------------------------------------------------------

/*! One automatable parameter of a target, with the device that owns it.
 *
 * The id is "<plugin>/<index>"; \c plugin is "inst" (the track's instrument) or
 * an "fx-<n>" device instance id, exactly the ids plugin.param_get and
 * dsp.get_state already use, so a parameter found there is automated here with
 * no second lookup scheme.
 */
struct AutomationParameter
{
	QString pluginId;
	QString devicePlugin;
	int index = 0;
	AutomatableModel* model = nullptr;

	QString id() const;
};

//! Every parameter of \a target in plugin.param_get's order: its instrument's, its chain's, then a mixer channel's
//! parallel chains' and post-fader inserts'.
LMMS_EXPORT QList<AutomationParameter> automationParameters(const ControlTarget& target);

//! Resolves a "<plugin>/<index>" id; false and *error set on failure.
LMMS_EXPORT bool findAutomationParameter(const ControlTarget& target, const QString& id,
	AutomationParameter* out, ControlResult* error);

//! invalid_args naming the model's own min..max (the same refusal plugin.param_set uses).
LMMS_EXPORT ControlResult automatableRangeRefusal(const AutomatableModel* model, double value);
//! The automation commands' one parser: `track` (a ch-/trk- target) and `parameter` of @a args.
LMMS_EXPORT bool resolveAutomationParameter(const QJsonObject& args, ControlTarget* target,
	AutomationParameter* parameter, ControlResult* error);

// ---------------------------------------------------------------------------
// automation clips
// ---------------------------------------------------------------------------

/*! Every automation track the engine plays automation from: the song's own
 *  tracks, the pattern store's, and the song's hidden global automation track
 *  (`Song::m_globalAutomationTrack`, where AutomationClip::globalAutomationClip()
 *  puts the clip for a model no track owns).
 *
 *  This is the ONE answer to "which clips exist", so the half of the surface
 *  that WRITES a clip's flag (existingAutomationClip, below) and the half that
 *  READS the clips back (automation.ramp_get) cannot disagree about the set.
 */
LMMS_EXPORT QList<Track*> automationTracks();

//! The first clip bound to \a model, whether or not it still has points.
LMMS_EXPORT AutomationClip* existingAutomationClip(AutomatableModel* model);

/*! What a clip's object is addressed by on the control surface.
 *
 *  \c target is the device-addressed id ramp_set / add_point accept ("ch-<n>"
 *  or "trk-<n>") and \c parameter carries the "<plugin>/<index>" id beside it,
 *  i.e. the exact pair a client passes back in. Both are derived through the
 *  commands' own resolver and parameter order, never re-spelled here.
 */
struct ParameterAddress
{
	QString target;
	AutomationParameter parameter;
};

/*! The address of \a model, or false when the surface has no id for it.
 *
 *  An automation clip can be bound to ANY AutomatableModel - the song's tempo
 *  and master volume, a mixer channel's own fader, a track's volume - and those
 *  are not parameters any command addresses: the surface's parameters are the
 *  ones automationParameters() reports for a "ch-<n>" / "trk-<n>" target (a
 *  track's instrument and the effects on a track's or a channel's chain). False
 *  here is a real answer, so a caller reports the object rather than dropping
 *  it. Allocates - control thread only.
 */
LMMS_EXPORT bool addressableParameterForModel(const AutomatableModel* model,
	ParameterAddress* out);

/*! The clip that automates \a model, or a fresh one on a new AutomationTrack.
 *
 * The song's *global* automation track is deliberately not used: it is a
 * Track::Type::HiddenAutomation track, TrackContainer::addTrack() keeps those
 * out of the container's own list and the project file no longer serialises
 * them (DataFile::upgrade_noHiddenAutomationTracks), so automation written
 * there would vanish the moment render.render re-serialises the session. A
 * regular AutomationTrack is saved, loaded and played like any other track.
 *
 * A model whose only clip IS on the global track (a legacy project's inline
 * automation, or AutomationClip::globalAutomationClip()) gets a new clip on a
 * regular track seeded with that clip's points, shape and targets, and
 * \a created is set. The global clip is left alone: a clip on a regular track
 * takes priority over it, and undoing the new track returns to it.
 *
 * \a created is set when this call had to create the track and the clip.
 */
LMMS_EXPORT AutomationClip* automationClipForModel(AutomatableModel* model, bool* created,
	ControlResult* error);

//! True for a clip on the song's hidden global automation track, which the project file does not save.
LMMS_EXPORT bool automationClipIsUnsaved(const AutomationClip* clip);

/*! The refusal for an edit that can only change an EXISTING clip (it cannot move the clip to a saved
 *  track itself) when that clip is unsaved: say why, and point at automation.add_point, which does. */
LMMS_EXPORT ControlResult unsavedAutomationClipRefusal(const QString& parameterId);

/*! automationClipForModel, readied for an edit that is ONE undo step: a clip this call created
 *  gets an action step that removes its whole AutomationTrack again (no clip checkpoint can), an
 *  existing clip gets its journal checkpoint. The edit then follows. */
LMMS_EXPORT AutomationClip* automationClipForEdit(AutomatableModel* model, bool* created, ControlResult* error);

// ---------------------------------------------------------------------------
// read-back
// ---------------------------------------------------------------------------

//! The clip's nodes: "value" is the model's own unit (plugin.param_get's unit),
//! "raw_value" is what the clip stores (Song::processAutomations applies the
//! model's scale curve to it).
LMMS_EXPORT QJsonArray automationPointsJson(AutomationClip* clip, const AutomatableModel* model);

//! The clip as automation.get_state and the mutating commands report it.
LMMS_EXPORT QJsonObject automationJson(AutomationClip* clip, const AutomatableModel* model);

//! One parameter: its id, its range, its value and its automation.
LMMS_EXPORT QJsonObject automationParameterJson(const AutomationParameter& parameter);

/*! The control-surface spelling of an automation mode: the closed enum
 *  automation.mode_set accepts, and exactly the string
 *  automation.get_state reports back per parameter ("read", "touch", "latch",
 *  "write", "off"). ONE definition for both directions, so the command that
 *  sets a mode and the read that observes it cannot drift apart (the round trip
 *  is asserted in tests/src/core/ControlAutomationModesTest.cpp).
 *
 *  This header includes AutomatableModel.h for the enum, which is why it is
 *  not forward-declared here the way the clip is.
 */
LMMS_EXPORT QString automationModeName(const AutomatableModel::AutomationMode& mode);

// ---------------------------------------------------------------------------
// A16 transactions
// ---------------------------------------------------------------------------

/*! The transaction a mutating automation command records.
 *
 * A clip the engine already had takes a ProjectJournal checkpoint before the
 * edit, so control.undo reverses it. A clip this command *created* is not:
 * ProjectJournal has no checkpoint for the AutomationTrack creation (track.add
 * and track.remove are the same gap), so the brand-new track and clip survive a
 * control.undo. The two cases are recorded apart rather than assumed.
 */
LMMS_EXPORT QJsonObject automationTransaction(const AutomationParameter& parameter,
	const QJsonArray& before, int pointCountBefore, bool created);

} // namespace control

} // namespace lmms

#endif // LMMS_CONTROL_AUTOMATION_SUPPORT_H
