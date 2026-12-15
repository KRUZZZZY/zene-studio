/*
 * ControlBounceSupport.h - what the bounce and freeze commands share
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

#ifndef LMMS_CONTROL_BOUNCE_SUPPORT_H
#define LMMS_CONTROL_BOUNCE_SUPPORT_H

#include <vector>

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include "BounceInPlace.h"
#include "Track.h"
#include "lmms_export.h"

namespace lmms
{

class Track;

namespace control
{

//! `start`/`end` (ticks, together or neither) as a range; the refusal text, or empty when fine.
//! \a required: a region is needed (freeze.region).
LMMS_EXPORT QString parseRange(const QJsonObject& args, bool required, BounceInPlace::Range* range);
//! `out`, or the default `<project>-bounces/<trk>-<verb>[-<start>-<end>].wav`.
LMMS_EXPORT QString resolveOutPath(const QJsonObject& args, Track* track, const QString& verb,
	const BounceInPlace::Range& range);
//! Why a flatten (track.flatten, or render.queue_bounce's flatten) cannot commit \a track: the refusal text, or
//! empty when it can. Only a track that makes audio has a render to replace it with.
LMMS_EXPORT QString flattenRefusal(const Track* track);
//! A render's reply fields (path, rate, frames, bytes, sha256, the ticks it covers).
LMMS_EXPORT QJsonObject renderJson(const BounceInPlace::Result& rendered);
//! Region freeze preparation: cuts the track's clips that cross the region's edges at those edges and returns
//! the clips now inside it (the ones the freeze mutes); \a cut lists the clips that were cut, as they were.
LMMS_EXPORT std::vector<Track::FrozenTake::MutedClip> isolateFreezeRegion(Track* track,
	const BounceInPlace::Range& range, QJsonArray* cut);
//! Installs \a rendered as \a track's frozen take: one journal checkpoint, then (for a region) the
//! isolateFreezeRegion() cuts, then the freeze - one undo step. Everything that can refuse (the region window,
//! the take's audio) is checked BEFORE the checkpoint and the cuts, so a refusal (false, \a error filled)
//! leaves the arrangement and the journal untouched. freeze.track/freeze.region and the render queue share it.
LMMS_EXPORT bool installFreezeTake(Track* track, const BounceInPlace::Result& rendered,
	const BounceInPlace::Range& range, bool wholeTrack, QJsonArray* cut, QString* error);
//! Adds `audio_missing` and `recovery` to a frozen-take report when the take's file is gone: the ways out are
//! project.missing_assets / project.relink (point it at the moved file) and freeze.unfreeze (undoable).
LMMS_EXPORT void insertFrozenRecovery(Track* track, QJsonObject* report);
//! 0.5.0 L12 (ED-207, WF-045): a new audio track named @a name playing the file @a path from tick @a at,
//! moved to @a index in the song's list (left at the end when @a index is negative); nullptr when it
//! could not be made (ControlCommandsTrackFlatten.cpp).
LMMS_EXPORT Track* landAudioTrack(const QString& name, const QString& path, tick_t at, int index);

/*! The mixer a bounce's audio is rendered through, captured when the job is queued (cluster new-p14-49).
 *
 *  A bounce renders the tracks' contribution to the mix in a child process: their own devices, faders, pans
 *  and sends (and a hosted instrument's extra output buses), through their channels' devices, every bus in
 *  between, and the master. All of that channel state is baked into the audio the job lands, and NONE of it is
 *  in a track's XML - which carries the track's route (`mixch`) and nothing of the channel - so a stale-job
 *  check has to compare this as well. The alignment the path is delayed by counts too: a channel that only
 *  sends into the path still sets that point with its devices' latency.
 */
struct RenderMixerState
{
	std::vector<int> channels;  //!< the stable ids (ch-<n>) of the channels the audio runs through
	QByteArray fingerprint;     //!< their state, the path's alignment, and the mixer's own audio sections
};

//! Capture the mixer state @a tracks are rendered through: the master (the child render's file is its
//! output), each track's own channel and its routed output buses, and every channel those send into,
//! transitively; the channels sending into that path are captured with it, as the alignment it is delayed by.
LMMS_EXPORT RenderMixerState captureRenderMixer(const std::vector<Track*>& tracks);

//! Empty while the mixer still holds the state of @a captured; otherwise the refusal text.
LMMS_EXPORT QString renderMixerChanged(const RenderMixerState& captured);

} // namespace control

} // namespace lmms

#endif // LMMS_CONTROL_BOUNCE_SUPPORT_H
