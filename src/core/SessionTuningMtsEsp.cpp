/*
 * SessionTuningMtsEsp.cpp - the MTS-ESP publication half of SessionTuning
 *                           (board card #712)
 *
 * The vendored thirdparty/mts-esp/ pair (upstream ODDSound/MTS-ESP, 0BSD -
 * see the README beside the files) is a SHIM: at static initialisation it
 * dlopen's upstream's separately-installed IPC core (libMTS.so) if one is
 * there, and every MTS_* call is an inert no-op if it is not. The wrapper
 * exposes no "am I connected" call, so the presence probe asks the loader
 * directly - that is what makes mts.master_set's refusal honest instead of
 * a silent no-op dressed as a success. Split out of SessionTuning.cpp for
 * the file-length ratchet; all four functions are members of SessionTuning.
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
 * License along with this program (see COPYING); if not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "SessionTuning.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "thirdparty/mts-esp/libMTSMaster.h"

namespace lmms
{

bool SessionTuning::mtsEspLibraryPresent()
{
#ifdef LMMS_TESTING
	// Controllable-backend seam (new-p17-169 r2, test builds only): the
	// ZENE_TEST_MTS_ESP_PRESENT environment variable, when set and non-empty,
	// forces the presence answer ("0" forces absent) so a test can drive the
	// armed-master state machine on a box with no libMTS.so installed - the
	// wrapper's MTS_* calls stay inert no-ops there, which is all the state
	// machine needs. Checked before the cache so a test can toggle it within
	// one process; production builds never see this code.
	const QByteArray forced = qgetenv("ZENE_TEST_MTS_ESP_PRESENT");
	if (!forced.isEmpty()) { return forced != "0"; }
#endif
	// Cached: the wrapper loads (or fails to load) the IPC core once, at
	// static initialisation, and that cannot change for the life of the
	// process. The probe asks the LOADER - the wrappers expose no
	// "connected" call, and MTS_CanRegisterMaster() answers true with no
	// library at all (thirdparty/mts-esp/README.md records that reading).
	static const bool present = []() {
#ifdef _WIN32
		// The wrapper loads LIBMTS.dll from the Known Folder; ask for it by
		// base name. UNVERIFIED on a Windows builder - there is none in this
		// wave (docs/KNOWN-LIMITATIONS.md), so a Windows arm is a typed
		// refusal until someone measures it.
		return GetModuleHandleW(L"LIBMTS.dll") != nullptr;
#else
		// The two paths libMTSMaster.cpp's POSIX load_lib() tries, in order.
		// RTLD_NOLOAD: the wrapper already loaded the library if it exists,
		// so this only LOOKS - it never pulls a new dependency in.
		const char* const paths[] = {
#ifdef __APPLE__
			"/Library/Application Support/MTS-ESP/libMTS.dylib",
#endif
			"/usr/local/lib/libMTS.so"};
		for (const char* path : paths)
		{
			if (void* handle = dlopen(path, RTLD_NOW | RTLD_NOLOAD))
			{
				dlclose(handle);
				return true;
			}
		}
		return false;
#endif
	}();
	return present;
}

int SessionTuning::firstUnmappedKey() const
{
	const Table& table = m_tables[m_front.load(std::memory_order_acquire)];
	for (int key = 0; key < TableSize; ++key)
	{
		if (!(table.frequencies[key] > 0.0)) { return key; }
	}
	return -1;
}

int SessionTuning::unmappedKeyCount() const
{
	const Table& table = m_tables[m_front.load(std::memory_order_acquire)];
	int count = 0;
	for (int key = 0; key < TableSize; ++key)
	{
		if (!(table.frequencies[key] > 0.0)) { ++count; }
	}
	return count;
}

QString SessionTuning::unmappedTableError() const
{
	return QStringLiteral("the session tuning table has %1 unmapped key(s) "
		"(first at key %2, frequency 0) - MTS-ESP needs a live frequency for "
		"all 128 keys, so this table cannot be published and the master is "
		"not armed; map every key (a keymap without unmapped entries) or "
		"reset to 12-TET, then arm again")
		.arg(unmappedKeyCount()).arg(firstUnmappedKey());
}

bool SessionTuning::setMtsMaster(bool enabled, QString* error)
{
	if (!enabled)
	{
		MTS_DeregisterMaster();
		m_masterEnabled = false;
		return true;
	}
	// Checked before the library: a holed table is unpublishable even with
	// libMTS.so installed, and the refusal writes nothing either way (a
	// master armed earlier stays armed with the table it published).
	if (firstUnmappedKey() >= 0)
	{
		if (error != nullptr) { *error = unmappedTableError(); }
		return false;
	}
	if (!mtsEspLibraryPresent())
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("the MTS-ESP IPC library is not installed (upstream "
				"ODDSound/MTS-ESP's libMTS.so, Linux: /usr/local/lib/libMTS.so) - the master "
				"calls would be inert no-ops, so arming is refused rather than faked "
				"(thirdparty/mts-esp/README.md; docs/KNOWN-LIMITATIONS.md)");
		}
		return false;
	}
	MTS_RegisterMaster();
	m_masterEnabled = true;
	if (publishToMtsEsp()) { return true; }
	// A commit holed the table between the check above and the publish; the
	// failed publish has already brought the master down, so success is
	// never claimed for a table clients did not receive.
	if (error != nullptr) { *error = unmappedTableError(); }
	return false;
}

QJsonObject SessionTuning::mtsEspJson() const
{
	const bool present = mtsEspLibraryPresent();
	QJsonObject mts;
	mts.insert(QStringLiteral("library"), present
		? QStringLiteral("present") : QStringLiteral("absent"));
	mts.insert(QStringLiteral("master_enabled"), present && m_masterEnabled);
	mts.insert(QStringLiteral("unmapped_keys"), unmappedKeyCount());
	mts.insert(QStringLiteral("clients"), present ? MTS_GetNumClients() : 0);
	return mts;
}

bool SessionTuning::publishToMtsEsp()
{
	if (!m_masterEnabled || !mtsEspLibraryPresent()) { return false; }
	const Table& table = m_tables[m_front.load(std::memory_order_acquire)];
	for (int key = 0; key < TableSize; ++key)
	{
		// An unmapped key has no frequency to publish; MTS-ESP's master table
		// wants 128 live values, so a table with holes is NOT published. The
		// master comes down with the failed publish: staying registered
		// would leave clients on the previously published table while the
		// state claims this one is published. mts.get_state shows the table
		// and the unmapped count as they are either way.
		if (!(table.frequencies[key] > 0.0))
		{
			MTS_DeregisterMaster();
			m_masterEnabled = false;
			return false;
		}
	}
	MTS_SetNoteTunings(table.frequencies.data());
	const QByteArray name = m_source.toUtf8();
	MTS_SetScaleName(name.left(127).constData());
	return true;
}

} // namespace lmms
