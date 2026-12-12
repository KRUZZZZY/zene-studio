/*
 * ControlCommandsTelemetry.cpp - the telemetry.* command group (SPEC A15).
 *
 * Why these two commands exist, and why they are shaped this way
 * -------------------------------------------------------------
 * The Help menu has carried a "Telemetry - what we send..." action since #617,
 * and the agent-surface gate is right to fail on it: to an agent, a feature that
 * only exists in a menu is a feature that does not exist (AGENT-TOOLING.md
 * section 1). The fix is not to grandfather the action - it is to give it a
 * command to declare and a command an agent can actually use.
 *
 * The two commands split the feature along the one line that matters:
 *
 *   telemetry.consent  opens the consent screen. It declares `requires:
 *                      display, human` because it is a MODAL SCREEN: an agent
 *                      must never be able to consent on the user's behalf, and
 *                      include/UnattendedRun.h exists precisely because a modal
 *                      dialog in an unattended run is a wait on a click that
 *                      never comes (task #625). An agent that calls it gets a
 *                      typed `requires` refusal, and the registry refuses
 *                      before the handler runs - so no unattended caller can
 *                      ever open the screen.
 *
 *   telemetry.status   is READ-ONLY: it reports whether telemetry is compiled
 *                      in, whether consent is on, which groups are on, and the
 *                      exact payload the client would send (the same
 *                      Telemetry::buildPayload() bytes the consent screen
 *                      previews and submit() sends - there is no second list
 *                      here that could drift). It needs no display, no device
 *                      and no human, so the headless sweep exercises it.
 *
 * The product point of the split: an agent can SEE the telemetry state without
 * being able to change it. Consent stays a human act; visibility does not
 * require one (docs/TELEMETRY-V1.md).
 *
 * Names are not "registered whatever -DZENE_TELEMETRY says": with the packager
 * kill switch off the client does not exist, so the registry must not advertise
 * commands that could answer for it. The whole group is compiled out with the
 * client and the two ids are absent from the registry (74 commands ON, 72 OFF);
 * see docs/TELEMETRY-KILL-SWITCH.md for the differential evidence.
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
#include "lmmsconfig.h"  // the packager kill switch: ZENE_TELEMETRY_ENABLED lives here
#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QUrl>
#ifdef ZENE_TELEMETRY_ENABLED  // the packager kill switch: this whole file is the client
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Telemetry.h"
#include "TelemetryNetworkTransport.h"  // CODE-7: the transport policy telemetry.status reports
#include "UnattendedRun.h"

// The consent screen, its host window and the app singleton: the GUI half of the client.
#include "GuiApplication.h"
#include "MainWindow.h"
#include "TelemetryConsentDialog.h"
// This guard runs to the end of the file: off means none of the client compiles.

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

//! The consent record as a client reads it. Only inline members of the struct,
//! so this compiles in a build with the kill switch off too.
QJsonObject consentState(const TelemetryConsent& consent)
{
	QJsonObject out;
	out.insert(QStringLiteral("enabled"), consent.enabled);
	out.insert(QStringLiteral("hardware"), consent.hardware);
	out.insert(QStringLiteral("feature_usage"), consent.featureUsage);
	out.insert(QStringLiteral("crash_counts"), consent.crashCounts);
	out.insert(QStringLiteral("consent_version"), consent.consentVersion);
	// The gate, not a second opinion: sending needs the master switch AND at
	// least one group, and this is the same predicate submit() consults.
	out.insert(QStringLiteral("may_send"), consent.maySend());
	return out;
}

//! The six consent keys above, as a result-schema property set.
QJsonObject consentProperties()
{
	QJsonObject properties;
	properties.insert(QStringLiteral("enabled"), booleanProperty());
	properties.insert(QStringLiteral("hardware"), booleanProperty());
	properties.insert(QStringLiteral("feature_usage"), booleanProperty());
	properties.insert(QStringLiteral("crash_counts"), booleanProperty());
	properties.insert(QStringLiteral("consent_version"), integerProperty());
	properties.insert(QStringLiteral("may_send"), booleanProperty());
	return properties;
}

//! consentProperties() plus the one key telemetry.consent adds.
QJsonObject consentScreenProperties()
{
	QJsonObject properties = consentProperties();
	properties.insert(QStringLiteral("saved"), booleanProperty());
	return objectSchema(properties);
}

//! consentProperties() plus what only the read-only report answers.
QJsonObject statusSchema()
{
	QJsonObject properties = consentProperties();
	properties.insert(QStringLiteral("compiled_in"), booleanProperty());
	properties.insert(QStringLiteral("payload_json"), stringProperty());
	properties.insert(QStringLiteral("payload_fields"), arrayProperty());
	properties.insert(QStringLiteral("payload_schema_version"), integerProperty());
	properties.insert(QStringLiteral("notice_version"), integerProperty());
	// CODE-7: the transport's policy and whether the CONFIGURED endpoint would
	// actually be posted to. An endpoint is deployment configuration, and this
	// is where a client can see the verdict on it instead of guessing.
	properties.insert(QStringLiteral("transport_endpoint"), stringProperty());
	properties.insert(QStringLiteral("transport_endpoint_allowed"), booleanProperty());
	properties.insert(QStringLiteral("transport_endpoint_reason"), stringProperty());
	properties.insert(QStringLiteral("transport_policy"), stringProperty());
	properties.insert(QStringLiteral("transport_blocking"), booleanProperty());
	// Present only in a build with the kill switch off, where it says so. A
	// property is optional unless it is listed in "required", and none is.
	properties.insert(QStringLiteral("note"), stringProperty());
	return objectSchema(properties);
}

ControlResult telemetryStatus()
{
	QJsonObject result;
	result.insert(QStringLiteral("compiled_in"), Telemetry::isCompiledIn());

#ifdef ZENE_TELEMETRY_ENABLED
	const TelemetryConsent consent = Telemetry::loadConsent();
	const QJsonObject state = consentState(consent);
	for (auto it = state.constBegin(); it != state.constEnd(); ++it)
	{
		result.insert(it.key(), it.value());
	}

	// The exact bytes submit() would hand to the transport, built by the same
	// builder the consent screen previews. With consent off (the default) this
	// is the two non-consented fields, which is itself the answer to "what
	// would you send right now?".
	Telemetry client;
	client.setConsent(consent);
	client.setHardware(TelemetryHardware::collect());
	const TelemetryPayload payload = client.buildPayload();
	result.insert(QStringLiteral("payload_json"), QString::fromUtf8(payload.toJsonBytes()));
	result.insert(QStringLiteral("payload_fields"), QJsonArray::fromStringList(payload.presentFields()));
	result.insert(QStringLiteral("payload_schema_version"), Telemetry::PayloadSchemaVersion);
	result.insert(QStringLiteral("notice_version"), Telemetry::ConsentVersion);

	// CODE-7: the transport's own policy, and the verdict on the endpoint that
	// is actually configured. Reported here rather than left to the reader of
	// the config file, because "an endpoint is set" and "this build would post
	// to it" are different statements and only one of them is safe to assume.
	const QString endpoint = TelemetryNetworkTransport::configuredEndpoint();
	QString endpointReason;
	const bool endpointAllowed =
		TelemetryNetworkTransport::isAllowedEndpoint(QUrl(endpoint), &endpointReason);
	result.insert(QStringLiteral("transport_endpoint"),
		TelemetryNetworkTransport::redactedEndpoint(endpoint));
	result.insert(QStringLiteral("transport_endpoint_allowed"), endpointAllowed);
	result.insert(QStringLiteral("transport_endpoint_reason"), endpointReason);
	result.insert(QStringLiteral("transport_policy"), TelemetryNetworkTransport::endpointPolicy());
	// Not a setting: the transport has no wait in it (CODE-7), so this is the
	// constant the property exists to make checkable from a client.
	result.insert(QStringLiteral("transport_blocking"), false);
#else
	// The kill switch removes the consent store and the payload builder with the
	// rest of the client, so there is no state to read. Every other key is still
	// answered, with the values that are true of this build, so the result does
	// not change shape with how the package was configured.
	result.insert(QStringLiteral("enabled"), false);
	result.insert(QStringLiteral("hardware"), false);
	result.insert(QStringLiteral("feature_usage"), false);
	result.insert(QStringLiteral("crash_counts"), false);
	result.insert(QStringLiteral("consent_version"), 0);
	result.insert(QStringLiteral("may_send"), false);
	result.insert(QStringLiteral("payload_json"), QString());
	result.insert(QStringLiteral("payload_fields"), QJsonArray());
	result.insert(QStringLiteral("payload_schema_version"), Telemetry::PayloadSchemaVersion);
	result.insert(QStringLiteral("notice_version"), Telemetry::ConsentVersion);
	// CODE-7: no client means no transport, so the policy is reported as
	// absent rather than as a setting. The keys are still present, so the
	// result does not change shape with how the package was configured.
	result.insert(QStringLiteral("transport_endpoint"), QString());
	result.insert(QStringLiteral("transport_endpoint_allowed"), false);
	result.insert(QStringLiteral("transport_endpoint_reason"),
		QStringLiteral("this build has no telemetry transport at all"));
	result.insert(QStringLiteral("transport_policy"),
		QStringLiteral("https-only, non-blocking (no transport in this build)"));
	result.insert(QStringLiteral("transport_blocking"), false);
	result.insert(QStringLiteral("note"),
		QStringLiteral("this package was compiled with -DZENE_TELEMETRY=OFF: the consent store "
			"and the payload builder are not in this binary, so there is no telemetry state to "
			"report and nothing that could ever be sent."));
#endif
	return ControlResult::success(result);
}

} // namespace

ControlResult openTelemetryConsentScreen()
{
	// ONE implementation of the consent screen, shared by the Help menu action
	// (which declares telemetry.consent through the dynamic property
	// "controlCommand") and by the registry handler of that command - SPEC A11's
	// "one action, one implementation", so the menu item and the agent surface
	// cannot drift into two screens.
	//
	// The gate is the display alone (include/UnattendedRun.h): an agent instance
	// on a visible display (the GUI sweep) still has a person at the keyboard
	// who clicked Help or the palette, so its menu entry must open the screen.
	// Socket callers never reach here: the registry refuses `requires: human`
	// before this handler runs (ControlRegistry.cpp checkRequires), so an agent
	// can never consent on the user's behalf. Only a truly display-less run
	// refuses: QDialog::exec() there would block the instance on a click that
	// never comes (task #625). The registry's display flag (initialised from
	// hasDisplay(), overridable in tests - the CommandRun::announce precedent)
	// stands in for the platform under offscreen test runs; in production the
	// two agree, so a display-less run is refused either way.
	if (!hasDisplay() && !ControlRegistry::instance()->isDisplayAvailable())
	{
		return ControlResult::failure(ControlErrorKind::Requires,
			QStringLiteral("telemetry.consent opens a dialog and requires a human: this instance "
				"runs on a platform with no display, so the consent screen would never be "
				"answered. Consent is a human decision; read the state and the exact payload "
				"with telemetry.status instead."));
	}

#ifdef ZENE_TELEMETRY_ENABLED
	gui::GuiApplication* application = gui::getGUI();
	gui::MainWindow* window = application != nullptr ? application->mainWindow() : nullptr;
	if (window == nullptr)
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("telemetry.consent parents the consent screen on the main window, "
				"and this instance has no GUI."));
	}
	gui::TelemetryConsentDialog dialog(window);
	dialog.exec();
	// Read the persisted state from the one consent store, and report separately
	// whether this opening actually saved it. Save leaves the screen open, so the
	// dialog records that action instead of using exec()'s later close result.
	const TelemetryConsent consent = Telemetry::loadConsent();
	QJsonObject result = consentState(consent);
	result.insert(QStringLiteral("saved"), dialog.wasSaved());
	return ControlResult::success(result);
#else
	return ControlResult::failure(ControlErrorKind::Refused,
		QStringLiteral("this package was compiled with -DZENE_TELEMETRY=OFF: the consent screen "
			"and the rest of the telemetry client are not in this binary."));
#endif
}

void registerTelemetryCommands(ControlRegistry& registry)
{
	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("telemetry.consent");
		cmd.group = QStringLiteral("telemetry");
		cmd.verb = QStringLiteral("consent");
		cmd.description = QStringLiteral("Open the telemetry consent screen - the Help menu's "
			"\"Telemetry - what we send...\" action, with the live preview of the exact payload. "
			"A13/UnattendedRun: this one is a modal screen, so it declares `requires: display, "
			"human` and every unattended caller is refused, typed, before the handler runs - an "
			"agent can never consent on the user's behalf. Read the state with telemetry.status.");
		// SPEC A13's closed vocabulary. `human` is the load-bearing one: it makes
		// this command unreachable for any automated caller, which is exactly the
		// property "consent is a human act" needs. `display` is declared too
		// because the implementation opens a dialog, so a headless run is told
		// about the screen rather than about the human first.
		cmd.requiresDecl = QStringList{QStringLiteral("display"), QStringLiteral("human")};
		cmd.argsSchema = objectSchema({});
		cmd.resultSchema = consentScreenProperties();
		cmd.handler = [](const QJsonObject&) { return openTelemetryConsentScreen(); };
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("telemetry.status");
		cmd.group = QStringLiteral("telemetry");
		cmd.verb = QStringLiteral("status");
		cmd.description = QStringLiteral("Read-only: whether telemetry is compiled in, whether "
			"consent is on, which groups are on, and the exact payload submit() would send "
			"(the same bytes the consent screen previews). This is the agent's way to see the "
			"telemetry state without being able to change it - consent stays a human act.");
		// No `requires`: reading the configuration and the environment needs no
		// display, no device and no human, so the headless sweep exercises it
		// instead of the allowlist excusing it (SPEC A15 reverse completeness).
		cmd.argsSchema = objectSchema({});
		cmd.resultSchema = statusSchema();
		cmd.handler = [](const QJsonObject&) { return telemetryStatus(); };
		registry.registerCommand(cmd);
	}
}

} // namespace lmms

#else // !ZENE_TELEMETRY_ENABLED

// The packager kill switch (v0.2.0-alpha fix). With -DZENE_TELEMETRY=OFF the
// client does not exist, so neither does this command group: everything above
// compiles to nothing, telemetry.consent and telemetry.status are ABSENT from
// the registry (72 commands instead of 74), and there is no handler left that
// could answer for a client the packager removed. Registering them anyway and
// answering "not in this build" would have kept two command ids that describe a
// feature the binary does not contain. See docs/TELEMETRY-KILL-SWITCH.md.

#endif // ZENE_TELEMETRY_ENABLED
