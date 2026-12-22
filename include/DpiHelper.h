/*
 * DpiHelper.h - helpers for scaling hard-coded design sizes to the display
 *
 * Copyright (c) 2026 Zachariah Markusson <zachariahmarkusson@gmail.com>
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

#ifndef LMMS_GUI_DPI_HELPER_H
#define LMMS_GUI_DPI_HELPER_H

#include <QGuiApplication>
#include <QScreen>

namespace lmms::gui
{

//! Returns the factor by which the display scaling enlarges the UI, i.e. the
//! device pixel ratio of the primary screen. Qt keeps widget geometry in
//! device-independent pixels: a 20 px widget covers 20 logical pixels at
//! every scale factor and the compositor renders it at 20 * factor physical
//! pixels, so a design size handed to a geometry API must NOT be multiplied
//! by this factor - doing so applies the display scale twice (cluster 5054).
//! The factor is kept for the callers that genuinely need physical pixels:
//! pixel buffers (QImage/QPixmap) that must carry the display's resolution.
//! Returns 1.0 if there is no screen, e.g. when running headless.
inline float displayScaleFactor()
{
	const auto screen = QGuiApplication::primaryScreen();
	return screen ? static_cast<float>(screen->devicePixelRatio()) : 1.0f;
}

//! A hard-coded design size for a widget geometry API (setFixedHeight,
//! setFixedSize, a style-sheet px length, ...). Widget geometry is already
//! in device-independent pixels, so the design size IS the logical size and
//! no scaling is applied; Qt renders it at factor * designPixels physical
//! pixels. Kept as the one seam every hard-coded size goes through so the
//! logical-vs-physical contract lives in one place.
inline int scaledPixels(int designPixels)
{
	return designPixels;
}

//! Inverse of scaledPixels(): a widget geometry value is already a logical
//! (device-independent) size, so no unscaling is applied either. Kept next
//! to scaledPixels() so a round trip stays visibly a pair.
inline int unscaledPixels(int displayPixels)
{
	return displayPixels;
}

} // namespace lmms::gui

#endif // LMMS_GUI_DPI_HELPER_H
