/*
 * ProjectOpenLoadErrorsTest.cpp - cluster new-p17-21: what `project.open`
 * reports as `error_count`.
 *
 * The handler groups the load's errors by message - Song::collectError() keeps
 * ONE entry per distinct sentence and counts the occurrences in its value, and
 * Song::errorSummary() prints "(repeated N times)" for the ones that happened
 * more than once - and then reported the number of GROUPS as `error_count`.
 * Five samples missing the same way were therefore one load error in the reply
 * while the list beside it said count 5. `error_count` is now the sum of those
 * per-message counts, so the total agrees with the list it summarises.
 *
 * The fixture needs no plugin, sample or controller: each mixer channel
 * declares more effects than it carries, which the EffectChain reader reports
 * through Song::collectError, so N channels failing the same way are N
 * occurrences of ONE message. A project whose chains declare what they carry
 * is the negative control: the counting must not invent an error for it.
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

#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "DataFile.h"
#include "Engine.h"
#include "Song.h"

using namespace lmms;

namespace
{

bool writeText( const QString& path, const QString& text )
{
	QFile file( path );
	if( !file.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
	{
		return false;
	}
	return file.write( text.toUtf8() ) >= 0;
}


ControlResult run( const QString& id, const QJsonObject& args = {} )
{
	return ControlRegistry::instance()->invoke( id, args );
}


//! A project whose MIXER holds one channel per entry in `declaredEffects`, each
//! declaring that many effects and carrying none. Every such channel collects
//! the SAME load error from the EffectChain reader ("numofeffects declares N
//! effect(s), but 0 <effect> element(s) are present; loaded all of them"), so
//! the file is a deterministic source of REPEATED load errors that needs no
//! plugin, sample or controller to load. Nothing else in it can fail, so the
//! error list a caller reads back is exactly the one this fixture declares.
QString projectWithDeclaredEffects( const QList<int>& declaredEffects )
{
	DataFile fresh( DataFile::Type::SongProject );
	const QString version = fresh.documentElement().attribute( QStringLiteral( "version" ) );
	QString channels;
	for( int index = 0; index < declaredEffects.size(); ++index )
	{
		channels += QString( QStringLiteral(
			"      <mixerchannel num=\"%1\" name=\"ch%1\" muted=\"0\" soloed=\"0\" volume=\"1\">\n"
			"        <fxchain numofeffects=\"%2\" enabled=\"0\"/>\n"
			"      </mixerchannel>\n" ) ).arg( index ).arg( declaredEffects.at( index ) );
	}
	return QString( QStringLiteral(
		"<?xml version=\"1.0\"?>\n"
		"<lmms-project version=\"%1\" type=\"song\" creator=\"Zene Studio\">\n"
		"  <head bpm=\"140\" mastervol=\"100\" timesig_numerator=\"4\" timesig_denominator=\"4\" masterpitch=\"0\"/>\n"
		"  <song>\n"
		"    <trackcontainer type=\"song\"/>\n"
		"    <mixer>\n%2    </mixer>\n"
		"  </song>\n"
		"</lmms-project>\n" ) ).arg( version, channels );
}


//! A fresh session that has just OPENED the fixture above through project.open.
//! An unwritable fixture comes back as a failed reply, so a caller asserts one
//! thing - `opened.ok` - and never measures a half-made file.
ControlResult openDeclaredEffectsProject( const QTemporaryDir& dir, const QList<int>& declaredEffects )
{
	const QString project = dir.filePath( QStringLiteral( "declared-effects.mmp" ) );
	Song* song = Engine::getSong();
	song->clearProject();
	song->setLoadOnLaunch( false );
	if( !writeText( project, projectWithDeclaredEffects( declaredEffects ) ) )
	{
		return ControlResult::failure( ControlErrorKind::Refused,
			QStringLiteral( "the fixture could not be written: %1" ).arg( project ) );
	}
	return run( QStringLiteral( "project.open" ), {{ QStringLiteral( "path" ), project }} );
}


//! What the reply reports for the chain error that declares `declared` effects:
//! its `count` field, or -1 when no entry carries that sentence.
int occurrencesOfDeclared( const QJsonArray& errors, int declared )
{
	const QString needle = QStringLiteral( "declares %1 effect" ).arg( declared );
	for( const QJsonValue& value : errors )
	{
		const QJsonObject entry = value.toObject();
		if( entry.value( QStringLiteral( "message" ) ).toString().contains( needle ) )
		{
			return entry.value( QStringLiteral( "count" ) ).toInt();
		}
	}
	return -1;
}

} // namespace


class ProjectOpenLoadErrorsTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		Engine::init( true );
		ControlRegistry::setReady( true );
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady( false );
		Engine::destroy();
	}

	//! Five channels failing the same way are five load errors reported as ONE
	//! message whose own `count` is 5 - and the total the caller reads back has
	//! to agree with those counts.
	void repeatedLoadErrorsCountOccurrences()
	{
		QTemporaryDir dir;
		QVERIFY( dir.isValid() );

		const ControlResult opened = openDeclaredEffectsProject( dir, { 4, 4, 4, 4, 4 } );
		QVERIFY2( opened.ok, qPrintable( opened.errorMessage ) );
		const QJsonArray errors = opened.result.value( QStringLiteral( "errors" ) ).toArray();
		QCOMPARE( errors.size(), 1 );
		QCOMPARE( occurrencesOfDeclared( errors, 4 ), 5 );
		QVERIFY( opened.result.value( QStringLiteral( "loaded_with_errors" ) ).toBool() );
		QCOMPARE( opened.result.value( QStringLiteral( "error_count" ) ).toInt(), 5 );
	}

	//! The mixed shape: two channels that fail the same way and one that fails
	//! differently are three load errors in two messages, so the total is the
	//! SUM of the per-message counts - not the list length, and not the largest.
	void distinctAndRepeatedLoadErrorsAreSummed()
	{
		QTemporaryDir dir;
		QVERIFY( dir.isValid() );

		const ControlResult opened = openDeclaredEffectsProject( dir, { 4, 7, 4 } );
		QVERIFY2( opened.ok, qPrintable( opened.errorMessage ) );
		const QJsonArray errors = opened.result.value( QStringLiteral( "errors" ) ).toArray();
		QCOMPARE( errors.size(), 2 );
		QCOMPARE( occurrencesOfDeclared( errors, 4 ), 2 );
		QCOMPARE( occurrencesOfDeclared( errors, 7 ), 1 );
		QCOMPARE( opened.result.value( QStringLiteral( "error_count" ) ).toInt(), 3 );
	}

	//! Behaviour preservation: a project whose chains declare what they carry
	//! loads with no error at all, so the total is 0 and the flag is false -
	//! counting occurrences must not invent an error for a good file.
	void aCleanLoadReportsNoErrors()
	{
		QTemporaryDir dir;
		QVERIFY( dir.isValid() );

		const ControlResult opened = openDeclaredEffectsProject( dir, { 0, 0 } );
		QVERIFY2( opened.ok, qPrintable( opened.errorMessage ) );
		QCOMPARE( opened.result.value( QStringLiteral( "errors" ) ).toArray().size(), 0 );
		QCOMPARE( opened.result.value( QStringLiteral( "error_count" ) ).toInt(), 0 );
		QCOMPARE( opened.result.value( QStringLiteral( "loaded_with_errors" ) ).toBool(), false );
	}
};

QTEST_GUILESS_MAIN( ProjectOpenLoadErrorsTest )
#include "ProjectOpenLoadErrorsTest.moc"
