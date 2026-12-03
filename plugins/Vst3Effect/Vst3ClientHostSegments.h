/*
 * Vst3ClientHostSegments.h - the two mapped segments of one out-of-process
 *                            VST3 instance (Q050-265.1)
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#ifndef LMMS_VST3_CLIENT_HOST_SEGMENTS_H
#define LMMS_VST3_CLIENT_HOST_SEGMENTS_H

#include <QString>

#include "SharedMemory.h"
#include "Vst3ClientHost.h"
#include "Vst3ClientLink.h"

namespace lmms::vst3
{

/*! The two mapped segments. A class of its own so <SharedMemory.h> stays out of
 *  Vst3ClientHost.h: that header is included by the plug-in modules and by
 *  tests, and the mapping template is an implementation detail. Defined here
 *  rather than in Vst3ClientHost.cpp because the file reached the tree's
 *  500-line ratchet: the test seams and the export barrier live in
 *  Vst3ClientHostExport.cpp and need the same type. */
class ClientHost::Segments
{
public:
	SharedMemory<unsigned char[]> link;
	SharedMemory<unsigned char[]> init;
	link::Shared* shared = nullptr;
	unsigned char* base = nullptr;
	//! The keys this session's segments were created under: the client is told
	//! them on its command line, so they belong to the session, not to the frame.
	QString linkKey;
	QString initKey;
};

} // namespace lmms::vst3

#endif // LMMS_VST3_CLIENT_HOST_SEGMENTS_H
