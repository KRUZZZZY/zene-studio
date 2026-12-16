/*
 * Vst3String128Test.cpp - the host's one String128 -> QString conversion, bounded by its buffer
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

#include <QtTest>

#include <QString>

#include "Vst3HostInternals.h"

namespace lmms::vst3
{

namespace
{

//! The width of the SDK's fixed string: `typedef TChar String128[128]` (pluginterfaces/vst/vsttypes.h).
constexpr int String128Units = 128;
//! Units a guard string carries behind the buffer, so an over-read cannot stop on a zero.
constexpr int TailUnits = 8;

/*! A String128 with non-zero units behind it, so a conversion that looks for a terminator instead
 * of stopping at the buffer's 128 units has somewhere to run: the read reaches `tail` and the text
 * it returns is longer than the buffer, which a test sees in the QString rather than in a crash. */
struct GuardedString128
{
	String128 text{};
	char16_t tail[TailUnits]{};
};

void fill(char16_t* units, int count, char16_t value)
{
	for (int i = 0; i < count; ++i) { units[i] = value; }
}

//! Writes the first @a count units of @a source, which must reach a terminator there or earlier.
void put(char16_t* units, const char16_t* source, int count)
{
	for (int i = 0; i < count; ++i) { units[i] = source[i]; }
}

auto lastUnitOfABufferWithTerminator() -> GuardedString128
{
	GuardedString128 guarded;
	fill(guarded.text, String128Units - 1, u'C');
	fill(guarded.tail, TailUnits, u'D');
	return guarded;
}

} // namespace

//! The conversion the host applies to every String128 a plug-in fills in: its bus names, its
//! parameter titles, short titles and units, its value-to-text strings and its note-expression
//! titles. A plug-in may fill all 128 units and leave no terminator (cluster new-p16-260).
class Vst3String128Test : public QObject
{
	Q_OBJECT

private slots:
	void terminatedText();
	void stopsAtTheFirstTerminator();
	void emptyText();
	void terminatorInTheLastUnit();
	void aFullBufferIsBoundedByItsUnits();
	void textIsNotTrimmed();
};

void Vst3String128Test::terminatedText()
{
	String128 text{};
	put(text, u"Gain", 4);
	QCOMPARE(string128ToQString(text), QStringLiteral("Gain"));
}

void Vst3String128Test::stopsAtTheFirstTerminator()
{
	String128 text{};
	put(text, u"AB\0CD", 5);
	QCOMPARE(string128ToQString(text), QStringLiteral("AB"));
}

void Vst3String128Test::emptyText()
{
	String128 text{};
	QVERIFY(string128ToQString(text).isEmpty());
}

//! The 127 units a plug-in wrote are all kept: the terminator inside the buffer ends the text, the
//! buffer's width does not.
void Vst3String128Test::terminatorInTheLastUnit()
{
	const auto guarded = lastUnitOfABufferWithTerminator();
	const QString text = string128ToQString(guarded.text);
	QVERIFY(text.size() == String128Units - 1);
	QCOMPARE(text, QString(String128Units - 1, QLatin1Char('C')));
}

/*! A plug-in that fills all 128 units leaves no terminator. The host must hand Qt the 128 units and
 * read no further: the 8 non-zero units in `tail` are not part of the string. */
void Vst3String128Test::aFullBufferIsBoundedByItsUnits()
{
	GuardedString128 guarded;
	fill(guarded.text, String128Units, u'A');
	fill(guarded.tail, TailUnits, u'B');
	const QString text = string128ToQString(guarded.text);
	QVERIFY(text.size() == String128Units);
	QCOMPARE(text, QString(String128Units, QLatin1Char('A')));
}

//! Surrounding spaces are the caller's business: Vst3Host.cpp trims the parameter titles it builds,
//! Vst3HostReports.cpp keeps a note-expression title as the plug-in wrote it.
void Vst3String128Test::textIsNotTrimmed()
{
	String128 text{};
	put(text, u" Gain ", 6);
	QCOMPARE(string128ToQString(text), QStringLiteral(" Gain "));
}

} // namespace lmms::vst3

QTEST_GUILESS_MAIN(lmms::vst3::Vst3String128Test)

#include "Vst3String128Test.moc"
