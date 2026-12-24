/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Shared keyboard action file loader, lookup, and Lua-binding conflict tracker.
 *
 * Pure module (no Wayland/EGL dependency) built on libtam-actions so unit
 * tests exercise loading, atomic reload staging, conflict reporting, and
 * composer catalog integration without a display.
 */
#ifndef TAM_PANE_ACTIONS_H
#define TAM_PANE_ACTIONS_H

#include "tam-pane/bindings.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <tam_actions.h>

struct tp_lua;
struct tp_server;

struct tp_action_conflict {
	char id[TAM_ACTIONS_MAX_ID + 1];
	char file[256];
	uint32_t line;
	char chord_str[64];
	char lua_desc[128];
};

struct tp_actions {
	tam_actions_t *set;
	char sha256[65];
	struct tp_action_conflict *conflicts;
	size_t conflict_count;
	bool has_unmodified;
};

/* Execution outcome for tp_actions_run_id (server-side, src/bindings.c). */
enum tp_action_run_kind {
	TP_ACTION_RUN_RAN = 0,       /* command or forward executed */
	TP_ACTION_RUN_TEXT_RESULT,   /* text action; check text_status */
	TP_ACTION_RUN_NOT_FOUND,     /* unknown action ID */
	TP_ACTION_RUN_DISABLED,      /* action has disabled flag */
	TP_ACTION_RUN_LOCKED,        /* non-text action refused while locked */
	TP_ACTION_RUN_UNSUPPORTED,   /* e.g. template requires tam-input */
	TP_ACTION_RUN_FAILED,        /* execution error; see err buffer */
};

/* Convert between libtam-actions and tam-pane modifier bitmasks. */
uint32_t tp_actions_mods_to_tp(uint32_t amods);
uint32_t tp_actions_mods_from_tp(uint32_t tp_mods);

void tp_actions_init(struct tp_actions *a);
void tp_actions_finish(struct tp_actions *a);

/* Stage an action set without modifying active state. On failure, writes a
 * file:line diagnostic to err (if non-NULL) and returns false. */
bool tp_actions_stage_default(const char *prefix, tam_actions_t **out_set,
							  char *err, size_t err_size);
bool tp_actions_stage_dirs(const char *sys_dir, const char *local_dir,
						   const char *user_file, tam_actions_t **out_set,
						   char *err, size_t err_size);

/* Install a previously staged action set (taking ownership of new_set),
 * updating sha256, unmodified flag, and Lua-binding conflict reports. */
void tp_actions_commit(struct tp_actions *a, tam_actions_t *new_set,
					   const struct tp_lua *lua);

/* Convenience stage + commit; preserves the previous active set on error. */
bool tp_actions_load_default(struct tp_actions *a, const char *prefix,
							 const struct tp_lua *lua, char *err,
							 size_t err_size);
bool tp_actions_load_dirs(struct tp_actions *a, const char *sys_dir,
						  const char *local_dir, const char *user_file,
						  const struct tp_lua *lua, char *err,
						  size_t err_size);

/* Re-check conflicts between active action chords and active Lua bindings. */
void tp_actions_check_lua_conflicts(struct tp_actions *a,
									const struct tp_lua *lua);

/* True if entry belongs to a compositor-dispatched context (desktop/editor)
 * and is enabled. */
bool tp_actions_entry_is_compositor(const struct tam_action_entry *e);

/* True if a held chord for this entry should fire on key release (text
 * macros) rather than key press (commands and forwards). */
bool tp_actions_entry_fires_on_release(const struct tam_action_entry *e);

/* True if (id, chord) is recorded as conflicting with an active Lua binding. */
bool tp_actions_chord_conflicted(const struct tp_actions *a, const char *id,
								 const struct tam_action_key *chord);

/* Find an enabled, non-conflicting desktop/editor action matching (tp_mods,
 * sym, xkb_keycode) and press/release phase. */
const struct tam_action_entry *tp_actions_find_chord(const struct tp_actions *a,
													 uint32_t tp_mods,
													 tp_keysym_t sym,
													 uint32_t xkb_keycode,
													 bool released);

/* Look up any loaded action entry by stable ID. */
const struct tam_action_entry *tp_actions_find_id(const struct tp_actions *a,
												  const char *id);

size_t tp_actions_count(const struct tp_actions *a);
const struct tam_action_entry *tp_actions_get(const struct tp_actions *a,
											  size_t index);
const char *tp_actions_sha256(const struct tp_actions *a);
size_t tp_actions_conflict_count(const struct tp_actions *a);
const struct tp_action_conflict *tp_actions_conflict_get(
	const struct tp_actions *a, size_t index);

const char *tp_actions_kind_name(enum tam_action_kind kind);

/* Format all triggers of entry into buf (comma-separated) for IPC output. */
void tp_actions_format_triggers(const struct tam_action_entry *e, char *buf,
								size_t cap);

/* Execute an action by stable ID on server s (implemented in src/bindings.c).
 * When window_id != 0, text/forward actions require the focused window to
 * still match window_id. For TP_ACTION_RUN_TEXT_RESULT, *text_status_out
 * receives the tp_wire_ime_insert_result_name() string. */
enum tp_action_run_kind tp_actions_run_id(struct tp_server *s, const char *id,
										  uint64_t window_id,
										  const char **text_status_out,
										  char *err, size_t err_size);

#endif
