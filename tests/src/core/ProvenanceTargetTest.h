/*
 * ProvenanceTargetTest.h - cluster new-p10-324: the <z:change> `target` is an
 *                          OBJECT ADDRESS, so only a before-state field that
 *                          NAMES an object may supply it.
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

// Split out of ProvenanceSectionTest.cpp (the train's file-length ratchet: that
// file is already at its measured length), the way cluster 3145's interleaved
// dither case was split into ExportWavDitherInterleavedTest.h: declared in that
// test's class body and DEFINED here, out of line, so the slots are that test's
// own and reuse its pristine fixture, loadProject() and heldChanges().

	//! THE TARGET FIELD (new-p10-324): the target is an OBJECT ADDRESS, so only
	//! a before-state field that NAMES an object may supply it. track.rename
	//! records {track: "trk-<n>", name: "<previous name>"}
	//! (ControlCommandsArrangement.cpp:399), and QJsonObject iterates its keys
	//! in sorted order - `name` before `track` - so a track NAMED "trk-7" was
	//! recorded as the entry's target while the state's real address sat in
	//! `track`. Driven through the seam the registry itself uses.
void ProvenanceSectionTest::aTrackNameThatLooksLikeAnAddressIsNotRecordedAsTheTarget()
	{
		loadProject(m_pristine);
		provenance::recordChange(QStringLiteral("track.rename"),
			QJsonObject{{QStringLiteral("name"), QStringLiteral("trk-7")},
				{QStringLiteral("track"), QStringLiteral("trk-4")}},
			QJsonObject{{QStringLiteral("track"), QStringLiteral("trk-4")}});

		const QList<provenance::Change> changes = heldChanges();
		QCOMPARE(changes.size(), 1);
		QCOMPARE(changes.at(0).target, QStringLiteral("trk-4"));
	}

	//! The other half: a state that names NO object records NO target, even when
	//! its only string happens to spell an address. A track NAME is user data,
	//! never an address, so it must not become one on its own either.
void ProvenanceSectionTest::aStateWithNoAddressFieldRecordsNoTarget()
	{
		loadProject(m_pristine);
		provenance::recordChange(QStringLiteral("project.save"),
			QJsonObject{{QStringLiteral("name"), QStringLiteral("clip-9")}},
			QJsonObject{{QStringLiteral("path"), QStringLiteral("save.mmp")}});

		const QList<provenance::Change> changes = heldChanges();
		QCOMPARE(changes.size(), 1);
		QVERIFY2(changes.at(0).target.isEmpty(),
			qPrintable(QStringLiteral("a name was recorded as the target: %1")
				.arg(changes.at(0).target)));
	}

	//! Precedence among the states that DO name two objects is unchanged: the
	//! first address field in the object's own key order still wins (note
	//! transforms record {clip, track, ...}), so fixing the name must not
	//! re-order the rest.
void ProvenanceSectionTest::theFirstAddressFieldInKeyOrderIsStillTheTarget()
	{
		loadProject(m_pristine);
		provenance::recordChange(QStringLiteral("note.transform"),
			QJsonObject{{QStringLiteral("track"), QStringLiteral("trk-2")},
				{QStringLiteral("clip"), QStringLiteral("clip-9")}},
			QJsonObject{{QStringLiteral("clip"), QStringLiteral("clip-9")}});

		const QList<provenance::Change> changes = heldChanges();
		QCOMPARE(changes.size(), 1);
		QCOMPARE(changes.at(0).target, QStringLiteral("clip-9"));
	}

	//! END TO END, through the command that produces the shape: renaming a track
	//! to a name that spells an address records the TRACK's address as the
	//! target of the next rename, not the name it is replacing.
void ProvenanceSectionTest::aRenamedTrackKeepsItsAddressAsTheTarget()
	{
		loadProject(m_pristine);
		const ControlResult added = ControlRegistry::instance()->invoke(
			QStringLiteral("track.add"),
			QJsonObject{{QStringLiteral("type"), QStringLiteral("instrument")}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		const QString address = added.result.value(QStringLiteral("track")).toString();
		QVERIFY2(!address.isEmpty(), "track.add must report its stable trk-<n> id");

		const QString spelledLikeAnAddress = QStringLiteral("trk-9999");
		QVERIFY(address != spelledLikeAnAddress);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("track.rename"),
			QJsonObject{{QStringLiteral("track"), address},
				{QStringLiteral("name"), spelledLikeAnAddress}}).ok);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("track.rename"),
			QJsonObject{{QStringLiteral("track"), address},
				{QStringLiteral("name"), QStringLiteral("bass")}}).ok);

		const QList<provenance::Change> changes = heldChanges();
		QCOMPARE(changes.size(), 3);
		QCOMPARE(changes.at(2).command, QStringLiteral("track.rename"));
		QCOMPARE(changes.at(2).target, address);
	}
