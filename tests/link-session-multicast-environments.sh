#!/usr/bin/env bash
# link-session-multicast-environments.sh — run AbletonLinkSessionTest with the
# multicast probe's verdict FORCED, so the discovery tests no longer depend on
# what the host's live network happens to deliver.
#
# Why this file exists (cluster testfix-AbletonLinkSessionTest). The session test
# gates its five discovery slots on a two-socket probe over 224.76.78.75:20808
# (src/core/LinkUdpTransport.cpp:243-282). On a host that cannot loop a multicast
# datagram the probe says so and the slots skip; on a host that can, they join a
# real session. A regression test that relies on which host it runs on proves
# nothing: with the fix reversed it would pass wherever multicast works, because
# the crashing path is only taken when the probe fails. This script removes that
# dependence: an unprivileged user+network namespace gives the test process a
# private network, and the mode chooses the verdict.
#
#   absent               only loopback, which is not multicast-capable: the
#                        transport's IP_ADD_MEMBERSHIP fails, so the probe never
#                        runs (attempted=0, "No such device"). The skip path.
#   probe-not-delivered  an addressed veth pair whose route carries 224.0.0.0/4,
#                        plus a netfilter OUTPUT drop of the group: the socket
#                        configures, the probe RUNS and nothing arrives
#                        (attempted=1, elapsed_ms=-1, bound_ms=250) — the exact
#                        shape the cluster's finding reports. The skip path.
#   present              the same veth pair with no drop: the probe delivers and
#                        the two participants really join, so every slot runs.
#
# The seam is the namespace; the injected value is the probe verdict. Nothing here
# sleeps, polls for timing or races the test: the network is the fixture.
#
# Exit codes: 0 = the mode's expected outcome was observed, 1 = it was not (the
# output says which expectation failed), 77 = this platform has no network
# namespaces (reported as ctest "Skipped", never "Passed"). On Linux a host that
# cannot enter a namespace is a FAILURE, not a skip: the seam is what this test is.
#
# Usage: link-session-multicast-environments.sh {absent|probe-not-delivered|present} <binary>
#
# Copyright (c) 2026 Zene Studio contributors
#
# This file is part of LMMS - https://lmms.io
#
# This program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 2 of the License, or (at your option) any later version.

set -uo pipefail

GROUP=224.76.78.75
PORT=20808
VETH_UP=v0
VETH_DOWN=v1
VETH_NET=10.112.0

fail() {
	echo "FAIL: $*" >&2
	exit 1
}

usage() {
	echo "usage: $0 {absent|probe-not-delivered|present} <AbletonLinkSessionTest binary>" >&2
	exit 2
}

# Bring the namespace's only interface up. Loopback has no MULTICAST flag, which
# is exactly what the 'absent' mode needs.
loopback_up() {
	ip link set lo up || fail "cannot bring up lo"
}

# An addressed veth pair inside the namespace, with the group routed out of v0:
# a datagram sent to 224.76.78.75 leaves v0 and arrives on v1, where the second
# probe socket (and Link's own gateway) is listening.
veth_up() {
	ip link add "$VETH_UP" type veth peer name "$VETH_DOWN" \
		|| fail "cannot create the veth pair"
	ip addr add "$VETH_NET.1/24" dev "$VETH_UP" || fail "cannot address $VETH_UP"
	ip addr add "$VETH_NET.2/24" dev "$VETH_DOWN" || fail "cannot address $VETH_DOWN"
	ip link set "$VETH_UP" up || fail "cannot bring up $VETH_UP"
	ip link set "$VETH_DOWN" up || fail "cannot bring up $VETH_DOWN"
	ip route add 224.0.0.0/4 dev "$VETH_UP" || fail "cannot route 224.0.0.0/4 out of $VETH_UP"
}

# Drop the group on OUTPUT: the sockets configure, the probe runs, nothing arrives.
drop_group() {
	nft add table inet linkprobe || fail "cannot add the netfilter table"
	nft "add chain inet linkprobe out { type filter hook output priority 0 ; }" \
		|| fail "cannot add the output chain"
	nft add rule inet linkprobe out ip daddr "$GROUP" udp dport "$PORT" drop \
		|| fail "cannot add the drop rule for $GROUP:$PORT"
}

# The mode's network, then the test binary under it.
build_fixture() {
	loopback_up
	case "$1" in
		absent) ;;
		probe-not-delivered) veth_up; drop_group ;;
		present) veth_up ;;
		*) usage ;;
	esac
}

expect() {
	local pattern="$1" what="$2"
	grep -Eq "$pattern" <<<"$output" || fail "$mode: $what (no line matched '$pattern')"
}

expect_totals() {
	expect "^Totals: $1" "$2"
}

# Each mode states the outcome the test must show. A run that fails, crashes or
# takes a different path than the mode promises is a failure here, never a pass.
check_absent() {
	expect "attempted=0" "the probe must not have run (no multicast-capable interface)"
	expect "No such device" "IP_ADD_MEMBERSHIP must fail with ENODEV"
	expect_totals "3 passed, 0 failed, 5 skipped, .*" "every discovery slot must skip cleanly"
}

check_probe_not_delivered() {
	expect "attempted=1, elapsed_ms=-1, bound_ms=250" "the probe must run and measure nothing"
	expect_totals "3 passed, 0 failed, 5 skipped, .*" "every discovery slot must skip cleanly"
}

check_present() {
	if grep -q "^SKIP" <<<"$output"; then
		fail "present: a slot skipped although the probe delivers"
	fi
	expect_totals "8 passed, 0 failed, 0 skipped, .*" "every slot must run and pass"
}

check_result() {
	grep -Eq "^Totals:" <<<"$output" || fail "$mode: the test never reached its totals (exit $status)"
	case "$mode" in
		absent) check_absent ;;
		probe-not-delivered) check_probe_not_delivered ;;
		present) check_present ;;
	esac
}

main() {
	[[ $# -eq 2 ]] || usage
	mode="$1"
	binary="$2"
	[[ -x "$binary" ]] || fail "$binary is not executable"

	case "$(uname -s)" in
		Linux) ;;
		*) echo "SKIP: network namespaces are Linux-only (this is $(uname -s))"; exit 77 ;;
	esac

	if [[ "${LINK_MCAST_NS:-0}" != 1 ]]; then
		# Enter the namespace once. Its exit status is this script's: a Linux host
		# that cannot enter one fails here, loudly.
		unshare -rn env LINK_MCAST_NS=1 bash "$0" "$@"
		exit $?
	fi

	build_fixture "$mode"
	output="$("$binary" 2>&1)"
	status=$?
	printf '%s\n' "$output"
	echo "$mode: test exit=$status"
	[[ $status -eq 0 ]] || fail "$mode: the test exited $status"
	check_result
	echo "$mode: PASS"
	return 0
}

main "$@"
