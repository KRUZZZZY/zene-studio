/*
 * RenderManager.h - Provides a uniform interface for rendering the project or
 *                   individual tracks for the CLI and GUI.
 *
 * Copyright (c) 2015 Ryan Roden-Corrent <ryan/at/rcorre.net>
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

#ifndef LMMS_RENDER_MANAGER_H
#define LMMS_RENDER_MANAGER_H

#include <memory>
#include <optional>
#include <vector>

#include <QPointer>

#include "ProjectRenderer.h"
#include "OutputSettings.h"


namespace lmms
{


/// Settings for a stem export (`RenderManager::exportStems`).
struct StemExportOptions
{
	/// Bars rendered past the project end so an effect tail (reverb, delay) is not
	/// truncated. Defaults to 1 — the whole-project render's own convention
	/// (`Song::startExport()` appends one bar to every non-loop render).
	int tailBars = 1;

	/// Render every stem to the same length — the length the whole-project render
	/// would have — so the stems line up with the mix and with each other. When
	/// false each stem is trimmed to its own track's length (the legacy
	/// `renderTracks()` behaviour) and the stems cannot be summed.
	bool alignToProjectLength = true;
};


class RenderManager : public QObject
{
	Q_OBJECT
public:
	RenderManager(const OutputSettings& outputSettings, ProjectRenderer::ExportFileFormat fmt, QString outputPath);

	~RenderManager() override;

	/// Export all unmuted tracks into a single file
	void renderProject();

	/// Export all unmuted tracks into individual file
	void renderTracks();

	/// Export each track to its own file as a stem: post-fader, post-effects, and
	/// including the track's own sends (only that track's signal reaches them), with
	/// correct tail handling and predictable per-track naming. Selection is the same
	/// as renderTracks(): every unmuted Instrument/Sample track — and because soloing
	/// a track mutes the others, soloing is how a subset is chosen.
	/// `m_outputPath` is the destination directory. Runs on the calling (GUI/CLI)
	/// thread; the audio work happens on the ProjectRenderer threads it owns.
	void exportStems(const StemExportOptions& options = {});

	/// The length, in bars, every stem is rendered to (0 until exportStems runs).
	int stemLengthBars() const { return m_stemLengthBars; }

	/// File name for stem `index` (1-based) of `total`, from a track name.
	/// `index_name.ext`, index zero-padded to at least two digits, the name
	/// stripped of characters a filesystem will not take. Static so the naming
	/// contract in docs/STEM-EXPORT.md is directly testable.
	static QString stemFileName(const QString& trackName, int index, int total,
			const QString& extension);

	void abortProcessing();

	/// The loudness report of the last finished render, as text; empty when the
	/// render asked for none (OutputSettings::loudnessReport()). Same content as
	/// the ".loudness.txt" sidecar written beside the render.
	QString loudnessReportText() const { return m_loudnessReportText; }
	/// Path of the sidecar the report was written to; empty when there is none.
	QString loudnessReportPath() const { return m_loudnessReportPath; }
	/// Why the report could not be written; empty when it was written, or when
	/// none was requested.
	QString loudnessReportError() const { return m_loudnessReportError; }

	/*! True when a render this manager ran did not produce its output file: the file
	 *  could not be acquired at all (an unwritable destination, a full disk, a refused
	 *  render), or it could not be written completely (a write or the close failed, and
	 *  the incomplete file was removed). Read after finished(); sticky across the queued
	 *  renders of one export, so one failed stem is not lost to the next, and a partial
	 *  export still reports failure. The first failure's reason is in renderError().
	 *  A renderer still running (or waiting to be reaped after an abort) answers for itself. */
	bool hasWriteError() const
	{
		return m_writeFailed || (m_activeRenderer && m_activeRenderer->hasWriteError());
	}

	/// Why this export failed - the reason of its first failed render, in words: the
	/// renderer's own refusal when the settings were refused, otherwise what the failure
	/// was. Empty when every render wrote its file.
	QString renderError() const { return m_renderError; }

	/*! Renders performed by THIS manager: each finished renderer's own
	 *  ProjectRenderer::runCount(), captured in renderNextTrack() before the
	 *  renderer is destroyed, accumulated across the whole queue (so a stem
	 *  or per-track export counts every queued render, not the last one).
	 *  A renderer that was never ready contributes 0 - its run() never ran.
	 *  Unrelated renders started elsewhere in the process are not counted;
	 *  the process-wide ProjectRenderer::renderCount() still counts those. */
	int renderCount() const { return m_renderCount; }

signals:
	void progressChanged( int );
	void finished();
	/// Forwarded from the active renderer: the report, as text.
	void loudnessReportReady( const QString& report );

private slots:
	void renderNextTrack();
	void updateConsoleProgress();

private:
	QString pathForTrack( const Track *track, int num );
	QString pathForStem( const Track *track, int index, int total ) const;
	void restoreMutedState();
	Track* popNextLiveTrack();
	void collectTracksToRender();
	void prepareTrackExportLength(bool alignToProjectLength);
	void endTrackExport();

	void render( QString outputPath );

	const OutputSettings m_outputSettings;
	ProjectRenderer::ExportFileFormat m_format;
	QString m_outputPath;

	QString m_loudnessReportText;
	QString m_loudnessReportPath;
	QString m_loudnessReportError;

	std::unique_ptr<ProjectRenderer> m_activeRenderer;
	//! Set in renderNextTrack() for a finished renderer that reports hasWriteError(),
	//! and in render() for a renderer that could not acquire its output file at all.
	bool m_writeFailed = false;
	//! Why this export failed, in words; the first failure's reason wins.
	QString m_renderError;
	//! Renders this manager's renderers started (their captured runCount()s,
	//! summed in renderNextTrack()); see renderCount().
	int m_renderCount = 0;

	// Guarded pointers: a track can be deleted (or removed by undo) while an
	// earlier one renders, and the queue outlives each render. A deleted track
	// reads back as null and is skipped, never dereferenced.
	std::vector<QPointer<Track>> m_tracksToRender;
	std::vector<QPointer<Track>> m_unmuted;

	// Stem-export state. `m_exportingStems` selects the stem path in
	// renderNextTrack(); the rest is only meaningful while it is set.
	StemExportOptions m_stemOptions;
	bool m_exportingStems = false;
	int m_stemLengthBars = 0;
	int m_stemTotal = 0;
	int m_stemsRendered = 0;

	// Each saved setting is present only while this manager overrides it.
	std::optional<int> m_savedExportLengthOverrideBars;
	std::optional<int> m_savedExportTailBars;
} ;


} // namespace lmms


#endif // LMMS_RENDER_MANAGER_H
