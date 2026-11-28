/* bubblewrap
 * Copyright (C) 2026 Jarkko Sakkinen
 * SPDX-License-Identifier: LGPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library. If not, see <http://www.gnu.org/licenses/>.
 *
 */

#pragma once

#include <signal.h>
#include <stdint.h>

#include "utils.h"

extern bool opt_force_nsexec_fallback;

int   nsexec_open_checked (unsigned int flags);
int   nsexec_get_nsfd (int           nsexec_fd,
                       unsigned long nstype);
int   nsexec_share_nsfd (int nsexec_fd,
                         int ns_fd);
int   nsexec_share_proc_ns (int         nsexec_fd,
                            int         proc_dir_fd,
                            const char *ns_name);
int   nsexec_make_fsmount (int          nsexec_fd,
                           const char  *what,
                           const char  *fstype,
                           unsigned int attr_flags,
                           const char  *options);
int   nsexec_move_mount (int         mnt_fd,
                         int         mntns_fd,
                         const char *dest_path,
                         bool        follow_symlinks);
int   nsexec_clone_mount (int         from_dfd,
                          const char *from_path,
                          int         mntns_fd,
                          const char *dest_path,
                          bool        follow_symlinks);
int   nsexec_mount_in_mntns (int          nsexec_fd,
                             int          mntns_fd,
                             const char  *what,
                             const char  *dest_path,
                             const char  *fstype,
                             unsigned int attr_flags,
                             const char  *options,
                             bool         follow_symlinks);
pid_t nsexec_clone_into (int      nsexec_fd,
                         uint64_t extra_flags);
int   nsexec_wait (int        nsexec_fd,
                   siginfo_t *ret_si,
                   int        options);
