/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Test payload (CRAB_TEST_PAYLOAD_MB): N MiB of a known pattern appended to
 * the image, to find out how large a boot object iBoot loads. See
 * tools/mkpayload.py and payload_test_verify() in main.c.
 */

	.section .payload, "a"
	.balign 16384
	.global payload_test_start
payload_test_start:
	.incbin CRAB_TEST_PAYLOAD_FILE
	.global payload_test_end
payload_test_end:
