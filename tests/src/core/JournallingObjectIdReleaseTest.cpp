/*
 * JournallingObjectIdReleaseTest.cpp - the id a journalling object gives back.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio (an LMMS-derived product).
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

// THE BUG (cluster new-p21-201). A JournallingObject built with no live
// engine gets id 0 - the constructor stores it there on purpose and says so
// (src/core/JournallingObject.cpp, "id() 0 means \"no journal saw this
// object\" ... and the destructor's freeID() is skipped for the same reason").
// The destructor only checked that a journal EXISTS, not that this object was
// ever registered in it, so destroying such an object while an engine is up
// called freeID( 0 ). ProjectJournal::freeID is reallocID( _id, nullptr ), a
// plain `m_joIDs[_id] = nullptr` - so the journal's id table gained an entry
// for id 0, an id allocID() never hands out (every id it returns carries
// EO_ID_MSB, ProjectJournal.cpp). changeID() had the same hole on its own
// freeID() of the OLD id: an object that was never registered (id 0) frees 0
// before taking its new id.
//
// THE CONTRACT THIS TEST PINS DOWN. The journal's table holds only the ids
// the journal allocated: nothing an object does - being destroyed, or being
// given an id it did not have - may create an entry for id 0. The negative
// control is the normal path: an object the journal DID register still frees
// its id on destruction, so the guard cannot pass by doing nothing.
//
// No timing, no threads, no sleeps: the engine is brought up once, and every
// case reads the journal's own map (ProjectJournal::journallingObjects).

#include "Engine.h"
#include "JournallingObject.h"
#include "ProjectJournal.h"

#include <QDomDocument>
#include <QDomElement>
#include <QString>
#include <QtTest>

#include <memory>

namespace
{

//! A concrete journalling object, plus the one seam this test needs: changeID()
//! is protected, and an object re-bound to an id is what its second case drives.
class ProbeObject : public lmms::JournallingObject
{
public:
	QString nodeName() const override
	{
		return QStringLiteral( "probeobject" );
	}

	void saveSettings( QDomDocument &, QDomElement & ) override {}
	void loadSettings( const QDomElement & ) override {}

	//! JournallingObject::changeID(): the object asks for \a id instead of the one it holds.
	void claimId( const lmms::jo_id_t id )
	{
		changeID( id );
	}
};

//! Whether the journal's id table holds the id a never-registered object carries.
bool journalClaimsIdZero( const lmms::ProjectJournal * journal )
{
	return journal->journallingObjects().contains( 0 );
}

} // namespace


class JournallingObjectIdReleaseTest : public QObject
{
	Q_OBJECT

private slots:

	void initTestCase()
	{
		// The precondition the two cases rest on: the objects below are built
		// BEFORE the engine, so no journal saw them and each carries id 0.
		QVERIFY( lmms::Engine::projectJournal() == nullptr );
		m_destroyed = std::make_unique<ProbeObject>();
		m_reassigned = std::make_unique<ProbeObject>();
		QCOMPARE( m_destroyed->id(), lmms::jo_id_t{ 0 } );
		QCOMPARE( m_reassigned->id(), lmms::jo_id_t{ 0 } );

		lmms::Engine::init( true );
		QVERIFY( lmms::Engine::projectJournal() != nullptr );
	}

	void cleanupTestCase()
	{
		// A case that bailed out early leaves its object for here, which is
		// still a destruction under a live journal - the path under test.
		m_destroyed.reset();
		m_reassigned.reset();
		lmms::Engine::destroy();
	}

	//! Negative control: an object the journal registered still frees its id,
	//! so the cases below cannot pass by the destructor doing nothing at all.
	void destroyingARegisteredObjectStillFreesItsId()
	{
		lmms::ProjectJournal * journal = lmms::Engine::projectJournal();
		QVERIFY( journal != nullptr );

		auto registered = std::make_unique<ProbeObject>();
		const lmms::jo_id_t id = registered->id();
		QVERIFY( id != 0 );
		QCOMPARE( journal->journallingObject( id ), static_cast<lmms::JournallingObject *>( registered.get() ) );

		registered.reset();

		// Freed means "no longer a live object there": the entry itself is kept
		// (freeID keeps the journalling history of an id), the object is not.
		QVERIFY( journal->journallingObject( id ) == nullptr );
	}

	//! THE BUG: an object built with no journal is destroyed while one is live.
	void destroyingAnUnregisteredObjectDoesNotClaimIdZero()
	{
		lmms::ProjectJournal * journal = lmms::Engine::projectJournal();
		QVERIFY( journal != nullptr );
		// A case that ran before this one may have left the entry behind (that
		// is the bug), and clearJournal() drops the entries of freed ids, so
		// this starts from a table that holds only live objects.
		journal->clearJournal();
		QVERIFY( !journalClaimsIdZero( journal ) );
		QCOMPARE( m_destroyed->id(), lmms::jo_id_t{ 0 } );

		m_destroyed.reset();

		QVERIFY2( !journalClaimsIdZero( journal ),
			"~JournallingObject() called freeID( 0 ) for an id the journal never allocated, "
			"so the journal's id table now holds an entry for id 0" );
	}

	//! The same hole in changeID(): the object frees the id it holds (0) before
	//! taking the id it was given.
	void reassigningAnUnregisteredObjectDoesNotClaimIdZero()
	{
		lmms::ProjectJournal * journal = lmms::Engine::projectJournal();
		QVERIFY( journal != nullptr );
		journal->clearJournal();
		QVERIFY( !journalClaimsIdZero( journal ) );

		// A real id, released again: the claim below cannot collide, and the
		// value is not a guess at the allocator's next pick.
		lmms::jo_id_t free_id = 0;
		{
			ProbeObject donor;
			free_id = donor.id();
		}
		QVERIFY( free_id != 0 );
		QVERIFY( journal->journallingObject( free_id ) == nullptr );
		QCOMPARE( m_reassigned->id(), lmms::jo_id_t{ 0 } );

		m_reassigned->claimId( free_id );

		QCOMPARE( m_reassigned->id(), free_id );
		QCOMPARE( journal->journallingObject( free_id ), static_cast<lmms::JournallingObject *>( m_reassigned.get() ) );
		QVERIFY2( !journalClaimsIdZero( journal ),
			"changeID() called freeID( 0 ) for the id the object held before it was ever "
			"registered, so the journal's id table now holds an entry for id 0" );
	}

	void registeredZeroIdIsReleasedOnDestruction()
	{
		auto * journal = lmms::Engine::projectJournal();
		auto object = std::make_unique<ProbeObject>();
		object->claimId( 0 );
		QCOMPARE( journal->journallingObject( 0 ), static_cast<lmms::JournallingObject *>( object.get() ) );
		object.reset();
		QVERIFY( journal->journallingObject( 0 ) == nullptr );
	}

	void registeredZeroIdIsReleasedOnReassignment()
	{
		auto * journal = lmms::Engine::projectJournal();
		ProbeObject object;
		const auto originalId = object.id();
		object.claimId( 0 );
		QCOMPARE( journal->journallingObject( 0 ), static_cast<lmms::JournallingObject *>( &object ) );
		object.claimId( originalId );
		QCOMPARE( object.id(), originalId );
		QVERIFY( journal->journallingObject( 0 ) == nullptr );
	}

private:
	std::unique_ptr<ProbeObject> m_destroyed;
	std::unique_ptr<ProbeObject> m_reassigned;
};

QTEST_GUILESS_MAIN( JournallingObjectIdReleaseTest )

#include "JournallingObjectIdReleaseTest.moc"
