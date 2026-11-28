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

#include "config.h"

#include <sys/syscall.h>
#include <sys/wait.h>

#include "nsexec.h"

#if defined(_MIPS_SIM)
#  if _MIPS_SIM == _ABIO32
#    define NSEXEC_SYSCALL_BASE 4000
#  elif _MIPS_SIM == _ABI64
#    define NSEXEC_SYSCALL_BASE 5000
#  elif _MIPS_SIM == _ABIN32
#    define NSEXEC_SYSCALL_BASE 6000
#  else
#    error "Unknown MIPS ABI"
#  endif
#elif defined(__ia64__)
#  define NSEXEC_SYSCALL_BASE 1024
#elif defined(__alpha__)
#  define NSEXEC_SYSCALL_BASE 110
#elif defined(__x86_64__) && defined(__ILP32__)
#  define NSEXEC_SYSCALL_BASE 0x40000000
#else
#  define NSEXEC_SYSCALL_BASE 0
#endif

#ifndef __NR_clone3
#  define __NR_clone3 (NSEXEC_SYSCALL_BASE + 435)
#endif

struct bwrap_clone_args_v3
{
  __aligned_u64 flags;
  __aligned_u64 pidfd;
  __aligned_u64 child_tid;
  __aligned_u64 parent_tid;
  __aligned_u64 exit_signal;
  __aligned_u64 stack;
  __aligned_u64 stack_size;
  __aligned_u64 tls;
  __aligned_u64 set_tid;
  __aligned_u64 set_tid_size;
  __aligned_u64 cgroup;
  __aligned_u64 nsexec;
};

_Static_assert (sizeof (struct bwrap_clone_args_v3) == CLONE_ARGS_SIZE_VER3,
                "bwrap_clone_args_v3 size mismatch");

bool opt_force_nsexec_fallback = false;

int
nsexec_open_checked (unsigned int flags)
{
  if (opt_force_nsexec_fallback)
    {
      errno = ENOSYS;
      return -1;
    }

  return nsexec_open_wrapper (flags);
}

int
nsexec_get_nsfd (int           nsexec_fd,
                 unsigned long nstype)
{
  assert (nsexec_fd >= 0);

  return ioctl (nsexec_fd, NSEXEC_GET_NSFD, nstype);
}

int
nsexec_share_nsfd (int nsexec_fd,
                   int ns_fd)
{
  assert (nsexec_fd >= 0);
  assert (ns_fd >= 0);

  return ioctl (nsexec_fd, NSEXEC_SHARE_NSFD, (unsigned long) ns_fd);
}

int
nsexec_share_proc_ns (int         nsexec_fd,
                      int         proc_dir_fd,
                      const char *ns_name)
{
  cleanup_free char *rel_path = NULL;
  cleanup_fd int ns_fd = -1;

  assert (nsexec_fd >= 0);
  assert (proc_dir_fd >= 0);
  assert (ns_name != NULL);

  rel_path = strconcat ("self/ns/", ns_name);
  ns_fd = TEMP_FAILURE_RETRY (openat (proc_dir_fd, rel_path, O_RDONLY | O_CLOEXEC));
  if (ns_fd < 0)
    {
      if (errno == ENOENT)
        return 0;
      return -1;
    }

  return nsexec_share_nsfd (nsexec_fd, ns_fd);
}

static char *
mntns_target_path (const char *dest_path)
{
  const char *p = dest_path;
  size_t len;

  assert (dest_path != NULL);

  /* MOVE_MOUNT_T_MNTNS requires "/" for the initial root mount and relative
   * paths without a leading slash for mounts beneath the live root. */
  while (*p == '/')
    p++;

  if (*p == '\0')
    return xstrdup ("/");

  len = strlen (p);
  while (len > 0 && p[len - 1] == '/')
    len--;

  return xstrndup (p, len);
}

static int
apply_fsconfig_options (int         fs_fd,
                        const char *options)
{
  const char *p;

  if (is_empty_string (options))
    return 0;

  p = options;
  while (*p != '\0')
    {
      const char *start = p;
      bool in_quotes = false;
      cleanup_free char *token = NULL;
      char *eq;

      while (*p != '\0' && (in_quotes || *p != ','))
        {
          if (*p == '"')
            in_quotes = !in_quotes;
          p++;
        }

      token = xstrndup (start, (size_t) (p - start));
      if (*p == ',')
        p++;

      if (token[0] == '\0')
        continue;

      eq = strchr (token, '=');
      if (eq != NULL)
        {
          char *val = eq + 1;
          size_t val_len;

          *eq = '\0';
          val_len = strlen (val);
          if (val_len >= 2 && val[0] == '"' && val[val_len - 1] == '"')
            {
              val[val_len - 1] = '\0';
              val++;
            }

          if (fsconfig_wrapper (fs_fd, FSCONFIG_SET_STRING, token, val, 0) < 0)
            return -1;
        }
      else
        {
          if (fsconfig_wrapper (fs_fd, FSCONFIG_SET_FLAG, token, NULL, 0) < 0)
            return -1;
        }
    }

  return 0;
}

int
nsexec_make_fsmount (int          nsexec_fd,
                     const char  *what,
                     const char  *fstype,
                     unsigned int attr_flags,
                     const char  *options)
{
  int fs_fd;
  int mnt_fd;
  int saved_errno;

  assert (nsexec_fd >= 0);
  assert (fstype != NULL);

  fs_fd = fsopen_wrapper (fstype, FSOPEN_CLOEXEC);
  if (fs_fd < 0)
    return -1;

  /* Bind the context to the nsexec before setting any filesystem parameters. */
  if (fsconfig_wrapper (fs_fd, FSCONFIG_SET_NSEXEC, NULL, NULL, nsexec_fd) < 0)
    goto err_close_fs;

  if (what != NULL &&
      fsconfig_wrapper (fs_fd, FSCONFIG_SET_STRING, "source", what, 0) < 0)
    goto err_close_fs;

  if (apply_fsconfig_options (fs_fd, options) < 0)
    goto err_close_fs;

  if (fsconfig_wrapper (fs_fd, FSCONFIG_CMD_CREATE, NULL, NULL, 0) < 0)
    goto err_close_fs;

  mnt_fd = fsmount_wrapper (fs_fd, FSMOUNT_CLOEXEC, attr_flags);
  if (mnt_fd < 0)
    goto err_close_fs;

  close (fs_fd);
  return mnt_fd;

err_close_fs:
  saved_errno = errno;
  close (fs_fd);
  errno = saved_errno;
  return -1;
}

int
nsexec_move_mount (int         mnt_fd,
                   int         mntns_fd,
                   const char *dest_path,
                   bool        follow_symlinks)
{
  char *target;
  unsigned int flags;
  int r;
  int saved_errno;

  assert (mnt_fd >= 0);
  assert (mntns_fd >= 0);
  assert (dest_path != NULL);

  target = mntns_target_path (dest_path);
  flags = MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_MNTNS |
          (follow_symlinks ? MOVE_MOUNT_T_SYMLINKS : 0);

  r = move_mount_wrapper (mnt_fd, "", mntns_fd, target, flags);
  saved_errno = errno;
  free (target);
  errno = saved_errno;
  return r;
}

int
nsexec_clone_mount (int         from_dfd,
                    const char *from_path,
                    int         mntns_fd,
                    const char *dest_path,
                    bool        follow_symlinks)
{
  char *target;
  unsigned int flags;
  int r;
  int saved_errno;

  assert (from_dfd >= 0 || from_dfd == AT_FDCWD);
  assert (mntns_fd >= 0);
  assert (dest_path != NULL);

  target = mntns_target_path (dest_path);
  flags = MOVE_MOUNT_CLONE | MOVE_MOUNT_T_MNTNS;
  if (is_empty_string (from_path))
    flags |= MOVE_MOUNT_F_EMPTY_PATH;
  if (follow_symlinks)
    flags |= MOVE_MOUNT_T_SYMLINKS;

  r = move_mount_wrapper (from_dfd, from_path != NULL ? from_path : "",
                          mntns_fd, target, flags);
  saved_errno = errno;
  free (target);
  errno = saved_errno;
  return r;
}

int
nsexec_mount_in_mntns (int          nsexec_fd,
                       int          mntns_fd,
                       const char  *what,
                       const char  *dest_path,
                       const char  *fstype,
                       unsigned int attr_flags,
                       const char  *options,
                       bool         follow_symlinks)
{
  int mnt_fd;
  int r;
  int saved_errno;

  mnt_fd = nsexec_make_fsmount (nsexec_fd, what, fstype, attr_flags, options);
  if (mnt_fd < 0)
    return -1;

  r = nsexec_move_mount (mnt_fd, mntns_fd, dest_path, follow_symlinks);
  saved_errno = errno;
  close (mnt_fd);
  errno = saved_errno;
  return r;
}

pid_t
nsexec_clone_into (int      nsexec_fd,
                   uint64_t extra_flags)
{
  struct bwrap_clone_args_v3 args = {
    .flags = CLONE_INTO_NSEXEC | extra_flags,
    .exit_signal = SIGCHLD,
    .nsexec = (uint64_t) nsexec_fd,
  };
  long ret;

  assert (nsexec_fd >= 0);

  ret = syscall (__NR_clone3, &args, sizeof (args));
  if (ret < 0)
    return -1;

  return (pid_t) ret;
}

int
nsexec_wait (int        nsexec_fd,
             siginfo_t *ret_si,
             int        options)
{
  siginfo_t si = { 0 };

  assert (nsexec_fd >= 0);

  if (TEMP_FAILURE_RETRY (waitid ((idtype_t) P_NSEXEC,
                                  (id_t) nsexec_fd, &si, options)) < 0)
    return -1;

  if (ret_si != NULL)
    *ret_si = si;

  return 0;
}
