/*
 * Positional vectored I/O compatibility.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef QEMU_POSIX_IOV_H
#define QEMU_POSIX_IOV_H

/*
 * A Darwin SDK may declare and weak-link preadv/pwritev even when the
 * deployment target is older than macOS 11. Keep the native calls on
 * supported systems and let callers use their existing unsupported-I/O
 * path otherwise. A compiler without availability checks must not emit
 * these references for an older deployment target.
 */
#if defined(CONFIG_PREADV) && \
    (!defined(CONFIG_DARWIN) || __has_builtin(__builtin_available) || \
     (defined(MAC_OS_X_VERSION_MIN_REQUIRED) && \
      MAC_OS_X_VERSION_MIN_REQUIRED >= 110000))
#define QEMU_POSIX_IOV_NATIVE 1
#endif

static inline bool qemu_posix_iov_available(void)
{
#ifdef QEMU_POSIX_IOV_NATIVE
#if defined(CONFIG_DARWIN) && __has_builtin(__builtin_available)
    if (__builtin_available(macOS 11.0, iOS 14.0, tvOS 14.0, watchOS 7.0, *)) {
        return true;
    }
    return false;
#else
    return true;
#endif
#else
    return false;
#endif
}

static inline ssize_t qemu_preadv(int fd, const struct iovec *iov,
                                 int nr_iov, off_t offset)
{
#ifdef QEMU_POSIX_IOV_NATIVE
#if defined(CONFIG_DARWIN) && __has_builtin(__builtin_available)
    if (__builtin_available(macOS 11.0, iOS 14.0, tvOS 14.0, watchOS 7.0, *)) {
        return preadv(fd, iov, nr_iov, offset);
    }
#else
    return preadv(fd, iov, nr_iov, offset);
#endif
#endif
    errno = ENOSYS;
    return -1;
}

static inline ssize_t qemu_pwritev(int fd, const struct iovec *iov,
                                  int nr_iov, off_t offset)
{
#ifdef QEMU_POSIX_IOV_NATIVE
#if defined(CONFIG_DARWIN) && __has_builtin(__builtin_available)
    if (__builtin_available(macOS 11.0, iOS 14.0, tvOS 14.0, watchOS 7.0, *)) {
        return pwritev(fd, iov, nr_iov, offset);
    }
#else
    return pwritev(fd, iov, nr_iov, offset);
#endif
#endif
    errno = ENOSYS;
    return -1;
}

#undef QEMU_POSIX_IOV_NATIVE

#endif /* QEMU_POSIX_IOV_H */
