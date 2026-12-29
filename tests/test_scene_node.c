/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "check.h"
#include "tam-pane/scene_node.h"
#include <stdlib.h>
#include <string.h>

static int destroy_count;
static size_t children_at_destroy;
static int damage_count;
static int damage_x, damage_y, damage_w, damage_h;

static void on_destroy(struct tp_scene_listener *listener,
	struct tp_scene_node *node) {
	(void)listener;
	destroy_count++;
	children_at_destroy = tp_scene_node_child_count(node);
}

static void on_damage(struct tp_server *server, int x, int y, int w, int h) {
	(void)server;
	damage_count++;
	damage_x = x;
	damage_y = y;
	damage_w = w;
	damage_h = h;
}

static void test_env(void) {
	bool use_tam = false;

	unsetenv("TAM_PANE_NODES");
	CHECK(tp_scene_nodes_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_NODES", "", 1);
	use_tam = false;
	CHECK(tp_scene_nodes_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_NODES", "wlr", 1);
	use_tam = true;
	CHECK(!tp_scene_nodes_env_valid(&use_tam));
	CHECK(!use_tam);

	setenv("TAM_PANE_NODES", "tam", 1);
	use_tam = false;
	CHECK(tp_scene_nodes_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_NODES", "bogus", 1);
	CHECK(!tp_scene_nodes_env_valid(&use_tam));

	setenv("TAM_PANE_NODES", "tam", 1);
}

static void test_order(void) {
	struct tp_scene_node *root = tp_scene_tree_create(NULL);
	struct tp_scene_node *a = tp_scene_tree_create(root);
	struct tp_scene_node *b = tp_scene_tree_create(root);
	struct tp_scene_node *c = tp_scene_tree_create(root);
	CHECK(tp_scene_node_child_count(root) == 3);
	CHECK(tp_scene_next_child(root, NULL) == a);
	CHECK(tp_scene_next_child(root, a) == b);
	CHECK(tp_scene_next_child(root, b) == c);
	CHECK(tp_scene_next_child(root, c) == NULL);
	CHECK(tp_scene_next_child(a, NULL) == NULL);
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

static void test_disable_and_raise_damage(void) {
	const float color[4] = {0.0f, 1.0f, 0.0f, 1.0f};
	tp_scene_node_set_damager(on_damage);

	struct tp_scene_node *root = tp_scene_tree_create(NULL);
	struct tp_scene_node *leaf = tp_scene_rect_create(root, 40, 30, color);
	tp_scene_node_set_position(leaf, 10, 20, NULL, NULL);

	damage_count = 0;
	tp_scene_node_set_enabled(leaf, false);
	CHECK(damage_count == 1);
	CHECK(damage_x == 10 && damage_y == 20 && damage_w == 40 &&
		damage_h == 30);
	CHECK(!tp_scene_node_enabled(leaf));

	damage_count = 0;
	tp_scene_node_set_enabled(leaf, false);
	CHECK(damage_count == 0);

	tp_scene_node_set_enabled(leaf, true);
	struct tp_scene_node *other = tp_scene_rect_create(root, 40, 30, color);
	tp_scene_node_set_position(other, 10, 20, NULL, NULL);
	CHECK(tp_scene_node_child_at(root, 0) == leaf);
	CHECK(tp_scene_node_child_at(root, 1) == other);

	damage_count = 0;
	tp_scene_node_raise_to_top(leaf);
	CHECK(tp_scene_node_child_at(root, 1) == leaf);
	CHECK(damage_count == 1);
	CHECK(damage_x == 10 && damage_y == 20 && damage_w == 40 &&
		damage_h == 30);

	tp_scene_node_set_damager(NULL);
	tp_scene_node_destroy(root);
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
	CHECK(tp_scene_next_child(surface, NULL) == below);
	CHECK(tp_scene_next_child(surface, below) == main);
	CHECK(tp_scene_next_child(surface, main) == above);
	CHECK(tp_scene_next_child(surface, above) == NULL);
	CHECK(tp_scene_node_child_count(scratch) == 0);

	struct tp_scene_hit hit = {0};
	CHECK(tp_scene_node_at(window, 0, 0, &hit));
	CHECK(hit.node == main);
	CHECK(hit.surface == NULL);
	CHECK(hit.sx == 4.0 && hit.sy == 5.0);

	struct tp_scene_box old = {0}, now = {0};
	tp_scene_node_set_position(surface, 30, 0, &old, &now);
	CHECK(old.valid && old.x == -4 && old.y == -5 && old.w == 20 && old.h == 20);
	CHECK(now.valid && now.x == 26 && now.y == -5 && now.w == 20 && now.h == 20);

	tp_scene_node_destroy(window);
	tp_scene_node_destroy(scratch);
}

static bool test_input_map(struct tp_scene_node *node, double *sx, double *sy) {
	(void)node;
	*sx = *sx * 2.0 + 1.0;
	*sy = *sy * 2.0 + 3.0;
	return true;
}

static void test_source_box_and_input_map(void) {
	const float color[4] = {0.1f, 0.2f, 0.3f, 1.0f};
	struct tp_scene_node *root = tp_scene_tree_create(NULL);
	struct tp_scene_node *rect = tp_scene_rect_create(root, 40, 20, color);
	struct tp_scene_node *buf = tp_scene_buffer_create(root, NULL);
	tp_scene_buffer_set_dest_size(buf, 40, 20);
	tp_scene_node_set_position(buf, 0, 20, NULL, NULL);

	struct tp_frect src = {2.0, 4.0, 8.0, 6.0};
	tp_scene_buffer_set_source_box(buf, &src);
	struct tp_frect got = {0};
	tp_scene_buffer_source_box(buf, &got);
	CHECK(got.x == 2.0 && got.y == 4.0 && got.w == 8.0 && got.h == 6.0);
	tp_scene_buffer_set_source_box(buf, NULL);
	tp_scene_buffer_source_box(buf, &got);
	CHECK(got.w == 0.0 && got.h == 0.0);

	tp_scene_buffer_set_point_accepts(buf, test_input_map);
	struct tp_scene_hit hit = {0};
	CHECK(tp_scene_node_at(root, 5, 25, &hit));
	CHECK(hit.node == buf);
	CHECK(hit.sx == 11.0 && hit.sy == 13.0);

	/* Presentation-style mirror: copy rect into a sibling tree. */
	struct tp_scene_node *copy_root = tp_scene_tree_create(NULL);
	struct tp_scene_node *copy = tp_scene_rect_create(copy_root, 1, 1, color);
	tp_scene_rect_set_size(copy, 20, 10);
	tp_scene_node_set_position(copy, 10, 5, NULL, NULL);
	int px = 0, py = 0;
	tp_scene_node_position(copy, &px, &py);
	CHECK(px == 10 && py == 5);
	int w = 0, h = 0;
	tp_scene_node_wh(copy, &w, &h);
	CHECK(w == 20 && h == 10);

	destroy_count = 0;
	struct tp_scene_listener listener = {.notify = on_destroy};
	tp_scene_node_add_destroy_listener(rect, &listener);
	tp_scene_node_destroy(rect);
	CHECK(destroy_count == 1);

	tp_scene_node_destroy(root);
	tp_scene_node_destroy(copy_root);
}

static int visit_leaf_count;
static int visit_leaf_xs[8];
static int visit_leaf_ys[8];

static void on_visit_leaf(struct tp_scene_node *leaf, int lx, int ly,
	void *user) {
	(void)leaf;
	(void)user;
	if (visit_leaf_count < 8) {
		visit_leaf_xs[visit_leaf_count] = lx;
		visit_leaf_ys[visit_leaf_count] = ly;
	}
	visit_leaf_count++;
}

static void test_visit_node(void) {
	const float color[4] = {0.0f, 0.0f, 0.0f, 1.0f};
	struct tp_scene_node *window = tp_scene_tree_create(NULL);
	struct tp_scene_node *surface = tp_scene_surface_create(window);
	struct tp_scene_node *scratch = tp_scene_tree_create(NULL);
	struct tp_scene_node *below = tp_scene_rect_create(scratch, 4, 4, color);
	struct tp_scene_node *main = tp_scene_rect_create(scratch, 20, 20, color);
	struct tp_scene_node *above = tp_scene_rect_create(scratch, 2, 2, color);
	tp_scene_node_set_position(below, -4, -5, NULL, NULL);
	tp_scene_node_set_position(above, 6, 5, NULL, NULL);
	CHECK(tp_scene_surface_add_below(surface, below) == below);
	CHECK(tp_scene_surface_set_main(surface, main, -4, -5) == main);
	CHECK(tp_scene_surface_add_above(surface, above) == above);
	tp_scene_node_set_position(window, 10, 20, NULL, NULL);

	visit_leaf_count = 0;
	tp_scene_visit_node(window, 0, 0, on_visit_leaf, NULL);
	CHECK(visit_leaf_count == 3);
	CHECK(visit_leaf_xs[0] == 6 && visit_leaf_ys[0] == 15);
	CHECK(visit_leaf_xs[1] == 6 && visit_leaf_ys[1] == 15);
	CHECK(visit_leaf_xs[2] == 16 && visit_leaf_ys[2] == 25);

	tp_scene_node_destroy(window);
	tp_scene_node_destroy(scratch);
}

static void test_popup_sibling_and_hit_surface(void) {
	const float color[4] = {0.2f, 0.2f, 0.2f, 1.0f};
	struct tp_scene_node *window = tp_scene_tree_create(NULL);
	struct tp_scene_node *surface = tp_scene_surface_create(window);
	struct tp_scene_node *scratch = tp_scene_tree_create(NULL);
	struct tp_scene_node *main = tp_scene_rect_create(scratch, 40, 40, color);
	CHECK(tp_scene_surface_set_main(surface, main, -2, -3) == main);

	struct tp_scene_node *popup_tree = tp_scene_tree_create(window);
	struct tp_scene_node *popup_surface = tp_scene_surface_create(popup_tree);
	struct tp_scene_node *popup_main =
		tp_scene_rect_create(scratch, 10, 10, color);
	CHECK(tp_scene_surface_set_main(popup_surface, popup_main, 0, 0) ==
		popup_main);
	tp_scene_node_set_position(popup_tree, 50, 0, NULL, NULL);

	CHECK(tp_scene_node_child_count(window) == 2);
	CHECK(tp_scene_node_child_at(window, 0) == surface);
	CHECK(tp_scene_node_child_at(window, 1) == popup_tree);
	CHECK(tp_scene_surface_interior_count(surface) == 1);

	struct tp_scene_hit hit = {0};
	CHECK(tp_scene_node_at(window, 50, 1, &hit));
	CHECK(hit.node == popup_main);
	CHECK(hit.surface == NULL);
	CHECK(hit.sx == 0.0 && hit.sy == 1.0);

	/* Buffer leaves carry an optional surface pointer for live bind. */
	struct tp_scene_node *buf = tp_scene_buffer_create(scratch, NULL);
	CHECK(buf != NULL);
	tp_scene_buffer_set_dest_size(buf, 8, 8);
	CHECK(tp_scene_node_surface(buf) == NULL);
	tp_scene_buffer_set_surface(buf, NULL);
	CHECK(tp_scene_surface_add_above(surface, buf) == buf);
	CHECK(tp_scene_node_at(window, 0, 0, &hit));
	CHECK(hit.node == buf);
	CHECK(hit.surface == NULL);
	CHECK(hit.sx == 0.0 && hit.sy == 0.0);

	tp_scene_node_destroy(window);
	tp_scene_node_destroy(scratch);
}

/* E3: setting a value a node already has adds no damage. */
static void test_unchanged_setters_no_damage(void) {
	const float color[4] = {0.2f, 0.3f, 0.4f, 1.0f};
	tp_scene_node_set_damager(on_damage);
	struct tp_scene_node *root = tp_scene_tree_create(NULL);
	struct tp_scene_node *rect = tp_scene_rect_create(root, 10, 10, color);
	struct tp_scene_node *buf = tp_scene_buffer_create(root, NULL);
	tp_scene_buffer_set_dest_size(buf, 8, 8);
	struct tp_frect box = {.x = 0, .y = 0, .w = 8, .h = 8};
	tp_scene_buffer_set_source_box(buf, &box);

	damage_count = 0;
	tp_scene_rect_set_color(rect, color);
	tp_scene_rect_set_size(rect, 10, 10);
	tp_scene_node_set_position(rect, 0, 0, NULL, NULL);
	tp_scene_buffer_set_source_box(buf, &box);
	tp_scene_buffer_set_dest_size(buf, 8, 8);
	CHECK(damage_count == 0);

	const float other[4] = {1.0f, 0.0f, 0.0f, 1.0f};
	tp_scene_rect_set_color(rect, other);
	CHECK(damage_count == 1);
	tp_scene_node_destroy(root);
}

int main(void) {
	test_env();
	test_order();
	test_hit_and_destroy();
	test_disable_and_raise_damage();
	test_surface_leaf();
	test_source_box_and_input_map();
	test_visit_node();
	test_popup_sibling_and_hit_surface();
	test_unchanged_setters_no_damage();
	unsetenv("TAM_PANE_NODES");
	CHECK_DONE("test_scene_node");
}
