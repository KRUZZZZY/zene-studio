/*
 * AbletonLinkAllocatorTest.cpp - the vendored asio allocators refuse a count whose
 *                                byte size wraps, and the vendored Link header
 *                                clamps a client tempo into Link's range and
 *                                converts a double beat count without llround's
 *                                unspecified result.
 *
 * This file covers all three vendored-Link header contracts.
 *
 * THE CLAIM (allocators): allocate(n) on the three asio allocators that Link's asio build
 * compiles - detail::recycling_allocator, execution_context::allocator and
 * any_completion_handler_allocator - throws std::bad_array_new_length for the
 * count SIZE_MAX / sizeof(T) + 1. There sizeof(T) * n wraps to a small number,
 * and an unchecked allocator would hand back a block far too small for the
 * request. A count that fits still allocates, is usable and frees.
 *
 * Seams: none needed. Each test computes its overflowing count from the element
 * type and calls the allocator directly. There are no threads, timers, clocks or
 * sleeps, so the result does not depend on the machine's load.
 *
 * THE CLAIM (clampTempo): clampTempo(timeline) returns a timeline whose tempo lies in
 * [20, 999] BPM for every finite input, and whose tempo is a finite 120 BPM for NaN
 * and both infinities. The beat origin and the time origin are left unchanged. A
 * non-finite tempo must never reach the session, because a NaN tempo turns every
 * toBeats() result into NaN. The test calls clampTempo directly on a Timeline built
 * from plain values, with no clocks, threads, sockets or sleeps.
 *
 * THE CLAIM (Beats from a double): Beats{double} stores a microbeat count that is
 * always defined and monotone in its argument. std::llround's result is
 * unspecified when its argument is NaN or outside long long's range, so the
 * conversion saturates to the nearest representable microbeat count instead: NaN
 * stores 0, +inf and every value at or above 2^63 microbeats store INT64_MAX,
 * -inf and every value at or below -2^63 microbeats store INT64_MIN, and every
 * value inside the range stores exactly what llround stored before. -2^63 is
 * representable, so it keeps INT64_MIN (llround's own result) rather than moving
 * one microbeat towards zero. The test constructs Beats directly; no clocks,
 * threads or sleeps.
 *
 * THE CLAIM (cancel_after / cancel_at with an explicit timer): two operations
 * outstanding at once on the same supplied timer keep independent timeouts.
 * Initiating the second operation must not cancel the first operation's timer
 * wait, and the first operation completing must not cancel the second's wait.
 * The supplied timer provides only its clock/executor; each operation needs
 * its own internal timer. The tests drive asio::io_context::poll() with
 * already-due (zero) and far-future (one hour) expiries only: poll() returns
 * as soon as no handler is ready, so there are no sleeps, no run() waits and
 * no dependence on wall-clock timing beyond "now + 1h is in the future".
 */

#include <QtTest>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>

#include "asio/any_completion_handler.hpp"
#include "asio/cancel_after.hpp"
#include "asio/cancel_at.hpp"
#include "asio/detail/recycling_allocator.hpp"
#include "asio/error.hpp"
#include "asio/execution_context.hpp"
#include "asio/io_context.hpp"
#include "asio/steady_timer.hpp"

#include <ableton/link/ClientSessionTimelines.hpp>

using ableton::link::Beats;
using ableton::link::Tempo;
using ableton::link::Timeline;
using ableton::link::clampTempo;

namespace {

// The smallest count whose byte size sizeof(T) * n wraps around std::size_t.
template <typename T>
constexpr std::size_t overflowingCount()
{
	return std::numeric_limits<std::size_t>::max() / sizeof(T) + 1;
}

// True only when `call` throws std::bad_array_new_length, the contract std::allocator keeps.
template <typename Call>
bool throwsArrayLength(Call call)
{
	try {
		call();
	} catch (const std::bad_array_new_length&) {
		return true;
	} catch (...) {
		return false;
	}
	return false;
}

// The stored microbeat count for a floating-point beat value.
qint64 microBeatsOf(const double beats)
{
	return static_cast<qint64>(Beats{beats}.microBeats());
}

constexpr qint64 kMaxMicroBeats = std::numeric_limits<std::int64_t>::max();
constexpr qint64 kMinMicroBeats = std::numeric_limits<std::int64_t>::min();

// Records how one waited-on operation completed.
struct WaitOutcome
{
	bool done = false;
	bool aborted = false;
};

// A completion handler that records its outcome in `out`.
auto recordingHandler(WaitOutcome& out)
{
	return [&out](const asio::error_code& ec) {
		out.done = true;
		out.aborted = ec == asio::error::operation_aborted;
	};
}

// Runs every handler that is already ready, then returns. poll() never
// blocks on a future timer expiry, so this is not a sleep.
void pumpContext(asio::io_context& context)
{
	while (context.poll() > 0) {
	}
}

} // namespace

class AbletonLinkAllocatorTest : public QObject
{
	Q_OBJECT

private slots:
	void recyclingAllocatorRejectsWrappingCount();
	void recyclingAllocatorStillAllocatesAndFrees();
	void executionContextAllocatorRejectsWrappingCount();
	void anyCompletionHandlerAllocatorRejectsWrappingCount();
	void clampTempoStaysWithinTheLinkRange();
	void beatsFromNonFiniteDoublesAreDefined();
	void beatsFromHugeDoublesSaturate();
	void beatsFromOrdinaryDoublesAreUnchanged();
	void cancelAfterSharedTimerKeepsEarlierOperationPending();
	void cancelAfterCompletionDoesNotCancelOtherOperation();
	void cancelAfterExplicitTimerStillTimesOut();
	void cancelAtSharedTimerKeepsEarlierOperationPending();
};

void AbletonLinkAllocatorTest::recyclingAllocatorRejectsWrappingCount()
{
	using Alloc = asio::detail::recycling_allocator<std::uint64_t>;
	const std::size_t n = overflowingCount<std::uint64_t>();
	QVERIFY2(throwsArrayLength([&] { (void)Alloc().allocate(n); }),
	         "allocate(SIZE_MAX / sizeof(T) + 1) must throw std::bad_array_new_length");
}

void AbletonLinkAllocatorTest::recyclingAllocatorStillAllocatesAndFrees()
{
	asio::detail::recycling_allocator<std::uint64_t> alloc;
	const std::size_t n = 4;
	std::uint64_t* p = alloc.allocate(n);
	QVERIFY(p != nullptr);
	for (std::size_t i = 0; i < n; ++i) {
		p[i] = i + 1;
	}
	QCOMPARE(p[n - 1], std::uint64_t{ 4 });
	alloc.deallocate(p, n);
}

void AbletonLinkAllocatorTest::executionContextAllocatorRejectsWrappingCount()
{
	asio::io_context context;
	asio::execution_context::allocator<std::uint64_t> alloc(context);
	const std::size_t n = overflowingCount<std::uint64_t>();
	QVERIFY2(throwsArrayLength([&] { (void)alloc.allocate(n); }),
	         "execution_context::allocator must refuse a wrapping count");
}

void AbletonLinkAllocatorTest::anyCompletionHandlerAllocatorRejectsWrappingCount()
{
	asio::any_completion_handler<void()> handler([] {});
	asio::any_completion_handler_allocator<std::uint64_t, void()> alloc(handler.get_allocator());
	const std::size_t n = overflowingCount<std::uint64_t>();
	QVERIFY2(throwsArrayLength([&] { (void)alloc.allocate(n); }),
	         "any_completion_handler_allocator must refuse a wrapping count");
}

void AbletonLinkAllocatorTest::clampTempoStaysWithinTheLinkRange()
{
	const auto timeOrigin = std::chrono::microseconds{250000};
	const auto makeTimeline = [timeOrigin](double bpm) {
		return Timeline{Tempo{bpm}, Beats{3.5}, timeOrigin};
	};

	struct Case
	{
		double input;
		double expected;
	};

	const Case finiteCases[] = {
		{20.0, 20.0},
		{120.0, 120.0},
		{999.0, 999.0},
		{19.999, 20.0},
		{999.001, 999.0},
	};
	for (const Case &c : finiteCases) {
		const Timeline clamped = clampTempo(makeTimeline(c.input));
		QVERIFY(std::isfinite(clamped.tempo.bpm()));
		QCOMPARE(clamped.tempo.bpm(), c.expected);
		QCOMPARE(clamped.beatOrigin.floating(), 3.5);
		QVERIFY(clamped.timeOrigin == timeOrigin);
	}

	const double nonFiniteInputs[] = {
		std::numeric_limits<double>::quiet_NaN(),
		std::numeric_limits<double>::infinity(),
		-std::numeric_limits<double>::infinity(),
	};
	for (const double input : nonFiniteInputs) {
		const Timeline clamped = clampTempo(makeTimeline(input));
		QCOMPARE(clamped.tempo.bpm(), 120.0);
		const double oneSecondInBeats =
			clamped.toBeats(std::chrono::microseconds{1000000}).floating();
		QVERIFY(std::isfinite(oneSecondInBeats));
		QCOMPARE(clamped.beatOrigin.floating(), 3.5);
		QVERIFY(clamped.timeOrigin == timeOrigin);
	}
}

// std::llround's result is unspecified for NaN and for both infinities, so a
// stored value of INT64_MIN (what x86-64's cvttsd2si returns) or INT64_MAX
// (what aarch64 saturates to) is a coin toss. The contract is defined instead.
void AbletonLinkAllocatorTest::beatsFromNonFiniteDoublesAreDefined()
{
	QCOMPARE(microBeatsOf(std::numeric_limits<double>::quiet_NaN()), qint64{0});
	QCOMPARE(microBeatsOf(std::numeric_limits<double>::infinity()), kMaxMicroBeats);
	QCOMPARE(microBeatsOf(-std::numeric_limits<double>::infinity()), kMinMicroBeats);
	// A saturated value at the maximum is still representable through the
	// sign-flipping operators. (INT64_MIN has no negation in int64_t, so the
	// minimum endpoint is only ever stored, never negated.)
	QCOMPARE(static_cast<qint64>((-Beats{std::numeric_limits<double>::infinity()}).microBeats()),
	         -kMaxMicroBeats);
	// abs() of a Beats is the hidden friend in Beats.hpp, found by ADL only.
	QCOMPARE(static_cast<qint64>(
	             abs(Beats{std::numeric_limits<double>::infinity()}).microBeats()),
	         kMaxMicroBeats);
}

// Finite values at or beyond the int64 microbeat range saturate instead of
// wrapping to the "integer indefinite" value.
void AbletonLinkAllocatorTest::beatsFromHugeDoublesSaturate()
{
	QCOMPARE(microBeatsOf(1e300), kMaxMicroBeats);
	QCOMPARE(microBeatsOf(-1e300), kMinMicroBeats);
	QCOMPARE(microBeatsOf(std::numeric_limits<double>::max()), kMaxMicroBeats);
	QCOMPARE(microBeatsOf(std::numeric_limits<double>::lowest()), kMinMicroBeats);
	// 9.3e12 beats is 9.3e18 microbeats: finite and far inside a double's range,
	// but past int64's 9.223e18.
	QCOMPARE(microBeatsOf(9.3e12), kMaxMicroBeats);
	QCOMPARE(microBeatsOf(-9.3e12), kMinMicroBeats);
	// The exact ends of the range: 9223372036854.775 beats is 2^63 microbeats,
	// one above int64_t's maximum, so it saturates to the maximum; and
	// -9223372036854.775 beats is exactly -2^63, which int64_t represents, so
	// it keeps llround's own value.
	QCOMPARE(microBeatsOf(9223372036854.775), kMaxMicroBeats);
	QCOMPARE(microBeatsOf(-9223372036854.775), kMinMicroBeats);
	// -2^63 exactly is representable, so a value below it must not come out
	// above it: saturating to the nearest endpoint keeps the order monotone.
	const double ordered[] = {
		-1e300,
		-9223372036854.775,
		-3.5,
		0.0,
		3.5,
		9223372036854.775,
		1e300,
	};
	qint64 previous = kMinMicroBeats;
	for (const double input : ordered) {
		const qint64 stored = microBeatsOf(input);
		QVERIFY2(stored >= previous, "the stored microbeat count must be non-decreasing");
		previous = stored;
	}
	// The value a caller sees is finite and keeps its sign.
	QVERIFY(Beats{1e300}.floating() > 0.0);
	QVERIFY(Beats{-1e300}.floating() < 0.0);
}

// Everything inside the range keeps exactly the value llround produced before,
// and the integer constructor is untouched.
void AbletonLinkAllocatorTest::beatsFromOrdinaryDoublesAreUnchanged()
{
	QCOMPARE(microBeatsOf(0.0), qint64{0});
	QCOMPARE(microBeatsOf(3.5), qint64{3500000});
	QCOMPARE(microBeatsOf(-3.5), qint64{-3500000});
	QCOMPARE(microBeatsOf(1e9), qint64{1000000000000000});
	// llround rounds to the nearest microbeat: 0.6 up, 0.4 down.
	QCOMPARE(microBeatsOf(0.0000006), qint64{1});
	QCOMPARE(microBeatsOf(0.0000004), qint64{0});
	QCOMPARE(microBeatsOf(-0.0000006), qint64{-1});
	// Exactly -2^63 is representable and must retain llround's result.
	QCOMPARE(microBeatsOf(-9223372036854.775), (std::numeric_limits<qint64>::min)());
	QCOMPARE(Beats{1234.5678}.floating(), 1234.5678);
	// The integer constructor keeps both extremes exactly as before.
	const std::int64_t maxMicro = std::numeric_limits<std::int64_t>::max();
	QCOMPARE(static_cast<qint64>(Beats{maxMicro}.microBeats()), kMaxMicroBeats);
	QCOMPARE(static_cast<qint64>(Beats{-maxMicro}.microBeats()), -kMaxMicroBeats);
	QCOMPARE(static_cast<qint64>((Beats{1.25} + Beats{0.5}).microBeats()), qint64{1750000});
	QCOMPARE(static_cast<qint64>((Beats{1.25} - Beats{0.5}).microBeats()), qint64{750000});
}

// Initiating a second operation on the same explicit timer calls
// expires_after() on that timer, which cancels the first operation's pending
// timer wait. The first operation must stay pending: its one-hour timeout
// has not elapsed and nothing completed it.
void AbletonLinkAllocatorTest::cancelAfterSharedTimerKeepsEarlierOperationPending()
{
	asio::io_context context;
	asio::steady_timer shared(context);
	asio::steady_timer opTimer1(context);
	asio::steady_timer opTimer2(context);
	opTimer1.expires_after(std::chrono::hours(1));
	opTimer2.expires_after(std::chrono::hours(1));
	WaitOutcome outcome1;
	WaitOutcome outcome2;

	opTimer1.async_wait(asio::cancel_after(shared, std::chrono::hours(1),
		recordingHandler(outcome1)));
	opTimer2.async_wait(asio::cancel_after(shared, std::chrono::hours(1),
		recordingHandler(outcome2)));
	pumpContext(context);
	const bool firstPending = !outcome1.done;
	const bool secondPending = !outcome2.done;

	opTimer1.cancel();
	opTimer2.cancel();
	pumpContext(context);

	QVERIFY2(firstPending,
		"initiating a second cancel_after on the shared timer must not "
		"cancel the first operation");
	QVERIFY2(secondPending, "the second operation must still be pending");
	QVERIFY2(outcome1.done && outcome1.aborted,
		"cancelling the first operation itself must abort it");
	QVERIFY2(outcome2.done && outcome2.aborted,
		"cancelling the second operation itself must abort it");
}

// When an operation completes before its timeout, cancel_after cancels its
// timer wait. On a shared timer that cancel used to abort the other
// operation's wait instead. The other operation must stay pending.
void AbletonLinkAllocatorTest::cancelAfterCompletionDoesNotCancelOtherOperation()
{
	asio::io_context context;
	asio::steady_timer shared(context);
	asio::steady_timer opTimer1(context);
	asio::steady_timer opTimer2(context);
	opTimer1.expires_after(std::chrono::milliseconds(0));
	opTimer2.expires_after(std::chrono::hours(1));
	WaitOutcome outcome1;
	WaitOutcome outcome2;

	opTimer1.async_wait(asio::cancel_after(shared, std::chrono::hours(1),
		recordingHandler(outcome1)));
	opTimer2.async_wait(asio::cancel_after(shared, std::chrono::hours(1),
		recordingHandler(outcome2)));
	pumpContext(context);
	const bool firstCompleted = outcome1.done && !outcome1.aborted;
	const bool secondPending = !outcome2.done;

	opTimer2.cancel();
	pumpContext(context);

	QVERIFY2(firstCompleted,
		"an already-due operation must complete successfully before its timeout");
	QVERIFY2(secondPending,
		"one operation completing must not cancel the other's timeout wait");
	QVERIFY2(outcome2.done && outcome2.aborted,
		"cancelling the second operation itself must abort it");
}

// The normal path with an explicit timer: an already-due (zero) timeout
// cancels the pending operation.
void AbletonLinkAllocatorTest::cancelAfterExplicitTimerStillTimesOut()
{
	asio::io_context context;
	asio::steady_timer shared(context);
	asio::steady_timer opTimer(context);
	opTimer.expires_after(std::chrono::hours(1));
	WaitOutcome outcome;

	opTimer.async_wait(asio::cancel_after(shared, std::chrono::milliseconds(0),
		recordingHandler(outcome)));
	pumpContext(context);
	const bool timedOut = outcome.done && outcome.aborted;

	opTimer.cancel();
	pumpContext(context);

	QVERIFY2(timedOut,
		"a zero timeout on the explicit timer must cancel the pending operation");
}

// cancel_at has the same explicit-timer initiation (expires_at on the
// supplied timer), so the same reuse must not cancel the earlier operation.
void AbletonLinkAllocatorTest::cancelAtSharedTimerKeepsEarlierOperationPending()
{
	asio::io_context context;
	asio::steady_timer shared(context);
	asio::steady_timer opTimer1(context);
	asio::steady_timer opTimer2(context);
	opTimer1.expires_after(std::chrono::hours(1));
	opTimer2.expires_after(std::chrono::hours(1));
	const auto expiry = asio::steady_timer::clock_type::now() + std::chrono::hours(1);
	WaitOutcome outcome1;
	WaitOutcome outcome2;

	opTimer1.async_wait(asio::cancel_at(shared, expiry, recordingHandler(outcome1)));
	opTimer2.async_wait(asio::cancel_at(shared, expiry, recordingHandler(outcome2)));
	pumpContext(context);
	const bool firstPending = !outcome1.done;
	const bool secondPending = !outcome2.done;

	opTimer1.cancel();
	opTimer2.cancel();
	pumpContext(context);

	QVERIFY2(firstPending,
		"initiating a second cancel_at on the shared timer must not "
		"cancel the first operation");
	QVERIFY2(secondPending, "the second operation must still be pending");
	QVERIFY2(outcome1.done && outcome1.aborted,
		"cancelling the first operation itself must abort it");
	QVERIFY2(outcome2.done && outcome2.aborted,
		"cancelling the second operation itself must abort it");
}

QTEST_GUILESS_MAIN(AbletonLinkAllocatorTest)
#include "AbletonLinkAllocatorTest.moc"
