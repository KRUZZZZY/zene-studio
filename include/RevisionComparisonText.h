/*
 * RevisionComparisonText.h - a revisions.compare reply as the lines a person reads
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

#ifndef LMMS_GUI_REVISION_COMPARISON_TEXT_H
#define LMMS_GUI_REVISION_COMPARISON_TEXT_H

#include <QJsonObject>
#include <QString>

#include "lmms_export.h"

namespace lmms::gui
{

//! Whether \a reply is a revisions.compare reply: the two sides and the comparison of them.
LMMS_EXPORT bool isRevisionComparison(const QJsonObject& reply);

/*! \a reply (a revisions.compare result) as at most \a maxLines lines a person can read: which two
 *  revisions, whether they are the same bytes, the size and element counts on each side and the tags
 *  whose counts differ. The comparison is structural - when no tag count differs but the bytes do,
 *  the line says the difference lies inside elements' settings, which the counts cannot show. */
LMMS_EXPORT QString revisionComparisonText(const QJsonObject& reply, int maxLines);

} // namespace lmms::gui

#endif // LMMS_GUI_REVISION_COMPARISON_TEXT_H
