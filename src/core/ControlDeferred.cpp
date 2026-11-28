/*
 * ControlDeferred.cpp - a command whose reply comes later, so other connections are served meanwhile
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

#include "ControlDeferred.h"

#include <utility>

#include "ControlResultCheck.h"

namespace lmms::control
{

namespace
{

// All three are touched on the registry's thread only (handlers, runHandler and the server's dispatch
// all run there), so they are plain statics, not atomics.

//! The reply the handler that is running has deferred; taken by runHandler as soon as it returns.
std::shared_ptr<Deferred>& handlerSlot()
{
	static std::shared_ptr<Deferred> s_slot;
	return s_slot;
}

//! The reply runHandler left for invokeDeferred() to deliver later.
std::shared_ptr<Deferred>& dispatchSlot()
{
	static std::shared_ptr<Deferred> s_slot;
	return s_slot;
}

//! True only while invokeDeferred() is inside ControlRegistry::invoke(): the one dispatcher that can
//! deliver a reply later. Everything else gets the blocking wait.
bool s_asyncDispatch = false;
int s_inFlight = 0;

ControlResult finished(ControlRegistry* registry, const QString& id, ControlResult result)
{
	const ControlCommand* command = registry->command(id);
	if (command != nullptr) { finishResult(id, command->resultSchema, &result); }
	return result;
}

} // namespace

ControlResult deferReply(std::shared_ptr<Deferred> deferred)
{
	handlerSlot() = std::move(deferred);
	return ControlResult::success();
}

int deferredInFlight()
{
	return s_inFlight;
}

void detail::finishUnlessPending(bool replyPending, const QString& commandId, const QJsonObject& resultSchema,
	ControlResult* result)
{
	if (!replyPending) { finishResult(commandId, resultSchema, result); }
}

bool detail::settleHandlerReply(bool mutating, bool enclosedByMutating, bool enclosedByWrapper, ControlResult* result)
{
	const bool mustFinishNow = mutating || enclosedByMutating || enclosedByWrapper;
	std::shared_ptr<Deferred> deferred = std::move(handlerSlot());
	handlerSlot().reset();
	if (deferred == nullptr) { return false; }
	if (mustFinishNow || !s_asyncDispatch)
	{
		*result = deferred->wait();
		return false;
	}
	dispatchSlot() = std::move(deferred);
	return true;
}

void invokeDeferred(ControlRegistry* registry, const QString& id, const QJsonObject& args,
	std::function<void(const ControlResult&)> done)
{
	// Re-entrancy: a deferred command's own main-thread work may pump nothing, so no second
	// invokeDeferred can start inside this one; the flag is still restored, not cleared, to be safe.
	const bool outer = s_asyncDispatch;
	s_asyncDispatch = true;
	dispatchSlot().reset();
	const ControlResult result = registry->invoke(id, args);
	s_asyncDispatch = outer;

	std::shared_ptr<Deferred> deferred = std::move(dispatchSlot());
	dispatchSlot().reset();
	if (deferred == nullptr)
	{
		done(result);
		return;
	}
	++s_inFlight;
	deferred->whenDone([registry, id, done = std::move(done), deferred](const ControlResult& late) {
		--s_inFlight;
		done(finished(registry, id, late));
	});
}

} // namespace lmms::control
