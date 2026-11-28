/*
 * ControlRenderJob.h - a CLI render child watched from the event loop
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

#ifndef LMMS_CONTROL_RENDER_JOB_H
#define LMMS_CONTROL_RENDER_JOB_H

#include <functional>
#include <memory>

#include <QString>
#include <QStringList>

#include "ControlDeferred.h"

// Q050-518. render.render runs the shipped CLI renderer as a child process. It used to wait for that
// child on the control surface's one thread, so no other connection was answered until the render
// was done (measured: 1.4 to 10.8 s of silence on a meters-and-playhead connection). The wait is
// now this job's: the same child, the same staging and publishing (ControlRenderStaging.h), the same
// reply - reached either by blocking (every in-process caller) or from the child's finished signal
// (the control server, through control::Deferred), and listed in the task centre while it runs.

namespace lmms::control
{

//! What the child is asked to do. `staged` is the file it writes, `target` where a finished render is
//! published, `out` the path the caller named (what messages quote).
struct CliRenderRequest
{
	QStringList arguments;
	QString staged;
	QString target;
	QString out;
	//! The task centre's line for it, e.g. "Render mix.wav".
	QString title;
};

//! How it ended, as runCliRender reported it: whether the child finished inside the bound, its exit
//! code (-1 when it did not, or when the finished file could not be published) and its last words.
struct CliRenderOutcome
{
	bool finished = false;
	int exitCode = -1;
	QString diagnostics;
};

//! Start the child now and return the deferred reply for it. \p result turns the outcome into the
//! command's result; it runs exactly once, on this thread, whichever way the wait is taken.
std::shared_ptr<Deferred> startCliRender(const CliRenderRequest& request,
	std::function<ControlResult(const CliRenderOutcome&)> result);

//! The last thing a failed child said on stderr: the closing line of the log at \p path, or the whole
//! tail while it is short. Empty when there is nothing to read.
QString renderLastWords(const QString& path);

} // namespace lmms::control

#endif // LMMS_CONTROL_RENDER_JOB_H
