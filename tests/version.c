/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The version test_input_headless expects, apart from that long file so that
 * a new version does not compile it again. */
extern const char test_version_reply[];
const char test_version_reply[] = "OK\nversion\tversion=" TP_VERSION "\tsocket=";
