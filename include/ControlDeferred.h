/*
 * ControlDeferred.h - a command whose reply comes later, so other connections are served meanwhile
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

#ifndef LMMS_CONTROL_DEFERRED_H
#define LMMS_CONTROL_DEFERRED_H

#include <functional>
#include <memory>

#include <QJsonObject>
#include <QString>

#include "ControlRegistry.h"
#include "lmms_export.h"

// Q050-518 (Rune E2; docs/RENDER-CHILD-WAIT.md).
//
// The control surface is served from ONE thread. A command that waits there - render.render waits for
// a child process for seconds - stops every other connection: meters, the playhead, events. This
// header is how such a command hands its WAIT back to the event loop without changing what it answers.
//
// A handler that can wait asynchronously does its main-thread work as before, starts the slow part,
// and returns `control::deferReply(deferred)`. `deferred` carries the same wait in two forms:
//
//   wait()      block until the work is done and return the command's result. This is what the
//               handler did before, and it is what every caller that needs the answer NOW still gets:
//               ControlRegistry::invoke() from Lua, a menu, another command, a unit test.
//   whenDone(f) arrange for f(result) to be called once, later, on the registry's thread.
//
// Only one dispatcher asks for the second form: control::invokeDeferred(), used by the control
// server. So over the socket the connection that sent the command gets the SAME reply line it always
// got, when the work is done, and every other connection is served in between. A connection is still
// strictly one request, one reply, in order: its next request is not read until its reply has gone.
//
// What may be deferred: a top-level call of a command that is not `mutating`. A mutating command's
// undo step, transaction record and project_changed event are written around its handler, from its
// result; a deferred one is therefore finished with wait() inside the dispatch, exactly as before.
// The same holds for a call another command makes (a wrapper needs its child's answer to go on).

namespace lmms::control
{

struct Deferred
{
	using Finish = std::function<void(const ControlResult&)>;

	//! Block the calling thread until the work is done; the command's result. Called at most once,
	//! and never after whenDone.
	std::function<ControlResult()> wait;
	//! Call \p finish exactly once with the command's result, on the registry's thread, when the work
	//! is done. Called at most once, and never after wait.
	std::function<void(Finish)> whenDone;
};

//! Handler side. Registers \p deferred as this call's pending reply and returns the placeholder the
//! handler must return as its own result. The placeholder is never sent: the dispatch replaces it
//! with the deferred result (now, through wait(), or later, through whenDone()).
LMMS_EXPORT ControlResult deferReply(std::shared_ptr<Deferred> deferred);

//! Dispatcher side: ControlRegistry::invoke() for a dispatcher that can deliver the answer later.
//! \p done is called exactly once, on the registry's thread - before this returns for an ordinary
//! command, after the work finishes for a deferred one. The result has been held to the command's
//! resultSchema either way.
LMMS_EXPORT void invokeDeferred(ControlRegistry* registry, const QString& id, const QJsonObject& args,
	std::function<void(const ControlResult&)> done);

//! How many deferred replies are outstanding (control.ping-level diagnostics and tests).
LMMS_EXPORT int deferredInFlight();

namespace detail
{
//! Registry side (ControlRegistry::runHandler): settle the reply the handler that just returned
//! deferred, if any. A mutating call, or one another command made (\p enclosedByMutating,
//! \p enclosedByWrapper), is finished now: the result is taken with wait() and written into \p result.
//! Otherwise, inside invokeDeferred(), the reply is kept for it and true is returned.
LMMS_EXPORT bool settleHandlerReply(bool mutating, bool enclosedByMutating, bool enclosedByWrapper,
	ControlResult* result);
//! control::finishResult, skipped for the placeholder of a pending reply (the late result is held
//! to the schema when invokeDeferred delivers it).
LMMS_EXPORT void finishUnlessPending(bool replyPending, const QString& commandId, const QJsonObject& resultSchema,
	ControlResult* result);
} // namespace detail

} // namespace lmms::control

#endif // LMMS_CONTROL_DEFERRED_H
