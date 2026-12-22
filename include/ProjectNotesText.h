/*
 * ProjectNotesText.h - the project notes as text the engine holds (project.notes_get / notes_set)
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

#ifndef LMMS_PROJECT_NOTES_TEXT_H
#define LMMS_PROJECT_NOTES_TEXT_H

#include <QString>

#include "lmms_export.h"

class QDomDocument;
class QDomElement;

/*! The project notes - the `<projectnotes>` element of a project file, rich text as HTML.
 *
 *  Upstream keeps them in the notes window's editor and nowhere else, so a run without the interface (the served
 *  engine, a script) could neither read nor write them: a loaded project's element was carried through a save as an
 *  unclaimed section nothing looked into. With the interface the editor stays the one owner and these functions go
 *  through it; without it the element is claimed and its text kept here, written back by Song's save and cleared
 *  with the project. */
namespace lmms::projectnotes
{

//! The notes as they would be saved: HTML, empty when there are none.
LMMS_EXPORT QString html();
//! Replaces the notes (the editor's document with the interface, the kept text without).
LMMS_EXPORT void setHtml(const QString& html);

//! Without the interface: forget the kept notes (a project is being closed).
LMMS_EXPORT void clearKept();
//! Without the interface: keep a loaded project's `<projectnotes>` element, attributes included.
LMMS_EXPORT void keepLoaded(const QDomElement& element);
//! Without the interface: write the kept element under @a parent; nothing when there are no notes, so a project
//! that never had any keeps the bytes it always had.
LMMS_EXPORT void saveKept(QDomDocument& doc, QDomElement& parent);

//! The text of @a html without its markup: one line per paragraph or line break, entities resolved.
LMMS_EXPORT QString plainText(const QString& html);
//! @a text as HTML: escaped, one paragraph, its lines broken with `<br/>`; empty for empty text.
LMMS_EXPORT QString htmlFromPlainText(const QString& text);

} // namespace lmms::projectnotes

#endif // LMMS_PROJECT_NOTES_TEXT_H
