<!-- SPDX-License-Identifier: BSD-2-Clause -->
# 01 — KaOS Human Interface Guidelines

> **Status:** Draft 1 (2026-12-21). **Owner:** the project lead.
> **Feeds from:** [00-survey.md](00-survey.md). **Next:** the 12 candidate visual designs (P6, [Charter §5.5](../00-charter.md#55-visual-design-and-the-human-interface-guidelines)).

KaOS is a BeOS workalike for 64-bit RISC-V. These guidelines say how a KaOS program looks and behaves on the desktop. They keep the desktop conventions that came before tabletisation, and they make character, material and identity part of the design, not decoration added later. The research behind them is the [HIG survey](00-survey.md). This document gives the rules and a one-line reason for each. The evidence is in the survey.

## 1. Purpose, audience and how to read the rules

### 1.1 Audience

| Reader | Uses this document to |
|---|---|
| Application developers | Build programs that behave like every other KaOS program |
| Interface Kit and app_server developers | Set the defaults. The toolkit's defaults *are* the HIG in practice ([survey §1](00-survey.md#1-the-classic-canon-one-core-three-disputes), Winograd), so most rules here are written so that the Kit enforces them |
| P6 designers | Know what the 12 candidate visual designs must keep fixed and what they may vary (§15, §19) |

### 1.2 Scope

In scope: the desktop (Tracker, Deskbar, workspaces, replicants), windows, menus, keyboard, pointer, controls, layout, alerts, preferences, documents, feedback, text, themes, scripting, accessibility and search.

Out of scope: the 12 candidate visual designs (P6), exact pixel values not yet settled (marked **P6**), and the APIs themselves ([HLD-07](../hld/07-graphics.md), [HLD-11](../hld/11-api-and-kits.md)). Until P6 the desktop uses the plain interim theme (KD-20).

### 1.3 How to read a rule

Every normative rule has this form:

> **H-5.1** Every command MUST appear in a menu of the menu bar. *Why:* menus are the one place a user can browse everything a program does. (CP-1) [Be] [Mac] [Amiga] **Kit**

| Part | Meaning |
|---|---|
| `H-s.n` | Rule ID: section *s*, rule *n*. IDs are stable; a withdrawn rule keeps its number, marked *withdrawn* |
| **MUST**, **SHOULD**, **MAY** | RFC 2119 meanings. MUST NOT and SHOULD NOT likewise |
| *Why* | One line of reasoning. The evidence is in the survey, linked once per section |
| `(…)` | Trace: the candidate principle (CP-n, [survey §7](00-survey.md#7-candidate-hig-principles)), owner decision (HIG-Dn, [survey §9](00-survey.md#owner-decisions-2026-12-21)), architecture decision (KD-n, [01 §10](../01-architecture.md#10-architecture-decisions)) or HLD decision it implements |
| `[…]` | Provenance tags (below) |
| **Kit** | The Interface Kit or the app_server does this by default. A program complies by doing nothing; departing takes deliberate work, and is a bug |
| **P6** | A value or form not yet fixed. P6 prototyping and user tests set it. Reference values from other guides are given |
| *Candidate* | Not yet adopted. It follows an open question and is written so that it can be adopted or dropped without renumbering |

### 1.4 Provenance tags

The tags of the [document conventions](../README.md#conventions) apply, with two added for this document:

| Tag | Meaning |
|---|---|
| `[Be]` | From BeOS: the BeBook, Be Newsletter 1-51 and BeOS behaviour |
| `[Haiku]` | From Haiku's draft HIG, user guide or code (MIT), never copied without its licence |
| `[Mac]` | **Added here.** From Apple's 1992 *Macintosh HIG* or the 2008 Aqua HIG |
| `[Amiga]` | **Added here.** From Commodore's 1991 *Amiga User Interface Style Guide*; page numbers are the guide's |
| `[New]` | New to KaOS, or taken from another source (the Windows 7 UX guide, GNOME 2, published research). The *why* names the source |

### 1.5 Where the classic guides disagree

The owner's rule ([survey §9](00-survey.md#owner-decisions-2026-12-21)): **where the Amiga and another classic convention disagree, KaOS takes the Amiga's, unless an owner decision says otherwise.** The exceptions are HIG-D8 (mouse buttons), HIG-D9 (shortcut letters), HIG-D10 (menu names and Edit order) and HIG-D11 (window positions): where a convention is shared by BeOS, the Mac and Windows alike, muscle memory outweighs the tie-break. This draft applies the rule wherever the 1991 guide states a convention; the remaining judgements are listed for review in §20.3.

## 2. Principles

These eleven principles summarise the rules. They are not themselves normative; the rules in §3–§18 are.

| # | Principle | What it means | From |
|---|---|---|---|
| **HP-1** | **The user owns the presentation** | The user chooses the theme, fonts, density, menu placement and chrome form, for every program, and programs adapt. Vendors do not get to opt out | KD-22, HIG-D1, D2, D4, D5; Amiga "Power to the User" |
| **HP-2** | **Every command is in a menu** | The menu bar is the complete, browsable inventory. Toolbars, context menus, shortcuts, gestures, palettes and scripts are faster routes to the same commands, never the only route | CP-1, CP-4 |
| **HP-3** | **Signifiers at rest** | Anything the user can act on looks actionable before the pointer reaches it. Dense layouts need stronger signifiers, not fewer | CP-3, CP-22 |
| **HP-4** | **Perceived stability** | Things stay where the user left them: menus do not reorder, unavailable items dim rather than vanish, windows reopen where they were, content scrolls but the interface does not | CP-5, CP-8 |
| **HP-5** | **Pointer first, keyboard complete, touch tolerated** | Sized for a mouse; everything reachable from the keyboard; touch helped by invisible tolerance, never by finger-sized layout | CP-6, CP-14 |
| **HP-6** | **Show the expert path inside the novice path** | Shortcuts are printed in menus; search shows where a command lives; the user rehearses the fast route by using the slow one | CP-2 |
| **HP-7** | **Spatial and task-grouped** | Settings, folders and tools are places with a fixed layout the user can learn, not lists to drill down through | CP-10, CP-24 |
| **HP-8** | **Character with meaning** | The desktop has an identity. Material, light and depth say something (layer, focus, state, affordance); they are not applied everywhere for their own sake | CP-21, CP-22 |
| **HP-9** | **Layers over replacements** | New fast paths (search, palettes, autosave) are added on top of the visible ones, never instead of them | CP-17, CP-18, CP-19 |
| **HP-10** | **Forgiveness** | Cancel truly reverts, Undo is deep, work is never lost, and nothing the user did not cause can take their keystrokes | CP-11, CP-12, CP-17, CP-28 |
| **HP-11** | **Restraint in choices** | A preference must earn its place. Make the decision unless users split roughly evenly | CP-30 |

## 3. The desktop

The desktop is BeOS's: Tracker, the Deskbar, workspaces and replicants (Charter G-1). This section keeps their behaviour and adds what the survey found missing.

### 3.1 Tracker

- **H-3.1** Tracker MUST open each folder in its own window and remember that window's position, size, view and column layout per folder. *Why:* spatial memory is what turns a novice into an expert; Haiku's single-window mode loses it. (CP-5) [Be] [Haiku]
- **H-3.2** Tracker MAY offer single-window browsing as a user option. It MUST NOT be the default. (CP-30) [Haiku]
- **H-3.3** Tracker MUST show file attributes as columns the user can add, remove, reorder, sort on (with Shift-click for a secondary key) and edit in place. *Why:* attributes are BeOS's database; columns make them visible. [Be] [Haiku]
- **H-3.4** Find… MUST be reachable from the Deskbar, from every Tracker window and from the desktop. Its results MUST be ordinary Tracker windows, and they MUST be live. A saved query MUST be a document that runs again when opened. (CP-18) [Be] [Haiku]
- **H-3.5** The query window MUST offer a by-name search, an attribute builder (rows joined by AND/OR) and a formula view that shows the query string the builder made. *Why:* the builder teaches the formula. (CP-2) [Haiku]
- **H-3.6** Type-ahead in a Tracker window SHOULD match name prefix, then substring, then attributes. [Haiku]
- **H-3.7** The desktop MUST be a Tracker window that holds icons. *Why:* GNOME's removal of desktop icons is among the affordances its users restore. [Be] [New]

### 3.2 Deskbar

- **H-3.8** The Deskbar MUST be movable to any screen corner or along any edge (top, bottom, left or right), by dragging and by a setting, and MUST be able to fold to a strip that full-screen windows do not cover. Along an edge it MUST offer two layouts of the same Deskbar: a taskbar (one labelled entry per program) and a dock layout (larger icons, centred). The dock layout MUST be available on the bottom, left and right edges; on a side edge its entries stack vertically and keep their labels at rest. KaOS MUST NOT provide a separate dock beside it (HIG-D12). *Why:* frequent direct manipulation stays; Windows 11 lost and regained this. (CP-19) [Haiku]
- **H-3.9** The Deskbar's application list MUST show each running program and, on demand, its windows, with text labels in every form and layout; an icon-only form MUST NOT be offered. The user MUST be able to pin programs to the list, in an order they choose, and launch a pinned program with one click; running programs not pinned follow after a separator. A running entry MUST differ from a pinned one that is not running by more than a dot (for example an edge bar, label weight and a window count). It MUST accept a dropped file on a program's entry and offer it to that program. *Why:* Microsoft removed both and restored both. (CP-19) [Be] [New]
- **H-3.10** The Deskbar menu MUST be a folder the user can edit by dragging files and queries into it. [Haiku]
- **H-3.11** A program SHOULD put an item on the Deskbar shelf only for information that changes often or a function used several times a session, and SHOULD NOT add more than one. Anything on the shelf MUST also be reachable from the program's own window or menus. (CP-4) [Haiku]
- **H-3.11a** Status items MUST live on the Deskbar shelf, or in the status state of the on-demand strip if that form is adopted (Q-07.10). They MUST NOT share a strip with a program's menus at the same moment, and the always-visible global menu bar (HIG-D1) MUST NOT carry third-party status items. The shelf MUST have a capacity the user sets; items beyond it MUST go to a visible overflow control and never vanish. The user MUST be able to reorder and hide shelf items by dragging. *Why:* macOS users pay for tools (Bartender, Ice) because status icons crowd out program menus ([03](03-rice-survey.md) RS-4). [New]

### 3.3 Workspaces

- **H-3.12** KaOS MUST provide up to 32 workspaces, each with its own screen mode and desktop backdrop. A window MAY live on several workspaces or on all. [Be]
- **H-3.13** Switching workspace MUST be possible from the Deskbar, from the keyboard (System modifier plus a function key or arrow, §6) and by clicking in the Workspaces replicant. Moving a window to another workspace MUST be possible from its window menu (§4.4). (CP-1) [Be] [Haiku]
- **H-3.14** *Candidate.* A workspace MAY carry its own theme, scale and density step, as an Amiga screen carried its own palette, resolution and fonts. (CP-27, HIG-D4, HIG-D5) [Amiga]
- **H-3.15** *Candidate.* The user SHOULD be able to name the workspace or display a program opens on, and the program MUST NOT override that choice. Exclusive full-screen mode MUST be reserved for programs with a real need (games, video, presentation). (CP-27) [Amiga]

### 3.4 Replicants

- **H-3.16** A replicant MUST be an extra route, never the primary or only way to reach a function. [Haiku]
- **H-3.17** A replicant MUST work without its dragger's menu, since the user may hide draggers. It SHOULD have a visible frame and SHOULD NOT animate or use bright colours at rest. [Haiku]
- **H-3.18** A replicant runs in its own team (HLD-11-D8). Its size MUST follow the system font (§9), not fixed pixels. **Kit** [New]

### 3.5 Drag and drop

- **H-3.19** Every drag MUST give feedback at each stage: when picked up, when over a target that will accept it, when over one that will not, and on drop. [Be]
- **H-3.20** A drag with the secondary button SHOULD end in a menu of the possible actions (Move here, Copy here, Create link here, Cancel). [Haiku]
- **H-3.21** Hovering a drag over a folder SHOULD open its contents as a menu, so a drop can reach a nested folder. [Haiku]
- **H-3.22** Every drag-and-drop action MUST also be available as a menu command. *Why:* dragging is a fast route, not the inventory. (CP-1) [New]

## 4. Windows

Window looks, feels, focus and chrome belong to the app_server ([HLD-07 §4.6](../hld/07-graphics.md#46-the-app_server-compositor-and-window-manager)). Most rules here are therefore **Kit** rules; the rest are for programs.

### 4.1 Looks and feels

The BeBook's looks and feels keep their meaning. Programs choose them by purpose:

| Window | Look | Feel | Note |
|---|---|---|---|
| Document | `B_DOCUMENT_WINDOW_LOOK` | normal | Resizable; zooms to fit content |
| General program window | `B_TITLED_WINDOW_LOOK` | normal | |
| Tool palette | `B_FLOATING_WINDOW_LOOK` | floating subset or app | Visible only while its program or subset is in front |
| Alert, dialog | `B_MODAL_WINDOW_LOOK` with a title (H-10.12) | modal subset (one document) or modal app | Never modal-all except H-4.2 |
| Splash, special surfaces | `B_NO_BORDER_WINDOW_LOOK` | normal | Never for a window the user must move |

- **H-4.1** A program MUST choose a window's look and feel by the table above. [Be] [Haiku]
- **H-4.2** Modal-all MUST be used only for system-critical decisions such as shutdown. Floating-all MUST be used only for system monitors. [Haiku]
- **H-4.3** A program SHOULD scope a modal window to the smallest set of windows it concerns: the document's subset before the whole program. *Why:* BeOS's subset feels let a document alert block only its document. [Be] [Mac]
- **H-4.4** Windows MUST be modeless unless modelessness could lose the user's data. *Why:* "modal requesters confine the user's movements". (CP-12) [Be] [Haiku] [Amiga]

### 4.2 Chrome

- **H-4.5** The app_server MUST draw all window chrome. Programs MUST NOT draw their own decorations or put controls in the title area. The title area holds the title and the window controls only. *Why:* client-side decorations lose the drag area and the title, and cannot follow the user's theme. (CP-9, HLD-07-D7) [Mac] [Be] **Kit**
- **H-4.6** The chrome form, a full-width title bar or a BeOS-style tab, is the user's choice, globally or per program. Every look MUST exist in both forms, and tab sliding and Stack & Tile MUST work with both. Programs MUST NOT depend on the form. (HIG-D2, HLD-07-D14, KD-22) [Be] **Kit**
- **H-4.7** Every window that has a title MUST show it. A program's main window title SHOULD include the program's name; a new document is "Untitled" plus a number; a window opened from a menu item takes the item's label without the ellipsis. [Haiku]
- **H-4.8** Chrome MUST offer Close and Zoom as visible controls. Whether minimise and depth (send to back) are also visible controls is **P6**; they MUST at least be in the window menu (H-4.15). Every window control MUST show its action at rest by a glyph (Close a cross, Zoom a framed box, Minimise a bar), in active and inactive windows alike. A blank box, a dot, or colour alone (the Mac's traffic lights, whose glyphs appear only on hover) MUST NOT stand in for it, and each control MUST also have a tooltip and an accessible name. *Why:* the Amiga had close, depth and zoom gadgets; BeOS minimised by double-clicking the tab, which has no signifier. (CP-3) [Amiga] [Be]
- **H-4.9** The active window MUST differ from inactive windows by more than hue: at least two of title contrast, control colour, shadow depth or chrome material. It MUST remain clear in every theme and in grey-scale. *Why:* Apple weakened the cue in 2025 and strengthened it again in 2026. (CP-9, CP-20) [New] **Kit**

### 4.3 Geometry, size and placement

- **H-4.10** For pointer input, the hit area of every chrome part MUST equal its visible shape: resize edges and corners are where they appear, and a corner radius MUST NOT move the resize target outside the visible window. *Why:* Tahoe's rounder corners put about 75% of the resize target outside the window. (CP-7) [New] **Kit**
- **H-4.11** A resizable window MUST be resizable from every visible edge and corner. A program MUST NOT restrict resizing without reason. [Haiku] [Amiga] **Kit**
- **H-4.12** A window's initial size SHOULD be the smallest that shows all its controls, and that size SHOULD be its minimum. Zoom MUST go to the most sensible size for the content (an image viewer fits the image), without covering the Deskbar unless the user holds Shift. [Be] [Haiku]
- **H-4.13** New document windows MUST cascade from the last one by the title height. A lone window opens centred or slightly above centre. [Haiku] [Amiga] **Kit**
- **H-4.14** A program MUST reopen a window where the user last left it within the session. It MUST also keep that position and size across sessions, without being asked. If a saved position falls outside the current displays, the window MUST be moved onto the nearest display and then scaled to fit. *Why:* a spatial desktop is consistent: Tracker's folder windows already remember their places (H-3.1), and every window should too. The Amiga's save-only persistence (pp. 40–41) is not adopted (HIG-D11). (CP-5) [Be] [Haiku] [Mac]

### 4.4 The window menu

- **H-4.15** Secondary-clicking a window's title bar or tab MUST open a window menu listing Minimise, Zoom, Send to back, Move to workspace ▸, Stack with ▸, Tile ▸ and Close, each with its shortcut printed. *Why:* window management in BeOS was gestures (shift-drag, Option-drag) with no menu; every command belongs in a menu. (CP-1, CP-2) [New] **Kit**
- **H-4.16** A program with several document windows SHOULD have a Window menu (§5.3). [Mac]

### 4.5 Focus

- **H-4.17** Focus MUST follow clicks by default. Focus-follows-mouse MAY be offered as a user option. [Be]
- **H-4.18** The first click in an inactive window MUST only activate it; it is not passed to the content. Only monitors, the Deskbar and similar helpers MAY accept the first click, and never for a destructive control. *Why:* activating a window must never alter work (Amiga p. 39). [Be] [Haiku] [Amiga] [Mac] **Kit**
- **H-4.19** A window MUST take focus only by the user's action or at the request of the program that already has focus. A window opened by a program in the background MUST appear without focus and MUST mark its program's Deskbar entry for attention. (CP-28, HLD-07 §4.6) [Be] [Amiga] **Kit**

### 4.6 Stacking and tiling

- **H-4.20** Overlapping windows MUST be the default. Stack & Tile MUST be available beside them, through both a drag gesture and the window menu. The window menu's Tile ▸ MUST offer halves, thirds and quarters of the screen. Dragging a window to a screen edge or corner SHOULD offer the same presets, with a visible preview before release; the user MAY turn this off, and the edge the Deskbar occupies is excluded. A program MUST NOT assume it is tiled or that it is not. *Why:* tiling helps some tasks; overlapping wins where windows must be manipulated. (CP-24) [Haiku] **Kit**

### 4.7 Responsiveness

- **H-4.21** A window's thread MUST never block on slow work. Long work runs in another thread, so the window redraws and answers input within one frame. *Why:* responsiveness is BeOS's reputation and Charter G-4. [Be] [Haiku]

### 4.8 Toolbars

- **H-4.22** Every toolbar item MUST also be a menu command. Toolbar buttons MUST have visible bounds at rest and SHOULD show text labels by default. Toolbars MUST NOT scroll and SHOULD NOT exist for looks alone. (CP-1, CP-3) [Mac] [Haiku]
- **H-4.23** Toolbars SHOULD be customisable by the user. [Mac]

## 5. Menus

### 5.1 Placement

Menu placement is a user preference (HIG-D1, KD-22). The same `BMenuBar` draws inside the window (BeOS) or hands its model to the app_server's global bar at the screen's top edge (Mac) ([HLD-07 §4.6](../hld/07-graphics.md#46-the-app_server-compositor-and-window-manager)).

- **H-5.1** Every command MUST appear in a menu of the menu bar, including every command in a toolbar, a context menu, a drag, a gesture or a shortcut. *Why:* the menu bar is the one place the user can browse everything a program does. (CP-1) [Be] [Mac] [Amiga]
- **H-5.2** Every window that has commands MUST have a menu bar. A program MUST NOT replace it with a hamburger button, an overflow menu, a menu field or a gesture. (CP-4) [Haiku] [New]
- **H-5.3** A program MUST NOT depend on where its menu bar is drawn. It MUST NOT draw into the global bar, measure its own menu bar for layout, or hide it. (HIG-D1, HLD-07-D13) [New] **Kit**
- **H-5.4** Menu shortcuts, menu search (§18) and keyboard access to menus MUST work the same in every placement. (CP-2, CP-14) [New] **Kit**
- **H-5.5** Alerts and dialogs SHOULD NOT have menu bars. [New] (Windows 7)

> **Experimental, not normative: the on-demand global bar.** A third form, the Amiga's, would be one strip at the screen edge that shows status (the screen's title, the time, system state) and switches to the focused program's menus while a key is held. On the Amiga this saved no space: the strip was always there, and the button only switched what it showed, so status and menus could share it without being confused. It keeps the screen-edge target, but menus the user cannot see until summoned hide the command inventory (CP-1). The always-visible Mac-style bar may simply work better. Its adoption is open ([Q-07.10](../hld/07-graphics.md#10-open-questions), §20). If it is prototyped it MUST: be summoned by a held key, never a mouse button (HIG-D8); offer sticky menus and menus at the pointer as options (MagicMenu); and never stop other programs drawing. The prototypes MUST measure, against the always-visible global bar and the per-window bar:
>
> | Measure | Why |
> |---|---|
> | Time to a known command, for experienced users | Fitts favours the edge; the hold adds a step |
> | Discovery of an unknown command, for new users | A hidden bar hides the inventory (CP-1); hidden navigation halved use in NN/g's study |
> | Shortcut learning over sessions | Grossman et al. found hotkey use rose when menus cost more; a hidden bar might teach shortcuts, or only slow users |
> | Errors: wrong menu, accidental summon, keys swallowed by the summon key | The summon key must not collide with typing |
> | Hedonic quality (AttrakDiff) | A calm status strip that only shows menus on request is part of the case for it |
> | Which key summons it, and whether hold or toggle wins | MagicMenu's users chose sticky menus |

### 5.2 Standard menus and their order

The standard set merges BeOS/Haiku and Aqua with the Amiga's order. Where they disagree the Amiga's order wins, except for names and the Edit order (HIG-D10): the document menu is first and named **File**, holding About and Quit as BeOS's File menus did; **Settings** sits second from the right; the optional **User** menu is at the far right. Rarely used menus go in the middle, because "the user can most easily access the outside menus" (Amiga p. 75).

| Position | Menu | Present when | Source |
|---|---|---|---|
| 1 | **File** | Always. A program without documents still has About and Quit here | [Be] [Mac] (HIG-D10) |
| 2 | **Edit** | The program edits anything, including text fields | [Amiga] [Mac] [Haiku] |
| 3 | **Search** | The program can find within content | [Haiku] |
| 4 | **View** | The program has display options (zoom, columns, toolbar) | [Mac] |
| 5… | Program-specific menus (Format, Image, Go…) | As needed | [Mac] |
| … | **Window** | Several document windows | [Mac] |
| … | **Macros** | *Candidate* (§16) | [Amiga] |
| second from right | **Settings** | The program has settings | [Amiga] |
| right | **Help** | Always | [Mac] [Haiku] |
| far right | **User** | *Candidate* (§16): the user's own commands | [Amiga] |

- **H-5.6** A program MUST use the standard menus above, in that order, for the functions they cover, and MUST NOT rename them. It MUST omit a standard menu that would be empty, except File and Help. (CP-5) [Amiga] [Mac]
- **H-5.7** A program MUST put the standard items below in the order shown, omitting those it does not support. Separators (—) mark groups. [Amiga] [Haiku] [Mac]

| Menu | Items, in order |
|---|---|
| **File** | New · Open… · Open recent ▸ · — · Save · Save as… · Save a copy… · Revert ▸ (Last saved, Browse versions…) · Import… · Export… · — · Print… · Page setup… · — · Close · — · About *Program*… · — · Quit |
| **Edit** | Undo *action* · Redo *action* · — · Cut · Copy · Paste · Delete · — · Select all |
| **Search** | Find… · Find again · Find previous · Replace… · Use selection for find |
| **View** | Zoom in · Zoom out · Actual size · — · Show/hide toolbar · Customise toolbar… · — · *view options* |
| **Window** | Minimise · Zoom · — · *program window commands* · — · Bring all to front · — · *open documents* |
| **Settings** | *Options for this session* · — · Settings… · Save settings · Save settings as… · Load settings… |
| **Help** | *Search field* (§18) · *Program* manual · — · *program help items* · — · Go to website |

Notes on the table:

- File follows the Amiga's order (Save, Save as, Print, then Close, About, Quit), with CP-17's Save a copy and Revert, and Haiku's Import and Export (Export is for lossy conversion only). Page setup… is the Amiga's Print as… under its common name.
- Edit puts Undo and Redo first, as BeOS, Haiku, the Mac and Windows do, then the clipboard commands and Delete (HIG-D10). Undo and Redo name the action ("Undo typing") [Haiku] [Mac].
- Find sits in its own Search menu, as in Haiku, which keeps Edit within the Amiga's dozen-item limit.
- Settings follows the Amiga (pp. 84–85): options chosen in this menu apply for the session; Save settings keeps them (§11.4).

### 5.3 Menu items

- **H-5.8** An item that needs more input before it acts (opens a window, a panel or a requester) MUST end with an ellipsis, drawn as the single Unicode character. Items that act at once, and About-style windows that only show information, MUST NOT. [Mac] [Haiku] [Amiga] **Kit**
- **H-5.9** A toggle MUST be shown with a check mark beside a constant label, never by changing the label ("Show grid", not "Show grid"/"Hide grid"). More than two states MUST be listed as items with one marked. A toggle MUST NOT be an on/off submenu. (CP-5) [Haiku] [Amiga] [New]
- **H-5.10** An item that cannot act now MUST be dimmed, not removed. A menu title MUST never be dimmed, even when every item is. Menus MUST NOT reorder, hide or add items by usage. *Why:* "Never allow the user to select something that does nothing"; a stable menu is learnable. (CP-5) [Mac] [Amiga] **Kit**
- **H-5.11** Item labels MUST NOT change, except Undo, Redo and Paste, which name what they act on. [Haiku] [Mac]
- **H-5.12** A menu SHOULD hold about a dozen items or fewer. A submenu SHOULD hold about six or fewer and MUST NOT nest more than one level; a larger submenu becomes a menu. Large variable sets (fonts, colours) belong in a panel, not a menu. Menus MUST NOT scroll, except lists of the user's own things (Open recent, Window). [Amiga] [Haiku] [Mac]
- **H-5.13** Items SHOULD be grouped by function with separators, the frequent ones at the top. Dangerous items (Delete, Format) MUST be separated from frequent ones. [Amiga]
- **H-5.14** Action items MUST be labelled with verbs ("Print", not "Printer"), in one to three words, and MUST NOT repeat the menu title. [Amiga]
- **H-5.15** Menu items SHOULD NOT carry icons, except where the icon is the content (a list of documents, programs or workspaces). *Why:* Tahoe's icon on every item was reverted within nine months. [Mac] [New]
- **H-5.16** Shortcuts MUST be printed in the right margin and check marks in the left. [Be] **Kit**
- **H-5.17** Every menu and item MUST have a trigger letter, unique at its level, shown whenever the keyboard is driving the menu. [Be] [New] (Windows 7) **Kit**
- **H-5.18** Menus MUST be sticky: a click opens a menu and leaves it open; press, drag and release also works. An open menu MUST NOT stop other programs drawing. [Haiku] [Amiga] (MagicMenu) **Kit**

### 5.4 Context menus

- **H-5.19** The secondary button MUST open the context menu of the object under the pointer. The primary button MUST NOT open a context menu. (HIG-D8, KD-22) [Be] [Haiku]
- **H-5.20** Every command in a context menu MUST also be in the menu bar. (CP-1) [Mac] [New] (Windows 7)
- **H-5.21** A context menu MAY omit commands that do not apply to its object, but MUST keep sets whole (Cut, Copy and Paste together). It SHOULD put the primary action first, then clipboard commands, then Delete and Rename, then Info last. [New] (Windows 7)
- **H-5.22** Context menus MUST print shortcuts as menu-bar menus do. *Why:* every menu is a place to learn the fast route. (CP-2) [New]
- **H-5.23** The keyboard MUST be able to open the context menu of the focused object (§6.2). (CP-14) [New] **Kit**

## 6. Keyboard

### 6.1 Modifiers

KaOS keeps BeOS's modifier model and adds the Amiga's split between system and program keys.

| Modifier | Role | Owner |
|---|---|---|
| **Command** | Program shortcuts. On PC keyboards it is Alt by default, as in BeOS | Programs |
| **Control** | Control characters. Never a program shortcut, so terminals keep Ctrl-C | The text being typed |
| **Option** | Alternative characters; with Command, a variant of a shortcut | Programs (with Command) |
| **Shift** | Extends or reverses a shortcut or a movement | Programs |
| **System** | The system and the window manager: workspaces, window commands, alert buttons, program switching | The system only |

- **H-6.1** Programs MUST use Command for shortcuts and MUST NOT use Control as a shortcut modifier, except a terminal passing control characters through. (CP-15) [Be]
- **H-6.2** The System modifier MUST be reserved for the system. The app_server consumes it, and programs MUST NOT bind it. Which physical key it is (Super, Ctrl+Alt, or one side of the keyboard) is open (§20). (CP-15) [Amiga] **Kit**
- **H-6.3** Option with Command SHOULD give a close variant of the plain shortcut. Shift SHOULD extend or reverse it. A Shift combination MUST NOT be the only way to do anything. [Haiku] [Amiga]

### 6.2 Standard shortcuts

- **H-6.4** A program MUST NOT give a standard shortcut a different meaning. A program that lacks the standard function SHOULD leave its shortcut unused. [Haiku] [Mac]
- **H-6.5** Shortcuts SHOULD be kept for frequent commands. A shortcut MUST NOT be the only way to do anything. (CP-1) [New] (Windows 7)
- **H-6.6** The letters of the standard shortcuts MUST be the same in every locale and keyboard layout, and MUST be set by the system, never by each program. *Why:* localised letters break muscle memory, documentation and switching layouts; the Amiga's localised shortcuts (p. 147) are not adopted (HIG-D9). [New] (Windows 7) **Kit**

| Command | Keys | Source |
|---|---|---|
| New | Command+N | [Amiga] [Haiku] |
| Open… | Command+O | [Amiga] [Haiku] |
| Save | Command+S | [Amiga] [Haiku] |
| Save as… | Command+Shift+S | [Haiku] [Mac] (HIG-D9) |
| Print… | Command+P | [Amiga] [Haiku] |
| Close | Command+W | [Haiku] [Mac] |
| Quit | Command+Q | [Amiga] [Haiku] |
| Cut, Copy, Paste | Command+X, C, V | [Amiga] [Haiku] |
| Undo | Command+Z | [Amiga] [Haiku] |
| Redo | Command+Shift+Z | [Haiku] [Mac] |
| Select all | Command+A | [Be] [Haiku] [Mac] (HIG-D9) |
| Find…, Find again | Command+F, Command+G | [Haiku] [Mac] |
| Find previous | Command+Shift+G | [Mac] |
| Replace… | Command+Option+F | [Haiku] |
| Settings… | Command+, (comma) | [Haiku] [Mac] |
| Bold, Italic, Underline | Command+B, I, U | [Haiku] [Mac] |
| Help search (§18) | Command+? | [Mac] |
| Enter the menu bar | Command+Esc, or the Menu key | [Be] |
| Context menu of the focused object | Shift+Menu key, or Command+Shift+Esc | [New] |
| Next/previous control | Tab, Shift+Tab | [Haiku] [Amiga] |
| Cancel in a dialog | Esc | HIG-D6 |
| Outer dialog buttons | System+*letter*, System+*letter* (§10.3) | HIG-D6 [Amiga] |
| Minimise, Zoom | System+M, System+Z | [Haiku] (Ctrl+Alt+M, Z) |
| Switch program | System+Tab | [New] |
| Workspace *n*; previous workspace | System+F*n*; System+\` | [Haiku] (Alt+F*n*) |
| Workspace by direction, carrying the active window | System+arrows; System+Shift+arrows | [Haiku] (Ctrl+Alt) |

### 6.3 Keyboard navigation

- **H-6.7** Every control MUST be reachable with Tab and Shift+Tab, in reading order, cycling through all stops in both directions. A radio group is one stop, with arrows inside it. (CP-14) [New] (Windows 7) [Amiga] **Kit**
- **H-6.8** The focused control MUST always show a focus ring. No theme may remove it. (CP-14, CP-3) [Be] **Kit**
- **H-6.9** Moving focus MUST NOT change a control's value or raise an error. A focused control MUST NOT be disabled. [New] (Windows 7)
- **H-6.10** Every control in a window SHOULD have an underlined access key, unique in the window, shown when the keyboard is in use, except the outer dialog buttons, which have System keys, and a destructive alternative, which has none (§10). A window SHOULD need no more than about twenty. [Amiga] [New] (Windows 7)
- **H-6.11** A key that activates a control MUST act on key-down and show the same pressed feedback as a click. [Amiga] **Kit**
- **H-6.12** Command+Esc (or the Menu key) MUST enter the menu bar, with arrows and trigger letters reaching every item. (CP-14) [Be] **Kit**
- **H-6.13** The system SHOULD let the keyboard move the pointer and press its buttons (System plus arrows and two click keys), so the whole interface is reachable even where a program gave no key. [Amiga]

### 6.4 Rebinding

- **H-6.14** Function keys belong to the user. Programs SHOULD NOT bind them by default; a program that does MUST let the user rebind them. The system uses them only with the System modifier. (CP-29) [Amiga]
- **H-6.15** The user SHOULD be able to bind any menu command of any program to a key, through a per-program key table that the Kit keeps. *Candidate* pending the 90% test (CP-29, CP-30). [Amiga] **Kit**

## 7. Pointer, scrolling and touch

### 7.1 Buttons

| Button | Role |
|---|---|
| Primary | Select, activate, drag, double-click to open |
| Secondary | Context menus (§5.4); a secondary drag ends in an action menu (H-3.20) |
| Middle (usually the wheel press) | Scrolling: middle-drag pans; a press MAY toggle autoscroll |
| Wheel | Scrolling, with modifiers (H-7.6) |

- **H-7.1** The buttons MUST keep the roles above. The middle button MUST NOT paste, close or open anything. (HIG-D8, KD-22) [Be] [Haiku]
- **H-7.2** Programs MUST rely only on single click, primary double-click, secondary click and primary drag. They MUST NOT require click-and-a-half, non-primary multi-click, four or more clicks, or chords of buttons and modifiers. [Haiku]
- **H-7.3** A click MUST act on release, so that moving off a control before releasing cancels it. [Amiga] **Kit**
- **H-7.4** Hover MUST NOT be the only way to reveal a control or a command. Tooltips MAY add to a visible label; they MUST NOT replace it. (CP-3, CP-4) [New]

### 7.2 Scrolling

- **H-7.5** Scroll bars MUST be visible at rest whenever content can scroll. Overlay scroll bars that appear only on movement MUST NOT be the default, and no theme may make them so. (CP-8) [New] **Kit**
- **H-7.6** The wheel MUST scroll. With Option it SHOULD scroll by a page, with Command zoom, and with Control change the text size. Over a Deskbar status item that shows a value (volume, brightness), the wheel SHOULD adjust that value, with the same modifiers. The middle button gains no new role (H-7.1). [Haiku] **Kit**
- **H-7.7** A click in the scroll track MUST move one viewful, leaving one line of overlap. Dragging the thumb MUST update the view live. [Amiga] **Kit**

### 7.3 Pointer shapes

- **H-7.8** A wait pointer MUST be shown only over the window that is busy, never system-wide. Work longer than a moment SHOULD show a progress window instead (§13.2). *Why:* the pointer leaves with the user; progress must stay with the work (Amiga pp. 29–30). [Amiga] [Be]
- **H-7.9** A program's custom pointer MUST stay visible over any background and in any theme. [Amiga]

### 7.4 Touch tolerance

KaOS is pointer-first and touch-tolerant ([survey §2](00-survey.md#2-the-evidence-graded-problem-by-problem)). Touch helps, particularly older users, but the interface is never sized for fingers.

- **H-7.10** The presence of a touchscreen MUST NOT change any size, spacing or layout. (CP-6) [New] **Kit**
- **H-7.11** Touch contacts SHOULD resolve to the nearest target within an invisible tolerance. Pointer hits are not affected (H-4.10). *Why:* tolerance helps touch without inflating layout. (CP-6, CP-7) [New] **Kit**
- **H-7.12** Direct manipulation by touch (drag, pinch to zoom, two-finger scroll) MAY be supported. A gesture, an edge swipe or a hot corner MUST NOT be the only route to anything. (CP-4) [New]

## 8. Controls and their signifiers

### 8.1 The depth vocabulary

Depth means something. This is the Amiga's 1991 rule (pp. 20–21, 68), and it is how KaOS answers "flat design is boring" with something that is also a usability rule ([survey §6](00-survey.md#6-aesthetics-and-character-why-flat-is-boring-and-why-that-matters)).

| State | Means | Examples |
|---|---|---|
| **Raised** | Actionable: press it | Push buttons, pop-up menu buttons, toolbar buttons, scroll thumbs |
| **Entry** | Editable: type or choose here | Text fields, editable lists. Distinct from recessed; the Amiga drew a ridge. Drawing is **P6** |
| **Flat** | Not interactive | Labels, backgrounds, content |
| **Recessed** | Read-only: shows a value you cannot change here | Display fields, read-only text, status areas |
| **Pressed** | Being pressed, or on | A pressed button becomes recessed and highlighted; a toggle button stays so while on |

- **H-8.1** Every interactive element MUST carry a signifier at rest, without hover. (CP-3) [Amiga] [New] **Kit**
- **H-8.2** Every theme MUST draw raised, entry, flat, recessed and pressed so that they are told apart at a glance and in grey-scale, and MUST keep their meanings. How each is drawn (bevel, shadow, tone, outline) is the theme's choice. (CP-22, CP-23) [Amiga] **Kit**
- **H-8.3** A control that cannot act MUST be dimmed and MUST NOT respond. Its dimmed state MUST still be readable. [Amiga] [Mac] **Kit**
- **H-8.4** A program MUST NOT make an element that looks like a standard control but behaves differently, or redraw a standard control to stand out. (HLD-11-D9) [Amiga] [Haiku]
- **H-8.5** Where movable objects sit beside buttons (notes in a score, shapes on a canvas), the user MUST be able to tell which is which at a glance. [Amiga]
- **H-8.6** A custom control MUST provide normal, pressed, focused and disabled appearances, take its colours from semantic roles (§15.3), and answer the accessibility properties (§17). [Amiga] [Haiku]

### 8.2 Control choice

- **H-8.7** On/off settings MUST use check boxes. The Kit offers no phone-style switch. (CP-10) [New] **Kit**
- **H-8.8** Push buttons, including the primary one, MUST have visible bounds at rest. Ghost, borderless or text-only push buttons MUST NOT be used for commands. *Why:* borderless toolbar buttons were Big Sur's most criticised change. (CP-3) [New]
- **H-8.9** Buttons MUST take their size from their label and the system font. A window SHOULD use no more than three button widths. A button MUST NOT be blank or serve as a label. [Haiku] [New] (Windows 7) **Kit**
- **H-8.10** A radio group SHOULD have no more than five or six choices; more go in a pop-up menu or a list. A pop-up (cycle) menu sets an attribute, never runs an action, and never offers only on/off. More than about a dozen choices go in a scrolling list. [Haiku] [Amiga]
- **H-8.11** A slider MUST put the largest value at the right or top and MUST NOT be used as a progress bar. [Haiku]
- **H-8.12** A text field MUST NOT limit its length without reason, and MUST NOT clear incorrect input (passwords excepted). [Haiku] [New] (Windows 7)
- **H-8.13** Tabs MUST NOT be used to select a mode, nest, scroll, appear on more than one side, stand alone, use unlabelled icons, contain the window's commit buttons, or hold a scrolling form. [Haiku]
- **H-8.14** Group boxes MUST NOT nest or enclose a whole window. Spacing SHOULD be preferred to separators, and separators to boxes. [Haiku] [New] (Windows 7)
- **H-8.15** Lists and other content areas SHOULD grow with their window, so a pane stays usable as its content grows. *Why:* the old System Preferences aged badly where panes could not resize. [New]

## 9. Layout, metrics and density

### 9.1 Font-relative metrics

All metrics derive from the system font size, as in Haiku ([survey §1](00-survey.md#1-the-classic-canon-one-core-three-disputes)). HiDPI is the display scale factor on top ([HLD-07 §4.7](../hld/07-graphics.md#47-scale-and-coordinates)).

- **H-9.1** Programs MUST lay out with the layout API and the Kit's named spacing constants, never fixed pixel frames for controls or raw spacing numbers. (CP-16, CP-23, HLD-11-D7) [Haiku] **Kit**
- **H-9.2** A layout MUST hold, without truncation or overlap, at every font size the user can choose and at both density steps. The Kit MUST NOT fall back to a fixed font when a layout does not fit. *Why:* the Amiga's guide told programs to "revert to the Topaz 8 font", which overrode the user (pp. 54, 73). (CP-23) [Amiga] **Kit**
- **H-9.3** Layouts MUST allow translated text to grow; the Amiga allowed 30–50% for German. [Amiga]

The baseline is Haiku's formula, with *f* the plain font size in points:

| Constant | Haiku formula | At *f* = 12 |
|---|---|---|
| Item spacing (the unit, *s*) | ceil(0.85 × *f*) | 11 |
| Half, small | 0.5 *s*, 0.7 *s* | 6, 8 |
| Window margin | 1.0 *s* | 11 |
| Corner | 1.272 *s* | 14 |
| Big (between unrelated groups) | 1.8 *s* | 20 |
| Border | max(1, *s* ÷ 11) | 1 |
| Label to control | ceil(*f* ÷ 2) | 6 |
| Icon scale | *f* ÷ 12 | 1 |

The KaOS values are **P6**. The reference values at 96 dpi:

| Metric | Windows 7 | GNOME 2 | Aqua 2008 | Haiku | KaOS |
|---|---|---|---|---|---|
| Dialog margin | 11 px | 12 px | 20 px (alerts 24) | 11 px | **P6** |
| Related controls | 7 px | 6 px multiples | 8 px | 0.7–1.0 *s* | **P6** |
| Unrelated groups | 11 px | 18 px | 12 px | 1.8 *s* | **P6** |
| Label to control | 5 px | 12 px | 8 px | 6 px | **P6** |
| Between push buttons | 7 px | — | 12 px | — | **P6** |
| Push button | 75 × 23 px | — | — | from font | **P6** |
| Minimum interactive target | 16 × 16 px | — | — | — | above 16 px at the base font; **P6** |
| Base font | 9 pt Segoe UI | — | 13 pt | 12 pt | **P6** |

The Amiga gave no pixel table; its rule was that everything adapts to the user's font and screen (pp. 17, 31).

- **H-9.4** The minimum interactive target at the base font size MUST be larger than the classic 16 × 16 px and MUST scale with the font. The value is **P6**. *Why:* small targets measurably slow older users. (CP-6) [New] **Kit**
- **H-9.5** A window SHOULD use one control size throughout. [Mac]
- **H-9.6** Lines of running text in the interface SHOULD stay under about 80 characters. [New] (Windows 7)

### 9.2 Density

- **H-9.7** Each screen MUST have a density step, **standard** or **comfort**, beside its scale factor. The Screen preferences propose a step from the panel's size and pixel density, and the user can change it. (HIG-D4, HLD-07-D15) [New] **Kit**
- **H-9.8** The comfort step MUST loosen spacing and padding for pointer use at that scale and MUST NOT approach touch sizes. How much it loosens is **P6**. *Why:* touch minimums (44 pt, 48 dp) come from thumb studies on phones and have no basis for a mouse. (CP-6) [New]
- **H-9.9** Programs MUST NOT offer their own density modes. Density is the screen's. (HIG-D4, CP-30) [New]

### 9.3 Forms

- **H-9.10** Forms, property pages, dialogs and settings panes MUST NOT scroll. If controls do not fit, the window MUST be split into tabs or panes. Content scrolls; the interface does not. (CP-8) [Haiku] [New] (Windows 7)
- **H-9.11** A window SHOULD start a task at the upper left and finish it on the bottom row: the positive choice at the lower left, Cancel at the lower right (§10). (HIG-D3) [Amiga]

## 10. Alerts, dialogs and requesters

Alert behaviour is set by owner decisions HIG-D3 and HIG-D6 and is built into `BAlert` ([HLD-11](../hld/11-api-and-kits.md)).

### 10.1 Button order

```
 ┌──────────────────────────────────────────────────────────┐
 │ ⚠  Save changes to "Report" before closing?              │
 │    If you don't save, your changes since 10:42 are lost. │
 │                                                          │
 │  [ Save ]          [ Discard changes ]         [ Cancel ]│
 │  System+key        (no key; set apart)    Esc, System+key│
 └──────────────────────────────────────────────────────────┘
```

- **H-10.1** The positive choice MUST be the leftmost button and the safe way out (Cancel) the rightmost. Other buttons go between them. The Kit lays alert buttons out in this order whatever order the program gives them. (HIG-D3, KD-22) [Amiga] **Kit**
- **H-10.2** Every alert, dialog and requester MUST have a safe way out. [Amiga]
- **H-10.3** A destructive alternative (Discard changes, Delete) MUST be set apart from the outer buttons by a wider gap, the moat, and drawn with the destructive colour role. Its width is **P6**; Aqua's reference is 24 px at a 13 pt font. A destructive alternative between the outer buttons MUST NOT have a keyboard equivalent other than Tab and Space. (CP-12) [Mac] [New]

### 10.2 Labels

- **H-10.4** Buttons MUST be labelled with the action, in one to three words ("Save", "Discard changes", "Replace"). Yes/No and OK/Cancel MUST NOT be used to answer a question. OK MAY be used only to acknowledge information. Two buttons MUST NOT have the same label. (CP-12) [Amiga] [Haiku] [Mac]
- **H-10.5** "Cancel" MUST be used only if it leaves everything exactly as it was before the window opened. Otherwise the button is "Stop". A modeless window's dismiss button is "Close". (CP-12) [Amiga] [New] (Windows 7)
- **H-10.6** A button that opens another window MUST end with an ellipsis. [Amiga] [Mac]

### 10.3 Keys

- **H-10.7** Return and Enter MUST NOT activate any dialog button, focused or not. Space presses the focused button. A focused single-line field MAY act on Return when the field is itself the command (a search field runs its search); this never presses a button. (HIG-D6) [Amiga] **Kit**
- **H-10.8** System plus a key MUST press the leftmost (positive) button, and System plus another key the rightmost (Cancel). The two letters are set by an LLD. The Amiga's guide contradicts itself on them (Left-Amiga+V for the leftmost on p. 56, Left-Amiga+B on p. 144). (HIG-D6) [Amiga] **Kit**
- **H-10.9** Esc MUST be the same as the rightmost button when that button is Cancel, Stop or Close. (HIG-D6) [Mac] [Be] **Kit**
- **H-10.10** An alert or panel the user did not cause (raised by a program on its own, not in answer to the user's last action) MUST NOT take focus and MUST NOT accept any key, including System keys and Esc, until the user clicks in it or moves focus to it. (HIG-D6, CP-28) [Amiga] [Be] **Kit**

### 10.4 Content and placement

- **H-10.11** An alert's text MUST say what happened and what the user can do, naming the file or object concerned (§13.3). Its first line SHOULD be a short question or statement, with any explanation below. [Amiga] [Haiku]
- **H-10.12** Alerts and requesters MUST have a title bar or tab, naming the program, so the user can tell who is asking and can drag it aside. *Why:* the Amiga required a draggable title on every requester (p. 43); BeOS alerts had none. [Amiga] **Kit**
- **H-10.13** An alert about one document MUST open over or beside that document's window and be modal to that document only. An alert about the whole program is modal to the program. [Amiga] [Mac] [Be]
- **H-10.14** An alert SHOULD carry one of the standard icons: information, idea, warning, stop. [Be]
- **H-10.15** A program MUST NOT ask "Are you sure you want to quit?" A confirmation MUST be used only before destruction that cannot be undone; an undoable action needs no confirmation. *Why:* over-asking trains reflexive confirmation. (CP-12) [Haiku]
- **H-10.16** Closing or quitting with unsaved changes MUST ask once per document, with Save, Discard changes and Cancel. Quitting with several unsaved documents SHOULD offer to review them one at a time. [Amiga] [Mac]
- **H-10.17** A program's manual MUST NOT be shown in an alert. [Haiku]
- **H-10.18** Programs MUST use the system's standard panels for files, fonts, colours and printing. *Why:* "a user shouldn't have to learn new requester operations with each new software package" (Amiga p. 47). [Amiga] [Be]

## 11. Preferences and settings

Settings are where tabletisation is easiest to see ([survey §4](00-survey.md#4-worked-example-settings-from-spatial-panes-to-a-maze-of-lists)). The models are the Aqua System Preferences and the BeOS and Haiku preference windows. Ventura's System Settings is the example not to follow, and the Windows Control Panel is not a model in any era.

### 11.1 The settings map

- **H-11.1** All system settings MUST live in one place, Preferences, from the first release. *Why:* Windows has kept two maps for 14 years. (CP-10) [Mac] [Be]
- **H-11.2** The Preferences overview MUST show every pane at once, grouped by task under visible group labels. It MUST NOT be a sidebar list, a hub-and-spoke page or a drill-down list. (CP-10) [Mac]
- **H-11.3** Each pane MUST open in its own window, laid out by hand at a fixed size, with tabs inside it where needed. It remembers its position and last tab. Every pane MUST also be listed in the Deskbar's Preferences menu. *Why:* separate windows let two panes be compared side by side, as BeOS's preference windows did; the overview gives Aqua's map. (CP-10) [Be] [Mac]
- **H-11.4** Typing in the overview's search field MUST highlight the panes that match and dim the rest, at each keystroke; within an open pane it MUST highlight the matching control. Search shows where a setting lives; it does not replace the map. (CP-10, CP-18) [Mac]
- **H-11.5** Every pane MUST be fully usable from the keyboard and MUST use check boxes for on/off settings (H-8.7). Panes MUST NOT scroll (H-9.10); lists inside them SHOULD grow with the window (H-8.15). (CP-10, CP-14) [New]

The task groups are **P6**. A starting point, from the Amiga's and Haiku's preference sets:

| Group | Panes |
|---|---|
| Appearance | Theme, Fonts, Icons and pointers, Backdrop, Sounds |
| Screens and windows | Screen (mode, scale, density), Workspaces, Deskbar, Windows (chrome form, menu placement, focus) |
| Input | Keyboard, Keymap, Shortcuts, Mouse, Touch |
| Language and time | Locale, Time |
| Hardware and network | Network, Printers, Storage, Power |
| People and safety | Accessibility, Permissions, Backup and versions, Notifications |

### 11.2 Use, Save, Cancel

Every settings window, the system's and each program's, follows HIG-D7.

| Button | Position | Effect |
|---|---|---|
| **Save** | left | Apply now and keep across restarts |
| **Use** | middle | Apply now for this session only |
| **Cancel** | right | Leave everything as it was when the window opened |

- **H-11.6** A settings window MUST have Save, Use and Cancel, in that order, at the bottom. Esc MUST be Cancel. (HIG-D7, HIG-D3) [Amiga] **Kit**
- **H-11.7** A settings window SHOULD preview a change live where the preview is safe and cheap. Cancel MUST undo any preview. *Why:* Be put "apply immediately" first; HIG-D7 adds the session/permanent split. [Be] [Amiga]
- **H-11.8** A settings window MUST have an Edit menu with Reset to defaults, Last saved, Restore (to the state when the window opened) and Undo. (HIG-D7) [Amiga] **Kit**
- **H-11.9** A change that could make the screen unreadable (screen mode, scale, theme, contrast) MUST be undoable with Esc alone, without seeing the screen. It SHOULD revert by itself unless the user confirms it within a short time. (HIG-D7) [New]
- **H-11.10** A setting MUST take effect in running programs without restarting anything. (CP-11) [Be] [Amiga]
- **H-11.11** A settings editor SHOULD be able to save its state as a preset: a document with an icon that, when opened, applies those settings as Use does. Presets MAY be shared and copied like any file. (HIG-D7) [Amiga]
- **H-11.12** A settings editor SHOULD be runnable from the Terminal without its window, to apply, use or save a preset. [Amiga]

### 11.3 Program settings

- **H-11.13** A program's settings MUST be reached from its Settings menu (§5.2): simple options as items in the menu, the rest in a Settings… window. Options changed in the menu apply for the session; Save settings keeps them. (HIG-D7) [Amiga]
- **H-11.14** A program MUST NOT add a separate settings editor outside its own menus, unless it has no window or the setting is machine-wide. [Amiga]

### 11.4 Whether a preference should exist

- **H-11.15** A program SHOULD NOT add a preference because its designers could not decide, or because it is easy to build. If about 90% of users would prefer one behaviour and nearly all the rest can live with it, there is no preference. Even splits (menu placement, chrome form) qualify. *Why:* "it is far easier to add a control next version than it is to take one away" (Amiga p. 162). (CP-30) [Amiga]

### 11.5 What not to do

| Ventura's System Settings did | KaOS does instead |
|---|---|
| A fixed-width sidebar that never shows every item | An overview of all panes (H-11.2) |
| Long, centred, scrolling forms in place of laid-out panes | Fixed panes with tabs (H-11.3, H-9.10) |
| Switches | Check boxes (H-8.7) |
| Settings hidden behind "Info", "Advanced" and "Options" buttons | Tabs inside the pane, visible at once |
| Help at the bottom of a scroll | Help in the pane's Help menu |
| Parts not reachable by keyboard | Full keyboard traversal (H-11.5) |

## 12. Documents and files

### 12.1 Saving

- **H-12.1** A program MUST keep a crash-safe draft of every open document, written automatically and often, so that a crash or power loss never loses more than a moment's work. The draft is restored when the program next opens. (CP-17) [New]
- **H-12.2** The document file MUST change only when the user saves. Save, Save as…, Save a copy… and Revert MUST be visible in the File menu. *Why:* Lion's autosave without Save As was reversed a year later; the user decides when the file changes. (CP-17) [Mac] [Amiga]
- **H-12.3** Each save SHOULD keep the previous version, and Revert ▸ Browse versions… SHOULD show them. (CP-17) [Mac] [New]
- **H-12.4** Save on a document never saved MUST open the save panel. [Amiga] [Mac]
- **H-12.5** Export… MUST be used only for conversions that lose information; a lossless format belongs in Save as…. [Haiku]
- **H-12.6** Open recent MUST show document names, not paths, and SHOULD hold a short list. [Mac] [Haiku]

### 12.2 File panels

- **H-12.7** Programs MUST use `BFilePanel` for opening and saving. The panel runs in the powerbox and hands the program a capability for the chosen file only. *Why:* this keeps BeOS's panels while confining the program. (KD-8) [Be] [New] **Kit**
- **H-12.8** The file panel MUST remember the last location (falling back to Home), suggest a file name on save, take its title from the task ("Save report"), filter out types the program cannot open while showing untyped files, and accept a folder dragged from Tracker as its new location. [Haiku] **Kit**
- **H-12.9** Dropping a document on a program's window or its Deskbar entry SHOULD open it in that program. [Haiku] [Amiga]

### 12.3 Attributes and types

- **H-12.10** A program MUST set a document's type when it saves it. [Be]
- **H-12.11** A program MUST keep attributes it does not recognise when it rewrites a file. *Why:* the Amiga required programs to keep unknown Tool Types; attributes are the user's data. [Amiga] [Be]
- **H-12.12** A program that manages many items (mail, contacts, music, photos) SHOULD store their properties as indexed attributes, so that Tracker shows them as columns and queries find them. [Be]

## 13. Feedback, errors and notifications

### 13.1 Feedback

- **H-13.1** Every action MUST give visible feedback within one frame, where the user is looking. When real work takes longer, surrogate feedback (an outline, a placeholder) MUST appear at once. *Why:* "the illusion of responsiveness … is as good as the real thing" (Amiga p. 15). [Amiga] [Be]

### 13.2 Progress

- **H-13.2** Work that takes more than a moment MUST show progress in a modeless window or in the window it concerns, with Cancel if the work can be rolled back and Stop if it leaves partial results. It SHOULD offer Pause where that is possible. [Be] [Amiga] [New] (Windows 7)
- **H-13.3** One progress bar MUST NOT be refilled for successive phases. Show the phase by name, or one bar for the whole. [Amiga]

### 13.3 Errors

- **H-13.4** A program SHOULD prevent errors before reporting them: constrain input, choose safe defaults, dim what cannot act. [New] (Windows 7)
- **H-13.5** An error MUST be reported in the lightest way that works: beside the field for a single bad input, in the window for a problem found on commit, and in an alert only otherwise. [New] (Windows 7)
- **H-13.6** An error message MUST state the problem, its cause where known, and what the user can do. It MUST name the program and the file or object concerned. Technical details and codes MAY follow behind a Details control. [New] (Windows 7) [Amiga]
- **H-13.7** Error text MUST NOT blame the user, use exclamation marks or capitals for emphasis, or use "illegal", "invalid", "fatal" or "abort". Prefer "problem", "incorrect" and "stop". [New] (Windows 7) [Amiga]

### 13.4 Notifications

- **H-13.8** A notification (`BNotification`) MUST NOT take focus or accept keys, and MUST appear in one consistent place. (CP-28) [New] **Kit**
- **H-13.9** Notifications MUST be kept in a history the user can open from the Deskbar. A notification that needs action MUST lead to the window where the action is taken. [New]
- **H-13.10** The user MUST be able to silence notifications per program. [New] **Kit**

### 13.5 Sound

- **H-13.11** Sound MUST NOT be the only cue for anything, and the user MUST be able to turn every system and program sound off. [Amiga]
- **H-13.12** System sounds are part of the theme (§15). A program SHOULD NOT beep on an input error. [New] (Windows 7)

## 14. Text and typography

- **H-14.1** Programs MUST use the system fonts (plain, bold and fixed), which the user chooses. Control labels MUST be in the plain system font at its size. (HIG-D5) [Be] [Haiku] [Amiga] **Kit**
- **H-14.2** Interface text SHOULD use sentence case: "Save as…", "Show hidden files". [Haiku]
- **H-14.3** Interface text MUST NOT use thin or light weights. Its minimum size at the base setting is **P6**. *Why:* thin fonts lengthened fixations in Burmistrov's study (weak evidence). [New]
- **H-14.4** All interface text MUST come from a translation catalogue. Scripting keywords and reserved command names MUST NOT be translated (§16). [Amiga]
- **H-14.5** Labels MUST use the user's words, not the implementer's: "Stop", not "Abort"; "Print", not "Printer". [Amiga] [Haiku]
- **H-14.6** Typography MUST use the real characters: the ellipsis (…), curly quotes, the multiplication sign. **Kit** [Haiku]

## 15. Visual language and themes

Appearance is theme data drawn by the app_server and the Interface Kit (KD-20, [HLD-07](../hld/07-graphics.md)). Until P6 the desktop uses a plain interim theme. This section says what any theme, the default one included, may and may not do.

### 15.1 Structure and surface

The structure is fixed in the toolkit. The surface is the theme's, and the user's.

| Fixed structure (no theme can change) | Themable surface |
|---|---|
| The metric formula and its relationships (§9) | Colours, through semantic roles (§15.3) |
| Hit geometry equals visible geometry (H-4.10) | Material, light and shadow model |
| Signifiers at rest and the depth vocabulary's meanings (§8.1) | Chrome decoration, in both forms (title bar and tab) |
| The contrast floor (§15.4) | Corner radius, within H-4.10 |
| Focus rings and the active-window cue (H-6.8, H-4.9) | Icons, pointers, sounds |
| Persistent scroll bars (H-7.5) | Font families (sizes are the user's) |
| Button order, menus and their contents, keyboard behaviour | Motion style, within §17 |
| What is shown: no theme hides a control | Backdrop and desktop |

- **H-15.1** A theme MUST NOT change anything in the left column. The theme engine MUST refuse a theme that would. (CP-23) [Amiga] [New] **Kit**
- **H-15.2** A theme MUST be data. Theme code MUST NOT run in the app_server or in programs. *Why:* an add-on in the server would have authority over every window. (HLD-07-D7) [New] **Kit**

### 15.2 Who styles a program

- **H-15.3** The user's theme MUST reach every program, third-party programs included. No program may opt out. (HIG-D5, HLD-11-D9, KD-22) [Amiga] **Kit**
- **H-15.4** The user MAY apply a theme, fonts and colours globally or to one program, as MUI allowed. (HIG-D5) [Amiga] **Kit**
- **H-15.5** A program MUST colour its own content through semantic roles and MUST NOT restyle standard controls. (HLD-11-D9) [Haiku]
- **H-15.6** The user SHOULD be able to replace any icon, including a program's document icons, and the pointer set. (HIG-D5) [Amiga]

### 15.3 Semantic colour roles

A theme is a set of roles, extending BeOS's `ui_color` constants. The full list is set by an LLD. It covers at least:

| Role group | Roles |
|---|---|
| Surfaces | Window background, panel background, content background, desktop |
| Controls | Raised control, entry field, recessed display, pressed control, control border |
| Text | Primary text, secondary text, dimmed text, text on raised control, text on selection |
| State | Selection, focus ring, active chrome, inactive chrome, attention |
| Meaning | Accent, destructive, warning, success, link |

- **H-15.7** A program MUST take every colour it draws from a role, unless the colour is the content itself (an image, a user's chosen colour). (CP-23) [Be] [Amiga]

### 15.4 The contrast floor

- **H-15.8** Text and essential interface MUST meet a contrast ratio of at least 4.5:1 against its background, in every theme state, including over translucency. (CP-20) [New] (WCAG)
- **H-15.9** Every functionally significant colour MUST differ by luminance from its neighbours, checked in grey-scale, under any theme the user makes. The floor for non-text elements is **P6**. *Why:* the Amiga required this of every user palette in 1991 (pp. 16–17). (CP-20) [Amiga] **Kit**
- **H-15.10** Colour MUST NOT be the only cue for anything. [Amiga]

### 15.5 Character

- **H-15.11** The default theme MUST have an identifiable visual language with one or two signature elements, recognisable in a screenshot. *Why:* a deliberately neutral style scores low on identification by construction ([survey §6](00-survey.md#6-aesthetics-and-character-why-flat-is-boring-and-why-that-matters)). (CP-21) [New]
- **H-15.12** Richness MUST be semantic: material, light and depth encode layer, focus, state, affordance or ownership. A theme SHOULD spend its richness on chrome, icons, pointers, sound and motion, and SHOULD keep content areas plain. (CP-22) [New] [Amiga]
- **H-15.13** A theme SHOULD NOT imitate literal materials (leather, stitching, wood) without a behavioural reason. [New]
- **H-15.14** Translucency behind text SHOULD NOT be used in the default theme. Where any theme uses it, H-15.8 still applies. *Why:* Tahoe needed a contrast slider within months. (CP-20) [New]
- **H-15.15** The default theme and the themes KaOS ships MUST NOT recreate BeOS's 1990s look. The user may make any theme they like. (NG-8, KD-20) [New]

### 15.6 Theme data, packages and effects

These rules come from the customisation survey ([03-rice-survey.md](03-rice-survey.md) §5, RS-1 to RS-7; HIG-D13).

- **H-15.16** Theme data MUST declare the version of the role schema it targets. The schema MUST name every role in §15.3, plus focused and unfocused window borders, a 16-slot terminal (ANSI) palette and the symbol ink (H-15.21). A theme SHOULD supply light, dark and high-contrast flavours from one role map. A newer schema MUST load an older theme, filling new roles from documented defaults. *Why:* Catppuccin reached 457 ports because it names roles, not colours. (RS-1) [New] **Kit**
- **H-15.17** The theme tool SHOULD import base16 (tinted-theming), Catppuccin and iTerm2 palettes, and SHOULD export KaOS roles to the same formats. Import MUST map source colours to roles through a mapping the user can edit, not by hue alone, and MUST flag any mapping that breaches H-15.8 or H-15.9, naming the role pairs that fail. The user MAY then override any single role. (RS-2) [New]
- **H-15.18** Where a theme does not specify bevel highlight and shadow, the theme engine MUST derive them from each surface role, so that a flat palette still draws all five depth states of §8.1 distinguishably (H-8.2). A theme MAY override the derivation. *Why:* rice palettes are flat colour fields; imported, they must not make KaOS flat. (RS-3) [New] **Kit**
- **H-15.19** Blur, translucency and motion MUST each be a separate switch, in theme data and in Appearance, and MUST obey Reduce motion and Reduce transparency (H-17.5). The contrast floor MUST be measured over the worst region of the backdrop an effect can show (CP-20). Motion MUST show where something came from or went, MUST NOT delay input or the first frame of feedback (H-4.21, H-13.1), and SHOULD be interruptible. (RS-5) [New] **Kit**
- **H-15.20** A theme package SHOULD be able to cover chrome, controls, icons, pointers, sounds, the symbol set, the terminal palette, the boot and login screens and the desktop backdrop. It MUST be data only (H-15.2) and MUST carry its schema version (H-15.16). Applying one MUST follow Use, Save, Cancel (HIG-D7), so a bad package is one Cancel from undone. A package SHOULD be shareable as a single document. *Why:* Chicago95's following rests on completeness. (RS-7) [New]
- **H-15.21** A theme SHOULD supply a vector symbol set (window gadgets, Deskbar status, toolbar and alert glyphs), sized from the system font and coloured from roles. Programs MUST request symbols by name, not by code point. A symbol MUST NOT be a control's only signifier where H-4.8, H-4.22 or H-8.9 requires a label, tooltip or accessible name. (RS-6) [New] **Kit**

## 16. Scripting and automation

BeOS scripting is kept whole ([HLD-04 §4.13](../hld/04-messaging.md#413-scripting)). The Amiga adds policy: every program scriptable, with one standard vocabulary. Whether the HIG *requires* this is open ([survey §9](00-survey.md#questions-still-open)), so these rules are SHOULD and MAY.

- **H-16.1** *Candidate.* Every program SHOULD be scriptable through BeOS scripting. The Kit SHOULD expose every menu item through `B_EXECUTE_PROPERTY`, so that a program that follows H-5.1 is scriptable at no cost. (CP-26) [Be] [Amiga] **Kit**
- **H-16.2** *Candidate.* The reserved command names below SHOULD mean the same thing in every program, and MUST NOT be translated. They bind to the `B_*` messages behind the standard menu items. (CP-26) [Amiga]

| Reserved command | Meaning |
|---|---|
| New, Open, Save, SaveAs, Close, Print, Quit | The File menu items |
| Undo, Redo, Cut, Copy, Paste, Delete | The Edit menu items |
| Clear | Empty the current document, as ARexx's `CLEAR` |
| Help | List every command and property the program accepts |

- **H-16.3** *Candidate.* A program SHOULD answer `B_GET_SUPPORTED_SUITES` with every command and property it accepts. (CP-26) [Be] [Amiga] **Kit**
- **H-16.4** Scripting MUST obey capability policy: a script reaches a program only through a messenger the registrar grants. (KD-8) [New] **Kit**
- **H-16.5** *Candidate.* A program MAY offer a Macros menu (Start learning, Stop learning, Assign macro…) that records the scripting messages it receives. (CP-29) [Amiga]
- **H-16.6** *Candidate.* The Kit MAY offer a User menu, at the far right, holding the user's own scripts and commands for that program. (CP-29) [Amiga] **Kit**

## 17. Accessibility

- **H-17.1** Every view MUST answer the accessibility properties (Role, Name, Value, State, Description, Children). Standard controls do; a custom view MUST override `GetAccessibleInfo()`. ([HLD-07 §4.12](../hld/07-graphics.md#412-accessibility)) [New] **Kit**
- **H-17.2** Everything MUST be operable from the keyboard (§6.3). (CP-14) [Amiga] [New]
- **H-17.3** The user MUST be able to enlarge the system font, and every layout MUST hold (H-9.2). (CP-16) [Haiku] **Kit**
- **H-17.4** KaOS MUST ship a high-contrast theme and SHOULD offer a contrast control that works over any theme. *Why:* Apple added one after Tahoe. (CP-20) [New]
- **H-17.5** Every theme and program MUST honour the user's Reduce motion and Reduce transparency settings. [New] **Kit**
- **H-17.6** The user MUST be able to choose the pointer's size and set. Assistive pointer behaviour (sticky targets, a larger hit area) MAY be offered. *Why:* area cursors cut older users' selection time by up to 50% on small targets. [Amiga] [New]
- **H-17.7** The compositor MUST offer screen zoom. [New] **Kit**
- **H-17.8** An assistive tool MUST reach windows only through the accessibility capability, granted by user policy. ([HLD-07 §4.12](../hld/07-graphics.md#412-accessibility), KD-8) [New] **Kit**

## 18. Search and command palettes

Search is a layer over the menus and the file system, never a replacement ([survey §5](00-survey.md#5-what-the-modern-era-got-right-and-how-to-keep-it)). Ubuntu's HUD shows the failure: a search that replaces menus cannot be browsed.

- **H-18.1** A search, palette or typed command MUST NOT be the only route to a command or a setting. (CP-18) [New]
- **H-18.2** The first item of every Help menu MUST be a search of that program's menus. Each result MUST show its menu path and shortcut, and choosing it MUST show the item in its menu before acting. Command+? opens it. (CP-2, CP-18) [Mac] **Kit**
- **H-18.3** A program MAY offer a command palette. It MUST list only commands that are in the menus, MUST show each one's menu path and shortcut, and MUST dim unavailable commands rather than hide them. (CP-2, CP-5) [New]
- **H-18.4** File search MUST use the query system (§3.1), and its results MUST be Tracker windows, so they can be browsed, sorted and kept. (CP-18) [Be]
- **H-18.5** Settings search MUST highlight the map, not replace it (H-11.4). (CP-10) [Mac]

## 19. What P6 prototypes must test

P6 builds the 12 candidate designs on the running system ([survey §8](00-survey.md#8-inputs-for-the-12-candidate-visual-designs)). Every candidate meets the constraints in survey §8 and the fixed structure in §15.1. Each must also be tested on:

| Test | Settles |
|---|---|
| Element-finding time and misclicks, novices and experts | Signifier strength of each depth vocabulary (§8.1) |
| Keyboard-only task completion | §6.3 |
| AttrakDiff: pragmatic, stimulation and identification | CP-21; whether the candidate has character. Testing one axis only would repeat the flat era's mistake |
| Each candidate in both chrome forms, both menu placements, both density steps and at two scales | HIG-D1, D2, D4 |
| A user restyling of each candidate | HIG-D5: the structure survives |
| Grey-scale and contrast checks of every role pair | §15.4 |
| Two workspaces with different scales or themes side by side | CP-27 (candidate) |
| The on-demand menu bar against the always-visible global bar | Q-07.10 (§5.1) |
| Spacing, minimum target, moat width, comfort step, base font size | Every **P6** value in §9 and §10 |
| The full alert set, the settings overview and one pane, drawn in each candidate | §10, §11 |

## 20. Open questions

### 20.1 Carried from the survey and HLD-07

| # | Question | Owner of the answer |
|---|---|---|
| Q-HIG.1 | Which physical key is the System modifier, and does Ctrl+Alt clash with AltGr on international keymaps? Candidates: Super, Ctrl+Alt (Haiku), one side of the keyboard (Amiga) | Keymap LLD; checked against keymaps |
| Q-HIG.2 | Defaults on a fresh install for menu placement and chrome form: fixed, or a first-run choice? ([Q-07.9](../hld/07-graphics.md#10-open-questions)) | P6 |
| Q-HIG.3 | Does the on-demand global menu bar earn a place beside the always-visible Mac-style bar? ([Q-07.10](../hld/07-graphics.md#10-open-questions); §5.1) | P6 prototypes |
| Q-HIG.4 | Should a workspace carry its own theme, scale and density (H-3.14, H-3.15)? | P6 |
| Q-HIG.5 | Should scriptability and the reserved vocabulary be required (§16), and should the Kit offer macro recording, the User menu and per-program key binding (H-6.15, H-16.5, H-16.6)? | Owner; the 90% test |

### 20.2 New in this draft

| # | Question | Why it is open |
|---|---|---|
| Q-HIG.6 | The cursor-key ladder. The Amiga moves to the window edge with Shift, by word with Alt, to the document edge with Ctrl (pp. 148–149). Every other system uses Shift to extend a selection | The tie-break would take the Amiga's, but it would break selection by keyboard everywhere. Needs an owner decision |
| Q-HIG.7 | The System letters for the outer dialog buttons (H-10.8) | The Amiga guide contradicts itself; which shipped was not verified |
| Q-HIG.8 | How the entry state is drawn so it differs from recessed (§8.1) | Most systems draw editable fields recessed; the Amiga reserves recessed for read-only |
| Q-HIG.9 | The non-text contrast floor (H-15.9) | The survey has WCAG's 4.5:1 for text only |
| Q-HIG.10 | The task groups of the Preferences overview (§11.1) | A curated taxonomy decides whether spatial panes age well |
| Q-HIG.11 | Whether minimise and depth get visible chrome controls (H-4.8) | BeOS had neither; the Amiga had depth; CP-3 asks for signifiers |
| Q-HIG.12 | The Help key on keyboards without one, and whether F1 may be the system's Help key, given H-6.14 gives function keys to the user | The Amiga had a dedicated Help key |

### 20.3 Drafting judgements for the owner to confirm

These are decisions this draft made that neither the survey nor the owner's decisions settle, or results of the tie-break rule that carry a cost.

| # | Judgement | Where | Alternative |
|---|---|---|---|
| J-1 | **Decided: HIG-D9** (the alternative). The tie-break gives **Save as… = Command+A** (Amiga p. 147). Select all moves to Command+Shift+A, provisionally | §6.2 | An owner exception, like HIG-D8: Command+Shift+S for Save as and Command+A for Select all, as in BeOS, Haiku, Mac and Windows |
| J-2 | **Decided: HIG-D10** (the alternative). The tie-break gives the Amiga's **labels**: the first menu is **Project**, and Edit's delete-selection item is **Erase** | §5.2 | "File" and "Delete" (BeOS, Mac, Windows). Labels are names, not behaviour; the owner may exempt them |
| J-3 | **Decided: HIG-D10** (the alternative). The tie-break gives the Amiga's **Edit order**: Cut, Copy, Paste, Erase, then Undo and Redo | §5.2 | Undo and Redo first (Mac, Windows, Haiku) |
| J-4 | **Decided: HIG-D9** (the alternative). The tie-break gives **standard shortcut letters set per locale** (Amiga p. 147), made central by the system | H-6.6 | Unlocalised letters (Windows 7) |
| J-5 | **Decided: HIG-D11** (the alternative). The tie-break gives **window positions kept across sessions only on Save settings** (Amiga pp. 40–41). Tracker's per-folder memory is kept automatic as BeOS's | H-4.14 | Automatic persistence (Haiku, Mac) |
| J-6 | **Kept** by the owner. The tie-break gives **program settings applied for the session, kept by Save settings**, in place of Haiku's instant apply that persists | H-11.13 | Instant apply with Revert and Defaults (Be, Haiku) |
| J-7 | **Kept** by the owner. The tie-break gives **alerts a title bar or tab** naming the program (Amiga p. 43), where BeOS alerts had none | H-10.12 | BeOS's untitled alerts |
| J-8 | **Menu order** puts Help right of Settings and the User menu (candidate) at the far right | §5.2 | Help at the far right (Mac) |
| J-9 | A separate **Search** menu (Haiku), not Find in Edit | §5.2 | Find in Edit (Mac, Windows) |
| J-10 | Amiga **Hide and Reveal…** are not adopted; the Window menu and the Deskbar list windows | §5.2 | The Amiga's Project items |
| J-11 | **Autosave writes a crash-safe draft; the document file changes only on Save.** Closing with changes still asks | H-12.1, H-12.2 | Lion's model: autosave writes the file itself |
| J-12 | A **window menu** on secondary-click of the title or tab, replacing Haiku's right-click "send to back" | H-4.15 | Haiku's behaviour, with window commands only as shortcuts |
| J-13 | **Context menus print shortcuts** | H-5.22 | Windows 7: they do not |
| J-14 | **System+Tab** switches programs and **System+F*n*** switches workspaces, moving them off Control and Command | §6.2 | Haiku's Ctrl+Tab and Alt+F*n* |
| J-15 | The **destructive alternative in the middle** of three buttons, with a moat on both sides and no keyboard equivalent | H-10.3 | Aqua's moat, which assumed the Mac order |
| J-16 | **Return may act in a search field** that is itself the command, never on a button | H-10.7 | Return does nothing anywhere in a dialog |
| J-17 | **Preference panes open as separate windows** from an overview, rather than replacing the overview's content | H-11.3 | Aqua's single window with Show All |
| J-18 | Screen-unreadable changes **revert by themselves** unless confirmed | H-11.9 | Esc only |
| J-19 | **Sentence case** for interface text (Haiku); the Amiga leaves case to the language | H-14.2 | Title case (Mac) |
| J-20 | **Rules from Windows 7 and WCAG are tagged [New]** with the source named, rather than given tags of their own | §1.4 | Add `[Win]` |

## Appendix A. Traceability

### A.1 Candidate principles

| CP | Principle (short) | Adopted in | Strength of rule |
|---|---|---|---|
| CP-1 | Menus are the complete command inventory | H-5.1, H-5.20, H-3.22, H-4.15, H-4.22 | MUST |
| CP-2 | Expert path inside the novice path | H-5.16, H-5.22, H-3.5, H-18.2, H-18.3 | MUST |
| CP-3 | Signifiers at rest | H-8.1, H-8.8, H-4.8, H-4.22, H-7.4 | MUST |
| CP-4 | No hidden primary navigation | H-5.2, H-3.11, H-7.4, H-7.12 | MUST |
| CP-5 | Perceived stability | H-5.10, H-5.11, H-5.9, H-3.1, H-4.14 | MUST |
| CP-6 | Pointer-first, touch-tolerant density | H-9.4, H-9.8, H-7.10, H-7.11 | MUST |
| CP-7 | Hit geometry matches visible geometry | H-4.10, H-7.11 | MUST |
| CP-8 | Content scrolls, UI doesn't | H-7.5, H-9.10 | MUST |
| CP-9 | The system draws window chrome | H-4.5, H-4.9 | MUST |
| CP-10 | Settings are spatial and task-grouped | §11.1 (H-11.1 to H-11.5), H-8.7 | MUST |
| CP-11 | Use, Save, Cancel | §11.2 (H-11.6 to H-11.12) | MUST |
| CP-12 | Dialogs speak in verbs | §10 (H-10.3 to H-10.10, H-10.15) | MUST |
| CP-13 | The Amiga button order | H-10.1, H-11.6, H-9.11 | MUST |
| CP-14 | Full keyboard operability | §6.3, H-5.4, H-5.23, H-17.2 | MUST |
| CP-15 | Command separate from Control; a system modifier | H-6.1, H-6.2 | MUST |
| CP-16 | Metrics from the system font | H-9.1, H-17.3 | MUST |
| CP-17 | Autosave with versions, plus visible Save As | H-12.1 to H-12.3 | MUST (versions SHOULD) |
| CP-18 | Search layered over menus | §18, H-3.4, H-11.4 | MUST |
| CP-19 | Frequent direct manipulation stays | H-3.8, H-3.9 | MUST |
| CP-20 | A contrast floor | H-15.8 to H-15.10, H-4.9, H-15.14, H-17.4 | MUST |
| CP-21 | Character lives in the defaults | H-15.11 | MUST (default theme) |
| CP-22 | Richness is semantic; depth encodes affordance | §8.1, H-8.2, H-15.12 | MUST |
| CP-23 | Fixed structure, themable surface, owned by the user | §15.1, H-9.1, H-9.2, H-15.1 | MUST |
| CP-24 | Tiling beside overlapping | H-4.20 | MUST |
| CP-25 | Weigh complaints by persistence, task impact and lost capability | Not a rule for developers. It is the method for revising this HIG after P6's tests | Process |
| CP-26 | Every program scriptable, standard vocabulary | §16 (H-16.1 to H-16.3) | SHOULD, *candidate* (Q-HIG.5) |
| CP-27 | The user decides where a program is presented | H-3.14, H-3.15 | MAY/SHOULD, *candidate* (Q-HIG.4) |
| CP-28 | A window the user did not cause takes no keys | H-4.19, H-10.10, H-13.8 | MUST |
| CP-29 | The user can rebind behaviour | H-6.14, H-6.15, H-16.5, H-16.6 | SHOULD/MAY, *candidate* (Q-HIG.5) |
| CP-30 | A preference must earn its place | H-11.15, H-3.2, H-9.9 | SHOULD |

No candidate principle is rejected. CP-25 is adopted as process, not as a rule. CP-26, CP-27 and CP-29 are adopted as candidates, pending the open questions.

### A.2 Owner decisions

| Decision | Implemented in |
|---|---|
| HIG-D1 Menu placement a user preference; on-demand form unsettled | §5.1 (H-5.3, H-5.4, the experimental note), Q-HIG.2, Q-HIG.3 |
| HIG-D2 Title bar or tab | H-4.6, §19 |
| HIG-D3 Amiga button order | H-10.1, H-11.6, H-9.11 |
| HIG-D4 Density follows scale, with a comfort step | §9.2 (H-9.7 to H-9.9) |
| HIG-D5 Themes reach every program, globally or per program | §15.2 (H-15.3 to H-15.6), H-14.1 |
| HIG-D6 Return never activates a button; System keys; Esc; no keys for uncaused alerts | §10.3 (H-10.7 to H-10.10) |
| HIG-D7 Use/Save/Cancel, the Edit menu, presets | §11.2 (H-11.6 to H-11.12), H-11.13 |
| HIG-D8 Mouse buttons keep their BeOS roles | §7.1 (H-7.1), H-5.19 |
| HIG-D9 Shared shortcut letters: Command+A Select all, Command+Shift+S Save as; letters the same in every locale | §6.2 (H-6.6) |
| HIG-D10 Menu names File and Delete; Undo first in Edit | §5.2 (H-5.6, H-5.7) |
| HIG-D11 Window positions persist automatically | §4.3 (H-4.14) |
| HIG-D12 The Deskbar stays; pinned programs; corner, taskbar and dock layouts (dock on the bottom or either side); labels always; no separate dock | §3.2 (H-3.8, H-3.9) |
| HIG-D13 The customisation survey's RS-1 to RS-9 adopted | H-3.11, H-3.11a, H-4.20, H-7.6, §15.6 (H-15.16 to H-15.21) |

### A.3 Architecture and HLD decisions

| Decision | Implemented in |
|---|---|
| KD-8 Capabilities and the powerbox | H-12.7, H-16.4, H-17.8 |
| KD-20 Appearance is theme data; no BeOS look | §15, H-15.2, H-15.15 |
| KD-22 The user owns the presentation | HP-1; §4.2, §5.1, §9.2, §10, §11.2, §15.2 |
| HLD-07-D7 Decorators are data, not add-ons | H-4.5, H-15.2 |
| HLD-07-D13, D14, D15 | H-5.3, H-4.6, H-9.7 |
| HLD-07-D16 Window memory in the app_server | H-4.14 |
| HLD-07-D17 The usable area; only the Deskbar and the global bar reserve an edge | H-3.8, H-4.20 |
| HLD-07-D18 Versioned role schema, derived depth, named symbols | H-15.16, H-15.18, H-15.21 |
| HLD-07-D19 Theme packages through a confined importer | H-15.2, H-15.17, H-15.20 |
| HLD-07-D20 Effects as separate opt-in switches | H-15.19, H-17.5 |
| HLD-07-D21 The keymap's shortcut layer | H-6.6 |
| HLD-11-D7 Haiku's layout API | H-9.1 |
| HLD-11-D8 Replicants in their own teams | H-3.18 |
| HLD-11-D9 No theme opt-out | H-8.4, H-15.3, H-15.5 |
| HLD-11-D10 Standard commands from the Kit | H-5.6, H-5.7, H-6.6, §6.2 |
| HLD-11-D11 Window memory needs no program code | H-4.14 |
| HLD-11-D12 Status items on a bounded shelf; no dock API; named symbols | H-3.8, H-3.11a, H-7.6, H-15.21 |
