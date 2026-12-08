/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "check.h"
#include "tam-pane/scene_node.h"
#include <stdlib.h>
#include <string.h>

static int destroy_count;
static size_t children_at_destroy;

static void on_destroy(struct tp_scene_listener *listener,
	struct tp_scene_node *node) {
	(void)listener;
	destroy_count++;
	children_at_destroy = tp_scene_node_child_count(node);
}

static void test_env(void) {
	bool use_tam = true;

	unsetenv("TAM_PANE_NODES");
	CHECK(tp_scene_nodes_env_valid(&use_tam) && !use_tam);
	CHECK(!tp_scene_nodes_use_tam());

	setenv("TAM_PANE_NODES", "", 1);
	use_tam = true;
	CHECK(tp_scene_nodes_env_valid(&use_tam) && !use_tam);
	CHECK(!tp_scene_nodes_use_tam());

	setenv("TAM_PANE_NODES", "wlr", 1);
	use_tam = true;
	CHECK(tp_scene_nodes_env_valid(&use_tam) && !use_tam);
	CHECK(!tp_scene_nodes_use_tam());

	setenv("TAM_PANE_NODES", "tam", 1);
	use_tam = false;
	CHECK(tp_scene_nodes_env_valid(&use_tam) && use_tam);
	CHECK(tp_scene_nodes_use_tam());

	setenv("TAM_PANE_NODES", "bogus", 1);
	CHECK(!tp_scene_nodes_env_valid(&use_tam));
	CHECK(!tp_scene_nodes_use_tam());

	setenv("TAM_PANE_NODES", "tam", 1);
}

static void test_order(void) {
	struct tp_scene_node *root = tp_scene_tree_create(NULL);
	struct tp_scene_node *a = tp_scene_tree_create(root);
	struct tp_scene_node *b = tp_scene_tree_create(root);
	struct tp_scene_node *c = tp_scene_tree_create(root);
	CHECK(tp_scene_node_child_count(root) == 3);
	CHECK(tp_scene_node_child_at(root, 0) == a);
	CHECK(tp_scene_node_child_at(root, 1) == b);
	CHECK(tp_scene_node_child_at(root, 2) == c);

	tp_scene_node_place_above(a, c);
	CHECK(tp_scene_node_child_at(root, 0) == b);
	CHECK(tp_scene_node_child_at(root, 1) == c);
	CHECK(tp_scene_node_child_at(root, 2) == a);

	tp_scene_node_place_below(a, b);
	CHECK(tp_scene_node_child_at(root, 0) == a);
	CHECK(tp_scene_node_child_at(root, 1) == b);
	CHECK(tp_scene_node_child_at(root, 2) == c);

	tp_scene_node_raise_to_top(b);
	CHECK(tp_scene_node_child_at(root, 2) == b);
	tp_scene_node_lower_to_bottom(b);
	CHECK(tp_scene_node_child_at(root, 0) == b);

	struct tp_scene_node *other = tp_scene_tree_create(NULL);
	CHECK(tp_scene_node_reparent(c, other));
	CHECK(tp_scene_node_child_count(root) == 2);
	CHECK(tp_scene_node_child_at(other, 0) == c);
	CHECK(tp_scene_node_parent(c) == other);
	CHECK(!tp_scene_node_reparent(other, c));
	CHECK(tp_scene_node_parent(c) == other);
	CHECK(tp_scene_node_child_count(other) == 1);

	tp_scene_node_destroy(root);
	tp_scene_node_destroy(other);
	tp_scene_node_destroy(NULL);
}

static void test_hit_and_destroy(void) {
	const float color[4] = {1.0f, 0.0f, 0.0f, 1.0f};
	struct tp_scene_node *root = tp_scene_tree_create(NULL);
	struct tp_scene_node *bottom = tp_scene_rect_create(root, 10, 10, color);
	struct tp_scene_node *top = tp_scene_rect_create(root, 10, 10, color);
	struct tp_scene_hit hit = {0};
	CHECK(tp_scene_node_at(root, 1, 1, &hit));
	CHECK(hit.node == top);
	CHECK(hit.sx == 1.0 && hit.sy == 1.0);
	CHECK(!tp_scene_node_at(root, 20, 20, &hit));

	tp_scene_node_set_enabled(root, false);
	int lx = 0, ly = 0;
	CHECK(!tp_scene_node_coords(top, &lx, &ly));
	CHECK(!tp_scene_node_at(root, 1, 1, &hit));
	tp_scene_node_set_enabled(root, true);
	CHECK(tp_scene_node_coords(bottom, &lx, &ly));

	struct tp_scene_listener listener = {.notify = on_destroy};
	destroy_count = 0;
	children_at_destroy = 0;
	tp_scene_node_add_destroy_listener(root, &listener);
	tp_scene_node_destroy(root);
	CHECK(destroy_count == 1);
	CHECK(children_at_destroy == 2);
}

static void test_surface_leaf(void) {
	const float color[4] = {0.0f, 0.0f, 0.0f, 1.0f};
	struct tp_scene_node *window = tp_scene_tree_create(NULL);
	struct tp_scene_node *scratch = tp_scene_tree_create(NULL);
	struct tp_scene_node *surface = tp_scene_surface_create(window);
	struct tp_scene_node *below = tp_scene_rect_create(scratch, 4, 4, color);
	struct tp_scene_node *main = tp_scene_rect_create(scratch, 20, 20, color);
	struct tp_scene_node *above = tp_scene_rect_create(scratch, 2, 2, color);
	tp_scene_node_set_position(above, 10, 10, NULL, NULL);
	CHECK(tp_scene_surface_add_below(surface, below) == below);
	CHECK(tp_scene_surface_set_main(surface, main, -4, -5) == main);
	CHECK(tp_scene_surface_add_above(surface, above) == above);

	CHECK(tp_scene_node_child_count(window) == 1);
	CHECK(tp_scene_node_child_at(window, 0) == surface);
	CHECK(tp_scene_surface_interior_count(surface) == 3);
	CHECK(tp_scene_surface_interior_at(surface, 0) == below);
	CHECK(tp_scene_surface_interior_at(surface, 1) == main);
	CHECK(tp_scene_surface_interior_at(surface, 2) == above);
	CHECK(tp_scene_node_child_count(scratch) == 0);

	struct tp_scene_hit hit = {0};
	CHECK(tp_scene_node_at(window, 0, 0, &hit));
	CHECK(hit.node == main);
	CHECK(hit.sx == 4.0 && hit.sy == 5.0);

	struct tp_scene_box old = {0}, now = {0};
	tp_scene_node_set_position(surface, 30, 0, &old, &now);
	CHECK(old.valid && old.x == -4 && old.y == -5 && old.w == 20 && old.h == 20);
	CHECK(now.valid && now.x == 26 && now.y == -5 && now.w == 20 && now.h == 20);

	tp_scene_node_destroy(window);
	tp_scene_node_destroy(scratch);
}

int main(void) {
	test_env();
	test_order();
	test_hit_and_destroy();
	test_surface_leaf();
	unsetenv("TAM_PANE_NODES");
	CHECK_DONE("test_scene_node");
}
