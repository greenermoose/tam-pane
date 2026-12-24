/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Unit tests for src/actions.c: loading, shadowing, SHA-256 digest, atomic
 * last-good preservation on bad reload, modifier conversion, chord lookup,
 * and Lua-binding conflict reporting.
 */
#include "check.h"
#include "tam-pane/actions.h"
#include "tam-pane/lua.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void write_text_file(const char *path, const char *content) {
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL);
	if (!f)
		return;
	fwrite(content, 1, strlen(content), f);
	fclose(f);
}

static void test_mod_conversion(void) {
	for (uint32_t m = 0; m < 16; m++) {
		uint32_t tp = tp_actions_mods_to_tp(m);
		uint32_t back = tp_actions_mods_from_tp(tp);
		CHECK(back == m);
	}
	CHECK(tp_actions_mods_to_tp(TAM_ACTION_MOD_META) == TP_MOD_META);
	CHECK(tp_actions_mods_to_tp(TAM_ACTION_MOD_CTRL) == TP_MOD_CTRL);
	CHECK(tp_actions_mods_to_tp(TAM_ACTION_MOD_ALT) == TP_MOD_ALT);
	CHECK(tp_actions_mods_to_tp(TAM_ACTION_MOD_SHIFT) == TP_MOD_SHIFT);
	CHECK(tp_actions_mods_to_tp(TAM_ACTION_MOD_META | TAM_ACTION_MOD_ALT) ==
		  (TP_MOD_META | TP_MOD_ALT));
}

static void test_load_reload_and_conflicts(void) {
	char tmpdir[] = "/tmp/tp-actions-XXXXXX";
	CHECK(mkdtemp(tmpdir) != NULL);

	char sys_dir[256], local_dir[256], user_file[256];
	char sys_file[300], local_file[300];
	snprintf(sys_dir, sizeof(sys_dir), "%s/sys", tmpdir);
	snprintf(local_dir, sizeof(local_dir), "%s/local", tmpdir);
	snprintf(user_file, sizeof(user_file), "%s/actions", tmpdir);
	snprintf(sys_file, sizeof(sys_file), "%s/10-base.actions", sys_dir);
	snprintf(local_file, sizeof(local_file), "%s/10-base.actions", local_dir);
	CHECK(mkdir(sys_dir, 0700) == 0);
	CHECK(mkdir(local_dir, 0700) == 0);

	/* 1. Empty state without any files has count 0 and valid 64-char sha256. */
	struct tp_actions acts;
	tp_actions_init(&acts);
	CHECK(tp_actions_count(&acts) == 0);
	CHECK(strlen(tp_actions_sha256(&acts)) == 64);
	char empty_sha[65];
	snprintf(empty_sha, sizeof(empty_sha), "%s", tp_actions_sha256(&acts));

	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);

	/* Load from empty dirs: identical to 0.9.0. */
	char err[256] = {0};
	CHECK(tp_actions_load_dirs(&acts, sys_dir, local_dir, user_file, lua, err,
							   sizeof(err)));
	CHECK(tp_actions_count(&acts) == 0);
	CHECK(tp_actions_conflict_count(&acts) == 0);
	CHECK(strcmp(tp_actions_sha256(&acts), empty_sha) == 0);

	/* 2. System + user files load, sha256 changes, and chord lookup works. */
	write_text_file(sys_file,
					"version 1\n"
					"action sys-note\n"
					"  title System note\n"
					"  context editor\n"
					"  chord Meta+Alt+n\n"
					"  text hello from system\n"
					"end\n");
	write_text_file(user_file,
					"version 1\n"
					"action sig\n"
					"  title Signature\n"
					"  context editor\n"
					"  chord Meta+Alt+m\n"
					"  text Best wishes, Sam\n"
					"end\n"
					"action desk-close\n"
					"  title Close from action\n"
					"  context desktop\n"
					"  chord Meta+w\n"
					"  command close\n"
					"end\n"
					"action app-only\n"
					"  title App local\n"
					"  context tam-clif.messages\n"
					"  chord Ctrl+k\n"
					"  command line-up\n"
					"end\n");

	CHECK(tp_actions_load_dirs(&acts, sys_dir, local_dir, user_file, lua, err,
							   sizeof(err)));
	CHECK(tp_actions_count(&acts) == 4);
	CHECK(strcmp(tp_actions_sha256(&acts), empty_sha) != 0);
	char good_sha[65];
	snprintf(good_sha, sizeof(good_sha), "%s", tp_actions_sha256(&acts));

	/* Default Lua binds Meta+w to close -> reported conflict on desk-close. */
	CHECK(tp_actions_conflict_count(&acts) == 1);
	const struct tp_action_conflict *cf = tp_actions_conflict_get(&acts, 0);
	CHECK(cf != NULL && strcmp(cf->id, "desk-close") == 0);
	CHECK(cf != NULL && strcmp(cf->chord_str, "Meta+w") == 0);
	CHECK(cf != NULL && cf->line > 0 && cf->file[0] != '\0');
	CHECK(cf != NULL && cf->lua_desc[0] != '\0');

	/* Conflicted chord Meta+w is skipped by action lookup (Lua owns it). */
	CHECK(tp_actions_find_chord(&acts, TP_MOD_META, 'w', 0, false) == NULL);

	/* Non-conflicting editor macro Meta+Alt+m resolves on release, not press. */
	CHECK(tp_actions_find_chord(&acts, TP_MOD_META | TP_MOD_ALT, 'm', 0,
								false) == NULL);
	const struct tam_action_entry *sig =
		tp_actions_find_chord(&acts, TP_MOD_META | TP_MOD_ALT, 'm', 0, true);
	CHECK(sig != NULL && strcmp(sig->id, "sig") == 0);

	/* App-only context chord is NEVER globally bound in tam-pane. */
	CHECK(tp_actions_find_chord(&acts, TP_MOD_CTRL, 'k', 0, false) == NULL);
	CHECK(tp_actions_find_chord(&acts, TP_MOD_CTRL, 'k', 0, true) == NULL);

	/* Trigger formatting works for IPC metadata. */
	char trig[128];
	tp_actions_format_triggers(sig, trig, sizeof(trig));
	CHECK(strcmp(trig, "chord:Meta+Alt+m") == 0);

	/* 3. Broken edit during a session keeps the last good set and reports file:line. */
	write_text_file(user_file,
					"version 1\n"
					"action broken\n"
					"  title Missing context and payload\n"
					"  bogus_field 123\n"
					"end\n");
	err[0] = '\0';
	CHECK(!tp_actions_load_dirs(&acts, sys_dir, local_dir, user_file, lua, err,
								sizeof(err)));
	CHECK(strstr(err, user_file) != NULL);
	CHECK(strstr(err, ":4:") != NULL);
	/* Last good set is untouched. */
	CHECK(tp_actions_count(&acts) == 4);
	CHECK(strcmp(tp_actions_sha256(&acts), good_sha) == 0);
	CHECK(tp_actions_find_id(&acts, "sig") != NULL);

	/* 4. Local drop-in shadows same-named system drop-in. */
	write_text_file(local_file,
					"version 1\n"
					"action local-note\n"
					"  title Local note\n"
					"  context editor\n"
					"  chord Meta+Alt+l\n"
					"  text hello from local\n"
					"end\n");
	unlink(user_file);
	CHECK(tp_actions_load_dirs(&acts, sys_dir, local_dir, user_file, lua, err,
							   sizeof(err)));
	CHECK(tp_actions_count(&acts) == 1);
	CHECK(tp_actions_find_id(&acts, "local-note") != NULL);
	CHECK(tp_actions_find_id(&acts, "sys-note") == NULL);

	tp_lua_destroy(lua);
	tp_actions_finish(&acts);

	unlink(sys_file);
	unlink(local_file);
	rmdir(sys_dir);
	rmdir(local_dir);
	rmdir(tmpdir);
}

int main(void) {
	test_mod_conversion();
	test_load_reload_and_conflicts();
	CHECK_DONE("test_actions");
}
