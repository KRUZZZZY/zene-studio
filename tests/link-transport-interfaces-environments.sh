#!/usr/bin/env bash
# link-transport-interfaces-environments.sh — run LinkUdpTransportInterfacesTest
# in a private two-interface network, so its secondary-interface expectation is
# measured off the fixture and not off whatever host runs it.
#
# The namespace (unshare -rn, the same seam as
# link-session-multicast-environments.sh) carries two addressed veth pairs,
# v0/w0 (10.112.1.0/24) and v1/w1 (10.112.2.0/24), with the group routed out
# of v0 only: the kernel's INADDR_ANY join therefore lands on v0, and a peer
# announcing from the SECONDARY pair's receiver-side address (10.112.2.1)
# arrives on v1 (IP_MULTICAST_IF + loop delivery on that interface). A
# transport that joined only on v0 never hears it; one that joined every up
# interface does. The test binary gets the two receiver-side addresses as
# arguments, primary first, and asserts the payload it received - never a
# time. Nothing here sleeps, polls for timing or races the test: the network
# is the fixture.
#
# Exit codes: 0 = the test passed, 1 = it did not (the output says which
# expectation failed), 77 = this platform has no network namespaces
# (reported as ctest "Skipped", never "Passed"). On Linux a host that cannot
# enter a namespace is a FAILURE, not a skip: the seam is what this test is.
#
# Usage: link-transport-interfaces-environments.sh <LinkUdpTransportInterfacesTest binary>
#
# Copyright (c) 2026 Zene Studio contributors
#
# This file is part of LMMS - https://lmms.io
#
# This program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 2 of the License, or (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public
# License along with this program (see COPYING); if not, write to the
# Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
# Boston, MA 02110-1301 USA.

set -uo pipefail

GROUP=224.76.78.75
PRIMARY=v0
SECONDARY=v1
PRIMARY_ADDR=10.112.1.1
SECONDARY_ADDR=10.112.2.1

fail() {
	echo "FAIL: $*" >&2
	exit 1
}

usage() {
	echo "usage: $0 <LinkUdpTransportInterfacesTest binary>" >&2
	exit 2
}

build_fixture() {
	ip link set lo up || fail "cannot bring up lo"
	ip link add "$PRIMARY" type veth peer name w0 \
		|| fail "cannot create the primary veth pair"
	ip link add "$SECONDARY" type veth peer name w1 \
		|| fail "cannot create the secondary veth pair"
	ip addr add "$PRIMARY_ADDR/24" dev "$PRIMARY" || fail "cannot address $PRIMARY"
	ip addr add 10.112.1.2/24 dev w0 || fail "cannot address w0"
	ip addr add "$SECONDARY_ADDR/24" dev "$SECONDARY" || fail "cannot address $SECONDARY"
	ip addr add 10.112.2.2/24 dev w1 || fail "cannot address w1"
	# IFF_MULTICAST is set on a veth by being up with an address; the link-up
	# below is what the transport's UP filter reads.
	for dev in "$PRIMARY" w0 "$SECONDARY" w1; do
		ip link set "$dev" up || fail "cannot bring up $dev"
	done
	# The group leaves by the PRIMARY interface only, so the kernel resolves
	# an INADDR_ANY membership to the primary: the setup the finding reports.
	ip route add 224.0.0.0/4 dev "$PRIMARY" || fail "cannot route 224.0.0.0/4 out of $PRIMARY"
	# The receiving host must be able to accept the secondary peer's traffic
	# (strict reverse-path filtering would drop it); loopback delivery of a
	# multicast datagram is otherwise unaffected by this fixture.
	for iface in all "$PRIMARY" w0 "$SECONDARY" w1; do
		echo 0 > "/proc/sys/net/ipv4/conf/$iface/rp_filter" \
			|| fail "cannot relax rp_filter on $iface"
	done
}

main() {
	[[ $# -eq 1 ]] || usage
	binary="$1"
	[[ -x "$binary" ]] || fail "$binary is not executable"

	case "$(uname -s)" in
		Linux) ;;
		*) echo "SKIP: network namespaces are Linux-only (this is $(uname -s))"; exit 77 ;;
	esac

	if [[ "${LINK_TRANSPORT_IFACES_NS:-0}" != 1 ]]; then
		# Enter the namespace once. Its exit status is this script's: a Linux
		# host that cannot enter one fails here, loudly.
		unshare -rn env LINK_TRANSPORT_IFACES_NS=1 bash "$0" "$@"
		exit $?
	fi

	build_fixture
	# QtTest reads every argv entry after the program name as a test
	# function name, so the addresses travel as environment variables.
	output="$(ZENE_LINK_TEST_PRIMARY_ADDR="$PRIMARY_ADDR" \
		ZENE_LINK_TEST_SECONDARY_ADDR="$SECONDARY_ADDR" \
		"$binary" 2>&1)"
	status=$?
	printf '%s\n' "$output"
	echo "two-interface: test exit=$status"
	[[ $status -eq 0 ]] || fail "the test exited $status"
	grep -Eq "^Totals:" <<<"$output" || fail "the test never reached its totals"
	if grep -q "^FAIL" <<<"$output"; then
		fail "a slot failed inside the two-interface namespace"
	fi
	echo "two-interface: PASS"
	return 0
}

main "$@"
