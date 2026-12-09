#!/usr/bin/env python3
"""Regression for cluster new-p12-85: Apple fenv helpers must not share scratch.

include/fenv.h's Darwin polyfills (feenableexcept/fedisableexcept, both the
x86_64 and arm64 branches) used a function-local `static fenv_t` as scratch
storage. Two threads calling the same helper therefore raced on one shared
object (read in fegetenv, modified, written back in fesetenv) even though
each thread owns a separate floating-point environment, so a thread could
apply another thread's environment (status/reserved/control carried over)
and the return value could be computed from the wrong snapshot.

This box is Linux, so the check simulates Darwin: a fake <fenv.h> (reached
through the shim's #include_next, with __APPLE__/__MACH__ predefined by the
shim's own guard being satisfied via -D in the probe) provides a per-thread
environment, integer FE_* constants and fegetenv/fesetenv whose fegetenv
first copies the calling thread's environment and then rendezvouses both
threads on a barrier. With the shared static, the first thread to arrive
then reads back the second thread's copy, so its resulting environment
carries the wrong sentinel -- a deterministic failure, no sleeps or timing.
With per-call storage each thread keeps its own environment and passes.

Both layouts are compiled and run: the x86_64 __control/__mxcsr struct and
the arm64 __fpsr/__fpcr struct, each for feenableexcept and fedisableexcept,
sequentially and concurrently from two threads.

Usage: fenv-shim-threadsafe-check.py <c++ compiler> <source include dir>
"""

import os
import subprocess
import sys
import tempfile

FAKE_FENV = r"""
#pragma once
#include <atomic>

#if defined(ZENE_FAKE_ARM64)
typedef struct zene_fake_fenv {
    unsigned long long __fpsr;
    unsigned long long __fpcr;
} fenv_t;
#else
typedef struct zene_fake_fenv {
    unsigned short __control;
    unsigned short __status;
    unsigned int __mxcsr;
    char __reserved[8];
} fenv_t;
#endif

#define FE_INVALID 0x01
#define FE_DIVBYZERO 0x04
#define FE_OVERFLOW 0x08
#define FE_UNDERFLOW 0x10
#define FE_INEXACT 0x20
#define FE_ALL_EXCEPT (FE_INVALID | FE_DIVBYZERO | FE_OVERFLOW | FE_UNDERFLOW | FE_INEXACT)

extern thread_local fenv_t zene_fake_current_env;
extern std::atomic<int> zene_fake_arrived;
extern std::atomic<bool> zene_fake_release;
extern std::atomic<bool> zene_fake_sync;

inline int fegetenv(fenv_t *envp)
{
    *envp = zene_fake_current_env;
    if (zene_fake_sync.load()) {
        if (zene_fake_arrived.fetch_add(1) + 1 >= 2) {
            zene_fake_release.store(true);
        }
        while (!zene_fake_release.load()) {
        }
    }
    return 0;
}

inline int fesetenv(const fenv_t *envp)
{
    zene_fake_current_env = *envp;
    return 0;
}
"""

PROBE = r"""
#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>

#if defined(ZENE_FAKE_ARM64)
#undef __x86_64__
#undef __i386__
#define __arm64__ 1
#elif !defined(__x86_64__) && !defined(__i386__)
#define __x86_64__ 1
#endif

#include <fenv.h>

std::atomic<int> zene_fake_arrived{0};
std::atomic<bool> zene_fake_release{false};
std::atomic<bool> zene_fake_sync{false};
thread_local fenv_t zene_fake_current_env;
std::atomic<int> failures{0};

constexpr unsigned int kSentinelA = 0x1111;
constexpr unsigned int kSentinelB = 0x2222;
constexpr unsigned long long kFlushToZero = 0x01000000ULL;

void init_env(unsigned int sentinel, bool all_trapping)
{
#if defined(ZENE_FAKE_ARM64)
    zene_fake_current_env.__fpsr = sentinel;
    zene_fake_current_env.__fpcr = kFlushToZero;
    if (all_trapping) {
        zene_fake_current_env.__fpcr |= (unsigned long long)FE_ALL_EXCEPT << 8;
    }
#else
    zene_fake_current_env.__control =
        all_trapping ? 0 : (unsigned short)FE_ALL_EXCEPT;
    zene_fake_current_env.__status = (unsigned short)sentinel;
    zene_fake_current_env.__mxcsr =
        all_trapping ? 0 : ((unsigned int)FE_ALL_EXCEPT << 7);
    std::memset(zene_fake_current_env.__reserved,
                sentinel == kSentinelA ? 'A' : 'B', 8);
#endif
}

bool preserved(unsigned int sentinel)
{
#if defined(ZENE_FAKE_ARM64)
    return zene_fake_current_env.__fpsr == sentinel;
#else
    const char want = sentinel == kSentinelA ? 'A' : 'B';
    bool ok = zene_fake_current_env.__status == sentinel;
    for (char c : zene_fake_current_env.__reserved) {
        ok = ok && (c == want);
    }
    return ok;
#endif
}

bool check_enable(unsigned int sentinel, unsigned int bit, int ret)
{
    bool ok = preserved(sentinel) && (ret == (int)FE_ALL_EXCEPT);
#if defined(ZENE_FAKE_ARM64)
    ok = ok && (zene_fake_current_env.__fpcr ==
                (kFlushToZero | ((unsigned long long)bit << 8)));
#else
    const unsigned int want = (unsigned int)FE_ALL_EXCEPT & ~bit;
    ok = ok && (zene_fake_current_env.__control == want) &&
         (zene_fake_current_env.__mxcsr == (want << 7));
#endif
    return ok;
}

bool check_disable(unsigned int sentinel, unsigned int bit, int ret)
{
    bool ok = preserved(sentinel) && (ret == 0);
#if defined(ZENE_FAKE_ARM64)
    ok = ok && (zene_fake_current_env.__fpcr ==
                (kFlushToZero |
                 ((unsigned long long)((unsigned int)FE_ALL_EXCEPT & ~bit) << 8)));
#else
    ok = ok && (zene_fake_current_env.__control == bit) &&
         (zene_fake_current_env.__mxcsr == (bit << 7));
#endif
    return ok;
}

void run_enable(unsigned int sentinel, unsigned int bit)
{
    init_env(sentinel, false);
    const int ret = feenableexcept(bit);
    if (!check_enable(sentinel, bit, ret)) {
        failures.fetch_add(1);
        std::printf("FAIL enable sentinel=0x%x bit=0x%x ret=%d\n",
                    sentinel, bit, ret);
    }
}

void run_disable(unsigned int sentinel, unsigned int bit)
{
    init_env(sentinel, true);
    const int ret = fedisableexcept(bit);
    if (!check_disable(sentinel, bit, ret)) {
        failures.fetch_add(1);
        std::printf("FAIL disable sentinel=0x%x bit=0x%x ret=%d\n",
                    sentinel, bit, ret);
    }
}

void reset_barrier()
{
    zene_fake_arrived.store(0);
    zene_fake_release.store(false);
}

int main()
{
    run_enable(kSentinelA, FE_INVALID);
    run_disable(kSentinelA, FE_INVALID);

    zene_fake_sync.store(true);
    {
        std::thread t1(run_enable, kSentinelA, (unsigned int)FE_INVALID);
        std::thread t2(run_enable, kSentinelB, (unsigned int)FE_OVERFLOW);
        t1.join();
        t2.join();
    }
    reset_barrier();
    {
        std::thread t1(run_disable, kSentinelA, (unsigned int)FE_INVALID);
        std::thread t2(run_disable, kSentinelB, (unsigned int)FE_OVERFLOW);
        t1.join();
        t2.join();
    }
    zene_fake_sync.store(false);

    if (failures.load() != 0) {
        std::printf("FAIL: %d check(s) failed\n", failures.load());
        return 1;
    }
    std::printf("PASS: sequential and concurrent helpers kept per-thread envs\n");
    return 0;
}
"""


def run_case(compiler, include_dir, fake_dir, probe, label, extra_defines):
    exe = os.path.join(fake_dir, "probe-" + label)
    cmd = [compiler, "-std=c++20", "-pthread", "-Wall", "-Wextra",
           "-D__APPLE__=1", "-D__MACH__=1",
           "-I", include_dir, "-I", fake_dir]
    cmd += ["-D" + d for d in extra_defines]
    cmd += ["-o", exe, probe]
    build = subprocess.run(cmd, capture_output=True, text=True)
    if build.returncode != 0:
        print("FAIL [{}]: compile failed (exit {})".format(label, build.returncode))
        print("  command:", " ".join(cmd))
        print((build.stderr or build.stdout).strip()[:3000])
        return 1
    run = subprocess.run([exe], capture_output=True, text=True)
    out = (run.stdout + run.stderr).strip()
    if run.returncode != 0:
        print("FAIL [{}]: probe exit {}".format(label, run.returncode))
        if out:
            print(out[:3000])
        return 1
    print("PASS [{}]: {}".format(label, out.splitlines()[-1] if out else "(no output)"))
    return 0


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    compiler, include_dir = sys.argv[1], os.path.abspath(sys.argv[2])
    if not os.path.isfile(os.path.join(include_dir, "fenv.h")):
        print("FAIL: no fenv.h shim in", include_dir)
        return 1

    cases = [
        ("x86_64", []),
        ("arm64", ["ZENE_FAKE_ARM64=1"]),
    ]
    failures = 0
    with tempfile.TemporaryDirectory(prefix="zene-fenv-threadsafe-") as tmp:
        fake_dir = os.path.join(tmp, "fake_next")
        os.makedirs(fake_dir)
        with open(os.path.join(fake_dir, "fenv.h"), "w") as f:
            f.write(FAKE_FENV)
        probe = os.path.join(tmp, "probe.cpp")
        with open(probe, "w") as f:
            f.write(PROBE)
        for label, defines in cases:
            failures += run_case(compiler, include_dir, fake_dir, probe, label, defines)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
