/*
 * AbletonLinkPipeExecutorTest.cpp - the vendored Asio pipe getters return a
 *                                   reference to the pipe's stored executor,
 *                                   never to a temporary.
 *
 * THE CLAIM: basic_readable_pipe::get_executor() and
 * basic_readable_pipe::initiate_async_read_some::get_executor() (and their
 * basic_writable_pipe siblings) return `const executor_type&`. A finding
 * (cluster new-p10-512) claimed these references dangle because
 * io_object_impl::get_executor() supposedly returned an executor by value.
 * In this vendored Asio it does not: io_object_impl stores the executor in
 * the executor_ member (detail/io_object_impl.hpp:170, initialised at :50
 * and :59) and get_executor() returns a const reference to that member
 * (:113-116). The by-value getter at basic_io_object.hpp:104 belongs to the
 * deprecated basic_io_object, which basic_readable_pipe does not use - it
 * holds detail::io_object_impl<...> impl_ (basic_readable_pipe.hpp:627).
 * Both pipe getters therefore bind the pipe's own stored executor, whose
 * lifetime is the pipe's lifetime, and initiation passes
 * impl_.get_executor() itself to the service (basic_readable_pipe.hpp:613-615).
 *
 * WHAT THIS TEST PINS: two calls to get_executor() on one pipe return the
 * same address (storage owned by the pipe, not a per-call temporary), two
 * pipes on one io_context return different addresses, and the held
 * reference's context is the pipe's io_context. Deterministic: no I/O, no
 * threads, no clock - only construction and address/context comparisons.
 *
 * PLATFORMS: pipes exist only where ASIO_HAS_PIPE is defined
 * (detail/config.hpp:1106-1120: POSIX and IOCP, not Windows-plain or
 * Cygwin-W32). Elsewhere the suite compiles to the no-op main below.
 */

#include <QtTest>

#include "asio/detail/config.hpp"

#if defined(ASIO_HAS_PIPE)

#include <type_traits>

#include "asio/basic_readable_pipe.hpp"
#include "asio/basic_writable_pipe.hpp"
#include "asio/execution/context.hpp"
#include "asio/io_context.hpp"
#include "asio/query.hpp"

namespace {

using Executor = asio::io_context::executor_type;
using ReadablePipe = asio::basic_readable_pipe<Executor>;
using WritablePipe = asio::basic_writable_pipe<Executor>;

// The documented Asio API for both pipes: const executor_type&.
static_assert(std::is_same_v<decltype(std::declval<ReadablePipe&>().get_executor()),
	const Executor&>);
static_assert(std::is_same_v<decltype(std::declval<WritablePipe&>().get_executor()),
	const Executor&>);

} // namespace

class AbletonLinkPipeExecutorTest : public QObject
{
	Q_OBJECT

private slots:
	void readableGetterReturnsTheStoredExecutor();
	void writableGetterReturnsTheStoredExecutor();
	void twoPipesHoldDistinctExecutors();
	void readableExecutorBelongsToThePipesContext();
	void writableExecutorBelongsToThePipesContext();
};

void AbletonLinkPipeExecutorTest::readableGetterReturnsTheStoredExecutor()
{
	asio::io_context ctx;
	ReadablePipe pipe(ctx);

	const Executor& first = pipe.get_executor();
	const Executor& second = pipe.get_executor();

	QVERIFY2(&first == &second,
		"two get_executor() calls must return the same stored executor, "
		"not a fresh temporary each time");
}

void AbletonLinkPipeExecutorTest::writableGetterReturnsTheStoredExecutor()
{
	asio::io_context ctx;
	WritablePipe pipe(ctx);

	const Executor& first = pipe.get_executor();
	const Executor& second = pipe.get_executor();

	QVERIFY2(&first == &second,
		"two get_executor() calls must return the same stored executor, "
		"not a fresh temporary each time");
}

void AbletonLinkPipeExecutorTest::twoPipesHoldDistinctExecutors()
{
	asio::io_context ctx;
	ReadablePipe first(ctx);
	ReadablePipe second(ctx);

	QVERIFY(&first.get_executor() != &second.get_executor());
}

void AbletonLinkPipeExecutorTest::readableExecutorBelongsToThePipesContext()
{
	asio::io_context ctx;
	ReadablePipe pipe(ctx);

	const Executor& executor = pipe.get_executor();
	asio::execution_context& context = asio::query(executor, asio::execution::context);

	QCOMPARE(&context, static_cast<asio::execution_context*>(&ctx));
}

void AbletonLinkPipeExecutorTest::writableExecutorBelongsToThePipesContext()
{
	asio::io_context ctx;
	WritablePipe pipe(ctx);

	const Executor& executor = pipe.get_executor();
	asio::execution_context& context = asio::query(executor, asio::execution::context);

	QCOMPARE(&context, static_cast<asio::execution_context*>(&ctx));
}

QTEST_GUILESS_MAIN(AbletonLinkPipeExecutorTest)
#include "AbletonLinkPipeExecutorTest.moc"

#else // !ASIO_HAS_PIPE

// Pipes do not exist on this platform (ASIO_HAS_PIPE undefined,
// detail/config.hpp:1106-1120); there is no getter to pin.
int main()
{
	return 0;
}

#endif // ASIO_HAS_PIPE
