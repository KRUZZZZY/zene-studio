/*
 * ws2tcpip.h - host stand-in for the Winsock extensions header that Link's
 *              Windows port includes.
 *
 * Test-only (see winsock2.h beside this file). The port includes <ws2tcpip.h>
 * for getaddrinfo and the sockaddr_in6 helpers; the code paths this stand-in
 * serves never reach them, so the header only has to exist and must not
 * conflict with the host's own definitions.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#pragma once

#include <winsock2.h>
