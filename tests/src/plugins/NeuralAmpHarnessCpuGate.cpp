/*
 * NeuralAmpHarnessCpuGate.cpp - the NAM harness's CPU spec gate decides its exit status
 *
 * The headless harness (plugins/NeuralAmp/tests/nam_harness.cpp) prints the CPU
 * budget as a required check - "(b) cpu spec gate (<5% of one core @ ... Hz):
 * PASS|FAIL" - and its own header documents "Exit code 0 = all checks passed,
 * 1 = a check failed". The exit status used to cover only (a) finite/non-zero and
 * (c) colouring, so a run that printed "cpu spec gate ... FAIL" still returned 0.
 *
 * Every case drives the real harness binary with a model fixture that is a gain
 * of two (head_scale 2), so (a) and (c) PASS and the CPU gate is the only check
 * left that can decide the exit status.
 *
 * The CPU cost is injected, never measured: --cpu-micros-per-block fixes the cost
 * of one block, and the run's block duration fixes the rest (512 frames at 48 kHz
 * is 10666.67 us of audio per block), so the cost of a run is arithmetic:
 *   1000 us/block is 9.375 % of one core (over the spec's 5 % -> gate FAILS)
 *     10 us/block is 0.09375 % of one core (under it     -> gate PASSES)
 * The verdict therefore does not depend on this machine, its load, or the
 * resolution of its thread CPU clock - a clock that reports zero changes nothing.
 * The --cpu-gate cases inject a budget the same way, so they are just as fixed.
 *
 * The test executable depends on the nam_harness target: building this test always
 * rebuilds the harness it exercises, so the harness under test is never a stale
 * binary that hides a change in its own source.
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

#include <QtTest>

#include <QFile>
#include <QProcess>
#include <QTemporaryDir>

#include <memory>

namespace
{

struct HarnessResult
{
	bool started = false;
	bool finished = false;
	QProcess::ExitStatus status = QProcess::CrashExit;
	int exitCode = -1;
	QString error;
	QByteArray standardOutput;
	QByteArray standardError;
};

/// The one line the harness prints for the CPU spec gate.
QString cpuGateLine(const HarnessResult& result)
{
	const QStringList lines = QString::fromLatin1(result.standardOutput).split(QLatin1Char('\n'));
	for (const QString& line : lines)
	{
		if (line.contains(QStringLiteral("cpu spec gate"))) { return line.trimmed(); }
	}
	return QString();
}

} // namespace

class NeuralAmpHarnessCpuGateTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();
	void cpuSpecGateFailureFailsTheRun();
	void injectedBudgetFailureFailsTheRun();
	void metBudgetKeepsTheExitStatusClean();
	void rejectsAMalformedBudget();
	void rejectsANegativeBudget();
	void rejectsANonFiniteBudget();
	void rejectsAMalformedCpuCost();

private:
	HarnessResult runHarness(const QStringList& arguments) const;
	void expectChecksPassExceptTheGate(const HarnessResult& result) const;
	void expectUsageError(const QStringList& arguments, const QByteArray& message) const;

	std::unique_ptr<QTemporaryDir> m_directory;
	QString m_modelPath;
};

void NeuralAmpHarnessCpuGateTest::initTestCase()
{
	m_directory = std::make_unique<QTemporaryDir>();
	QVERIFY(m_directory->isValid());
	m_modelPath = m_directory->filePath(QStringLiteral("gain2.nam"));
	QFile model(m_modelPath);
	QVERIFY(model.open(QIODevice::WriteOnly));
	// One WaveNet layer whose head_scale (the last weight) is 2: the output is a
	// gain of two on the input, so the harness's (a) sanity and (c) colouring
	// checks pass and the (b) CPU spec gate is the only check left to fail.
	const QByteArray data = R"json({
		"architecture":"WaveNet",
		"version":"0.5.0",
		"config":{"layers":[{
			"input_size":1,"condition_size":1,"head_size":1,
			"head_bias":true,"channels":1,"bottleneck":1,
			"dilations":[1],"kernel_size":1
		}]},
		"weights":[1.0,1.0,0.0,0.0,1.0,0.0,1.0,0.0,2.0]
	})json";
	QCOMPARE(model.write(data), qint64(data.size()));
}

HarnessResult NeuralAmpHarnessCpuGateTest::runHarness(const QStringList& arguments) const
{
	QProcess process;
	QStringList fullArguments{m_modelPath};
	fullArguments.append(arguments);
	process.start(QStringLiteral(NAM_HARNESS_EXECUTABLE), fullArguments);
	HarnessResult result;
	result.started = process.waitForStarted();
	if (result.started) { result.finished = process.waitForFinished(); }
	result.status = process.exitStatus();
	result.exitCode = process.exitCode();
	result.error = process.errorString();
	result.standardOutput = process.readAllStandardOutput();
	result.standardError = process.readAllStandardError();
	return result;
}

/// The signal checks must not be the reason a case fails: (a) and (c) PASS on
/// every fixture run, so only the CPU gate can set the exit status.
void NeuralAmpHarnessCpuGateTest::expectChecksPassExceptTheGate(const HarnessResult& result) const
{
	const QString details = QStringLiteral("exit=%1 out=%2")
		.arg(result.exitCode)
		.arg(QString::fromLatin1(result.standardOutput));
	QVERIFY2(result.started, qPrintable(result.error));
	QVERIFY2(result.finished, qPrintable(result.error));
	QCOMPARE(result.status, QProcess::NormalExit);
	QVERIFY2(result.standardOutput.contains("(a) finite/non-zero: PASS"), qPrintable(details));
	QVERIFY2(result.standardOutput.contains("(c) signal colouring (not a pass-through): PASS"),
		qPrintable(details));
	// The verdict comes from the injected cost, and the harness says so.
	QVERIFY2(result.standardOutput.contains("cpu timing: injected"), qPrintable(details));
}

void NeuralAmpHarnessCpuGateTest::expectUsageError(const QStringList& arguments,
	const QByteArray& message) const
{
	const HarnessResult result = runHarness(arguments);
	QVERIFY2(result.started, qPrintable(result.error));
	QVERIFY2(result.finished, qPrintable(result.error));
	const QString details = QStringLiteral("args=%1 exit=%2 stderr=%3")
		.arg(arguments.join(' '))
		.arg(result.exitCode)
		.arg(QString::fromLatin1(result.standardError));
	QVERIFY2(result.status == QProcess::NormalExit, qPrintable(details));
	QVERIFY2(result.exitCode == 2, qPrintable(details));
	QVERIFY2(result.standardError.contains(message), qPrintable(details));
}

void NeuralAmpHarnessCpuGateTest::cpuSpecGateFailureFailsTheRun()
{
	// The reported scenario with the spec's own 5 % budget and no --cpu-gate:
	// one 512-frame block at 48 kHz lasts 10666.67 us, so an injected 1000 us per
	// block is 9.375 % of one core. The gate fails, (a) and (c) pass, and the
	// exit status must report the failure the harness prints.
	const HarnessResult result = runHarness({QStringLiteral("--block"), QStringLiteral("512"),
		QStringLiteral("--blocks"), QStringLiteral("8"), QStringLiteral("--warmup"),
		QStringLiteral("0"), QStringLiteral("--cpu-micros-per-block"), QStringLiteral("1000")});
	expectChecksPassExceptTheGate(result);
	const QString gate = cpuGateLine(result);
	QVERIFY2(gate.contains(QStringLiteral("<5% of one core")), qPrintable(gate));
	QVERIFY2(gate.contains(QStringLiteral("FAIL")), qPrintable(gate));
	QVERIFY2(result.exitCode == 1, qPrintable(gate));
}

void NeuralAmpHarnessCpuGateTest::injectedBudgetFailureFailsTheRun()
{
	// A budget of 0 % of one core can never be met: the gate verdict is fixed by
	// the option alone, whatever cost the run is given.
	const HarnessResult result = runHarness({QStringLiteral("--block"), QStringLiteral("512"),
		QStringLiteral("--blocks"), QStringLiteral("8"), QStringLiteral("--warmup"),
		QStringLiteral("0"), QStringLiteral("--cpu-micros-per-block"), QStringLiteral("10"),
		QStringLiteral("--cpu-gate"), QStringLiteral("0")});
	expectChecksPassExceptTheGate(result);
	const QString gate = cpuGateLine(result);
	QVERIFY2(gate.contains(QStringLiteral("FAIL")), qPrintable(gate));
	QVERIFY2(result.exitCode == 1, qPrintable(gate));
}

void NeuralAmpHarnessCpuGateTest::metBudgetKeepsTheExitStatusClean()
{
	// The same run and fixture with a cost under the spec's 5 % budget: 10 us
	// per 10666.67 us block is 0.09375 % of one core, so every check passes and
	// the exit status is the clean 0. The only difference from the failing case
	// is the injected cost.
	const HarnessResult result = runHarness({QStringLiteral("--block"), QStringLiteral("512"),
		QStringLiteral("--blocks"), QStringLiteral("8"), QStringLiteral("--warmup"),
		QStringLiteral("0"), QStringLiteral("--cpu-micros-per-block"), QStringLiteral("10")});
	expectChecksPassExceptTheGate(result);
	const QString gate = cpuGateLine(result);
	QVERIFY2(gate.contains(QStringLiteral("PASS")), qPrintable(gate));
	QVERIFY2(result.exitCode == 0, qPrintable(gate));
}

void NeuralAmpHarnessCpuGateTest::rejectsAMalformedBudget()
{
	expectUsageError({QStringLiteral("--cpu-gate"), QStringLiteral("half")},
		"--cpu-gate must be a finite percentage");
	expectUsageError({QStringLiteral("--cpu-gate")}, "--cpu-gate needs a value");
}

void NeuralAmpHarnessCpuGateTest::rejectsANegativeBudget()
{
	expectUsageError({QStringLiteral("--cpu-gate"), QStringLiteral("-1")},
		"--cpu-gate must be a finite percentage");
}

void NeuralAmpHarnessCpuGateTest::rejectsANonFiniteBudget()
{
	expectUsageError({QStringLiteral("--cpu-gate"), QStringLiteral("inf")},
		"--cpu-gate must be a finite percentage");
	expectUsageError({QStringLiteral("--cpu-gate"), QStringLiteral("nan")},
		"--cpu-gate must be a finite percentage");
}

void NeuralAmpHarnessCpuGateTest::rejectsAMalformedCpuCost()
{
	expectUsageError({QStringLiteral("--cpu-micros-per-block"), QStringLiteral("fast")},
		"--cpu-micros-per-block must be a finite number of microseconds");
	expectUsageError({QStringLiteral("--cpu-micros-per-block"), QStringLiteral("-1")},
		"--cpu-micros-per-block must be a finite number of microseconds");
	expectUsageError({QStringLiteral("--cpu-micros-per-block")},
		"--cpu-micros-per-block needs a value");
}

QTEST_GUILESS_MAIN(NeuralAmpHarnessCpuGateTest)
#include "NeuralAmpHarnessCpuGate.moc"
