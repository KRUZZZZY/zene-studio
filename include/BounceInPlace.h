/*
 * BounceInPlace.h - render a track's (or a region's) output to audio, the
 *                   engine half of freeze / bounce-in-place.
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

#ifndef LMMS_BOUNCE_IN_PLACE_H
#define LMMS_BOUNCE_IN_PLACE_H

#include <memory>
#include <vector>

#include <QString>
#include <QStringList>

#include "LmmsTypes.h"
#include "TempoMap.h"
#include "lmms_export.h"

class QTemporaryDir;

namespace lmms
{

class MixerChannel;
class Track;

/*! The offline render behind bounce-in-place and freeze.
 *
 *  WHAT IT RENDERS, AND WHY IT IS A CHILD PROCESS
 *  ----------------------------------------------
 *  `renderTrack` produces ONE track's own contribution to the mix - its
 *  devices, its fader, its pan and its sends, which is what the engine's stem
 *  export already means by a stem - by serialising the session, muting every
 *  other track in the serialised copy, and running the product's own CLI render
 *  (`zene render <file> -o <out>`) on that copy.
 *
 *  It is a CHILD PROCESS for the reason ControlCommandsProject.cpp's
 *  render.render documents: rendering in this process would drive the running
 *  instance's audio engine (ProjectRenderer calls audioEngine()->
 *  startProcessing()/stopProcessing(), which owns the device thread) and leave
 *  the instance unable to quit cleanly. The session is serialised first, so the
 *  render is the audio truth of exactly the state the caller has built, and the
 *  running instance is not touched at all - which is what makes `bounce.in_place`
 *  a `not_mutating` command in the SPEC A16 table.
 *
 *  Range: `end <= start` means the whole track. A range is rendered by
 *  rendering the track and trimming the result to the range's frame window
 *  (`trimWav`), so the returned file covers exactly the ticks asked for.
 */
class LMMS_EXPORT BounceInPlace
{
public:
	/*! The timeline window a render covers, in ticks. `end <= start` means the
	 *  whole track: the render stops at the track's own length. */
	struct Range
	{
		tick_t start = 0;
		tick_t end = 0;

		bool coversWholeTrack() const { return end <= start; }
	};

	struct Result
	{
		bool ok = false;
		QString error;      //!< why it failed, empty when it did not
		QString path;       //!< the audio file written
		Range range;        //!< the ticks the file covers
		int sampleRate = 0;
		qint64 frames = 0;  //!< frames in the written file
		qint64 bytes = 0;
		QString sha256;

		//! The typed refusal text for a caller that has its own error type.
		static Result failure(const QString& why);
	};

	/*! Immutable inputs for an asynchronous child render. Created on the UI
	 *  thread while the Song and tracks are live; safe to copy to a worker after
	 *  that point because it contains no model pointers. */
	struct PreparedRender
	{
		std::shared_ptr<QTemporaryDir> scratch;
		QString projectPath;
		QString mutedProjectPath;
		QString renderPath;
		QString stagedPath;
		QString outputPath;
		QString backupPath;
		Range range;
		TempoMap tempoMap;
		int sampleRate = 44100;
		int globalTempo = 140;
		float framesPerTick = 0.0f;
		qint64 startFrame = 0;
		qint64 wantedFrames = 0;
		bool trimmed = false;
		bool installed = false;
		bool replacedPrevious = false;
	};

	/*! Renders \a track's output to \a outPath (WAV, 44100 Hz by default).
	 *
	 *  The track is rendered UNMUTED even when the session has it muted - a
	 *  bounce of a muted track is its audio, not silence - and every other
	 *  track is muted in the serialised copy only. The session in this process
	 *  is not modified.
	 *
	 *  `range.coversWholeTrack()` renders the whole track; a range renders the
	 *  track and trims the result to the range's frame window.
	 */
	static Result renderTrack(Track* track, const QString& outPath, const Range& range,
			int sampleRate = 44100);

	/*! Q050-124: renders mixer bus @a bus's own output - its routed inputs through its trim, inserts, VCA and pan,
	 *  i.e. the signal just before its fader - to @a outPath (32-bit float WAV at the engine's rate). The child
	 *  render captures that channel instead of the master (`render ... --capture-channel <id>`), so the session is
	 *  not modified. Refuses a channel that is not a bus, a frozen bus, a bus nothing is routed to and a project
	 *  whose tempo map is in force. Defined in MixerBusFreeze.cpp. */
	static Result renderBus(MixerChannel* bus, const QString& outPath);

	/*! 0.5.0 L12 (ED-205): the same render with every track of @a tracks unmuted - their summed
	 *  contribution to the mix (a selection bounced to one file). The tracks' own state decides
	 *  their sends and pans, exactly as for one track. */
	static Result renderTracks(const std::vector<Track*>& tracks, const QString& outPath, const Range& range,
			int sampleRate = 44100);

	//! Capture the mutable project inputs now. The caller must discard the live
	//! Track pointers after this returns; only the prepared value object crosses
	//! to the queued render process.
	static bool prepareRenderTracks(const std::vector<Track*>& tracks, const QString& outPath,
			const Range& range, int sampleRate, PreparedRender* prepared, QString* error);
	//! CLI args for the existing shipped render path.
	static QStringList renderArguments(const PreparedRender& prepared);
	//! Trim/validate/hash the child output; contains no Engine or Track access.
	static Result finishPreparedRender(const PreparedRender& prepared, QString* error);
	//! Install the finished staged WAV, preserving any old destination for rollback.
	static bool installPreparedOutput(PreparedRender* prepared, QString* error);
	static void commitPreparedOutput(PreparedRender* prepared);
	/*! Puts a preserved previous output back - after a failed install, or after an install that
	 *  is being undone. Clears `installed` as soon as the installed render is really gone, so a
	 *  retry can never delete a file that appeared at the destination after a failure; it refuses
	 *  to restore onto an occupied destination, and keeps backupPath and replacedPrevious - naming
	 *  the backup in @a error - until a rename actually succeeds. Returns false with that retained
	 *  state reachable when the previous output is not back yet. Defined in BounceOutputs.cpp. */
	static bool rollbackPreparedOutput(PreparedRender* prepared, QString* error);
	//! Appends @a detail to @a error after `; ` (or alone when @a error is empty); ignores an empty detail.
	static void appendReason(QString* error, const QString& detail);
	//! True when @a outPath names the session the user has open, which a bounce must not replace.
	static bool namesOpenProject(const QString& outPath);
	//! Remove all job-owned scratch and any uncommitted staged output.
	static void discardPreparedRender(PreparedRender* prepared);

	//! Whether the output path uses the current platform's absolute-path syntax.
	static bool isAbsoluteOutputPath(const QString& outPath);

	//! Whether \a target and \a source name one file: the same resolved path, or the same device and inode
	//! (a symlink or a hard link). A name that does not exist names no file.
	static bool namesTheSameFile(const QString& source, const QString& target);

	//! The whole-track bounce: the same call with an empty range. Declared here
	//! and defined in the .cpp because a default argument of `Range{}` is
	//! ill-formed for a NESTED class (its default member initializers are not
	//! complete until the end of the enclosing class).
	static Result renderTrack(Track* track, const QString& outPath);

	/*! Copies frames [\a startFrame, \a startFrame + \a frameCount) of a WAV to
	 *  a new WAV, clamping the window to the source. Returns false and fills
	 *  \a error when either file cannot be opened. \a framesWritten receives
	 *  the number of frames actually written.
	 *
	 *  Public because it is the whole of the range half of a bounce and is
	 *  directly testable without a render. */
	static bool trimWav(const QString& source, const QString& target,
			qint64 startFrame, qint64 frameCount, qint64* framesWritten, QString* error);

	//! Frames in a WAV file, -1 when it is not a readable WAV. Used for the
	//! `frames` a render reports, measured from the file rather than asserted.
	static qint64 wavFrameCount(const QString& path);

	//! Frames from tick @a from to @a to, following the tempo map when it is active and non-empty.
	static double framesBetweenTicks(tick_t from, tick_t to, float framesPerTick, const TempoMap& map,
			int globalTempo, int sampleRate);

	/*! The tick @a frames of audio after tick @a start at @a framesPerTick frames per tick: the inverse of
	 *  framesBetweenTicks() at one rate, for a render that follows no tempo map. The duration is rounded
	 *  and added in a wider type, and the result SATURATES at the end of the tick range: a render longer
	 *  than the timeline can express reports the last tick instead of narrowing to an
	 *  implementation-defined - often negative - one. A rate that is not positive adds no ticks. */
	static tick_t ticksAfterFrames(tick_t start, qint64 frames, float framesPerTick);

	//! sha256 of a file, empty when it cannot be read.
	static QString sha256OfFile(const QString& path);
};

} // namespace lmms

#endif // LMMS_BOUNCE_IN_PLACE_H
