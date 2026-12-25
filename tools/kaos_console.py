# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The rules by which a KaOS console is judged (LLD-12.6 §3.5, §4.9; LLD-12.4 §3.3): the `.qtest`
# files, the Matcher that a run's lines are fed to, and recorded runs. For tools/qemu-run and
# tools/board-run.
import re
import shlex
import sys
from dataclasses import dataclass, field
from pathlib import Path

import kaos_card

ROOT = Path(__file__).resolve().parent.parent
SHUTDOWN_GRACE = 5.0
OFF_GRACE = 15.0         # `off`: the services' stop comes first, which has 10 s
TAIL_LINES = 40


class RunnerError(Exception):
    """A bad .qtest or configuration: exit 2."""


# ---- The .qtest (§3.5) ------------------------------------------------------------------------

@dataclass
class Expect:
    regex: re.Pattern
    text: str
    within: float | None


@dataclass
class Qtest:
    path: Path
    configs: list = field(default_factory=list)
    boards: list = field(default_factory=list)     # real ones (LLD-12.4 §3.3)
    kernel: str = "debug"
    firmware: str | None = None     # None: the pinned OpenSBI
    bootfs: str | None = None
    initrd_offset: int = 0          # put the image this far past where QEMU would
    cmdline: list = field(default_factory=list)
    timeout: float = 60.0
    settle: float = 0.0
    expects: list = field(default_factory=list)
    counts: list = field(default_factory=list)      # (n, regex, text)
    forbids: list = field(default_factory=list)     # (regex, text)
    done: int | None = None
    off: bool = False        # after the last expect the system turns itself off
    controls: dict = field(default_factory=dict)    # id -> Control
    long: bool = False
    reboot: bool = False            # a reset starts the machine again
    extra: list = field(default_factory=list)
    sends: list = field(default_factory=list)       # (expects before it, lines)
    disk: int = 0                   # KiB of a virtio disk, made anew for each run
    disk_image: str = ""            # or a file of the images' directory, copied for each run
    uboot: list | None = None       # U-Boot and a card: [] or [board.toml, script] (LLD-12.3 §8.1)
    board_env: list = field(default_factory=list)   # the lines of the card's kaos/board.env
    firmware_memory: str | None = None              # how the firmware's tree gives the memory
    card_changes: list = field(default_factory=list)    # a control's (kaos_card.CHANGES)


@dataclass
class Control:
    """A variant that must fail: its changes, and the regex its failure must show, if any."""
    kernel: str | None = None
    firmware: str | None = None
    bootfs: str | None = None
    cmdline: list = field(default_factory=list)
    card: str | None = None
    because: re.Pattern | None = None
    because_text: str | None = None


CHANGES = ("kernel", "firmware", "bootfs", "card", "cmdline+")
CONTROL_WORDS = CHANGES + ("because",)


def parse_control(rest, where):
    """`<id> <change>... [because <regex>]`, each change `kernel <f>`, `firmware <f>`, `bootfs <m>`,
    `card <change of kaos_card>` or `cmdline+ <words>...` (its words run to the next keyword)."""
    head, sep, because = rest.partition(" because ")
    words = head.split()
    if len(words) < 3 or words[1] not in CHANGES:
        raise RunnerError(f"{where}: control <id> kernel|firmware|bootfs|card|cmdline+ <value>... [because <regex>]")
    c = Control()
    i = 1
    while i < len(words):
        kind = words[i]
        if kind not in CHANGES or i + 1 >= len(words):
            raise RunnerError(f"{where}: control: expected kernel|firmware|bootfs|card|cmdline+ <value>, got {kind!r}")
        if kind == "cmdline+":
            j = i + 1
            while j < len(words) and words[j] not in CONTROL_WORDS:
                c.cmdline.append(words[j])
                j += 1
            i = j
        else:
            setattr(c, kind, words[i + 1])
            i += 2
    if c.card and c.card not in (*kaos_card.CHANGES, kaos_card.SPOILT):
        raise RunnerError(f"{where}: control: no change {c.card!r} of a card")
    if sep:
        c.because_text = because.strip()
        c.because = _regex(c.because_text, where)
    return words[0], c


def _strip_comment(line):
    # A `#` starts a comment when it begins the line or follows whitespace (regexes may hold `#`
    # only after a non-space).
    m = re.search(r"(^|\s)#", line)
    return line[: m.start()] if m else line


def _regex(text, where):
    try:
        return re.compile(text)
    except re.error as e:
        raise RunnerError(f"{where}: bad regex {text!r}: {e}")


def parse_qtest(path, config=None):
    """Reads `path`; with `config`, expands ${harts}, ${mem} and ${config} first."""
    q = Qtest(path=Path(path))
    try:
        lines = Path(path).read_text().splitlines()
    except OSError as e:
        raise RunnerError(f"{path}: {e.strerror}")
    for no, raw in enumerate(lines, 1):
        line = _strip_comment(raw).strip()
        if not line:
            continue
        where = f"{path}:{no}"
        if config is not None:
            line = (line.replace("${harts}", str(config.harts)).replace("${mem}", config.mem)
                    .replace("${config}", config.name))
        word, _, rest = line.partition(" ")
        rest = rest.strip()
        if word == "configs":
            q.configs = rest.split()
        elif word == "boards":
            q.boards = rest.split()
        elif word == "kernel":
            q.kernel = rest
        elif word == "firmware":
            q.firmware = rest
        elif word == "bootfs":
            q.bootfs = rest
        elif word == "cmdline":
            q.cmdline += rest.split()
        elif word == "timeout":
            q.timeout = float(rest)
        elif word == "settle":
            q.settle = float(rest)
        elif word == "expect":
            m = re.match(r"^(.*?)\s+within\s+([0-9.]+)$", rest)
            text, within = (m.group(1), float(m.group(2))) if m else (rest, None)
            q.expects.append(Expect(_regex(text, where), text, within))
        elif word == "count":
            n, _, text = rest.partition(" ")
            if config is None and n == "${harts}":
                n = "0"     # --describe: any configuration's
            if not n.isdigit():
                raise RunnerError(f"{where}: count needs a number, got {n!r}")
            q.counts.append((int(n), _regex(text.strip(), where), text.strip()))
        elif word == "forbid":
            q.forbids.append((_regex(rest, where), rest))
        elif word == "initrd-offset":
            if not rest.isdigit():
                raise RunnerError(f"{where}: initrd-offset needs a number, got {rest!r}")
            q.initrd_offset = int(rest)
        elif word == "done":
            q.done = int(rest)
        elif word == "off":
            q.off = True
        elif word == "control":
            cid, c = parse_control(rest, where)
            q.controls[cid] = c
        elif word == "long":
            q.long = True
        elif word == "reboot":
            q.reboot = True
        elif word == "extra":
            q.extra += shlex.split(rest)
        elif word == "send":
            q.sends.append((len(q.expects), [rest]))
        elif word == "send-lines":
            n, _, text = rest.partition(" ")
            if not n.isdigit() or not text:
                raise RunnerError(f"{where}: send-lines <n> <text>")
            q.sends.append((len(q.expects), [text.replace("{n}", str(i + 1)) for i in range(int(n))]))
        elif word == "disk":
            if not rest.isdigit() or int(rest) == 0:
                raise RunnerError(f"{where}: disk needs a number of KiB, got {rest!r}")
            q.disk = int(rest)
        elif word == "disk-image":
            if not rest or "/" in rest:
                raise RunnerError(f"{where}: disk-image needs the name of a file, got {rest!r}")
            q.disk_image = rest
        elif word == "uboot":
            q.uboot = rest.split()
            if len(q.uboot) not in (0, 2):
                raise RunnerError(f"{where}: uboot [<board.toml> <script>]")
        elif word == "board-env":
            q.board_env.append(rest)
        elif word == "firmware-memory":
            q.firmware_memory = rest
        else:
            raise RunnerError(f"{where}: unknown directive {word!r}")
    if not q.configs and not q.boards:
        raise RunnerError(f"{path}: no configs")
    if not q.expects and not q.counts:
        raise RunnerError(f"{path}: it expects nothing, so nothing could fail")
    if q.boards:
        check_board_test(q)
    cards = q.board_env or q.firmware_memory or any(c.card for c in q.controls.values())
    if q.uboot is None and cards:
        raise RunnerError(f"{path}: board-env, firmware-memory and control's card need uboot")
    if q.disk and q.disk_image:
        raise RunnerError(f"{path}: disk and disk-image, and there is one disk")
    if q.uboot is not None and (q.initrd_offset or q.disk or q.disk_image or not q.bootfs):
        raise RunnerError(f"{path}: uboot needs a bootfs, and has neither disk nor initrd-offset")
    return q


KTEST_END = re.compile(r"^KTEST-END (\S+) pass=(\d+) fail=(\d+) skip=(\d+)")


def check_board_test(q):
    """What a test on a board cannot have (LLD-12.4 §3.3), and what it must have (§4.6): the serial line
    loses lines, so a pass must rest on a line that says so."""
    qemu = [n for n, v in (("extra", q.extra), ("disk", q.disk or q.disk_image), ("send", q.sends), ("firmware", q.firmware),
                           ("initrd-offset", q.initrd_offset), ("uboot", q.uboot is not None)) if v]
    if qemu:
        raise RunnerError(f"{q.path}: boards, and {', '.join(qemu)}, which only QEMU has")
    if q.counts:
        raise RunnerError(f"{q.path}: count in a test on a board: its serial line loses lines")
    if any(c.firmware or c.card for c in q.controls.values()):
        raise RunnerError(f"{q.path}: a control's firmware or card on a board")
    if q.done is None and not any("KTEST-END" in e.text for e in q.expects):
        raise RunnerError(f"{q.path}: a test on a board needs `done`, or an expect of its KTEST-END")


def apply_control(q, cid):
    if cid not in q.controls:
        raise RunnerError(f"{q.path}: no control {cid!r}")
    c = q.controls[cid]
    q.cmdline += c.cmdline
    if c.kernel:
        q.kernel = c.kernel
    if c.firmware:
        q.firmware = None if c.firmware == "opensbi" else c.firmware
    if c.bootfs:
        q.bootfs = c.bootfs
    if c.card:
        q.card_changes.append(c.card)
    return c


# ---- Matching (§4.9 steps 4-8) ------------------------------------------------------------------

STATUS_LINE = re.compile(r"^KaOS status: call=(\d+) op=(-?\d+) status=(\d+)$")
_statuses = None


def load_statuses(golden=ROOT / "tests/abi/abi1.golden", table=ROOT / "tests/abi/call-statuses.txt"):
    """{(call, op or -1): {status, ...}} from tests/abi/call-statuses.txt (LLD-02.1 §8)."""
    num = {}
    for line in golden.read_text().splitlines():
        w = line.split()
        if len(w) == 3 and w[0] == "const":
            num[w[1]] = int(w[2], 0)
    out = {}
    for n, line in enumerate(table.read_text().splitlines(), 1):
        w = line.split("#")[0].split()
        if not w or w[1] in ("waits", "never"):
            continue
        call, _, op = w[0].partition(".")
        try:
            key = (num[f"KAOS_SYS_{call}"], num[f"KAOS_{call.removesuffix('_CTL')}_OP_{op}"] if op else -1)
            out[key] = {num[f"KAOS_{s}"] for s in w[1:]}
        except KeyError as e:
            raise RunnerError(f"{table}:{n}: no {e.args[0]} in the ABI")
    return out


def stray_status(text):
    """Why a debug kernel's `KaOS status:` line is wrong, or None. A call without a line in the
    table is not built: UNSUPPORTED only."""
    global _statuses
    m = STATUS_LINE.match(text)
    if not m:
        return None
    if _statuses is None:
        _statuses = load_statuses()
    call, op, status = (int(x) for x in m.groups())
    if status in _statuses.get((call, op), {16}):
        return None
    return f"a status that tests/abi/call-statuses.txt does not list: {text}"


class Matcher:
    """Fed (seconds, line) in order; decides PASS or FAIL."""

    def __init__(self, q):
        self.q = q
        self.cursor = 0
        self.counts = [0] * len(q.counts)
        self.failure = None
        self.done_status = None
        self.done_at = None
        self.all_expected_at = 0.0 if not q.expects else None
        self.tail = []
        self.opensbi = None
        self.because = None      # a control's reason: seen on a console line?
        self.because_seen = False

    def line(self, t, text):
        self.tail = (self.tail + [text])[-TAIL_LINES:]
        if self.opensbi is None and text.startswith("OpenSBI v"):
            self.opensbi = text
        if self.because is not None and self.because.search(text):
            self.because_seen = True
        if self.failure:
            return
        self.check_within(t)
        if self.failure:
            return
        stray = stray_status(text)
        if stray:
            self.failure = stray
            return
        for rx, src in self.q.forbids:
            if rx.search(text):
                self.failure = f"forbid {src!r} matched: {text}"
                return
        if self.cursor < len(self.q.expects) and self.q.expects[self.cursor].regex.search(text):
            self.cursor += 1
            if self.cursor == len(self.q.expects):
                self.all_expected_at = t
        for i, (_, rx, _) in enumerate(self.q.counts):
            if rx.search(text):
                self.counts[i] += 1
        m = re.match(r"^KAOS DONE status=(-?\d+)\s*$", text)
        if m and self.done_status is None:
            self.done_status = int(m.group(1))
            self.done_at = t
            if self.q.done is None:
                self.failure = f"KAOS DONE status={self.done_status} with no done directive"
            elif self.done_status != self.q.done:
                self.failure = f"KAOS DONE status={self.done_status}, want {self.q.done}"

    def check_within(self, t):
        if self.failure:
            return
        if self.cursor < len(self.q.expects):
            e = self.q.expects[self.cursor]
            if e.within is not None and t > e.within:
                self.failure = f"expect {e.text!r} not seen within {e.within:g} s"
            elif t > self.q.timeout:
                self.failure = f"timeout {self.q.timeout:g} s waiting for expect {e.text!r}"
        elif self.q.done is not None and self.done_at is None and t > self.q.timeout:
            self.failure = f"timeout {self.q.timeout:g} s waiting for KAOS DONE status={self.q.done}"

    def finished(self, t):
        """True when the run can stop: failed, done (and settled), or every expect seen."""
        self.check_within(t)
        if self.failure:
            return True
        if self.q.done is not None:
            return self.done_at is not None and self.cursor == len(self.q.expects)
        return self.all_expected_at is not None and t >= self.all_expected_at + self.wait()

    def wait(self):
        """How long a run without `done` goes on after its last expect. With `off` its end is QEMU's."""
        return OFF_GRACE if self.q.off else self.q.settle

    def deadline(self):
        """The next time at which something must have happened (seconds), or None."""
        times = [self.q.timeout]
        if self.cursor < len(self.q.expects) and self.q.expects[self.cursor].within is not None:
            times.append(self.q.expects[self.cursor].within)
        if self.q.done is None and self.all_expected_at is not None:
            times.append(self.all_expected_at + self.wait())
        return min(times)

    def end(self, t, exited, exited_at=None):
        """The verdict at the end of the run. `exited`: QEMU exited by itself."""
        if self.failure:
            return self.failure
        if self.cursor < len(self.q.expects):
            e = self.q.expects[self.cursor]
            if exited:
                return f"QEMU exited before expect {e.text!r}"
            return f"timeout {self.q.timeout:g} s waiting for expect {e.text!r}"
        if self.q.done is not None:
            if self.done_at is None:
                return f"no KAOS DONE status={self.q.done}" + (" (QEMU exited)" if exited else "")
            if not exited or exited_at is None or exited_at > self.done_at + SHUTDOWN_GRACE:
                return "no shutdown"
        if self.q.off and not exited:
            return "no shutdown"
        for (n, _, src), got in zip(self.q.counts, self.counts):
            if got != n:
                return f"count {src!r}: {got} lines, want {n}"
        return None


def replay(path, matcher):
    """A recorded console.log: `<ms> <text>` lines; `@exit <ms>` marks QEMU's own exit; `#`
    starts a comment line."""
    exited, exited_at, t = False, None, 0.0
    for raw in Path(path).read_text().splitlines():
        if raw.startswith("#"):
            continue
        if raw.startswith("@exit "):
            exited, exited_at = True, int(raw.split()[1]) / 1000
            t = exited_at
            break
        ms, _, text = raw.partition(" ")
        t = int(ms) / 1000
        if matcher.finished(t) and (matcher.failure or matcher.q.done is None):
            break
        matcher.line(t, text)
    if not exited and not matcher.failure:
        t = max(t, matcher.deadline())   # the run went on until something gave out
        matcher.check_within(t)
    return matcher.end(t, exited, exited_at)


def report(verdict, m, control, prog="qemu-run"):
    """Prints the verdict. A control with a reason that failed for another reason is an error
    (exit 2, no FAIL line), so it does not count as the control failing."""
    if (verdict is not None and control is not None and control.because is not None
            and not m.because_seen and not control.because.search(verdict)):
        print(f"{prog}: the control failed, but not because /{control.because_text}/: {verdict}",
              file=sys.stderr)
        for line in m.tail[-10:]:
            print(f"  | {line}", file=sys.stderr)
        return 2
    print("PASS" if verdict is None else f"FAIL {verdict}")
    if verdict is not None:
        for line in m.tail[-10:]:
            print(f"  | {line}")
    return 0 if verdict is None else 1
