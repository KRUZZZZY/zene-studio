/*
 * PortMappingPmpOnlyTest.h - a malformed version-zero packet must not be read as a NAT-PMP-only
 *                            gateway, for PortMappingCodecTest (cluster new-p16-173-port)
 *
 * Definitions split from PortMappingCodecTest.cpp to keep that file under the per-file length ratchet, as
 * PortMappingGrantTest.h is. A NAT-PMP-only gateway answers a PCP MAP request with an 8-byte
 * "unsupported version" response (RFC 6886 3.5: version 0, result 1, epoch), with the opcode byte
 * either 0 (the RFC's diagram) or 0x81 (128 + the PCP MAP opcode, as miniupnpd sends). Anything
 * shorter, or with any other opcode byte, is not that answer and must not end the PCP attempt.
 */

void PortMappingCodecTest::malformedVersionZeroPacketDoesNotTriggerPmpFallback()
{
	const QByteArray nonce = hex("0102030405060708090a0b0c");
	// The two legitimate unsupported-version answers: 0x81 (miniupnpd) and 0 (RFC 6886 3.5).
	QVERIFY(decodePcpReply(hex("00810001000003e8"), nonce).pmpOnly);
	QVERIFY(decodePcpReply(hex("00000001000003e8"), nonce).pmpOnly);
	// Truncated (missing part of the epoch), request-shaped, other opcodes, and a different result
	// code are all malformed as an unsupported-version answer: none may trigger the fallback.
	const char* const malformed[] = {"00810001", "00000001", "00810001000003", "00000001000003",
		"00010001000003e8", "00800001000003e8", "00820001000003e8", "00020001000003e8",
		"00ff0001000003e8", "00810002000003e8"};
	for (const char* text : malformed)
	{
		const PcpReply reply = decodePcpReply(hex(text), nonce);
		QVERIFY2(!reply.pmpOnly, text);
		QVERIFY2(!reply.valid, text);
	}
}
