/*
 * PluginEditorHost.cpp - R4.1: the run loop a plugin editor asks its host for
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

#include "PluginEditorHost.h"

#include <algorithm>

#include <QPointer>
#include <QSocketNotifier>
#include <QTimer>

#if defined(Q_OS_UNIX)
#include <poll.h>
#endif

namespace lmms
{

struct PluginEditorHost::FdEntry
{
	unsigned flags = 0;
	FdCallback callback;
	std::unique_ptr<QSocketNotifier> notifiers[2];  //! Read, Write
	//! new-p20-97: an Error watcher rides the same Read notifier (see applyFlags):
	//! while the callback has not asked for Read, readable-but-not-error data would
	//! spin the loop, so the shared notifier sleeps here and is re-checked by timer.
	std::unique_ptr<QTimer> errorCheck;
};

struct PluginEditorHost::TimerEntry
{
	TimerCallback callback;
	std::unique_ptr<QTimer> timer;
};


PluginEditorHost::PluginEditorHost(QObject* parent) :
	QObject(parent)
{
}


PluginEditorHost::~PluginEditorHost() = default;


bool PluginEditorHost::registerFd(int fd, unsigned flags, FdCallback callback)
{
	if (fd < 0 || (flags & (Read | Write | Error)) == 0 || !callback || m_fds.count(fd) != 0) { return false; }
	auto entry = std::make_unique<FdEntry>();
	entry->callback = std::move(callback);
	entry->flags = flags;
	applyFlags(fd, *entry);
	m_fds.emplace(fd, std::move(entry));
	return true;
}


bool PluginEditorHost::modifyFd(int fd, unsigned flags)
{
	const auto it = m_fds.find(fd);
	if (it == m_fds.end() || (flags & (Read | Write | Error)) == 0) { return false; }
	it->second->flags = flags;
	applyFlags(fd, *it->second);
	return true;
}


bool PluginEditorHost::unregisterFd(int fd)
{
	const auto it = m_fds.find(fd);
	if (it == m_fds.end()) { return false; }
	// A notifier (or the re-check timer) may be the sender of the signal this call is
	// running under (a callback that unregisters its own descriptor): it is disabled
	// now and deleted by the loop.
	for (auto& notifier : it->second->notifiers)
	{
		if (notifier == nullptr) { continue; }
		notifier->setEnabled(false);
		notifier.release()->deleteLater();
	}
	if (it->second->errorCheck != nullptr)
	{
		it->second->errorCheck->stop();
		it->second->errorCheck.release()->deleteLater();
	}
	m_fds.erase(it);
	return true;
}


namespace
{
//! new-p20-97: the notifier a flag rides. Error shares the Read notifier (see
//! applyFlags) - every Unix dispatcher reports POLLERR/POLLHUP to Read, and
//! never to the Exception notifier on the Qt 5 / pre-6.9 glib dispatchers.
QSocketNotifier::Type notifierType(unsigned bit)
{
	return bit == PluginEditorHost::Write ? QSocketNotifier::Write : QSocketNotifier::Read;
}
} // namespace


void PluginEditorHost::applyFlags(int fd, FdEntry& entry)
{
	// new-p20-97: error/hangup detection must not ride QSocketNotifier::Exception.
	// That notifier means "an exception has occurred" (Qt docs) and its Unix
	// dispatchers watch POLLPRI first: urgent out-of-band data fires it while
	// Qt5 / pre-6.9 Glib dispatchers never put POLLHUP into its mask, so a peer
	// hangup could go unreported on supported builds. Instead an Error watcher
	// shares the Read notifier and the activation is classified with poll()
	// in onActivated, which says plainly which condition fired. On non-Unix
	// there is no poll() to classify with: activations are delivered as their
	// own bit and Error is never synthetically reported.
	syncNotifier(fd, entry, Read, (entry.flags & (Read | Error)) != 0);
	syncNotifier(fd, entry, Write, (entry.flags & Write) != 0);
	syncErrorWake(fd, entry);
}


void PluginEditorHost::syncNotifier(int fd, FdEntry& entry, unsigned bit, bool wanted)
{
	auto& slot = entry.notifiers[bit == Write ? 1 : 0];
	if (wanted && slot == nullptr)
	{
		slot = std::make_unique<QSocketNotifier>(fd, notifierType(bit));
		connect(slot.get(), &QSocketNotifier::activated, this, [this, fd, bit] { onActivated(fd, bit); });
	}
	else if (!wanted && slot != nullptr)
	{
		slot->setEnabled(false);
		slot.release()->deleteLater();
	}
}


void PluginEditorHost::syncErrorWake(int fd, FdEntry& entry)
{
#if defined(Q_OS_UNIX)
	// An Error-only watch must not spin on unread normal data delivered to the
	// shared Read notifier: it sleeps after each such activation and the timer
	// re-checks for a real error/hangup arriving later.
	const bool wantsWake = (entry.flags & Error) != 0 && (entry.flags & Read) == 0;
	if (wantsWake && entry.errorCheck == nullptr)
	{
		entry.errorCheck = std::make_unique<QTimer>();
		entry.errorCheck->setInterval(1);
		entry.errorCheck->setTimerType(Qt::PreciseTimer);
		connect(entry.errorCheck.get(), &QTimer::timeout, this, [this, fd] { onErrorRecheck(fd); });
	}
	else if (!wantsWake && entry.errorCheck != nullptr)
	{
		entry.errorCheck->stop();
		entry.errorCheck.release()->deleteLater();
		// The reconfiguration removed the only reason the shared notifier was
		// suspended (Error-only data spin guard): wake it so the new flags -
		// e.g. a fresh Read watch over already-pending data - fire at once.
		if (entry.notifiers[0] != nullptr) { entry.notifiers[0]->setEnabled(true); }
	}
#else
	(void)fd;
	(void)entry;
#endif
}


void PluginEditorHost::fire(int fd, unsigned flag)
{
	const auto it = m_fds.find(fd);
	if (it == m_fds.end()) { return; }
	// A copy: the callback may unregister (and so destroy) its own entry.
	const FdCallback callback = it->second->callback;
	callback(fd, flag);
}


namespace
{
//! Classify a descriptor's current conditions with poll() (zero timeout - this
//! only asks, it never waits): Error for POLLERR/POLLHUP/POLLNVAL, plain Read
//! data otherwise. Returns the FdFlag bits that apply right now (0 = quiet).
unsigned classifyFd(int fd)
{
#if defined(Q_OS_UNIX)
	struct pollfd pfd {};
	pfd.fd = fd;
	pfd.events = POLLIN;
	if (::poll(&pfd, 1, 0) <= 0) { return 0; }
	unsigned ready = 0;
	if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) { ready |= PluginEditorHost::Error; }
	if ((pfd.revents & (POLLIN | POLLPRI)) != 0) { ready |= PluginEditorHost::Read; }
	return ready;
#else
	(void)fd;
	return 0;
#endif
}
} // namespace


void PluginEditorHost::onActivated(int fd, unsigned notifierBit)
{
	const auto it = m_fds.find(fd);
	if (it == m_fds.end()) { return; }
	const unsigned wanted = it->second->flags;
#if defined(Q_OS_UNIX)
	if (notifierBit == Read)
	{
		const unsigned ready = classifyFd(fd);
		unsigned deliver = 0;
		// Read gets its report for readable data AND for a hangup/error with no
		// data left (POLLHUP/POLLERR without POLLIN reads as EOF to a reader).
		if ((ready & Read) != 0 || (ready & Error) != 0) { deliver |= wanted & Read; }
		if ((ready & Error) != 0) { deliver |= wanted & Error; }
		if (deliver != 0) { fire(fd, deliver); }
		if ((wanted & Error) != 0 && (deliver & Error) == 0)
		{
			// Not an error condition and the callback did not ask for Read:
			// unread data would re-fire this notifier in a spin, so it sleeps
			// until the re-check timer wakes it to look for a real hangup.
			suspendErrorWatch(fd);
		}
		return;
	}
#endif
	fire(fd, wanted & notifierBit);
}


void PluginEditorHost::onErrorRecheck(int fd)
{
	const auto it = m_fds.find(fd);
	if (it == m_fds.end()) { return; }
	if ((it->second->flags & Error) == 0) { return; }
#if defined(Q_OS_UNIX)
	if ((classifyFd(fd) & Error) != 0)
	{
		if (it->second->errorCheck != nullptr) { it->second->errorCheck->stop(); }
		fire(fd, Error);
		return;
	}
#endif
	// Still quiet or only data pending: wake the shared notifier so a later
	// hangup/error is seen at once instead of waiting for the next tick.
	if (it->second->notifiers[0] != nullptr) { it->second->notifiers[0]->setEnabled(true); }
}


void PluginEditorHost::suspendErrorWatch(int fd)
{
	const auto it = m_fds.find(fd);
	if (it == m_fds.end()) { return; }
	auto& entry = *it->second;
	if (entry.errorCheck == nullptr || entry.notifiers[0] == nullptr) { return; }
	entry.notifiers[0]->setEnabled(false);
	entry.errorCheck->start();
}


bool PluginEditorHost::registerTimer(std::uint32_t periodMs, TimerCallback callback, std::uint32_t* id)
{
	// A period past Qt's signed interval would reach QTimer negative, and Qt runs a negative one as
	// no timer at all (6.10 and later: a warning and a 1 ms timer). Refuse it: a timer that never
	// runs at the period asked for is not the timer the plugin registered.
	if (!callback || id == nullptr || periodMs > MaxTimerPeriodMs) { return false; }
	const std::uint32_t timerId = m_nextTimerId++;
	auto entry = std::make_unique<TimerEntry>();
	entry->callback = std::move(callback);
	entry->timer = std::make_unique<QTimer>();
	entry->timer->setInterval(static_cast<int>(std::max<std::uint32_t>(periodMs, 1)));
	// Precise: an editor's repaint timer is asked for by its interval, and Qt's default
	// CoarseTimer lets macOS coalesce a 10 ms timer to a third of the ticks (hosted run
	// 36720131455, macos-arm64: 3 of the >= 5 calls in 150 ms).
	entry->timer->setTimerType(Qt::PreciseTimer);
	connect(entry->timer.get(), &QTimer::timeout, this, [this, timerId] {
		const auto it = m_timers.find(timerId);
		if (it == m_timers.end()) { return; }
		const TimerCallback callback = it->second->callback;
		callback(timerId);
	});
	entry->timer->start();
	m_timers.emplace(timerId, std::move(entry));
	*id = timerId;
	return true;
}


bool PluginEditorHost::unregisterTimer(std::uint32_t id)
{
	const auto it = m_timers.find(id);
	if (it == m_timers.end()) { return false; }
	it->second->timer->stop();
	it->second->timer.release()->deleteLater();
	m_timers.erase(it);
	return true;
}

} // namespace lmms
