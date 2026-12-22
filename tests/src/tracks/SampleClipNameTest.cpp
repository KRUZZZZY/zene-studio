/*
 * SampleClipNameTest.cpp - a sample clip's name is part of its serialized state (Q050-521)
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

// SampleClip::saveSettings never wrote the clip's name and loadSettings never read it, while every other clip
// type does both. So a named sample clip (an import's file name, clip.rename) came back unnamed from a project
// file AND from every journal restore - a track checkpoint's undo, clip.move to another track. These pin the
// three halves of the fix: the name round-trips, an unnamed clip writes no attribute (older projects and
// projects without named sample clips serialise byte for byte as before), and absence resets the name.

#include <QDomDocument>
#include <QtTest>

#include "Engine.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"

using namespace lmms;

namespace
{

QDomElement saved(SampleClip& clip, QDomDocument& document)
{
	QDomElement element = document.createElement(QStringLiteral("sampleclip"));
	document.appendChild(element);
	clip.saveSettings(document, element);
	return element;
}

SampleClip* newClip(SampleTrack& track)
{
	return dynamic_cast<SampleClip*>(track.createClip(TimePos(0)));
}

} // namespace

class SampleClipNameTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	void aNamedClipKeepsItsNameThroughSaveAndLoad()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* source = newClip(track);
		QVERIFY(source != nullptr);
		source->setName(QStringLiteral("take one"));
		QDomDocument document;
		const QDomElement element = saved(*source, document);
		QCOMPARE(element.attribute(QStringLiteral("name")), QStringLiteral("take one"));
		SampleClip* copy = newClip(track);
		copy->loadSettings(element);
		QCOMPARE(copy->name(), QStringLiteral("take one"));
	}

	void anUnnamedClipWritesNoNameAttribute()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* clip = newClip(track);
		QVERIFY(clip->name().isEmpty());
		QDomDocument document;
		QVERIFY(!saved(*clip, document).hasAttribute(QStringLiteral("name")));
	}

	//! A file (or a checkpoint) without the attribute loads unnamed, whatever the clip was called.
	void anAbsentNameResetsTheClipsName()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* unnamed = newClip(track);
		QDomDocument document;
		const QDomElement element = saved(*unnamed, document);
		SampleClip* named = newClip(track);
		named->setName(QStringLiteral("renamed later"));
		named->loadSettings(element);
		QVERIFY(named->name().isEmpty());
	}
};

QTEST_GUILESS_MAIN(SampleClipNameTest)
#include "SampleClipNameTest.moc"
