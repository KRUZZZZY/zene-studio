/*
 * ControlCommandsProjectNotes.cpp - project.notes_get / project.notes_set, and the notes a run without the interface keeps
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

#include "ProjectNotesText.h"

#include <QDomDocument>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QRegularExpression>

#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlReversibility.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "ProjectNotes.h"
#include "Song.h"

namespace lmms
{

namespace projectnotes
{

namespace
{

const QString ElementName = QStringLiteral("projectnotes");

//! What a run without the interface keeps: the text, and the loaded element's attributes (the notes window's
//! placement, which an older build reading the file expects to find again).
struct Kept
{
	QString html;
	QList<QPair<QString, QString>> attributes;
};

Kept& kept()
{
	static Kept instance;
	return instance;
}

gui::ProjectNotes* editor()
{
	return gui::getGUI() != nullptr ? gui::getGUI()->getProjectNotes() : nullptr;
}

} // namespace

QString html()
{
	gui::ProjectNotes* notes = editor();
	if (notes == nullptr) { return kept().html; }
	// The editor's document, exactly as a save writes it.
	QDomDocument doc;
	QDomElement parent = doc.createElement(QStringLiteral("notes"));
	doc.appendChild(parent);
	notes->SerializingObject::saveState(doc, parent);
	return parent.firstChildElement(ElementName).text();
}

void setHtml(const QString& html)
{
	if (gui::ProjectNotes* notes = editor()) { notes->setText(html); }
	else { kept().html = html; }
}

void clearKept()
{
	kept() = Kept();
}

void keepLoaded(const QDomElement& element)
{
	Kept loaded;
	loaded.html = element.text();
	const QDomNamedNodeMap attributes = element.attributes();
	for (int i = 0; i < attributes.count(); ++i)
	{
		const QDomAttr attribute = attributes.item(i).toAttr();
		loaded.attributes.append({attribute.name(), attribute.value()});
	}
	kept() = loaded;
}

void saveKept(QDomDocument& doc, QDomElement& parent)
{
	const Kept& notes = kept();
	if (notes.html.isEmpty()) { return; }
	QDomElement element = doc.createElement(ElementName);
	for (const auto& attribute : notes.attributes) { element.setAttribute(attribute.first, attribute.second); }
	element.appendChild(doc.createCDATASection(notes.html));
	parent.appendChild(element);
}

QString plainText(const QString& html)
{
	const auto insensitive = QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption;
	QString text = html;
	text.remove(QRegularExpression(QStringLiteral("<head\\b.*?</head>"), insensitive));
	text.remove(QRegularExpression(QStringLiteral("<style\\b.*?</style>"), insensitive));
	// A line end in the markup is white space, not a line of the text.
	text.replace(QRegularExpression(QStringLiteral("[\\r\\n]+")), QStringLiteral(" "));
	text.replace(QRegularExpression(QStringLiteral("<br\\s*/?>|</p>|</div>|</li>|</h[1-6]>"), insensitive), QStringLiteral("\n"));
	text.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
	text.replace(QStringLiteral("&nbsp;"), QStringLiteral(" "));
	text.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
	text.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
	text.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
	text.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
	text.replace(QStringLiteral("&apos;"), QStringLiteral("'"));
	text.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
	QStringList lines;
	for (const QString& line : text.split(QLatin1Char('\n'))) { lines.append(line.trimmed()); }
	while (!lines.isEmpty() && lines.last().isEmpty()) { lines.removeLast(); }
	while (!lines.isEmpty() && lines.first().isEmpty()) { lines.removeFirst(); }
	return lines.join(QLatin1Char('\n'));
}

QString htmlFromPlainText(const QString& text)
{
	if (text.isEmpty()) { return QString(); }
	QStringList lines;
	for (const QString& line : text.split(QLatin1Char('\n'))) { lines.append(line.toHtmlEscaped()); }
	return QStringLiteral("<p>") + lines.join(QStringLiteral("<br/>")) + QStringLiteral("</p>");
}

} // namespace projectnotes

using namespace control;

namespace
{

//! A project's notes are a page or two; the bound keeps one call from parking megabytes in the undo stack. It is
//! HALF the control server's request-line cap (ControlServer::MaxRequestLineBytes, 1 MiB) on purpose: at the cap
//! itself (as it was) notes near the limit could not arrive at all - the server refuses the LINE (invalid_args,
//! id -1) before any command sees it - so this command's own refusal, under the caller's id, was unreachable.
constexpr int MaxNotesBytes = 512 * 1024;

//! What the last project.notes_set gave and what the notes then read as. The notes editor rewrites markup into its
//! own document form, so with the interface the text just written does not compare equal to the text read back.
struct LastWrite
{
	QString given;
	QString stored;
};

LastWrite& lastWrite()
{
	static LastWrite instance;
	return instance;
}

//! Whether the notes, reading \a before, already hold \a after: the same markup, or the markup the last set gave
//! while the notes still read exactly as that set left them.
bool alreadyHolds(const QString& before, const QString& after)
{
	if (after == before) { return true; }
	const LastWrite& last = lastWrite();
	return !last.given.isNull() && after == last.given && before == last.stored;
}

QJsonObject notesJson()
{
	const QString html = projectnotes::html();
	const QString text = projectnotes::plainText(html);
	return {{QStringLiteral("html"), html}, {QStringLiteral("text"), text}, {QStringLiteral("empty"), text.isEmpty()}};
}

ControlResult notesGet(const QJsonObject&)
{
	return ControlResult::success(notesJson());
}

ControlResult notesSet(const QJsonObject& args)
{
	const bool hasHtml = args.contains(QStringLiteral("html"));
	const bool hasText = args.contains(QStringLiteral("text"));
	if (hasHtml == hasText)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("project.notes_set takes exactly one of 'html' (rich text, as project.notes_get reports "
				"it) and 'text' (plain text; an empty one clears the notes)"));
	}
	const QString after = hasHtml ? args.value(QStringLiteral("html")).toString()
		: projectnotes::htmlFromPlainText(args.value(QStringLiteral("text")).toString());
	if (after.toUtf8().size() > MaxNotesBytes)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("project.notes_set: the notes are over %1 bytes; nothing was written").arg(MaxNotesBytes));
	}
	const QString before = projectnotes::html();
	const bool changed = !alreadyHolds(before, after);
	if (changed)
	{
		projectnotes::setHtml(after);
		lastWrite() = LastWrite{after, projectnotes::html()};
		addUndoStep([before]() { projectnotes::setHtml(before); }, [after]() { projectnotes::setHtml(after); });
		Engine::getSong()->setModified();
	}
	QJsonObject result = notesJson();
	result.insert(QStringLiteral("changed"), changed);
	// The text the notes already hold: no step and NO record. A record with an inverse and no journal step is one
	// control.undo refuses as irreversible, which blocked the undo of the last real change (Rune W16).
	if (!changed) { return ControlResult::success(result); }
	result.insert(QStringLiteral("__transaction"), transactionPayload(
		QJsonObject{{QStringLiteral("html"), before}}, QStringLiteral("project.notes_set"),
		QJsonObject{{QStringLiteral("html"), before}}, true,
		QStringLiteral("action checkpoint: the recorded undo step writes the previous notes back (the notes "
			"editor's document with the interface, the engine's kept text without), which is the whole of the change")));
	return ControlResult::success(result);
}

QJsonObject notesResultSchema(bool withChanged)
{
	QJsonObject properties{{QStringLiteral("html"), stringProperty()}, {QStringLiteral("text"), stringProperty()},
		{QStringLiteral("empty"), booleanProperty()}};
	if (withChanged) { properties.insert(QStringLiteral("changed"), booleanProperty()); }
	return objectSchema(properties);
}

} // namespace

void registerProjectNotesCommands(ControlRegistry& registry)
{
	ControlCommand get;
	get.id = QStringLiteral("project.notes_get");
	get.group = QStringLiteral("project");
	get.verb = QStringLiteral("notes_get");
	get.description = QStringLiteral("The project notes - the free text a project carries (File > Project Notes): "
		"'html' is the rich text as the project file holds it, 'text' the same without markup (one line per paragraph "
		"or line break) and 'empty' whether there is any text. Read-only.");
	get.argsSchema = objectSchema({});
	get.resultSchema = notesResultSchema(false);
	get.mutating = false;
	get.handler = notesGet;
	registry.registerCommand(get);

	ControlCommand set;
	set.id = QStringLiteral("project.notes_set");
	set.group = QStringLiteral("project");
	set.verb = QStringLiteral("notes_set");
	set.description = QStringLiteral("Replace the project notes: give exactly one of 'html' (rich text, as "
		"project.notes_get reports it) and 'text' (plain text, stored as one escaped paragraph with its line breaks; "
		"an empty one clears the notes). The html given is at most 512 KiB (524288 bytes; a plain text counts as "
		"the one escaped <p> it is stored as); over that the call is refused invalid_args and nothing is written. The whole "
		"request line is bounded at 1 MiB by the server, which answers a longer one with invalid_args under id -1 "
		"and closes the connection. The reply reads the notes back ('html', 'text', 'empty') and 'changed' says "
		"whether they differ from what was there. Saved with the project, with or without the interface; one undo "
		"step, none when nothing changed.");
	set.argsSchema = objectSchema({{QStringLiteral("html"), stringProperty()}, {QStringLiteral("text"), stringProperty()}});
	set.resultSchema = notesResultSchema(true);
	set.mutating = true;
	set.handler = notesSet;
	registry.registerCommand(set);
}

} // namespace lmms
