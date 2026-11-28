/*
 * Vst3HostClient.cpp - the client process that hosts ONE VST3 instance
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*! WHAT THIS PROCESS IS.
 *
 *  One VST3 instance, its own process. It loads the module, prepares it and then
 *  serves the shared-memory link described by include/Vst3ClientLink.h: it reads
 *  the period the host published, processes it, writes the output planes and the
 *  parameter values the plug-in ended up with, and publishes `ready`.
 *
 *  If the plug-in crashes - a real crash in its own process() - only this
 *  process dies. The host notices the exit, records it under the client
 *  executable's name and renders that instance as silence until a caller asks
 *  for `oop.restart`.
 *
 *  It is deliberately dumb about the project: it knows a module, a class id, a
 *  state chunk and a geometry, and nothing about songs, tracks or undo. That is
 *  what keeps the host the owner of every decision.
 */

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <QByteArray>
#include <QCoreApplication>
#include <QString>

#include "SharedMemory.h"
#include "Vst3ClientLink.h"
#include "Vst3Host.h"
#include "Vst3MidiQueue.h"

namespace lmms
{

namespace vst3
{

namespace
{

using lmms::SharedMemory;
using lmms::vst3::HostedPlugin;
using namespace lmms::vst3::link;

struct Options
{
	QString linkKey;
	QString initKey;
	QString modulePath;
	QString classId;
	std::uint32_t sampleRate = 0;
	int blockFrames = 0;
	int inChannels = 0;
	int outChannels = 0;

	//! True when every required option was given and is in range.
	auto complete() const -> bool
	{
		return !linkKey.isEmpty() && !initKey.isEmpty() && !modulePath.isEmpty()
			&& sampleRate > 0 && blockFrames > 0 && outChannels > 0;
	}
};

//! How one `--name=value` argument is applied. The set of options is DATA: a
//! table keeps the parser a loop, so a new flag costs no new branch.
struct OptionSetter
{
	const char* name;
	void (*apply)(Options*, const QString&);
};

const OptionSetter kOptionSetters[] = {
	{"link", [](Options* options, const QString& value) { options->linkKey = value; }},
	{"init", [](Options* options, const QString& value) { options->initKey = value; }},
	{"module", [](Options* options, const QString& value) { options->modulePath = value; }},
	{"class", [](Options* options, const QString& value) { options->classId = value; }},
	{"rate", [](Options* options, const QString& value) { options->sampleRate = value.toUInt(); }},
	{"block", [](Options* options, const QString& value) { options->blockFrames = value.toInt(); }},
	{"in", [](Options* options, const QString& value) { options->inChannels = value.toInt(); }},
	{"out", [](Options* options, const QString& value) { options->outChannels = value.toInt(); }},
};

//! Applies one option; false when this build does not know the name.
auto applyOption(Options* options, const QString& name, const QString& value) -> bool
{
	for (const OptionSetter& setter : kOptionSetters)
	{
		if (name == QLatin1String(setter.name))
		{
			setter.apply(options, value);
			return true;
		}
	}
	return false;
}

//! Parses `--name=value`. Unknown arguments are refused rather than ignored, so
//! a host that passes something this build does not understand fails loudly.
auto parseOptions(const QStringList& arguments, Options* options) -> bool
{
	for (const QString& argument : arguments)
	{
		const int separator = argument.indexOf(QLatin1Char('='));
		if (!argument.startsWith(QStringLiteral("--")) || separator < 0) { return false; }
		if (!applyOption(options, argument.mid(2, separator - 2), argument.mid(separator + 1)))
		{
			return false;
		}
	}
	return options->complete();
}

auto failure(Shared* shared, const std::string& why) -> int
{
	std::fprintf(stderr, "zene-vst3-client: %s\n", why.c_str());
	if (shared != nullptr)
	{
		const auto length = std::min(why.size(), sizeof(shared->error) - 1);
		std::memcpy(shared->error, why.data(), length);
		shared->error[length] = '\0';
		shared->status.store(static_cast<std::uint32_t>(Status::Failed), std::memory_order_release);
	}
	return 1;
}

auto toStdString(const QString& text) -> std::string
{
	const QByteArray utf8 = text.toUtf8();
	return std::string{utf8.constData(), static_cast<std::size_t>(utf8.size())};
}

/*! The attached segments and the plug-in they describe: everything the service
 *  loop touches, in one place, so each step below takes one argument. */
struct Client
{
	Options options;
	Shared* shared = nullptr;
	unsigned char* base = nullptr;
	unsigned char* initBase = nullptr;
	const InitHeader* initHeader = nullptr;
	HostedPlugin plugin;
	std::vector<const float*> inputs;
	std::vector<float*> outputs;
	std::vector<float> previousParameters;
};

/*! Attaches the two segments the host created. The host wrote them before it
 *  started this process, so a failure here is a mismatch, not a race. */
auto attachSegments(Client* client, SharedMemory<unsigned char[]>* linkSegment,
	SharedMemory<unsigned char[]>* initSegment, QString* why) -> bool
{
	try
	{
		linkSegment->attach(client->options.linkKey.toStdString());
		initSegment->attach(client->options.initKey.toStdString());
	}
	catch (const std::exception& exception)
	{
		*why = QString::fromLocal8Bit(exception.what());
		return false;
	}
	client->base = linkSegment->get();
	client->shared = reinterpret_cast<Shared*>(client->base);
	client->initBase = initSegment->get();
	client->initHeader = reinterpret_cast<const InitHeader*>(client->initBase);
	return true;
}

//! The host's link must be this build's protocol and the geometry it started me with.
auto linkProblem(const Client& client) -> const char*
{
	const Shared* const shared = client.shared;
	if (shared == nullptr || shared->version != kProtocolVersion)
	{
		return "the host's link protocol version does not match this client";
	}
	const Options& options = client.options;
	if (shared->inChannels != static_cast<std::uint32_t>(options.inChannels)
		|| shared->outChannels != static_cast<std::uint32_t>(options.outChannels)
		|| shared->framesPerPeriod != static_cast<std::uint32_t>(options.blockFrames))
	{
		return "the host's link geometry does not match the arguments";
	}
	return nullptr;
}

//! The state segment must be this build's protocol too, or its offsets mean nothing.
auto stateSegmentProblem(const Client& client) -> const char*
{
	if (client.initHeader == nullptr || client.initHeader->version != kProtocolVersion)
	{
		return "the host's state segment does not match this client";
	}
	return nullptr;
}

/*! The parameter surface must be the host's, in the host's order: the link
 *  carries values by index, so a module whose parameters differ would be fed one
 *  parameter's value into another. Refusing is the only safe answer. */
auto parametersDiffer(const Client& client) -> bool
{
	const auto& parameters = client.plugin.parameters();
	if (parameters.size() != client.initHeader->paramCount) { return true; }
	const std::uint32_t* const ids = initIds(client.initBase);
	for (std::size_t index = 0; index < parameters.size(); ++index)
	{
		if (parameters[index].id != ids[index]) { return true; }
	}
	return false;
}

/*! Publishes the values the plug-in ENDED UP with - after the state chunk or a
 *  period - so the host reads what the instance really holds, and so it can read
 *  it without rendering a block first. */
void publishParameters(Client* client, float* floats)
{
	const auto& parameters = client->plugin.parameters();
	float* const published = parametersOf(floats, *client->shared);
	for (std::size_t index = 0; index < parameters.size(); ++index)
	{
		published[index] = client->plugin.paramNormalized(parameters[index].id);
	}
	client->shared->paramsKnown.store(1, std::memory_order_release);
}

//! Loads the module, prepares it for the host's geometry and applies its state.
auto preparePlugin(Client* client, QString* why) -> bool
{
	const Options& options = client->options;
	if (!client->plugin.load(options.modulePath, options.classId, why)) { return false; }
	if (parametersDiffer(*client))
	{
		*why = QStringLiteral("the plug-in's parameter surface differs from the host's");
		return false;
	}
	if (!client->plugin.prepare(static_cast<double>(options.sampleRate), options.blockFrames, why))
	{
		return false;
	}
	const QByteArray componentState{
		reinterpret_cast<const char*>(initComponentState(client->initBase)),
		static_cast<int>(client->initHeader->componentStateBytes)};
	const QByteArray controllerState{
		reinterpret_cast<const char*>(initControllerState(client->initBase)),
		static_cast<int>(client->initHeader->controllerStateBytes)};
	if (!client->plugin.loadState(componentState, controllerState))
	{
		*why = QStringLiteral("the plug-in refused the state the host sent");
		return false;
	}
	return true;
}

//! The host's own notes for this period, handed to the plug-in in order.
void pushEvents(Client* client, const Slot& slot)
{
	for (std::uint32_t event = 0; event < slot.eventCount; ++event)
	{
		const MidiEvent& source = slot.events[event];
		lmms::vst3::MidiEventIn midi;
		midi.type = static_cast<std::uint8_t>(source.type);
		midi.channel = static_cast<std::uint8_t>(source.channel & 0x0fu);
		midi.data0 = static_cast<std::uint8_t>(source.data0 & 0x7fu);
		midi.data1 = static_cast<std::uint8_t>(source.data1 & 0x7fu);
		midi.frameOffset = source.frameOffset;
		client->plugin.pushMidiEvent(midi);
	}
}

//! Only what CHANGED becomes a parameter change: a value the host repeats every
//! period is not an edit, and a plug-in that logs edits sees only real ones.
void applyParameterValues(Client* client, const Slot& slot, float* values)
{
	const auto& descriptors = client->plugin.parameters();
	const std::size_t count = std::min<std::size_t>(slot.paramCount, descriptors.size());
	for (std::size_t parameter = 0; parameter < count; ++parameter)
	{
		if (std::fabs(values[parameter] - client->previousParameters[parameter]) <= 1e-6f) { continue; }
		client->plugin.setParamNormalized(descriptors[parameter].id, values[parameter]);
		client->previousParameters[parameter] = values[parameter];
	}
}

//! Points the plane arrays at this slot's buffers.
void bindPlanes(Client* client, float* floats, int inChannels, int outChannels)
{
	for (int channel = 0; channel < inChannels; ++channel)
	{
		client->inputs[static_cast<std::size_t>(channel)] =
			inputPlane(floats, *client->shared, static_cast<std::uint32_t>(channel));
	}
	for (int channel = 0; channel < outChannels; ++channel)
	{
		client->outputs[static_cast<std::size_t>(channel)] =
			outputPlane(floats, *client->shared, static_cast<std::uint32_t>(channel));
	}
}

/*! The events the plug-in generated for this period, into the slot it is about
 *  to acknowledge: the host reads them together with the period they belong to
 *  (protocol 2). A list that does not fit is truncated, never grown - the
 *  service loop must not allocate - and what was lost is counted, so a lost
 *  note is visible in `oop.get_state` instead of silent. */
void publishOutputEvents(Client* client, Slot* slot)
{
	const int produced = client->plugin.outputEventCount();
	const int stored = std::min(produced, static_cast<int>(kMaxMidiEventsPerSlot));
	for (int index = 0; index < stored; ++index)
	{
		const MidiEventIn& source = client->plugin.outputEvent(index);
		MidiEvent& target = slot->outputEvents[static_cast<std::size_t>(index)];
		target.type = static_cast<std::uint32_t>(source.type);
		target.channel = static_cast<std::uint32_t>(source.channel);
		target.data0 = static_cast<std::uint32_t>(source.data0);
		target.data1 = static_cast<std::uint32_t>(source.data1);
		target.frameOffset = source.frameOffset;
	}
	slot->outputEventCount = static_cast<std::uint32_t>(stored);
	if (produced > stored)
	{
		client->shared->outputEventsDropped.fetch_add(static_cast<std::uint32_t>(produced - stored),
			std::memory_order_relaxed);
	}
}

//! One period the host asked for: its notes, its values, its transport, and its
//! output planes back into the same slot.
void servePeriod(Client* client, std::uint32_t request)
{
	const std::uint32_t index = request % 2;
	Slot* const slot = slotAt(client->base, index);
	float* const floats = slotFloatsAt(client->base, *client->shared, index);
	const auto frames = static_cast<int>(slot->frames);
	const int inChannels = static_cast<int>(slot->inChannels);
	const int outChannels = static_cast<int>(slot->outChannels);

	pushEvents(client, *slot);
	applyParameterValues(client, *slot, parametersOf(floats, *client->shared));
	client->plugin.setTempo(slot->tempo);
	client->plugin.setTransportPlaying(slot->playing != 0);
	bindPlanes(client, floats, inChannels, outChannels);
	client->plugin.process(inChannels > 0 ? client->inputs.data() : nullptr, client->outputs.data(),
		inChannels, outChannels, frames);
	publishOutputEvents(client, slot);
	publishParameters(client, floats);
	client->shared->latency.store(client->plugin.latency(), std::memory_order_relaxed);
}

//! The client's whole life after preparation: answer periods until asked to quit.
auto runServiceLoop(Client* client) -> int
{
	Shared& shared = *client->shared;
	std::uint32_t served = 0;
	for (;;)
	{
		if (shared.quit.load(std::memory_order_acquire) != 0) { break; }
		const std::uint32_t request = shared.request.load(std::memory_order_acquire);
		if (request == served || request == 0)
		{
			// Nothing to do. The sleep is this process's own: the host's audio
			// thread never waits for the client, it pipelines.
			std::this_thread::sleep_for(std::chrono::microseconds{200});
			continue;
		}
		servePeriod(client, request);
		served = request;
		shared.ready.store(served, std::memory_order_release);
	}
	shared.status.store(static_cast<std::uint32_t>(Status::Stopped), std::memory_order_release);
	return 0;
}

//! Sizes the plane and value buffers ONCE, so answering a period never allocates.
void reservePeriodStorage(Client* client)
{
	const Options& options = client->options;
	client->inputs.assign(static_cast<std::size_t>(std::max(1, options.inChannels)), nullptr);
	client->outputs.assign(static_cast<std::size_t>(options.outChannels), nullptr);
	client->previousParameters.assign(client->plugin.parameters().size(), -1.0f);
}

/*! Attaches, validates, prepares and announces the client. Every refusal names
 *  the step that refused, and *why carries it back to `failure()`, which is what
 *  the host reads out of the state segment. */
auto bringUp(Client* client, SharedMemory<unsigned char[]>* linkSegment,
	SharedMemory<unsigned char[]>* initSegment, QString* why) -> bool
{
	if (!attachSegments(client, linkSegment, initSegment, why)) { return false; }
	if (const char* problem = linkProblem(*client)) { *why = QString::fromLatin1(problem); return false; }
	if (const char* problem = stateSegmentProblem(*client))
	{
		*why = QString::fromLatin1(problem);
		return false;
	}
	if (!preparePlugin(client, why)) { return false; }
	publishParameters(client, slotFloatsAt(client->base, *client->shared, 0));
	client->shared->latency.store(client->plugin.latency(), std::memory_order_relaxed);
	reservePeriodStorage(client);
	client->shared->status.store(static_cast<std::uint32_t>(Status::Running), std::memory_order_release);
	return true;
}

} // namespace

/*! Everything but `main` lives in lmms::vst3, so this translation unit belongs to
 *  the product's namespace like every other one; `main` is the thin entry point
 *  the operating system needs at global scope. */
auto clientMain(int argc, char** argv) -> int
{
	QCoreApplication application(argc, argv);
	QCoreApplication::setApplicationName(QStringLiteral("zene-vst3-client"));

	Client client;
	if (!parseOptions(QCoreApplication::arguments().mid(1), &client.options))
	{
		std::fprintf(stderr, "zene-vst3-client: bad arguments\n");
		return 2;
	}

	SharedMemory<unsigned char[]> linkSegment;
	SharedMemory<unsigned char[]> initSegment;
	QString error;
	if (!bringUp(&client, &linkSegment, &initSegment, &error))
	{
		return failure(client.shared, toStdString(error));
	}
	return runServiceLoop(&client);
}

} // namespace vst3

} // namespace lmms

int main(int argc, char** argv)
{
	return lmms::vst3::clientMain(argc, argv);
}
