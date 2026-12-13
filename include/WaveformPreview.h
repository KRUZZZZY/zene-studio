/*
 * WaveformPreview.h - the browser's waveform of the selected sample (browser.peaks)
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

#ifndef LMMS_GUI_WAVEFORM_PREVIEW_H
#define LMMS_GUI_WAVEFORM_PREVIEW_H

#include <QList>
#include <QString>
#include <QVector>
#include <QWidget>

#include "BrowserPeakCache.h"
#include "lmms_export.h"

namespace lmms::gui
{

/*! WF-010: the waveform of the sample selected in the browser, drawn from browser.peaks - the
 *  same bounded peak cache an agent reads, so the picture and the socket agree. Nothing is
 *  decoded here: an unreadable file, or a path that is not audio, shows its reason as text. */
class LMMS_EXPORT WaveformPreview : public QWidget
{
	Q_OBJECT
public:
	explicit WaveformPreview(QWidget* parent = nullptr);

	/*! Show @a path's waveform (empty clears it). A long file not in the peak cache is analysed in the background
	 *  (browser.peaks_start, Q050-010): this returns false at once and the waveform appears when the job ends.
	 *  Selecting something else cancels the job. Returns whether peaks were read now. */
	bool setPath(const QString& path);
	QString path() const { return m_path; }
	//! The peaks drawn, as (min, max) pairs; empty when none.
	const QVector<QPair<float, float>>& peaks() const { return m_peaks; }
	QString message() const { return m_message; }

	QSize sizeHint() const override;

protected:
	void paintEvent(QPaintEvent* event) override;

private:
	bool readPeaks();
	void showMessage(const QString& message);
	void cancelPending();

	QString m_pendingTask;  //!< the app.tasks id of the analysis this view waits for, if any
	QString m_path;
	QString m_message;
	QVector<QPair<float, float>> m_peaks;
	/*! The same buckets as \a m_peaks, with the answer's own frame length and span: the
	 *  width is mapped to the file's frames, not to one bucket per column. The answer's
	 *  spans are ceiling-sized, so the last ones can run past the end of the file and a
	 *  bucket per column would compress the waveform and draw a silent tail. */
	QList<BrowserPeak> m_buckets;
	qint64 m_frames = 0;
	qint64 m_bucketFrames = 0;
	double m_seconds = 0;
};

} // namespace lmms::gui

#endif // LMMS_GUI_WAVEFORM_PREVIEW_H
