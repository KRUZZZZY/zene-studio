/*
 * SafeStartPrompt.h - the safe-start offer a person gets at startup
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

#ifndef LMMS_GUI_SAFE_START_PROMPT_H
#define LMMS_GUI_SAFE_START_PROMPT_H

#include <functional>

#include <QString>

#include "lmms_export.h"

class QMessageBox;

namespace lmms::gui
{

/*! The offer of a start the previous session did not live through: when safe-start mode is
 *  active (a crash marker was found at launch, include/SafeStart.h), ask ONCE how THIS session
 *  should load - "Start in Safe Mode" (the default: the third-party plug-in instances the
 *  project references stay skipped, which is the state the session is already in) or "Load
 *  Plug-ins Anyway" (safeStart::setSkipEnabled(false), the session-scoped half of the load-time
 *  predicate, so this session's project loads its third-party plug-ins and the crash marker is
 *  left alone for the next launch). Returns true when the offer was made - that is, when this
 *  session runs safe - and false in every ordinary session, which is never asked anything.
 *
 *  Called by main() beside the crash reporter's own startup offers, before the project is
 *  loaded, so the answer is in effect for that load. An unattended run (UnattendedRun.h: an
 *  agent instance or no display) is offered nothing modal - main()'s stderr line and
 *  safestart.get_state are its offer - because a box there waits on a click that never comes
 *  (task #625). @a ask replaces the box for tests; it returns true for "Start in Safe Mode".
 *
 *  GUI SWEEP gui-1129: before this, the offer only went to stderr and to the control surface,
 *  so a person starting after a crash was never shown it (docs/KNOWN-LIMITATIONS.md carried the
 *  absence). */
LMMS_EXPORT bool offerSafeStart(const std::function<bool(const QString&)>& ask = {});

/*! The box offerSafeStart() shows, built from the crashed session's own record: the title, the
 *  question, "Start in Safe Mode" (default, object name `safeStartAccept`) and "Load Plug-ins
 *  Anyway" (object name `safeStartDecline`). The CALLER owns it. It is public so a test can drive
 *  the real controls (click the buttons, grab the box) instead of an injectable answer, and it is
 *  what offerSafeStart() execs in a person's run. */
LMMS_EXPORT QMessageBox* buildSafeStartPrompt();

} // namespace lmms::gui

#endif // LMMS_GUI_SAFE_START_PROMPT_H
