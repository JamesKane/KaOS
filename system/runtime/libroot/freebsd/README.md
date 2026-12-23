<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026, The KaOS Authors -->
# What libroot has from FreeBSD

LLD-10.1 §4.1 says which functions. The files come from FreeBSD's source at revision
`70cd2e11da59b76fa00b300de584508a35f671d7`; `third_party/MANIFEST` names each with its path there and its
licence. They keep their own style, and the format and tidy checks leave them alone.

| Directory | From | What |
|---|---|---|
| `regex/`, `gen/`, `stdlib/` | `lib/libc` | `regcomp`, `fnmatch`, `glob`, `fts`, `ftw`, `setmode`, `getopt_long` |
| `stdtime/` | `lib/libc/stdtime` | `strptime` |
| `tzcode/` | `contrib/tzcode` | Local time, `mktime`, `asctime` |
| `msun/` | `lib/msun`, `contrib/arm-optimized-routines` | The math functions LLVM libc has not |
| `compat/`, `stdtime/timelocal_c.c` | KaOS | What stands around those files in FreeBSD |

The public headers `regex.h`, `fnmatch.h`, `glob.h`, `fts.h`, `ftw.h` and `getopt.h`, in `../include/`, are
FreeBSD's without its own macros and without the functions that take Blocks.

**Changes.** One line: `gen/fts.c` takes the length of a name with `strlen`, since our `struct dirent` has
no `d_namlen`. Everything else is done in `compat/`, whose `compat.h` is included before each file.
It also makes `wint_t` signed, as it is in FreeBSD: `regexec` depends on it.

**To take a newer revision:** copy the files that `third_party/MANIFEST` names, make the change
above, and run `qemu.libroot`.
