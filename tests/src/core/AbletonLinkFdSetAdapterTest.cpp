/*
 * AbletonLinkFdSetAdapterTest.cpp - reset() on the vendored POSIX descriptor set puts
 *                                   its maximum descriptor back to invalid_socket.
 *
 * THE CLAIM: asio::detail::posix_fd_set_adapter::max_descriptor() reports the highest
 * descriptor currently in the set, and nothing else. reset() empties the set, so after
 * it max_descriptor() must be invalid_socket until set() puts a descriptor back. The
 * Windows sibling keeps exactly that contract - win_fd_set_adapter::reset() stores
 * invalid_socket again (asio/detail/win_fd_set_adapter.hpp:54-58) - and the POSIX
 * adapter's own constructor starts from invalid_socket
 * (asio/detail/posix_fd_set_adapter.hpp:39-43).
 *
 * WHY IT MATTERS: select_reactor::run() resets its three descriptor sets on every pass
 * and derives the nfds it hands to select() from their maxima
 * (asio/detail/impl/select_reactor.ipp:207-219, then max_fd + 1 at :264). With the
 * maximum left behind, one high-numbered descriptor that has already left the set keeps
 * nfds at that descriptor for the rest of the process - select() scans descriptors that
 * are not in any set, and fails with EINVAL on an implementation that refuses an nfds
 * above what the process may hold. nfds must therefore fall back as soon as the
 * descriptor leaves.
 *
 * SEAMS: none needed, and none used. The adapter is plain bookkeeping over an fd_set -
 * no syscall, no socket, no thread, no clock. Every case drives set()/reset() directly
 * and compares max_descriptor() and is_set() with the value the contract requires, so
 * the result does not depend on timing, load or the machine's descriptors.
 *
 * PLATFORMS: posix_fd_set_adapter is guarded by !ASIO_WINDOWS &&
 * !ASIO_CYGWIN_W32_SOCKETS && !ASIO_WINDOWS_RUNTIME (posix_fd_set_adapter.hpp:17-20),
 * so the suite is compiled only where the class exists. A Windows build takes
 * fd_set_adapter.hpp's win_fd_set_adapter instead, whose reset() already restores the
 * maximum, so it compiles to the no-op main below and has nothing left to prove.
 */

#include <QtTest>

#include "asio/detail/config.hpp"

#if !defined(ASIO_WINDOWS) \
	&& !defined(ASIO_CYGWIN_W32_SOCKETS) \
	&& !defined(ASIO_WINDOWS_RUNTIME)

#include <initializer_list>

#include "asio/detail/posix_fd_set_adapter.hpp"

namespace {

using Adapter = asio::detail::posix_fd_set_adapter;
using asio::detail::invalid_socket;
using asio::detail::socket_type;

// What select_reactor::run() passes as nfds: max_descriptor() over the sets, floored at
// zero (socket_type max_fd = 0; ... if (max_descriptor() > max_fd)), plus one
// (asio/detail/impl/select_reactor.ipp:207-219, 264).
int nfdsFor(const Adapter& set)
{
	const socket_type highest =
		set.max_descriptor() > socket_type{ 0 } ? set.max_descriptor() : socket_type{ 0 };
	return static_cast<int>(highest) + 1;
}

// One pass of the reactor: reset the set, then put these descriptors in it. Returns
// false when the adapter refused a descriptor, which the caller asserts on.
bool onePassOfTheReactor(Adapter& set, std::initializer_list<socket_type> descriptors)
{
	set.reset();
	for (const socket_type descriptor : descriptors)
	{
		if (!set.set(descriptor))
			return false;
	}
	return true;
}

} // namespace

class AbletonLinkFdSetAdapterTest : public QObject
{
	Q_OBJECT

private slots:
	void aFreshAdapterHasNoMaximum();
	void setRecordsTheHighestDescriptor();
	void setKeepsTheHighestOfSeveralDescriptors();
	void resetRestoresTheMaximum();
	void resetDropsTheDescriptorsItHeld();
	void theReactorNfdsShrinksAfterAHighDescriptorLeaves();
	void repeatedResetsKeepTheMaximumInvalid();
	void theLastDescriptorBelowFdSetSizeIsRecorded();
	void aDescriptorAtFdSetSizeIsRefusedAndLeavesTheMaximumAlone();
};

void AbletonLinkFdSetAdapterTest::aFreshAdapterHasNoMaximum()
{
	Adapter set;
	QCOMPARE(set.max_descriptor(), invalid_socket);
	QVERIFY(!set.is_set(0));
}

void AbletonLinkFdSetAdapterTest::setRecordsTheHighestDescriptor()
{
	Adapter set;
	QVERIFY(set.set(7));
	QCOMPARE(set.max_descriptor(), socket_type{ 7 });
	QVERIFY(set.is_set(7));
}

void AbletonLinkFdSetAdapterTest::setKeepsTheHighestOfSeveralDescriptors()
{
	Adapter set;
	QVERIFY(set.set(200));
	QVERIFY(set.set(3));
	QVERIFY(set.set(64));
	QCOMPARE(set.max_descriptor(), socket_type{ 200 });
	QVERIFY(set.is_set(3));
	QVERIFY(set.is_set(64));
}

void AbletonLinkFdSetAdapterTest::resetRestoresTheMaximum()
{
	Adapter set;
	QVERIFY(set.set(200));
	QCOMPARE(set.max_descriptor(), socket_type{ 200 });

	set.reset();

	QVERIFY2(set.max_descriptor() == invalid_socket,
		"reset() must put max_descriptor() back to invalid_socket: the descriptor it "
		"reported is no longer in the set");
}

void AbletonLinkFdSetAdapterTest::resetDropsTheDescriptorsItHeld()
{
	Adapter set;
	QVERIFY(set.set(9));
	QVERIFY(set.is_set(9));

	set.reset();

	QVERIFY(!set.is_set(9));
	QCOMPARE(set.max_descriptor(), invalid_socket);
}

void AbletonLinkFdSetAdapterTest::theReactorNfdsShrinksAfterAHighDescriptorLeaves()
{
	Adapter set;

	// A pass in which a high-numbered descriptor is watched.
	QVERIFY(onePassOfTheReactor(set, { 3, 200 }));
	QCOMPARE(nfdsFor(set), 201);

	// Its operation completed and the descriptor left the reactor; the next pass holds
	// only the low one. nfds has to follow the set down, or every later select() scans
	// 200 descriptors that are in none of its sets.
	QVERIFY(onePassOfTheReactor(set, { 3 }));
	QCOMPARE(nfdsFor(set), 4);
	QVERIFY(set.is_set(3));
	QVERIFY(!set.is_set(200));
}

void AbletonLinkFdSetAdapterTest::repeatedResetsKeepTheMaximumInvalid()
{
	Adapter set;
	QVERIFY(set.set(9));
	set.reset();
	set.reset();

	QCOMPARE(set.max_descriptor(), invalid_socket);

	// A set() after the resets records the new descriptor, not the old one.
	QVERIFY(set.set(4));
	QCOMPARE(set.max_descriptor(), socket_type{ 4 });
}

void AbletonLinkFdSetAdapterTest::theLastDescriptorBelowFdSetSizeIsRecorded()
{
	Adapter set;
	const socket_type last = static_cast<socket_type>(FD_SETSIZE) - 1;
	QVERIFY(set.set(last));
	QCOMPARE(set.max_descriptor(), last);

	set.reset();

	QCOMPARE(set.max_descriptor(), invalid_socket);
}

void AbletonLinkFdSetAdapterTest::aDescriptorAtFdSetSizeIsRefusedAndLeavesTheMaximumAlone()
{
	Adapter set;
	QVERIFY(set.set(5));
	const socket_type atLimit = static_cast<socket_type>(FD_SETSIZE);
	QVERIFY(!set.set(atLimit));
	QCOMPARE(set.max_descriptor(), socket_type{ 5 });

	set.reset();

	// A refused descriptor must not have been recorded either; the set it would have
	// left behind is the low one it was paired with.
	QCOMPARE(set.max_descriptor(), invalid_socket);
}

QTEST_GUILESS_MAIN(AbletonLinkFdSetAdapterTest)
#include "AbletonLinkFdSetAdapterTest.moc"

#else // ASIO_WINDOWS || ASIO_CYGWIN_W32_SOCKETS || ASIO_WINDOWS_RUNTIME

// posix_fd_set_adapter does not exist on these platforms; fd_set_adapter.hpp selects
// win_fd_set_adapter, whose reset() already restores max_descriptor_.
int main()
{
	return 0;
}

#endif // !ASIO_WINDOWS && !ASIO_CYGWIN_W32_SOCKETS && !ASIO_WINDOWS_RUNTIME
