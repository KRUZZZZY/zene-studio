/*
 * RemotePluginHandshakePumpTestParts.h - companion cases for the handshake pump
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
 * License along with this program (see COPYING); if not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#ifndef LMMS_REMOTE_PLUGIN_HANDSHAKE_PUMP_TEST_PARTS_H
#define LMMS_REMOTE_PLUGIN_HANDSHAKE_PUMP_TEST_PARTS_H

#ifndef SYNC_WITH_SHM_FIFO
#include <poll.h>
#include <signal.h>

namespace remote_plugin_handshake_pump_test
{
volatile sig_atomic_t g_sigPipeRaised = 0;
void recordSigPipe(int) { g_sigPipeRaised = 1; }

//! A RemotePlugin whose socket-side waits a test drives without the wall clock (cluster new-p12-211): the
//! handshake pump's receive asks waitForMessageReadable() for each piece of a frame that has started, and the
//! hook either supplies the next piece or reports that it never comes. A socketpair stands in for the client;
//! no client process is started. Every bound the receive asks for is recorded, in order.
class TestPumpRemotePlugin final : public RemotePlugin
{
public:
	explicit TestPumpRemotePlugin(RemotePluginAudioPortsController& controller)
		: RemotePlugin{controller}
	{
	}

	bool waitForMessageReadable(int timeoutMs) override
	{
		waitBounds.append(timeoutMs);
		return waitHook ? waitHook(timeoutMs) : RemotePlugin::waitForMessageReadable(timeoutMs);
	}

	std::function<bool(int)> waitHook;
	QList<int> waitBounds;
};

//! One wire frame of a channel-count message: id, argument count, then each argument as a length and its bytes.
//! Encoded little-endian, the byte order the wire reader's memcpy of an int32 assumes on every supported host.
auto countFrame(const std::array<char, 2>& counts) -> std::array<char, 18>
{
	std::array<char, 18> frame{};
	std::size_t at = 0;
	const auto putInt = [&frame, &at](std::int32_t value)
	{
		for (std::size_t byte = 0; byte < sizeof value; ++byte)
		{
			frame[at++] = static_cast<char>((value >> (8 * byte)) & 0xff);
		}
	};
	putInt(IdChangeInputOutputCount);
	putInt(static_cast<std::int32_t>(counts.size()));
	for (const char count : counts)
	{
		putInt(1);
		frame[at++] = count;
	}
	return frame;
}

//! Makes the peer end of a socketpair non-blocking, so a test offers the client's bytes without ever blocking on a
//! full buffer and a full buffer shows up as "no room", the state a client blocked in write() is in.
auto makeNonBlocking(int fd) -> bool
{
	const int flags = ::fcntl(fd, F_GETFL, 0);
	return flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

//! Whether the peer end reports that the connection ended (POLLHUP/POLLERR). That is what releases a peer blocked
//! in write(): the read side of the host is gone, so a full buffer no longer means "wait for the host to read".
auto peerSawConnectionEnd(int fd) -> bool
{
	pollfd entry{};
	entry.fd = fd;
	entry.events = POLLIN | POLLOUT;
	const int ready = ::poll(&entry, 1, 0);
	return ready > 0 && (entry.revents & (POLLERR | POLLHUP)) != 0;
}

//! Writes as much of \a bytes as the non-blocking peer socket takes, moving \a *sent past it.
//! @return false when the socket had no room at all: its buffer is full, and what it holds is for the host to read.
auto offerBytes(int fd, const std::string& bytes, std::size_t* sent) -> bool
{
	bool wrote = false;
	while (*sent < bytes.size())
	{
		const auto n = ::send(fd, bytes.data() + *sent, bytes.size() - *sent, 0);
		if (n <= 0) { break; }
		*sent += static_cast<std::size_t>(n);
		wrote = true;
	}
	return wrote;
}

} // namespace remote_plugin_handshake_pump_test

using namespace remote_plugin_handshake_pump_test;

//! cluster new-p12-211: before a shared audio block exists the deferred pump is the only reader of the
//! handshake. It used to take a message only when its whole frame was already in the socket, so a client
//! sending more than the socket buffer holds - it blocks in that write - could never finish its frame:
//! every tick declined to read it and host and client waited for each other for good. A frame that has
//! started must be finished, within the bound the main thread's waits use.
inline void RemotePluginAudioPortsTest::deferredPumpFinishesAStartedFrame()
{
	int sockets[2];
	QVERIFY(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);

	{
		TestRemotePluginAudioPorts ports{false, nullptr};
		TestPumpRemotePlugin plugin{ports.controller()};
		plugin.m_socket = sockets[0];
		QVERIFY(CachedRunningState<RemotePlugin>::steer(plugin, true));
		plugin.m_failed = false;

		// The client got this much of its frame into the socket and is blocked in write() for the rest:
		// the peek can tell that a frame started, but not where it ends.
		const auto frame = countFrame({'2', '2'});
		constexpr std::size_t startedBytes = 12;
		QVERIFY(::write(sockets[1], frame.data(), startedBytes) == static_cast<ssize_t>(startedBytes));

		bool supplied = false;
		plugin.waitHook = [&sockets, &frame, &supplied](int timeoutMs)
		{
			if (timeoutMs == 0) { return true; } // bytes are there: the frame is only not complete
			if (supplied) { return true; }        // the rest is already in the socket
			supplied = true;
			// The host read, so the client's write has room again: the rest of the frame arrives.
			return ::write(sockets[1], frame.data() + startedBytes, frame.size() - startedBytes)
				== static_cast<ssize_t>(frame.size() - startedBytes);
		};

		plugin.applyDeferredClientRequests();

		QVERIFY2(supplied, "the pump never read the started frame, so a client blocked in write() cannot proceed");
		QCOMPARE(ports.audioPortsModel().in().channelCount(), ch_cnt_t{2});
		QCOMPARE(ports.audioPortsModel().out().channelCount(), ch_cnt_t{2});
		QVERIFY(!plugin.waitBounds.isEmpty());
		QCOMPARE(plugin.waitBounds.first(), 0); // nothing is waited for before a frame is known to have started
		for (const int bound : plugin.waitBounds)
		{
			QVERIFY2(bound <= static_cast<int>(RemotePluginBase::StartedFrameTimeout.count()),
				"a started frame asked to wait longer than the started-frame bound");
		}
		QVERIFY(plugin.waitBounds.last() > 0);
	}

	::close(sockets[1]);
	::close(sockets[0]);
}

//! The bound that keeps the pump honest: a started frame whose rest never arrives must not hold the main
//! thread. The receive gives up at the started-frame bound and the connection is marked lost, so the
//! handshake fails instead of waiting for ever. The hook reports that the rest never comes, so no wall
//! clock is involved.
inline void RemotePluginAudioPortsTest::deferredPumpGivesUpOnAStartedFrameThatStalls()
{
	int sockets[2];
	QVERIFY(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);

	{
		TestRemotePluginAudioPorts ports{false, nullptr};
		TestPumpRemotePlugin plugin{ports.controller()};
		plugin.m_socket = sockets[0];
		QVERIFY(CachedRunningState<RemotePlugin>::steer(plugin, true));
		plugin.m_failed = false;

		const auto frame = countFrame({'2', '2'});
		constexpr std::size_t startedBytes = 12;
		QVERIFY(::write(sockets[1], frame.data(), startedBytes) == static_cast<ssize_t>(startedBytes));
		plugin.waitHook = [](int timeoutMs) { return timeoutMs == 0; }; // the rest never arrives

		plugin.applyDeferredClientRequests();

		QVERIFY2(plugin.isInvalid(), "a started frame that stalls left the connection open");
		QVERIFY2(plugin.failed(), "the abandoned handshake frame was not reported as a failed plugin");
		QVERIFY(!plugin.waitBounds.isEmpty());
		QVERIFY2(plugin.waitBounds.last() > 0,
			"the pump gave up on the started frame without ever waiting for its next piece");
	}

	::close(sockets[1]);
	::close(sockets[0]);
}

//! A client can send a message larger than the peek window during the handshake: a debug text or a state blob.
//! The peek cannot size such a frame, and refusing it would stall the handshake, so it is streamed in as it
//! arrives. The frame is followed by a complete IdInitDone, which proves the stream stayed in frame sync after
//! the large argument - a mis-sized read would leave the next message unreadable.
inline void RemotePluginAudioPortsTest::deferredPumpFinishesAFrameLargerThanThePeekWindow()
{
	// The frame's argument is past the window the audio thread peeks through: the boundary this case covers.
	const std::string payload(RemotePluginBase::PeekWindowBytes + 4096, 'x');
	QVERIFY(payload.size() > RemotePluginBase::PeekWindowBytes);

	const std::array<std::int32_t, 3> header = {
		IdInformationUpdated, 1, static_cast<std::int32_t>(payload.size())};
	std::string rest = payload;
	const std::int32_t initDone[] = {IdInitDone, 0};
	rest.append(reinterpret_cast<const char*>(initDone), sizeof(initDone));

	int sockets[2];
	QVERIFY(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);

	{
		TestRemotePluginAudioPorts ports{false, nullptr};
		TestPumpRemotePlugin plugin{ports.controller()};
		plugin.m_socket = sockets[0];
		QVERIFY(CachedRunningState<RemotePlugin>::steer(plugin, true));
		plugin.m_failed = false;
		QVERIFY(makeNonBlocking(sockets[1]));

		// The client got the frame's header and length out, and is blocked in write() for the argument.
		QVERIFY(::write(sockets[1], header.data(), sizeof(header)) == static_cast<ssize_t>(sizeof(header)));

		std::size_t sent = 0;
		plugin.waitHook = [&](int timeoutMs)
		{
			(void)timeoutMs;
			// Top the socket up, so the host always has bytes to read and never waits: the receive streams the
			// frame, and the client's blocked write() would be released as the host reads. The answer is the
			// host's own poll, so a read that follows a true cannot block and an exhausted frame ends cleanly.
			offerBytes(sockets[1], rest, &sent);
			return plugin.RemotePluginBase::waitForMessageReadable(0);
		};

		plugin.applyDeferredClientRequests();

		QCOMPARE(sent, rest.size()); // the whole large argument (and the frame after it) went through
		QVERIFY2(plugin.m_initDoneSeen, "the frame after the large argument was not read: the stream lost sync");
		QVERIFY(!plugin.failed());
		QVERIFY2(!peerSawConnectionEnd(sockets[1]), "a large frame that arrived in pieces ended the connection");
	}

	::close(sockets[1]);
	::close(sockets[0]);
}

//! The state the finding describes: the client's socket buffer is full, so its write() is blocked and the rest
//! of the frame cannot arrive. The pump abandons the frame at the bound - and must end the connection, or the
//! client stays blocked in a write nobody will ever read, and report the handshake as failed. "No room at all"
//! is answered by the hook in place of the wall clock, and the peer's own socket shows the release.
inline void RemotePluginAudioPortsTest::deferredPumpWakesABlockedWriterAndFailsTheHandshake()
{
	const std::string payload(512 * 1024, 'y');
	const std::array<std::int32_t, 3> header = {
		IdInformationUpdated, 1, static_cast<std::int32_t>(payload.size())};

	int sockets[2];
	QVERIFY(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);

	{
		TestRemotePluginAudioPorts ports{false, nullptr};
		TestPumpRemotePlugin plugin{ports.controller()};
		plugin.m_socket = sockets[0];
		QVERIFY(CachedRunningState<RemotePlugin>::steer(plugin, true));
		plugin.m_failed = false;
		QVERIFY(makeNonBlocking(sockets[1]));
		QVERIFY(::write(sockets[1], header.data(), sizeof(header)) == static_cast<ssize_t>(sizeof(header)));

		std::size_t sent = 0;
		plugin.waitHook = [&](int timeoutMs)
		{
			if (timeoutMs == 0) { return true; }             // the frame has started
			if (sent != 0) { return false; }                 // the writer has no room: it is blocked
			return offerBytes(sockets[1], payload, &sent);   // fills the buffer to "no room at all"
		};

		QVERIFY(!peerSawConnectionEnd(sockets[1])); // control: nothing has ended the connection yet

		plugin.applyDeferredClientRequests();

		QVERIFY2(plugin.isInvalid(), "the abandoned frame left the connection open");
		QVERIFY2(peerSawConnectionEnd(sockets[1]),
			"the host abandoned the frame without ending the socket: a peer blocked in write() waits for ever");
		QVERIFY2(plugin.failed(), "the abandoned handshake frame was not reported as a failed plugin");
	}

	::close(sockets[1]);
	::close(sockets[0]);
}

//! The common case stays free of waits: a whole message already in the socket is taken at once, and the
//! pump asks for no waiting bound at all - the fast path the fix must not cost anything.
inline void RemotePluginAudioPortsTest::deferredPumpTakesACompleteMessageWithoutWaiting()
{
	int sockets[2];
	QVERIFY(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);

	{
		TestRemotePluginAudioPorts ports{false, nullptr};
		TestPumpRemotePlugin plugin{ports.controller()};
		plugin.m_socket = sockets[0];
		QVERIFY(CachedRunningState<RemotePlugin>::steer(plugin, true));
		plugin.m_failed = false;

		const auto frame = countFrame({'2', '2'});
		QVERIFY(::write(sockets[1], frame.data(), frame.size()) == static_cast<ssize_t>(frame.size()));
		plugin.waitHook = [](int) { return false; };

		plugin.applyDeferredClientRequests();

		QCOMPARE(ports.audioPortsModel().in().channelCount(), ch_cnt_t{2});
		QCOMPARE(ports.audioPortsModel().out().channelCount(), ch_cnt_t{2});
		for (const int bound : plugin.waitBounds)
		{
			QCOMPARE(bound, 0); // a complete message is never waited for
		}
	}

	::close(sockets[1]);
	::close(sockets[0]);
}

//! A write to a socket whose peer is gone must fail as a lost connection, not raise SIGPIPE and terminate
//! the host. The handler observes the signal without killing the test process: before the fix the write
//! delivers SIGPIPE, after it MSG_NOSIGNAL/SO_NOSIGPIPE suppresses it and the connection is still invalidated.
inline void RemotePluginAudioPortsTest::disconnectedSocketWriteDoesNotRaiseSigPipe()
{
	int sockets[2];
	QVERIFY(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
	QVERIFY(::close(sockets[1]) == 0);

	struct sigaction action{};
	action.sa_handler = recordSigPipe;
	sigemptyset(&action.sa_mask);
	struct sigaction previous{};
	QVERIFY(::sigaction(SIGPIPE, &action, &previous) == 0);
	g_sigPipeRaised = 0;

	bool invalid = false;
	{
		TestRemotePluginBase sender{sockets[0]};
		sender.sendMessage(RemotePluginBase::message(IdSyncKey).addString("closed"));
		invalid = sender.isInvalid();
	}
	::sigaction(SIGPIPE, &previous, nullptr);

	QVERIFY2(g_sigPipeRaised == 0,
		"writing to a disconnected socket raised SIGPIPE, which terminates the host by default");
	QVERIFY2(invalid, "the failed write to a disconnected socket did not mark the connection invalid");
}

#endif // SYNC_WITH_SHM_FIFO

#endif // LMMS_REMOTE_PLUGIN_HANDSHAKE_PUMP_TEST_PARTS_H
