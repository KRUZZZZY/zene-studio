/*
 * ControlCommandsChainTools.cpp - chain.bypass_all and chain.clean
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

/*! 0.5.0 L10 (MX-078): every device of a chain bypassed or back on, and the bypassed ones removed. */

#include <functional>
#include <vector>

#include "ControlCommandDef.h"
#include "ControlDeviceMoves.h"
#include "ControlDevicePlacement.h"
#include "ControlDeviceSupport.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlReversibility.h"
#include "ControlVocabulary.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Song.h"

namespace lmms
{

using namespace control;

namespace
{

//! The chain the arguments name, found again on every call (an undo may have rebuilt it).
std::function<EffectChain*()> chainFinder(const QJsonObject& args)
{
	return [args]() -> EffectChain* {
		ControlTarget target;
		ControlResult ignored;
		return resolveChainTarget(args, &target, &ignored) ? target.chain : nullptr;
	};
}

void setEnabledAll(const std::function<EffectChain*()>& chainOf, const std::vector<bool>& enabled)
{
	EffectChain* chain = chainOf();
	if (chain == nullptr) { return; }
	for (std::size_t i = 0; i < chain->effects().size() && i < enabled.size(); ++i) { chain->effects()[i]->setEnabled(enabled[i]); }
}

ControlResult bypassAll(const QJsonObject& args)
{
	const auto chainOf = chainFinder(args);
	ControlTarget target;
	ControlResult error;
	if (!resolveChainTarget(args, &target, &error)) { return error; }
	EffectChain* chain = target.chain;
	std::vector<bool> before;
	for (const Effect* effect : chain->effects()) { before.push_back(effect->isEnabled()); }
	const std::vector<bool> after(before.size(), !args.value(QStringLiteral("bypass")).toBool(true));
	setEnabledAll(chainOf, after);
	addUndoStep([chainOf, before]() { setEnabledAll(chainOf, before); }, [chainOf, after]() { setEnabledAll(chainOf, after); });
	Engine::getSong()->setModified();
	return ControlResult::success({{QStringLiteral("devices"), static_cast<int>(after.size())}, {QStringLiteral("bypassed"), !after.empty() && !after.front()}});
}

ControlResult clean(const QJsonObject& args)
{
	ControlTarget target;
	ControlResult error;
	if (!resolveChainTarget(args, &target, &error)) { return error; }
	EffectChain* chain = target.chain;
	std::vector<Effect*> bypassed;
	for (Effect* effect : chain->effects()) { if (!effect->isEnabled()) { bypassed.push_back(effect); } }
	if (!devicesRecordable(bypassed))
	{
		return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("a bypassed device's state is too large to keep for an undo"));
	}
	const int removed = removeDevicesRecorded(chainFinder(args), bypassed);
	// Nothing removed (nothing bypassed, or the journal refused every step) is no edit: marking the project
	// modified then dirties a saved file over a call that changed not one device (new-p21-37, as mixer.console_apply).
	if (removed > 0) { Engine::getSong()->setModified(); }
	return ControlResult::success({{QStringLiteral("removed"), removed}});
}

} // namespace

void registerChainToolCommands(ControlRegistry& registry)
{
	const QJsonObject chainArgs{{QStringLiteral("target"), stringProperty()}, {QStringLiteral("chain"), integerProperty(0, 64)}};
	QJsonObject bypassArgs = chainArgs;
	bypassArgs.insert(QStringLiteral("bypass"), booleanProperty());
	defineCommandWithSchema(registry, QStringLiteral("chain.bypass_all"), QStringLiteral("Bypass every device of the chain of 'target' (a track or channel; 'chain' n for "
		"a rack's parallel chain), or with 'bypass' false switch them all back on. One undo step."),
		objectSchema(bypassArgs, {QStringLiteral("target")}), true, bypassAll);
	defineCommandWithSchema(registry, QStringLiteral("chain.clean"), QStringLiteral("Remove every bypassed device from the chain of 'target' ('chain' n for a rack's "
		"parallel chain). One undo step puts them back where they were."),
		objectSchema(chainArgs, {QStringLiteral("target")}), true, clean);
}

} // namespace lmms
