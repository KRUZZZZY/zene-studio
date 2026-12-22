/*
 * AbletonLinkCancellationSlotTest.cpp - the vendored asio cancellation_slot
 *                                     refuses to install a handler while it is
 *                                     disconnected, instead of dereferencing
 *                                     a null handler pointer.
 *
 * THE CLAIM: a default-constructed cancellation_slot has handler_ == 0
 * (cancellation_signal.hpp:127-128) and is_connected() == false. emplace() /
 * assign() return a reference to the installed handler, so a disconnected
 * slot has no object to return. Before the fix, emplace() wrote through
 * *handler_ (cancellation_signal.hpp:161) after prepare_memory() dereferenced
 * it first (impl/cancellation_signal.ipp:58, guarded only by a debug-only
 * assert at :56), so release builds crashed on a null dereference. The fix
 * throws std::logic_error at the top of emplace() - before any allocation or
 * construction - and prepare_memory() keeps the same guard as
 * defence-in-depth. Internal callers (cancellation_state.hpp:100,124,157,
 * deadline_timer_service.hpp:270 and the other *_service.hpp sites) already
 * check is_connected() before emplace(), so the throw is unreachable for
 * them and connected-slot behaviour is unchanged.
 *
 * Seams: none needed. The test calls the public API directly on a
 * default-constructed slot and on a connected slot. There are no threads,
 * timers, clocks or sleeps, so the result does not depend on machine load.
 */

#include <QtTest>

#include <cstddef>
#include <stdexcept>

#include "asio/cancellation_signal.hpp"

// Qt defines `emit` away; this test calls asio's emit() member.
#undef emit

namespace {

// Counts calls and the last cancellation type it was invoked with.
struct CountingHandler
{
	void operator()(asio::cancellation_type_t)
	{
		++calls;
	}

	int calls = 0;
};

struct NamedHandler
{
	explicit NamedHandler(int value)
		: value(value)
	{
	}

	void operator()(asio::cancellation_type_t)
	{
	}

	int value;
};

template <typename Call>
bool throwsLogicError(Call call)
{
	try {
		call();
	} catch (const std::logic_error&) {
		return true;
	} catch (...) {
		return false;
	}
	return false;
}

// True only when `call` throws std::logic_error, the contract this fix adds
// for a disconnected slot.
bool disconnectedEmplaceThrows()
{
	return throwsLogicError([] {
		asio::cancellation_slot slot;
		(void)slot.emplace<NamedHandler>(42);
	});
}

// Construction counters: a refused install must not construct the handler
// (the memory would be leaked by auto_delete_helper, which deallocates raw
// without destroying, and the handler's destructor must run).
struct LifetimeHandler
{
	explicit LifetimeHandler(int* constructions)
		: constructions(constructions)
	{
		++*constructions;
	}

	~LifetimeHandler()
	{
		--*constructions;
	}

	void operator()(asio::cancellation_type_t)
	{
	}

	int* constructions;
};

} // namespace

class AbletonLinkCancellationSlotTest : public QObject
{
	Q_OBJECT

private slots:
	void defaultSlotIsDisconnected();
	void disconnectedAssignThrowsLogicError();
	void disconnectedEmplaceThrowsLogicError();
	void disconnectedInstallConstructsNoHandler();
	void connectedSlotInstallsAndEmits();
	void connectedSlotEmplaceForwardsArguments();
	void connectedSlotClearsHandler();
};

void AbletonLinkCancellationSlotTest::defaultSlotIsDisconnected()
{
	const asio::cancellation_slot slot;
	QVERIFY(!slot.is_connected());
	QVERIFY(!slot.has_handler());
}

void AbletonLinkCancellationSlotTest::disconnectedAssignThrowsLogicError()
{
	asio::cancellation_slot slot;
	CountingHandler handler;
	QVERIFY2(throwsLogicError([&] { (void)slot.assign(handler); }),
	         "assign() on a disconnected slot must throw std::logic_error");
	QVERIFY(!slot.is_connected());
	QVERIFY(!slot.has_handler());
	QCOMPARE(handler.calls, 0);
}

void AbletonLinkCancellationSlotTest::disconnectedEmplaceThrowsLogicError()
{
	QVERIFY2(disconnectedEmplaceThrows(),
	         "emplace<Handler>() on a disconnected slot must throw std::logic_error");
}

void AbletonLinkCancellationSlotTest::disconnectedInstallConstructsNoHandler()
{
	int live = 0;
	asio::cancellation_slot slot;
	QVERIFY(throwsLogicError(
		[&] { (void)slot.emplace<LifetimeHandler>(&live); }));
	QCOMPARE(live, 0);
}

void AbletonLinkCancellationSlotTest::connectedSlotInstallsAndEmits()
{
	asio::cancellation_signal cancelSignal;
	asio::cancellation_slot slot = cancelSignal.slot();
	QVERIFY(slot.is_connected());
	QVERIFY(!slot.has_handler());

	int calls = 0;
	CountingHandler& installed =
		slot.assign(CountingHandler{});
	(void)installed;
	// The handler was decay-copied into the slot; emitting invokes the copy.
	cancelSignal.emit(asio::cancellation_type::total);
	QVERIFY(slot.has_handler());

	// Use a handler that reports through a captured counter instead.
	calls = 0;
	(void)slot.assign([&calls](asio::cancellation_type_t) { ++calls; });
	cancelSignal.emit(asio::cancellation_type::terminal);
	QCOMPARE(calls, 1);
	cancelSignal.emit(asio::cancellation_type::total);
	QCOMPARE(calls, 2);
	calls = 0;
}

void AbletonLinkCancellationSlotTest::connectedSlotEmplaceForwardsArguments()
{
	asio::cancellation_signal cancelSignal;
	asio::cancellation_slot slot = cancelSignal.slot();
	NamedHandler& installed = slot.emplace<NamedHandler>(42);
	QCOMPARE(installed.value, 42);
	QVERIFY(slot.has_handler());
}

void AbletonLinkCancellationSlotTest::connectedSlotClearsHandler()
{
	asio::cancellation_signal cancelSignal;
	asio::cancellation_slot slot = cancelSignal.slot();
	int calls = 0;
	(void)slot.assign([&calls](asio::cancellation_type_t) { ++calls; });
	QVERIFY(slot.has_handler());
	slot.clear();
	QVERIFY(slot.is_connected());
	QVERIFY(!slot.has_handler());
	cancelSignal.emit(asio::cancellation_type::total);
	QCOMPARE(calls, 0);
	// Clearing a disconnected slot is a no-op (already guarded in clear()).
	asio::cancellation_slot disconnected;
	disconnected.clear();
	QVERIFY(!disconnected.is_connected());
}

QTEST_GUILESS_MAIN(AbletonLinkCancellationSlotTest)
#include "AbletonLinkCancellationSlotTest.moc"
