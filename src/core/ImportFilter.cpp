/*
 * ImportFilter.cpp - base-class for all import-filters
 *
 * Copyright (c) 2006-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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


#include <algorithm>
#include <memory>
#include <utility>
#include <vector>
// qWarning() << ... below needs the complete QDebug; <QtGlobal> only forward-declares
// the class, and Qt5's widget headers do not drag it in (see
// docs/QDEBUG-CLASS-AND-MIME-RENAME.md).
#include <QDebug>
#include <QMessageBox>

#include "ImportFilter.h"
#include "UnattendedRun.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "PatternStore.h"
#include "Song.h"
#include "Track.h"
#include "TrackContainer.h"
#include "PluginFactory.h"
#include "ProjectJournal.h"


namespace lmms
{

using std::unique_ptr;

ImportFilter::ImportFilter( const QString & _file_name,
							const Descriptor * _descriptor ) :
	Plugin( _descriptor, nullptr ),
	m_file( _file_name )
{
}





void ImportFilter::import( const QString & _file_to_import,
							TrackContainer* tc )
{
	const bool successful = tryImportFile( _file_to_import, tc );

	if( successful == false )
	{
		// This box is raised on the import path, which an agent instance can
		// drive (--import) with nobody to click it (task #625).
		if (!lmms::isUnattendedRun())
		{
			QMessageBox::information( nullptr,
				TrackContainer::tr( "Couldn't import file" ),
				TrackContainer::tr( "Couldn't find a filter for "
						"importing file %1.\n"
						"You should convert this file "
						"into a format supported by "
						"Zene Studio using another software."
						).arg( _file_to_import ),
					QMessageBox::Ok,
					QMessageBox::NoButton );
		}
		else
		{
			qWarning() << TrackContainer::tr( "Couldn't find a filter for importing file %1." )
					.arg( _file_to_import );
		}
	}
}




namespace
{

//! The tracks every container an import filter writes to held before one
//! attempt: the target container, the song (MidiImport adds its tempo and
//! time-signature lanes there) and the pattern store (HydrogenImport adds its
//! drum tracks there). The journal is paused while a filter runs, so a track
//! it creates and then abandons (it returns false or throws) has no undo
//! record; this is what takes such a track back out.
class ImportAttemptTracks
{
public:
	explicit ImportAttemptTracks(TrackContainer* tc)
	{
		remember(tc);
		remember(Engine::getSong());
		remember(Engine::patternStore());
	}

	//! Deletes, newest first, every track that is in a container now and was
	//! not there before the attempt. The container is read again after each
	//! delete, so a track whose removal takes another one with it is never
	//! reached through a stale list.
	void removeAdded() const
	{
		for (const auto& [container, before] : m_before)
		{
			while (Track* added = newestAdded(*container, before)) { deleteTrack(added); }
		}
	}

private:
	static Track* newestAdded(const TrackContainer& container, const TrackContainer::TrackList& before)
	{
		const TrackContainer::TrackList& now = container.tracks();
		for (auto it = now.rbegin(); it != now.rend(); ++it)
		{
			if (std::find(before.begin(), before.end(), *it) == before.end()) { return *it; }
		}
		return nullptr;
	}

	void remember(TrackContainer* container)
	{
		if (container == nullptr) { return; }
		for (const auto& entry : m_before)
		{
			if (entry.first == container) { return; }
		}
		m_before.emplace_back(container, container->tracks());
	}

	//! The product's own delete (TrackContainerView::deleteTrackView): the
	//! render is held off while the track leaves its container, and the
	//! track's view closes itself from Track::destroyedTrack().
	static void deleteTrack(Track* track)
	{
		AudioEngine* audio = Engine::audioEngine();
		if (audio != nullptr) { audio->requestChangeInModel(); }
		delete track;
		if (audio != nullptr) { audio->doneChangeInModel(); }
	}

	std::vector<std::pair<TrackContainer*, TrackContainer::TrackList>> m_before;
};

} // namespace




bool ImportFilter::tryImportFile( const QString & fileToImport, TrackContainer* tc )
{
	bool successful = false;

	QByteArray s = fileToImport.toUtf8();
	s.detach();

	// do not record changes while importing files
	ProjectJournal* journal = Engine::projectJournal();
	const bool j = journal->isJournalling();
	struct JournallingRestore
	{
		ProjectJournal* journal;
		bool previousState;
		~JournallingRestore() { journal->setJournalling( previousState ); }
	} restore{ journal, j };
	journal->setJournalling( false );

	for (const Plugin::Descriptor* desc : getPluginFactory()->descriptors(Plugin::Type::ImportFilter))
	{
		unique_ptr<Plugin> p(Plugin::instantiate( desc->name, nullptr, s.data() ));
		auto filter = dynamic_cast<ImportFilter*>(p.get());
		if (filter == nullptr) { continue; }

		// A filter that gives up (false) or fails (throws) part-way through a
		// malformed file must not leave what it already built in the project.
		const ImportAttemptTracks attempt(tc);
		try
		{
			successful = filter->tryImport(tc);
		}
		catch (...)
		{
			attempt.removeAdded();
			throw;
		}
		if (successful) { break; }
		attempt.removeAdded();
	}

	return successful;
}




bool ImportFilter::openFile()
{
	if( m_file.open( QFile::ReadOnly ) == false )
	{
		// No modal in an unattended run (--control-socket / no display): the
		// caller gets the typed failure instead of a wait on a click (#625).
		if (!lmms::isUnattendedRun())
		{
			QMessageBox::critical( nullptr,
				TrackContainer::tr( "Couldn't open file" ),
				TrackContainer::tr( "Couldn't open file %1 "
							"for reading.\nPlease make "
							"sure you have read-"
							"permission to the file and "
							"the directory containing the "
							"file and try again!" ).arg(
								m_file.fileName() ),
					QMessageBox::Ok,
					QMessageBox::NoButton );
		}
		else
		{
			qWarning() << TrackContainer::tr( "Couldn't open file %1 for reading." )
					.arg( m_file.fileName() );
		}
		return false;
	}
	return true;
}



} // namespace lmms
