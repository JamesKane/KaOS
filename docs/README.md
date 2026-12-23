<!-- SPDX-License-Identifier: BSD-2-Clause -->
# KaOS design documents

KaOS is a BeOS-workalike for 64-bit RISC-V. These documents come before the code
(Charter §6). Read them in this order:

| Document | Subject | Status |
|---|---|---|
| [00-charter.md](00-charter.md) | Why the project exists, its goals, scope, constraints and process | Accepted |
| [01-architecture.md](01-architecture.md) | The whole system: layers, components, key decisions (KD-n), the BeOS mapping | Accepted |
| [hld/](hld/README.md) | One high-level design per subsystem | Accepted |
| [lld/](lld/README.md) | Low-level designs, written when an HLD names one: the 18 for P1; P2's in batches | Accepted, as far as written |
| [hig/00-survey.md](hig/00-survey.md) | Desktop HIG survey: the classic guidelines, the evidence, and post-2012 practice. Research base for the P6 HIG and visual design (Charter §5.5). Notes in [hig/survey-notes/](hig/survey-notes/) | Draft 1 |
| [hig/01-hig.md](hig/01-hig.md) | KaOS Human Interface Guidelines: the normative rules (H-n.m) for programs and for the Interface Kit's defaults, traced to the survey's principles and the owner's decisions HIG-D1–D13 | Draft 1 |
| [hig/02-candidates.md](hig/02-candidates.md) | The P6 candidate visual designs: round 1, twelve themes over one fixed desktop structure; round 2, CDE/Motif and cassette futurism, with their source in [hig/prototypes/](hig/prototypes/) | Draft 1 |
| [hig/03-rice-survey.md](hig/03-rice-survey.md) | Desktop customisation survey: what rices, themes and restoration tools across Linux, Windows and macOS say about the HIG; proposals RS-1 to RS-9; notes in [hig/rice-notes/](hig/rice-notes/) | Draft 1 |

The kernel's base design is **Athanor draft 4**
(`../Athanor-workspace/Athanor-workspace/design/`, cited as `Ath-NN §n`). KaOS
implements it in C++ on RV64 and records every departure in
[HLD-02](hld/02-kernel.md).

## Document lifecycle

| Status | Meaning |
|---|---|
| **Draft n** | Being written. Anything may change |
| **Review** | Complete. Waiting for the owner's reading |
| **Accepted** | The owner has accepted it. A change needs a decision (KD-n) or a new version |
| **Superseded** | Replaced. The header names the replacement |

No code is written for a subsystem until its HLD is Accepted. Code that needs more
detail than an HLD gives waits for an LLD (Charter §6).

## Conventions

- **Identifiers.** `G-n` goals, `NG-n` non-goals and `C-n` constraints are in the
  charter. `KD-n` are KaOS architecture decisions, logged in
  [01-architecture.md](01-architecture.md) §10. `Q-n` are open questions, kept in the
  document that owns them. Athanor's own clauses keep their names: `K.n`, `R.n`, `A.n`,
  `D1`–`D18`, `Q1`–`Q37`.
- **Provenance tags.** `[Be]` taken from BeOS as the BeBook describes it. `[Ath]` taken
  from Athanor. `[New]` new to KaOS, with the research behind it cited. `[Haiku]`
  informed by Haiku's reimplementation (MIT), never copied without its licence.
- **MUST**, **SHOULD**, **MAY** have their RFC 2119 meanings.
- **Hardware facts** about the SpacemiT K1 and K3 come from
  `../chinese-wall/specs/spacemit-k{1,3}/` and keep that set's `[HW]`, `[POLICY]`,
  `[ABI]` and *(vendor)* tags when quoted.
- **Every file carries an SPDX line.** Documents use an HTML comment. Source files use
  their language's comment (C-6).
- Write plainly. Short sentences, tables for comparisons, one fact in one place, links
  instead of repeats.
