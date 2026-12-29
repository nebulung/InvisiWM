// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE /* memfd_create */
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#include <drm_fourcc.h>
#include <wlr/backend.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/pixman.h>
#include <wlr/util/log.h>
#include <wlr/version.h>
#include "shm_allocator.h"

#if WLR_VERSION_NUM < ((0 << 16) | (19 << 8) | 3)

struct shm_buffer {
	struct wlr_buffer base;
	struct wlr_shm_attributes shm;
	void *data;
	size_t size;
};

static void shm_buffer_destroy(struct wlr_buffer *wlr_buffer) {
	struct shm_buffer *b = wl_container_of(wlr_buffer, b, base);
	wlr_buffer_finish(wlr_buffer); /* what wlroots' own leaves out */
	munmap(b->data, b->size);
	close(b->shm.fd);
	free(b);
}

static bool shm_buffer_get_shm(struct wlr_buffer *wlr_buffer,
		struct wlr_shm_attributes *shm) {
	struct shm_buffer *b = wl_container_of(wlr_buffer, b, base);
	*shm = b->shm;
	return true;
}

static bool shm_buffer_begin_access(struct wlr_buffer *wlr_buffer,
		uint32_t flags, void **data, uint32_t *format, size_t *stride) {
	struct shm_buffer *b = wl_container_of(wlr_buffer, b, base);
	*data = b->data;
	*format = b->shm.format;
	*stride = (size_t)b->shm.stride;
	return true;
}

static void shm_buffer_end_access(struct wlr_buffer *wlr_buffer) {
}

static const struct wlr_buffer_impl shm_buffer_impl = {
	.destroy = shm_buffer_destroy,
	.get_shm = shm_buffer_get_shm,
	.begin_data_ptr_access = shm_buffer_begin_access,
	.end_data_ptr_access = shm_buffer_end_access,
};

/* The formats TrinityWM and wlroots' outputs ask for: four bytes a pixel. */
static bool four_bytes(uint32_t format) {
	switch (format) {
	case DRM_FORMAT_ARGB8888:
	case DRM_FORMAT_XRGB8888:
	case DRM_FORMAT_ABGR8888:
	case DRM_FORMAT_XBGR8888:
	case DRM_FORMAT_RGBA8888:
	case DRM_FORMAT_RGBX8888:
	case DRM_FORMAT_BGRA8888:
	case DRM_FORMAT_BGRX8888:
	case DRM_FORMAT_ARGB2101010:
	case DRM_FORMAT_XRGB2101010:
	case DRM_FORMAT_ABGR2101010:
	case DRM_FORMAT_XBGR2101010:
		return true;
	}
	return false;
}

static struct wlr_buffer *shm_create_buffer(struct wlr_allocator *allocator,
		int width, int height, const struct wlr_drm_format *format) {
	if (width < 1 || height < 1 || width > INT_MAX / 4 / height ||
			!four_bytes(format->format)) {
		wlr_log(WLR_ERROR, "Can't make a %dx%d buffer of format 0x%08x",
			width, height, format->format);
		return NULL;
	}
	size_t size = (size_t)width * 4 * (size_t)height;
	int fd = memfd_create("trinitywm-buffer", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	if (fd < 0 || ftruncate(fd, (off_t)size) < 0) {
		wlr_log_errno(WLR_ERROR, "No shared memory for a buffer");
		if (fd >= 0) {
			close(fd);
		}
		return NULL;
	}
	/* Whoever it is shared with can't shrink it under us. */
	fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_SEAL);
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct shm_buffer *b = data == MAP_FAILED ? NULL : calloc(1, sizeof(*b));
	if (!b) {
		wlr_log_errno(WLR_ERROR, "Can't map a buffer");
		if (data != MAP_FAILED) {
			munmap(data, size);
		}
		close(fd);
		return NULL;
	}
	wlr_buffer_init(&b->base, &shm_buffer_impl, width, height);
	b->shm = (struct wlr_shm_attributes){.fd = fd, .format = format->format,
		.width = width, .height = height, .stride = width * 4};
	b->data = data;
	b->size = size;
	return &b->base;
}

static void shm_allocator_destroy(struct wlr_allocator *allocator) {
	free(allocator);
}

static const struct wlr_allocator_interface shm_allocator_impl = {
	.create_buffer = shm_create_buffer,
	.destroy = shm_allocator_destroy,
};

struct wlr_allocator *allocator_create(struct wlr_backend *backend,
		struct wlr_renderer *renderer) {
	const uint32_t caps = WLR_BUFFER_CAP_SHM | WLR_BUFFER_CAP_DATA_PTR;
	/* Just where wlroots would pick its own. */
	if (!wlr_renderer_is_pixman(renderer) || !(backend->buffer_caps & caps)) {
		return wlr_allocator_autocreate(backend, renderer);
	}
	struct wlr_allocator *allocator = calloc(1, sizeof(*allocator));
	if (allocator) {
		wlr_allocator_init(allocator, &shm_allocator_impl, caps);
	}
	return allocator;
}

#else

struct wlr_allocator *allocator_create(struct wlr_backend *backend,
		struct wlr_renderer *renderer) {
	return wlr_allocator_autocreate(backend, renderer);
}

#endif
