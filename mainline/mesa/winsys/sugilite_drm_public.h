/* SPDX-License-Identifier: MIT */
#ifndef SUGILITE_DRM_PUBLIC_H
#define SUGILITE_DRM_PUBLIC_H
struct pipe_screen;
struct pipe_screen_config;
struct pipe_screen *sugilite_drm_screen_create(int fd, const struct pipe_screen_config *config);
#endif
