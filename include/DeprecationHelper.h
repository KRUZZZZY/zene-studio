/*
 * DeprecationHelper.h - This file contains the declarations of helper functions
 * which helps centralize the #ifdefs preprocessors regarding deprecation based on Qt versions.
 * The functions are defined differently based on the callers' Qt versions.
 *
 * Copyright (c) 2020 Tien Dat Nguyen <ntd.bk.k56/at/gmail.com>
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

#ifndef LMMS_DEPRECATIONHELPER_H
#define LMMS_DEPRECATIONHELPER_H

#include <cmath>
#include <type_traits>

#include <QDomDocument>
#include <QFontMetrics>
#include <QColor>
#include <QJsonValue>
#include <QKeySequence>
#include <QVariant>
#include <QWheelEvent>

namespace lmms
{

/**
 * @brief position is a backwards-compatible adapter for
 * QDropEvent::position and pos functions.
 * @param me
 * @return the position of the drop event
 */
inline QPoint position(const QDropEvent* de)
{
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	return de->position().toPoint();
#else
	return de->pos();
#endif
}

/**
 * @brief position is a backwards-compatible adapter for
 * QMouseEvent::position and pos functions.
 * @param me
 * @return the position of the mouse event
 */
inline QPoint position(const QMouseEvent* me)
{
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	return me->position().toPoint();
#else
	return me->pos();
#endif
}

/**
 * @brief positionF is a backwards-compatible adapter for
 * QMouseEvent::position and localPos functions.
 * @param me
 * @return the position of the mouse event
 */
inline QPointF positionF(const QMouseEvent* me)
{
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	return me->position();
#else
	return me->localPos();
#endif
}

/**
 * @brief globalPosition is a backwards-compatible adapter for
 * QMouseEvent::globalPosition and globalPos functions.
 * @param me
 * @return the global position of the mouse event
 */
inline QPoint globalPosition(const QMouseEvent* me)
{
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	return me->globalPosition().toPoint();
#else
	return me->globalPos();
#endif
}

//! Backwards-compatible adapter for QJsonValue::toInteger (Qt 6 only). Qt 6 returns the default for anything
//! that is not a whole number representable as qint64; so does the Qt 5 branch, with one deliberate tightening:
//! a Qt 5 number is a double, so integers at or above 2^53 in magnitude may already have been rounded by the
//! parse (9007199254740993 arrives as 9007199254740992.0) and cannot be told apart from exact ones. The Qt 5
//! branch therefore returns the default for |number| >= 2^53 instead of handing back an altered integer; the
//! Qt 6 branch keeps the full qint64 range because it can hold programmatic integers exactly.
inline qint64 jsonInteger(const QJsonValue& value, qint64 defaultValue = 0)
{
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	return value.toInteger(defaultValue);
#else
	if (!value.isDouble()) { return defaultValue; }
	const double number = value.toDouble();
	// NaN fails the first test, infinities and out-of-range values the others; 2^53 itself is out of range
	// because it is the first magnitude at which consecutive integers stop being distinct doubles.
	if (!(number == std::floor(number)) || std::abs(number) >= 9007199254740992.0)
	{
		return defaultValue;
	}
	return static_cast<qint64>(number);
#endif
}

//! Backwards-compatible adapter for QColor::isValidColorName (Qt 6.4); Qt 5 spells it isValidColor.
inline bool isValidColorName(const QString& name)
{
#if (QT_VERSION >= QT_VERSION_CHECK(6, 4, 0))
	return QColor::isValidColorName(name);
#else
	return QColor::isValidColor(name);
#endif
}

namespace detail
{

template<typename T>
inline constexpr bool IsKeyOrModifier = std::is_same_v<T, Qt::Key>
	|| std::is_same_v<T, Qt::Modifier> || std::is_same_v<T, Qt::KeyboardModifier>;

} // namespace detail

/**
 * @brief Combines Qt key and modifier arguments together,
 * replacing `A | B` which was deprecated in C++20
 * due to the enums being different types. (P1120R0)
 * @param args Any number of Qt::Key, Qt::Modifier, or Qt::KeyboardModifier
 * @return The combination of the given keys/modifiers as a QKeySequence
 */
template<typename... Args> requires (detail::IsKeyOrModifier<Args> && ...)
inline QKeySequence keySequence(Args... args)
{
	return (0 | ... | static_cast<int>(args));
}

/**
 * @brief typeId is a backwards-compatible adapter for
 * QVariant::typeId and type functions.
 * @param variant
 * @return the type id of the variant
 */
inline QMetaType::Type typeId(const QVariant& variant)
{
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	return static_cast<QMetaType::Type>(variant.typeId());
#else
	return static_cast<QMetaType::Type>(variant.type());
#endif
}

//! Backwards-compatible adapter for QDomDocument::setContent
inline bool setContent(QDomDocument& doc, const QByteArray& text,
	QString* errorMsg = nullptr, int* errorLine = nullptr, int* errorColumn = nullptr)
{
#if (QT_VERSION >= QT_VERSION_CHECK(6, 5, 0))
	auto result = doc.setContent(text, QDomDocument::ParseOption::Default);
	if (result) { return true; }
	if (errorMsg) { *errorMsg = std::move(result.errorMessage); }
	if (errorLine) { *errorLine = static_cast<int>(result.errorLine); }
	if (errorColumn) { *errorColumn = static_cast<int>(result.errorColumn); }
	return false;
#else
	return doc.setContent(text, errorMsg, errorLine, errorColumn);
#endif
}

//! Backwards-compatible adapter for QDomDocument::setContent
inline bool setContent(QDomDocument& doc, QIODevice* dev, bool namespaceProcessing,
	QString* errorMsg = nullptr, int* errorLine = nullptr, int* errorColumn = nullptr)
{
#if (QT_VERSION >= QT_VERSION_CHECK(6, 5, 0))
	const auto options = namespaceProcessing
		? QDomDocument::ParseOption::UseNamespaceProcessing
		: QDomDocument::ParseOption::Default;
	auto result = doc.setContent(dev, options);
	if (result) { return true; }
	if (errorMsg) { *errorMsg = std::move(result.errorMessage); }
	if (errorLine) { *errorLine = static_cast<int>(result.errorLine); }
	if (errorColumn) { *errorColumn = static_cast<int>(result.errorColumn); }
	return false;
#else
	return doc.setContent(dev, namespaceProcessing, errorMsg, errorLine, errorColumn);
#endif
}

} // namespace lmms

#endif // LMMS_DEPRECATIONHELPER_H
