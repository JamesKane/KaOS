<!-- SPDX-License-Identifier: BSD-2-Clause -->
# 02 — Candidate visual designs

> **Status:** Draft 1 (2026-12-21).
> **Feeds from:** [00-survey.md](00-survey.md) §8 (dimensions and constraints) and [01-hig.md](01-hig.md) §19 (what P6 prototypes must test).
> **Canvases:** round 1, [KaOS candidate visual designs](https://claude.ai/artifact/2vuHU5JHrfg98v2839465H); round 2, [KaOS candidate visual designs, round 2](https://claude.ai/artifact/9zgD5eED31BvnbdE2Bb6EL) (both private to the owner until shared).
> **Source:** [prototypes/round1/](prototypes/round1/), [prototypes/round2/](prototypes/round2/).

## 1. Method

Round 1 draws twelve visual directions for P6 (Charter §5.5). Each one is a
**theme over one fixed structure**. Every board renders the same desktop from one
component, [`KDesktop.dc.html`](prototypes/round1/KDesktop.dc.html), and differs only in
theme data: colours, fonts, radii, bevels, shadows and the desk background. This is the
model KD-20 and HLD-07 set for the real system (appearance is theme data drawn by the
app_server and the Interface Kit), and it tests CP-23 and HIG-D5 directly: if a
direction can only be drawn by changing the structure, it fails.

The boards are mock-ups, not the running system. They test look and character, not
behaviour or timing. The charter's P6 still requires prototypes on the running system
and tests with users before the HIG and visual design are Accepted.

### 1.1 The scene

Every board shows the same scene, at 1280 × 800:

| Element | What it exercises |
|---|---|
| Tracker window, "Query: design", with attribute columns (Name, Size, Modified, Kind), a selected row, a persistent scroll bar with arrows and a status line | Dense pointer-sized lists (CP-6), signifiers at rest (CP-3), persistent scroll bars (CP-8), Tracker as a query browser |
| Appearance preferences: a tab view with grouped radio buttons, a density slider, accent swatches, a font field, check boxes, and **Save · Use · Cancel** | Spatial, task-grouped settings (CP-10, H-11), HIG-D7, check boxes not switches |
| An alert: "An item named “Proposal.txt” already exists", with **Keep both · Replace · Cancel** | The Amiga button order and the destructive moat (HIG-D3, HIG-D6, H-10), a titled alert (J-7) |
| Deskbar: clock, workspace, running programs | BeOS's Deskbar; the active program marked |
| Desktop icons: Home, Data, Trash | Icon style |
| Optional: Tracker's File menu open | Menu items, separators, dimmed items, printed shortcuts (CP-1, CP-2, CP-5) |

Active and inactive windows appear together, so each candidate shows its key-window
cue (CP-9).

### 1.2 The levers on every board

Each board's Tweaks switch the structural options the HIG makes user preferences, so a
candidate is judged in all of them (survey §8 constraints):

| Lever | Values | Decision |
|---|---|---|
| Chrome | Title bar, Tab | HIG-D2 |
| Menu bar | In each window, At the top of the screen | HIG-D1 |
| Density | Standard, Comfort | HIG-D4 |
| Scene | Alert, File menu open | — |

The on-demand menu strip (Q-07.10) is not drawn in round 1.

## 2. The candidates

| # | Candidate | Direction | Signature | Depth encoding | Type (body / titles) | Accent | Radius |
|---|---|---|---|---|---|---|---|
| 00 | Interim plain | The unthemed component: the P3 interim theme | None | Light bevel | Inter | #2f6fb3 | 4 |
| 01 | Graphite Amber | Restraint, Platinum lineage | Amber gadgets on graphite chrome | Crisp 1 px bevel | IBM Plex Sans | #f0a531 | 3 |
| 02 | Liquid Light | Material behaviour, not texture; Aqua's optimism | Gloss and light on what can be pressed; gel close gadget | Highlight above, soft shadow below | Lexend | #1f6fd1 | 9 |
| 03 | **Neon Noir** | **Cyberpunk retro-future** (the owner's request) | Night grid desk, magenta and cyan light, scan lines | Outer glow = actionable, inner glow = read-only | Chakra Petch / Share Tech Mono | #00f0ff | 0 |
| 04 | Workbench Revival | The Amiga light-source rule, modernised | Striped active title bar, hard drop shadows | Hard 2 px bevel: raised acts, recessed reads | Atkinson Hyperlegible | #ff8a1f | 0 |
| 05 | Letterpress | Paper and ink, editorial | Vermilion rule under the active title | Offset print shadow | Source Serif 4 / Fraunces | #b8321f | 0 |
| 06 | Instrument | Industrial equipment | Signal-orange gadgets, pill keys, dot-grid bench | Machined highlight and drop | Space Grotesk, upper-case titles | #ff5a1f | 6 (keys 14) |
| 07 | Solar Tab | The tab as signature | Teal tab over a sunset desk (opens in tab mode) | Soft highlight | Jost | #127a73 | 7 |
| 08 | Nocturne | Dark first | Warm lamp glow on the active window only | Light = focus; shadow = rest | Inter | #ffb45e | 8 |
| 09 | Riso Pop | Flat, but never vague | Thick ink outlines, offset shadows, halftone desk | Offset shadow | Archivo, upper-case titles | #ff48b0 | 10 |
| 10 | Daylight Aero | Frutiger Aero optimism, held to the contrast floor | Sky and hills, split-gloss chrome, gel gadgets | Gloss highlight | Nunito | #0a74c2 | 8 |
| 11 | Blueprint | Technical drawing | Gridded blue desk, mono upper-case titles | Drafted under-shadow | IBM Plex Sans / IBM Plex Mono | #ffb000 | 0 |
| 12 | Atomic | 1950s retro-future | Starburst desk, teal and coral, wide-tracked capitals | Soft highlight and drop | Josefin Sans | #c94f35 | 14 |

Every candidate keeps one depth vocabulary (CP-22): raised controls act, recessed fields
and group boxes read, pressed controls recess. They differ in how they draw it.

## 3. What round 1 has shown so far

| Finding | Source | Action |
|---|---|---|
| Group-box titles were struck through by the box's border | Owner's screenshot of 04 | Fixed in the shared component: titles sit on the panel colour |
| The alert had a dead band below its buttons | Same | Fixed: alerts size to their content |
| The Deskbar's "KaOS" mark in the accent colour lacked contrast on several themes | Same | Fixed: the Deskbar header takes the active title-bar colours |
| Window gadgets were blank boxes that did not say what they do: the flat anti-pattern the HIG exists to prevent | Owner | Fixed: Close, Minimise and Zoom carry glyphs at rest, in active and inactive windows, with a per-theme glyph ink (`gadgetink`); H-4.8 now requires it |
| 04's orange check and radio fills meet the contrast floor against fields, not panels | Review | Open: measure in the contrast audit |

## 4. Known risks

| Risk | Candidates | Check |
|---|---|---|
| Contrast of muted text and non-text elements (Q-HIG contrast floor) | 03, 04, 10 first; all | A contrast audit of every token pair the scene uses |
| Glow and translucency over busy desks | 02, 03, 10 | The contrast floor over the worst desk region (CP-20) |
| Upper-case, wide-tracked titles cost legibility and width | 03, 06, 09, 11, 12 | Title truncation at the comfort step |
| Period styles date quickly (survey §6) | 03, 09, 10, 12 | Hedonic rating again after a week |
| Thin or decorative faces at small sizes | 05, 12 | 11 px muted labels at standard density |

## 5. Next

1. Owner review on the canvas: keep, merge or drop each direction.
2. A contrast audit of the survivors' tokens (CP-20).
3. Narrow to three or four directions and draw the scenes round 1 leaves out: the
   on-demand menu strip (Q-07.10), a document window, a file panel, an icon set, cursors,
   and the dark and high-contrast variants.
4. Test on the running system once P3's desktop exists, on both axes the HIG requires:
   pragmatic (element-finding time, misclicks, keyboard completion) and hedonic
   (AttrakDiff stimulation and identification) (HIG §19).

## 6. Source files

| File | What it is |
|---|---|
| [`prototypes/round1/KDesktop.dc.html`](prototypes/round1/KDesktop.dc.html) | The shared desktop component: structure, scene and the theme-token defaults (the interim plain theme) |
| [`prototypes/round1/gen-candidates.py`](prototypes/round1/gen-candidates.py) | The theme table for the twelve candidates; generates the boards and the canvas index (`python3 gen-candidates.py OUTPUT_DIR`) |
| [`prototypes/round2/KDesktop.dc.html`](prototypes/round2/KDesktop.dc.html) | The round-1 component with the round-2 fonts added (Arimo, VT323, Michroma, Barlow, Barlow Semi Condensed); structure unchanged |
| [`prototypes/round2/gen-candidates.py`](prototypes/round2/gen-candidates.py) | The theme table for candidates 13 to 16; reuses round 1's board generator |
| [`prototypes/round2/gen-deskbar.py`](prototypes/round2/gen-deskbar.py) | Generates the HIG-D12 Deskbar board (`python3 gen-deskbar.py OUTPUT_FILE`) |

## 7. Round 2: CDE/Motif and cassette futurism

Round 2 draws two styles the customisation survey ([03-rice-survey.md](03-rice-survey.md))
found with real followings that round 1 had not tried, two variants of each. The method,
scene and levers are round 1's (§1): one component, theme data only.

| # | Candidate | Direction | Signature | Depth encoding | Type (body / titles) | Accent | Radius |
|---|---|---|---|---|---|---|---|
| 13 | CDE Workstation | CDE's default palette, Motif widgets | Plum active frame, lavender-grey surfaces, patterned backdrop, thick grab frame | Two-pixel Motif bevel on every control | Arimo (for Helvetica) | #b24d7a | 0 |
| 14 | CDE Desert | The same grammar in CDE's warm Desert palette | Teal active frame, sand surfaces, sienna accent, woven backdrop | Two-pixel Motif bevel | Arimo | #a8411f | 0 |
| 15 | Cassette Amber | Cassette futurism on the screen: amber-phosphor CRT | Inverse-video title bars, scan lines, curved-glass vignette | Double-ruled keys with glow = actionable; dark recess = read-only | Barlow Semi Condensed / IBM Plex Mono, upper-case titles | #ffb641 | 0 |
| 16 | Cassette Console | Cassette futurism as hardware | Putty plastic, smoked title bars with green fluorescent-display lettering, safety-orange gadgets | Chunky keys with travel | Barlow / Michroma, upper-case titles | #e8742a | 4 (keys 3) |

What each pair tests:

- **CDE/Motif** tests whether a strict, uniform bevel grammar can carry the whole
  identity, and how far it travels on colour alone (13 against 14). Its lineage is the
  Unix workstation, so a small following is no argument against it (03 §1, lineage).
  The CDE palettes are approximations, not taken from CDE's palette files.
- **Cassette futurism** tests character without gloss or translucency. 15 is the CRT
  itself; 16 is the hardware around it. Both keep a proportional interface face and
  confine monospace to titles and labels (03, the monospace-UI conflict).

The round-2 canvas also holds **HIG-D12: One Deskbar, three forms**, a board drawing the
Deskbar in its corner form, as a labelled taskbar and in its dock layout, with pinned
programs and the running, not-running and attention states (H-3.8, H-3.9).

Round-2 risks to check in the contrast audit: muted amber text on 15, the green title
text on 16's smoked bar, and the 16 px title gadgets against CDE's thick frames.
