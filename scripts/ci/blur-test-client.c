// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal ext-background-effect-v1 client used by scripts/ci/blur-test.sh.
 * Maps a translucent xdg_toplevel and requests blur for its whole surface.
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "ext-background-effect-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define WIDTH 200
#define HEIGHT 120

struct client_state {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct xdg_wm_base *wm_base;
	struct ext_background_effect_manager_v1 *background_effect_manager;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	struct ext_background_effect_surface_v1 *background_effect;
	struct wl_buffer *buffer;
	void *pixels;
	size_t pixels_size;
	uint32_t background_effect_capabilities;
	bool background_effect_capabilities_seen;
	bool configured;
};

static void
registry_handle_global(void *data, struct wl_registry *registry,
		uint32_t name, const char *interface, uint32_t version)
{
	struct client_state *state = data;

	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		state->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, version < 4 ? version : 4);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		state->shm = wl_registry_bind(registry, name,
			&wl_shm_interface, 1);
	} else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
		state->wm_base = wl_registry_bind(registry, name,
			&xdg_wm_base_interface, 1);
	} else if (strcmp(interface,
			ext_background_effect_manager_v1_interface.name) == 0) {
		state->background_effect_manager = wl_registry_bind(registry,
			name, &ext_background_effect_manager_v1_interface, 1);
	}
}

static void
registry_handle_global_remove(void *data, struct wl_registry *registry,
		uint32_t name)
{
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_handle_global,
	.global_remove = registry_handle_global_remove,
};

static void
wm_base_handle_ping(void *data, struct xdg_wm_base *wm_base,
		uint32_t serial)
{
	(void)data;
	xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {
	.ping = wm_base_handle_ping,
};

static void
xdg_surface_handle_configure(void *data, struct xdg_surface *xdg_surface,
		uint32_t serial)
{
	struct client_state *state = data;

	xdg_surface_ack_configure(xdg_surface, serial);
	state->configured = true;
}

static const struct xdg_surface_listener xdg_surface_listener = {
	.configure = xdg_surface_handle_configure,
};

static void
toplevel_handle_configure(void *data, struct xdg_toplevel *toplevel,
		int32_t width, int32_t height, struct wl_array *states)
{
	(void)data;
	(void)toplevel;
	(void)width;
	(void)height;
	(void)states;
}

static void
toplevel_handle_close(void *data, struct xdg_toplevel *toplevel)
{
	(void)data;
	(void)toplevel;
}

static void
toplevel_handle_configure_bounds(void *data, struct xdg_toplevel *toplevel,
		int32_t width, int32_t height)
{
	(void)data;
	(void)toplevel;
	(void)width;
	(void)height;
}

static void
toplevel_handle_wm_capabilities(void *data, struct xdg_toplevel *toplevel,
		struct wl_array *capabilities)
{
	(void)data;
	(void)toplevel;
	(void)capabilities;
}

static const struct xdg_toplevel_listener toplevel_listener = {
	.configure = toplevel_handle_configure,
	.close = toplevel_handle_close,
	.configure_bounds = toplevel_handle_configure_bounds,
	.wm_capabilities = toplevel_handle_wm_capabilities,
};

static void
background_effect_manager_handle_capabilities(void *data,
		struct ext_background_effect_manager_v1 *manager,
		uint32_t flags)
{
	struct client_state *state = data;
	(void)manager;

	state->background_effect_capabilities = flags;
	state->background_effect_capabilities_seen = true;
}

static const struct ext_background_effect_manager_v1_listener
		background_effect_manager_listener = {
	.capabilities = background_effect_manager_handle_capabilities,
};

static bool
create_shm_buffer(struct client_state *state)
{
	int fd = -1;
	char path[] = "/tmp/labwc-blur-test-XXXXXX";

	fd = mkstemp(path);
	if (fd < 0) {
		perror("mkstemp");
		return false;
	}
	unlink(path);
	state->pixels_size = WIDTH * HEIGHT * 4;
	if (ftruncate(fd, state->pixels_size) < 0) {
		perror("ftruncate");
		close(fd);
		return false;
	}
	state->pixels = mmap(NULL, state->pixels_size,
		PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (state->pixels == MAP_FAILED) {
		perror("mmap");
		state->pixels = NULL;
		close(fd);
		return false;
	}
	uint32_t *pixels = state->pixels;
	for (size_t i = 0; i < WIDTH * HEIGHT; i++) {
		pixels[i] = 0x80ffffff;
	}

	struct wl_shm_pool *pool =
		wl_shm_create_pool(state->shm, fd, state->pixels_size);
	state->buffer = wl_shm_pool_create_buffer(pool, 0,
		WIDTH, HEIGHT, WIDTH * 4, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return state->buffer != NULL;
}

static void
destroy_state(struct client_state *state)
{
	if (state->background_effect) {
		ext_background_effect_surface_v1_destroy(
			state->background_effect);
	}
	if (state->buffer) {
		wl_buffer_destroy(state->buffer);
	}
	if (state->toplevel) {
		xdg_toplevel_destroy(state->toplevel);
	}
	if (state->xdg_surface) {
		xdg_surface_destroy(state->xdg_surface);
	}
	if (state->surface) {
		wl_surface_destroy(state->surface);
	}
	if (state->background_effect_manager) {
		ext_background_effect_manager_v1_destroy(
			state->background_effect_manager);
	}
	if (state->wm_base) {
		xdg_wm_base_destroy(state->wm_base);
	}
	if (state->shm) {
		wl_shm_destroy(state->shm);
	}
	if (state->compositor) {
		wl_compositor_destroy(state->compositor);
	}
	if (state->registry) {
		wl_registry_destroy(state->registry);
	}
	if (state->pixels) {
		munmap(state->pixels, state->pixels_size);
	}
	if (state->display) {
		wl_display_disconnect(state->display);
	}
}

int
main(void)
{
	struct client_state state = {0};

	state.display = wl_display_connect(NULL);
	if (!state.display) {
		fprintf(stderr, "failed to connect to Wayland display\n");
		return 1;
	}
	state.registry = wl_display_get_registry(state.display);
	wl_registry_add_listener(state.registry, &registry_listener, &state);
	if (wl_display_roundtrip(state.display) < 0) {
		fprintf(stderr, "failed to roundtrip after registry\n");
		destroy_state(&state);
		return 1;
	}
	if (!state.compositor || !state.shm || !state.wm_base) {
		fprintf(stderr, "missing core Wayland globals\n");
		destroy_state(&state);
		return 1;
	}
	if (!state.background_effect_manager) {
		fprintf(stderr,
			"ext_background_effect_manager_v1 not advertised\n");
		destroy_state(&state);
		return 1;
	}
	ext_background_effect_manager_v1_add_listener(
		state.background_effect_manager,
		&background_effect_manager_listener, &state);
	if (wl_display_roundtrip(state.display) < 0 ||
			!state.background_effect_capabilities_seen) {
		fprintf(stderr,
			"did not receive background effect capabilities\n");
		destroy_state(&state);
		return 1;
	}
	if (!(state.background_effect_capabilities &
			EXT_BACKGROUND_EFFECT_MANAGER_V1_CAPABILITY_BLUR)) {
		fprintf(stderr, "compositor does not advertise blur\n");
		destroy_state(&state);
		return 1;
	}

	xdg_wm_base_add_listener(state.wm_base, &wm_base_listener, &state);

	state.surface = wl_compositor_create_surface(state.compositor);
	state.xdg_surface =
		xdg_wm_base_get_xdg_surface(state.wm_base, state.surface);
	xdg_surface_add_listener(state.xdg_surface,
		&xdg_surface_listener, &state);
	state.toplevel = xdg_surface_get_toplevel(state.xdg_surface);
	xdg_toplevel_add_listener(state.toplevel, &toplevel_listener, &state);
	xdg_toplevel_set_title(state.toplevel, "labwc-blur-test");
	wl_surface_commit(state.surface);

	while (!state.configured) {
		if (wl_display_dispatch(state.display) < 0) {
			fprintf(stderr, "failed to receive configure\n");
			destroy_state(&state);
			return 1;
		}
	}

	if (!create_shm_buffer(&state)) {
		fprintf(stderr, "failed to create shm buffer\n");
		destroy_state(&state);
		return 1;
	}
	wl_surface_attach(state.surface, state.buffer, 0, 0);
	wl_surface_damage(state.surface, 0, 0, WIDTH, HEIGHT);
	wl_surface_commit(state.surface);
	if (wl_display_roundtrip(state.display) < 0) {
		fprintf(stderr, "failed to map test surface\n");
		destroy_state(&state);
		return 1;
	}

	state.background_effect =
		ext_background_effect_manager_v1_get_background_effect(
			state.background_effect_manager, state.surface);
	struct wl_region *region =
		wl_compositor_create_region(state.compositor);
	wl_region_add(region, 0, 0, WIDTH, HEIGHT);
	ext_background_effect_surface_v1_set_blur_region(
		state.background_effect, region);
	wl_region_destroy(region);
	wl_surface_commit(state.surface);
	if (wl_display_roundtrip(state.display) < 0) {
		fprintf(stderr, "failed to commit blur region\n");
		destroy_state(&state);
		return 1;
	}

	destroy_state(&state);
	return 0;
}
