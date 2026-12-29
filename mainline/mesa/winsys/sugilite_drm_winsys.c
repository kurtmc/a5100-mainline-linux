/* SPDX-License-Identifier: MIT */
#include "sugilite_drm_public.h"

#include "sugilite/sug.h"
#include "util/os_file.h"
#include "util/u_screen.h"

static struct pipe_screen *
create(int fd, const struct pipe_screen_config *config, struct renderonly *ro)
{
   return sug_screen_create(fd, config);
}

struct pipe_screen *
sugilite_drm_screen_create(int fd, const struct pipe_screen_config *config)
{
   return u_pipe_screen_lookup_or_create(os_dupfd_cloexec(fd), config, NULL, create);
}
