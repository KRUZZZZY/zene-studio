/*
 * ControlRegistryCommandCount.h - the measured size of the command registry.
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
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston,
 * MA 02110-1301 USA.
 */

#ifndef ZENE_TESTS_CONTROL_REGISTRY_COMMAND_COUNT_H
#define ZENE_TESTS_CONTROL_REGISTRY_COMMAND_COUNT_H

//! The registry's size with the packager kill switch OFF (`-DZENE_TELEMETRY=OFF`).
//! MEASURED, never derived: a count computed from `commandIds()` cannot disagree
//! with `commandIds()`, so it would ratchet nothing, and the no-tautology gate
//! refuses one. Measured 2026-12-04 against this tree's release configuration
//! (telemetry ON, stem separation ON, no WASM sandbox) with
//!   QT_QPA_PLATFORM=offscreen python3 tests/control-commands-snapshot.py build/zene
//! which reported `live ids 940 command(s)` and agreed id for id with the
//! committed snapshot; minus the two ids only a telemetry build registers
//! (`registerTelemetryCommands`, src/core/ControlCommandsTelemetry.cpp:269) that
//! is 938.
//!
//! cluster 4999: the assertion in ControlRegistryTest carried 863, a Q050-317.1
//! measurement that the 0.5.0 command groups had outgrown. It stayed invisible
//! because that assertion is compiled only into the OFF configuration, which no
//! gate builds; ControlRegistryCommandCountTest now asserts this same number in
//! the release configuration every lane does build.
//!
//! A mismatch at the tip is a finding: re-measure with the command above and
//! update the numbers here, not the assertions.
constexpr int kTelemetryOffCommandCount = 938;

//! telemetry.consent and telemetry.status: the whole group the kill switch removes.
constexpr int kTelemetryCommandCount = 2;

#endif // ZENE_TESTS_CONTROL_REGISTRY_COMMAND_COUNT_H
