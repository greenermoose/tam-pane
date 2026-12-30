/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_SCREEN_H
#define TAM_PANE_SCREEN_H
#include <stdbool.h>
struct tp_server;
void tp_screen_adopt(struct tp_server *s);
void tp_screen_start(struct tp_server *s);
void tp_screen_finish(struct tp_server *s);
void tp_screen_close_fd(struct tp_server *s);
bool tp_screen_linked(const struct tp_server *s);
void tp_screen_notify_lock(struct tp_server *s, bool covered);
bool tp_screen_give(struct tp_server *s, const char **why);
bool tp_screen_take(struct tp_server *s, const char **why);
#endif
