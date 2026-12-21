/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Test payload (crabTestPayloadMb): N MiB of a known pattern appended to
 * the image, to find out how large a boot object iBoot loads. See
 * tools/mkpayload.py and payloadTestVerify() in main.c.
 */

	.section .payload, "a"
	.balign 16384
	.global payloadTestStart
payloadTestStart:
	.incbin CRAB_TEST_PAYLOAD_FILE
	.global payloadTestEnd
payloadTestEnd:
