# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# Reads third_party/MANIFEST: the files of others outside third_party/, which keep their own
# licence lines and style.
from pathlib import Path

NAME = "third_party/MANIFEST"


def files(root):
    """{path: (line number, licence)}; without the directories."""
    out = {}
    p = Path(root) / NAME
    if not p.exists():
        return out
    for n, line in enumerate(p.read_text(encoding="utf-8").splitlines(), 1):
        parts = [x.strip() for x in line.split(" | ")]
        if line.startswith(("#", "from ")) or not line.strip() or parts[0].endswith("/"):
            continue
        out[parts[0]] = (n, parts[2] if len(parts) == 3 else "")
    return out
