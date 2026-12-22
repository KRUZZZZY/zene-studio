/*
 * PatchWiring.cpp - the authored wiring of a derived routing graph.
 *
 * @see include/PatchWiring.h for what this is and for the three bounds it
 * states. This file is data and parsing only: no RoutingGraph, no EffectChain,
 * no audio path, which is why it can be tested without an Engine.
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

#include "PatchWiring.h"

#include <QDomDocument>
#include <QDomElement>
#include <QJsonObject>
#include <QJsonValue>

#include <cmath>
#include <limits>

namespace lmms
{

namespace
{

constexpr auto INPUT_TEXT = "input";
constexpr auto EFFECT_PREFIX = "effect:";

//! Reads one `from_port`/`to_port` field. Absent (or null) means the node's own
//! port 0. Present but not a JSON integer that fits an int - a string, a
//! fraction, an out-of-range number - is malformed and rejected: silently
//! keeping the default would wire a different port than the caller asked for,
//! and port 0 usually exists, so nothing downstream would object.
bool readPortField(const QJsonValue& value, int* port)
{
	if (value.isUndefined() || value.isNull()) { return true; }
	if (!value.isDouble()) { return false; }
	const double number = value.toDouble();
	if (!std::isfinite(number) || std::floor(number) != number
		|| number < static_cast<double>(std::numeric_limits<int>::min())
		|| number > static_cast<double>(std::numeric_limits<int>::max()))
	{
		return false;
	}
	*port = static_cast<int>(number);
	return true;
}

//! The project-file form (@see PatchWiring::saveXml)
constexpr auto XML_ELEMENT = "patchwiring";
constexpr auto XML_EDGE = "edge";

//! Reads one <edge>'s port attribute: absent means port 0, as in the JSON form;
//! present but not an integer is malformed.
bool readXmlPort(const QDomElement& entry, const QString& name, int* port)
{
	if (!entry.hasAttribute(name)) { return true; }
	bool ok = false;
	const int value = entry.attribute(name).toInt(&ok);
	if (!ok) { return false; }
	*port = value;
	return true;
}

//! One saved <edge>, or false (and @a error) when a reference or a port is malformed
bool readXmlEdge(const QDomElement& entry, PatchEdge* edge, QString* error)
{
	if (!PatchRef::parse(entry.attribute(QStringLiteral("from")), &edge->from, error)
		|| !PatchRef::parse(entry.attribute(QStringLiteral("to")), &edge->to, error))
	{
		return false;
	}
	if (!readXmlPort(entry, QStringLiteral("fromport"), &edge->fromPort)
		|| !readXmlPort(entry, QStringLiteral("toport"), &edge->toPort))
	{
		if (error != nullptr) { *error = QStringLiteral("edge port is not an integer"); }
		return false;
	}
	return true;
}

} // namespace

auto PatchRef::input() -> PatchRef
{
	PatchRef ref;
	ref.m_none = false;
	ref.m_input = true;
	return ref;
}

auto PatchRef::effect(int index) -> PatchRef
{
	PatchRef ref;
	ref.m_none = false;
	ref.m_index = index;
	return ref;
}

auto PatchRef::toString() const -> QString
{
	if (m_none) { return QString(); }
	if (m_input) { return QString::fromLatin1(INPUT_TEXT); }
	return QString::fromLatin1(EFFECT_PREFIX) + QString::number(m_index);
}

auto PatchRef::parse(const QString& text, PatchRef* ref, QString* error) -> bool
{
	const auto fail = [error](const QString& message) {
		if (error != nullptr) { *error = message; }
		return false;
	};
	if (ref == nullptr) { return fail(QStringLiteral("no reference to fill")); }

	const QString wanted = text.trimmed();
	if (wanted == QString::fromLatin1(INPUT_TEXT))
	{
		*ref = input();
		return true;
	}
	if (!wanted.startsWith(QString::fromLatin1(EFFECT_PREFIX)))
	{
		return fail(QStringLiteral("'%1' is not a node reference: use \"input\" or \"effect:<index>\"")
			.arg(text));
	}

	bool ok = false;
	const int index = wanted.mid(static_cast<int>(sizeof(EFFECT_PREFIX)) - 1).toInt(&ok);
	if (!ok || index < 0)
	{
		return fail(QStringLiteral("'%1' is not a node reference: an effect index is a "
			"non-negative integer").arg(text));
	}
	*ref = effect(index);
	return true;
}

auto PatchRef::equals(const PatchRef& other) const -> bool
{
	// An unset reference equals only another unset one: "names no node" is a
	// state, not "effect 0".
	if (m_none || other.m_none) { return m_none == other.m_none; }
	if (m_input != other.m_input) { return false; }
	return m_input || m_index == other.m_index;
}

void PatchWiring::clear()
{
	m_edges.clear();
	m_output = PatchRef();
}

auto PatchWiring::equals(const PatchWiring& other) const -> bool
{
	if (m_edges.size() != other.m_edges.size()) { return false; }
	if (!m_output.equals(other.m_output)) { return false; }

	for (std::size_t i = 0; i < m_edges.size(); ++i)
	{
		const PatchEdge& mine = m_edges[i];
		const PatchEdge& theirs = other.m_edges[i];
		if (mine.fromPort != theirs.fromPort || mine.toPort != theirs.toPort
			|| !mine.from.equals(theirs.from) || !mine.to.equals(theirs.to))
		{
			return false;
		}
	}
	return true;
}

auto PatchWiring::linear(int effectCount) -> PatchWiring
{
	PatchWiring wiring;
	if (effectCount <= 0) { return wiring; }

	wiring.addEdge(PatchEdge{PatchRef::input(), 0, PatchRef::effect(0), 0});
	for (int i = 1; i < effectCount; ++i)
	{
		wiring.addEdge(PatchEdge{PatchRef::effect(i - 1), 0, PatchRef::effect(i), 0});
	}
	wiring.setOutput(PatchRef::effect(effectCount - 1));
	return wiring;
}

auto PatchWiring::toJson() const -> QJsonArray
{
	QJsonArray edges;
	for (const PatchEdge& edge : m_edges)
	{
		QJsonObject entry;
		entry.insert(QStringLiteral("from"), edge.from.toString());
		entry.insert(QStringLiteral("from_port"), edge.fromPort);
		entry.insert(QStringLiteral("to"), edge.to.toString());
		entry.insert(QStringLiteral("to_port"), edge.toPort);
		edges.append(entry);
	}
	return edges;
}

auto PatchWiring::fromJson(const QJsonArray& array, PatchWiring* wiring, QString* error) -> bool
{
	const auto fail = [error](const QString& message) {
		if (error != nullptr) { *error = message; }
		return false;
	};
	if (wiring == nullptr) { return fail(QStringLiteral("no wiring to fill")); }

	// The array is the caller's - a control request's `edges`, or the canvas's
	// own wiring - and every entry below becomes a PatchEdge in the vector.
	// Without a bound, one request turns its whole array into a second copy on
	// the control thread and validateWiring() then walks the copy edge by edge.
	// Refused BEFORE anything is read, so a refusal costs the array that already
	// exists rather than the copy it would have made.
	if (array.size() > MaxEdges)
	{
		return fail(QStringLiteral("the edge list has %1 entries and the limit is %2 (PatchWiring::MaxEdges): "
			"a chain's graph holds one node per effect, one input port each, so a real wiring is far inside it")
			.arg(static_cast<qlonglong>(array.size())).arg(MaxEdges));
	}

	// Parsed into a local first: a malformed entry halfway through must not leave
	// a half-built wiring behind.
	PatchWiring parsed;
	for (const QJsonValue& value : array)
	{
		if (!value.isObject()) { return fail(QStringLiteral("every edge must be an object")); }
		const QJsonObject entry = value.toObject();

		PatchEdge edge;
		if (!PatchRef::parse(entry.value(QStringLiteral("from")).toString(), &edge.from, error)
			|| !PatchRef::parse(entry.value(QStringLiteral("to")).toString(), &edge.to, error))
		{
			return false;
		}
		// A JSON integer, or the port the node has when the field is absent. A
		// field that is present but is not an integer - a string, a fraction, a
		// number too large for an int - is malformed input, not port 0: silently
		// keeping the default would wire a different port than the caller asked
		// for, and port 0 usually exists, so nothing downstream would object.
		if (!readPortField(entry.value(QStringLiteral("from_port")), &edge.fromPort)
			|| !readPortField(entry.value(QStringLiteral("to_port")), &edge.toPort))
		{
			return fail(QStringLiteral("edge port is not an integer"));
		}
		parsed.addEdge(edge);
	}

	*wiring = parsed;
	return true;
}

void PatchWiring::saveXml(QDomDocument& doc, QDomElement& parent) const
{
	if (isEmpty()) { return; }  // the derivation is the absence of the element

	QDomElement element = doc.createElement(QString::fromLatin1(XML_ELEMENT));
	element.setAttribute(QStringLiteral("output"), m_output.toString());
	for (const PatchEdge& edge : m_edges)
	{
		QDomElement entry = doc.createElement(QString::fromLatin1(XML_EDGE));
		entry.setAttribute(QStringLiteral("from"), edge.from.toString());
		entry.setAttribute(QStringLiteral("fromport"), edge.fromPort);
		entry.setAttribute(QStringLiteral("to"), edge.to.toString());
		entry.setAttribute(QStringLiteral("toport"), edge.toPort);
		element.appendChild(entry);
	}
	parent.appendChild(element);
}

auto PatchWiring::loadXml(const QDomElement& parent, PatchWiring* wiring, QString* error) -> bool
{
	if (wiring == nullptr) { return false; }
	wiring->clear();

	const QDomElement element = parent.firstChildElement(QString::fromLatin1(XML_ELEMENT));
	if (element.isNull()) { return true; }

	// Parsed into a local first, as fromJson does: a malformed edge must not
	// leave a half-built wiring behind.
	PatchWiring parsed;
	for (QDomElement entry = element.firstChildElement(QString::fromLatin1(XML_EDGE)); !entry.isNull();
		entry = entry.nextSiblingElement(QString::fromLatin1(XML_EDGE)))
	{
		PatchEdge edge;
		if (!readXmlEdge(entry, &edge, error)) { return false; }
		parsed.addEdge(edge);
	}
	// An element with no <edge> and no output attribute is the derivation, the
	// absence saveXml() writes for one. An output-only element is a real wiring
	// (the authored bypass), so the edge count alone does not decide.
	const QString outputText = element.attribute(QStringLiteral("output"));
	if (parsed.edges().empty() && outputText.isEmpty()) { return true; }
	if (!PatchRef::parse(outputText, &parsed.m_output, error)) { return false; }

	*wiring = parsed;
	return true;
}

} // namespace lmms
