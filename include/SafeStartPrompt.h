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

#include "lmms_export.h"

class QMessageBox;
class QWidget;

namespace lmms::gui
{

/*! The offer of a start the previous session did not live through, as ONE NON-MODAL startup
 *  notice - the MissingDevicesNotice pattern (Qt::NonModal and show(), never exec()), so it is
 *  on screen while the project loads instead of holding the startup path still until someone
 *  clicks. It offers "Start in Safe Mode" (the default: the third-party plug-in instances the
 *  project references stay skipped, which is the state the session is already in) and "Load
 *  Plug-ins Anyway" (safestart::setSkipEnabled(false), the session-scoped half of the load-time
 *  predicate, so this session's project loads its third-party plug-ins; the crash marker is left
 *  alone, so the next launch is offered again).
 *
 *  @a parent is the main window, so the notice belongs to the window it is about. Returns the
 *  notice, or null - with nothing shown - when this session did not start safe. It deletes
 *  itself when closed, so the caller must not keep the pointer. EVERY launch whose marker is
 *  present is offered it, an unattended agent instance (UnattendedRun.h) included: a non-modal
 *  notice cannot block the instance, so there is no click that never comes to wait for.
 *
 *  Once it is really on screen it records that fact for the control surface
 *  (safestart::setOfferShown, safestart.get_state's offer.shown), so "was the offer displayed?"
 *  is answerable instead of a claim.
 *
 *  Called by main()'s startup path (announceSafeStart) once the main window is up and before the
 *  project is loaded, so the answer is in effect for that load. GUI SWEEP gui-1129: before this,
 *  the offer only went to stderr and to the control surface, so a person starting after a crash
 *  was never shown it (docs/KNOWN-LIMITATIONS.md carried the absence). */
LMMS_EXPORT QMessageBox* showSafeStartNotice(QWidget* parent);

} // namespace lmms::gui

#endif // LMMS_GUI_SAFE_START_PROMPT_H
