/* FileSizeLimitTestSupport.h - scoped POSIX file size limit for write-failure tests
 * Copyright (c) 2026 Zene Studio contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <QtGlobal>
#ifdef Q_OS_UNIX
#include <csignal>
#include <sys/resource.h>
#endif

namespace
{
#ifdef Q_OS_UNIX
/*! Lowers this process's file size limit for the lifetime of the object, so the kernel
 *  REFUSES a write past \a bytes (EFBIG) - a real refused write, not a simulated one. The
 *  signal that limit raises is ignored meanwhile. Both are restored on destruction. */
class FileSizeLimit
{
public:
	explicit FileSizeLimit(rlim_t bytes)
	{
		if (getrlimit(RLIMIT_FSIZE, &m_saved) != 0) { return; }
		rlimit lowered = m_saved;
		lowered.rlim_cur = bytes;
		if (setrlimit(RLIMIT_FSIZE, &lowered) != 0) { return; }
		m_previousSigxfsz = std::signal(SIGXFSZ, SIG_IGN);
		m_applied = (m_previousSigxfsz != SIG_ERR);
	}

	~FileSizeLimit()
	{
		if (!m_applied) { return; }
		std::signal(SIGXFSZ, m_previousSigxfsz);
		setrlimit(RLIMIT_FSIZE, &m_saved);
	}

	FileSizeLimit(const FileSizeLimit&) = delete;
	FileSizeLimit& operator=(const FileSizeLimit&) = delete;

	bool applied() const { return m_applied; }

private:
	rlimit m_saved{};
	void (*m_previousSigxfsz)(int) = SIG_DFL;
	bool m_applied = false;
};
#endif
} // namespace
