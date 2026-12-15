/*
 * ScriptConsole.h - script console output for the LMMS/Zene Lua API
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

#ifndef LMMS_SCRIPT_CONSOLE_H
#define LMMS_SCRIPT_CONSOLE_H

#include <QString>
#include <QStringList>

struct lua_State;

namespace lmms
{

/*! \brief The script console: script-visible output on the DAW's logging path.
 *
 *  Before this existed, `print()` and `lmms.log()` only appended to
 *  ScriptEngine's in-memory capture buffer (`m_logMessages`), which nothing
 *  renders: a script that printed for debugging was silent unless a host
 *  happened to call takeLogMessages() afterwards. The console streams each
 *  captured line onto Qt's message log - the same path every other qInfo() /
 *  qWarning() in the product takes, so it lands in the terminal (or in whatever
 *  handler a build installs) while the script is still running.
 *
 *  Threading: streamLine() runs on the script worker thread (`print` and
 *  `lmms.log()` calls) and on the apply side (the MIDI-out mirror in
 *  ScriptEngine::applyCommand). It takes no lock the audio thread can observe
 *  and is never called from an audio-thread path. setEnabled() is a diagnostic
 *  switch and is typically called once, before a run.
 */
namespace ScriptConsole
{

/*! Per-run output capture with limits on retained characters and lines. */
class CaptureBuffer
{
public:
	void reset();
	//! Append a line or the truncation notice; true only for the first dropped line.
	bool append(QStringList& messages, const QString& line);
	//! True once a line has been dropped, after which every later line is dropped
	//! too: the console stops streaming at the notice, as the buffer stops here.
	bool limitReached() const { return m_limitReached; }
	static const QString& truncationNotice();
	//! The per-run character limit; the single source for the capture cap.
	static constexpr qsizetype characterLimit() { return 1024 * 1024; }

private:
	qsizetype m_characters{0};
	qsizetype m_lines{0};
	bool m_limitReached{false};
};

//! Turn streaming on or off. On by default; only a host that already prints the
//! captured lines itself (the headless `--run-script` path, which owns stdout)
//! should turn it off, or every line is emitted twice.
void setEnabled(bool enabled);
bool enabled();

/*! Write one already-captured line to the console.
 *
 *  The line is prefixed with "lua:" so DAW diagnostics stay distinguishable
 *  from script output. A no-op while disabled, and for an empty line.
 */
void streamLine(const QString& line);

/*! \brief Appends every `print` argument to \a message, up to characterLimit().
 *
 *  Each argument is converted inside a Lua protected call. The conversion runs
 *  the value's `__tostring`, which is script code and may raise - and an
 *  unprotected raise is a longjmp that runs no C++ destructor, so it would
 *  strand \a message's buffer for the life of the process (cluster
 *  new-p14-291). Protected, the raise comes back as a status instead; the
 *  caller owns \a message and raises it again only after \a message is gone.
 *
 *  \return LUA_OK, or the failed conversion's status with its error object on
 *          top of the Lua stack. \a message keeps what was appended before the
 *          failure, and the caller decides whether to log it (it does not).
 */
int appendPrintArguments(lua_State* L, QString& message, int count);

} // namespace ScriptConsole

} // namespace lmms

#endif // LMMS_SCRIPT_CONSOLE_H
