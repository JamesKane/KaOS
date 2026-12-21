<!-- SPDX-License-Identifier: BSD-2-Clause -->
# 03 — Desktop customisation survey: what rice and restoration culture says about the HIG

> **Status:** Draft 1 (2026-12-21).
> **Feeds from:** [00-survey.md](00-survey.md) (CP-1 to CP-30, HIG-D1 to D13), [01-hig.md](01-hig.md) (rules, HP-n, J-n) and [02-candidates.md](02-candidates.md) (the round-1 candidates).
> **Notes:** [rice-notes/](rice-notes/): [linux_unixporn.md](rice-notes/linux_unixporn.md), [mainstream_distros.md](rice-notes/mainstream_distros.md), [retro_and_character.md](rice-notes/retro_and_character.md), [windows_macos_customisation.md](rice-notes/windows_macos_customisation.md).

When people are free to change their desktops, the largest measured effort goes to two
things. First, they put back persistent, visible furniture that vendors removed: docks
and taskbars, trays, start menus, desktop icons, full context menus, labels and edge
placement. Second, they restyle every surface the vendor's theme engine no longer
reaches. Both are paid for, worked around when vendors block them, and in Microsoft's
case conceded in 2026. Both support the HIG directly: signifiers at rest (CP-3),
reversible reconfiguration (CP-19) and themes that reach every app (HIG-D5, CP-23).

Rice culture, as measured on Arch, adds things the HIG lacks: a shared, role-named
palette format (the Catppuccin lesson), icon glyphs as part of the theme, and blur and
motion as wanted material. It also brings an interaction model the HIG rejects:
borderless windows, keyboard-only tiling and status-only bars. That model barely exists
outside Arch. Hyprland is installed on about 21% of opt-in Arch pkgstats submissions but
on 0.18% of Debian popcon submissions, and no source gives its share of all Linux
desktops (§1.3).

The macOS menu-bar managers show that a global bar fails when it carries both app menus
and unbounded status items. Any form of Q-07.10 therefore needs a bounded status area
kept apart from app menus. Classic-OS revival themes, BeOS and Amiga ones included, have
small download counts. Those counts measure dead install bases, not design merit, and
this survey does not hold them against the conventions. The clearest market gap is a
coherent, HiDPI-vector theme family with honest bevels.

## 1. Purpose, scope and method

### 1.1 Question and scope

The question: **what do desktop customisers on Linux, Windows and macOS actually build,
install and pay for, and which of those trends fit the KaOS HIG, conflict with it, or
should be adopted?** "Customisers" covers r/unixporn-style rices, theme and icon packs,
shell extensions, restoration tools and paid shell replacements, 2015–2026. The survey
synthesises the four research notes listed above, all compiled 2026-12-21. It adds no new
measurements. Where the notes disagree with this text, the notes' cited figures win.

Every percentage in this survey names its population in the same sentence. A share of
Arch pkgstats submitters, of Debian popcon submitters, or of a project's own survey
respondents is never a share of Linux desktops.

### 1.2 Evidence grades

Each note grades its evidence, and this survey keeps the grades:

| Grade | Meaning |
|---|---|
| **[M]** measured | A count read from an API, package statistic or published figure on the date given |
| **[E]** expert | Maintainers, vendors, journalists, design writers |
| **[C]** crowd | Forums, comments, votes and individual blogs |

All counts were read on 2026-12-21 unless dated otherwise. GitHub stars and store
downloads are cumulative, so they favour old projects.

### 1.3 Datasets, their populations and their biases

The owner considers Arch users unrepresentative, and the data agrees. Read every
figure against the population that produced it.

| Dataset | Population | What it counts | Bias and caveats | Used as |
|---|---|---|---|---|
| Arch `pkgstats` | Opted-in Arch installs; 33,571 samples in 2026-11 | Percentage of those submissions with a package **installed** (not used) | Enthusiast distro. Database "poisoned" with bogus entries in January 2026 and cleaned. Small late-2026 sample. Packages built from source (dwm) undercounted | **Enthusiast signal only** |
| r/unixporn | Ricers posting screenshots | — | **Unreachable**: Reddit and its mirrors refused automated fetches. Only proxies (Hyprland census, GitHub stars, dotfiles.lol) | Enthusiast signal, by proxy |
| Hyprland census (2022, 2024) | Self-selected respondents among Hyprland's own users; 85% of 2024 respondents on Arch, Arch-based or Nix | Survey answers | Self-selected; one project; says nothing about non-users | Enthusiast motive only |
| GitHub stars and topic counts | Developers with GitHub accounts | Cumulative stars | Developer-skewed; old repos favoured; stars are not use | Interest, not use |
| GitHub release downloads | Users of a tool | Asset fetches, newest 100 releases | **Inflated by auto-update and Homebrew fetches** (ExplorerPatcher, Rectangle) | Upper bound |
| extensions.gnome.org (EGO) | GNOME users installing through the site | Lifetime, non-unique installs | Reinstalls count again. **Excludes distro-shipped copies** (Ubuntu's dock and AppIndicator). Dead extensions keep their rank (Argos) | Mainstream demand, lower bound for docks and trays |
| KDE Store / Pling OCS | KDE and GTK theme downloaders | Lifetime downloads per entry | One theme splits into several entries. Counting method unpublished; may include "Get New…" fetches; possibly bot-inflated (unverified) | Mainstream taste, relative only |
| Debian popcon | Opted-in Debian installs; 297,944 submissions | Machines with a package installed | Server-heavy (only 47% of submitters have an X server). Long-lived machines over-represented. No Ubuntu or Mint | **Mainstream conservative baseline** |
| Flathub stats | Flatpak users | Install count | Theme runtimes may be pulled in automatically to match the host (inference, not verified) | Consistency demand |
| Steam Hardware Survey, 2026-11 | Sampled Steam clients | Share of all Steam users by distro | Gamers; Steam Deck dominates SteamOS; **no window-manager or desktop split** | Least self-selected desktop sample |
| Windhawk catalogue | Windows 10/11 users of Windhawk | Per-mod `users` field | **Definition unclear** (active or lifetime). One person with five mods counts five times | Windows demand, strongest per-feature signal |
| Mint and Zorin figures | Download-page traffic; Zorin's own telemetry | Self-reported | Downloads are not switchers. Mint figures date from March 2024 | Mainstream choice |
| gnome-info-collect (January 2023) | GNOME volunteers who ran the tool | 83% of participants had installed extensions | **Secondary**: known only through a [Slashdot summary](https://tech.slashdot.org/story/23/01/23/0355247/83-of-gnome-users-installed-extensions-survey-shows) of an OMG! Linux report | That one figure only |

The contrast that matters most. Each cell is the percentage of **that dataset's
submissions** with the package installed; neither column is a share of Linux desktops.

| Package | % of opt-in Arch pkgstats submissions (2026-11) | % of Debian popcon submissions (2026-12) |
|---|---|---|
| Hyprland | 20.81% | **0.18%** (537 machines) |
| sway | 11.83% | 0.8% |
| i3 | 9.59% | 1.1% |
| KDE Plasma | 44.01% | 9.2% (19.8% of Debian machines with a desktop task) |
| picom (X11 blur and shadows) | 9.3% | 0.9% (2,768 machines) |

**What the Hyprland figures do and do not mean.** Three different numbers circulate, and
none is Linux desktop share:

| Figure | Population | Meaning |
|---|---|---|
| ≈70% | Respondents to **Hyprland's own 2024 survey**, a self-selected group of its users | Of those respondents, about 70% said Hyprland is their only desktop. It measures loyalty among existing users |
| 20.8% | Opt-in **Arch pkgstats** submitters, 2026-11 | Package installed, not necessarily used, on an enthusiast distro |
| 0.18% | **Debian popcon** submitters, 2026-12 | Package installed; the nearest thing in the notes to a mainstream figure |

No source in the notes gives Hyprland's, or any window manager's, share of all Linux
desktops. Steam's survey splits Linux by distribution only.

### 1.4 Four lenses for weighing a trend

The owner asked for these explicitly. The trend table in §3 applies them as columns.

| Lens | Question | How it is weighed |
|---|---|---|
| **Familiarity** | Is it popular because people learned computers on it? | On the owner's estimate, about 75% of users first learned desktops on Windows. So Windows-9x and Windows 7 Aero nostalgia, and Windows-clone themes, partly measure inheritance, not taste. Zorin OS reports that over three-quarters of its Zorin OS 18 downloads came from Windows machines. Popularity from familiarity alone is not a design argument |
| **Demand** | Do people go out of their way for it? | Restoring, installing extensions, paying, and working around vendor blocks are the strongest signal: ExplorerPatcher survived a Defender flag, StartAllBack a hard block. A download is weaker; a star weaker still |
| **Fit** | Does it fit, refine or conflict with the HIG? | Cited by H-, CP- and HIG-D identifiers |
| **Lineage** | Is a small following just a small surviving platform? | Amiga Workbench's users are all Gen-X or older, and its influence vanished in the PC-clone era. BeOS is in the same position. Low counts for Workbench or BeOS themes do not count against those conventions. Amiga wins ties on design merit (HIG-D8 to D11 record the exceptions), not on popularity |

## 2. Findings by question

### 2.1 What customisers restore

**Takeaway.** The largest restoration efforts on every platform put back persistent,
visible controls. The single strongest signal is Microsoft conceding taskbar placement,
labels, ungrouping and a smaller taskbar in 2026, after five years of third-party tools.

| Platform | What is restored | Evidence | Grade |
|---|---|---|---|
| GNOME | Dock or taskbar | Dash to Dock 12.7M EGO installs (its own count up 103% since March 2023), Dash to Panel 5.5M; group ≈20.3M. Ubuntu has shipped its own dock fork since 17.10, outside these counts | M, E |
| GNOME | Tray | AppIndicator 3.3M EGO installs, tray group ≈5.0M; installed on 7.0% of the Debian popcon machines that have `task-gnome-desktop` | M |
| GNOME | App menu | Apps Menu 3.1M, ArcMenu 3.0M EGO installs; group ≈6.8M | M |
| GNOME | Desktop icons | DING and Gtk4 DING ≈2.6M EGO installs | M |
| GNOME | Status menus in the top bar | Vitals 3.4M, Caffeine 3.2M, Clipboard Indicator 2.7M, OpenWeather 2.6M, device chooser 2.1M, Removable Drive Menu 2.0M EGO installs | M |
| Windows | Start menu | Open-Shell 10.3M release downloads; StartAllBack ($4.99) and Start11 ($10, v3 announced 2026-11-04) are paid | M, E |
| Windows | Windows 10 taskbar | ExplorerPatcher 34.6k stars and 80M release downloads, **inflated by its auto-updater** | M |
| Windows | Taskbar position | Microsoft: "one of the most requested features", restored 2026-05 to any edge, by setting only, not by drag. Windhawk: on top 22k, vertical 17k | E, M |
| Windows | Full context menu | Windhawk 57k, plus unmeasured registry-tweak use; the press's most-cited gripe | M, E |
| Windows | Labels, ungrouping | Windhawk 38k and 32k; conceded by Microsoft 2026 | M, E |
| Windows | Retro taskbar | RetroBar 965k downloads, 4.5k stars | M |
| macOS | Per-window switching | alt-tab-macos 16.7k stars | M |
| macOS | Brightness and volume keys on external screens | MonitorControl 35.1k stars | M |

Two points sharpen the HIG reading. First, strict restoration is modest on Windhawk, tens
of thousands of installs per mod, because paid tools already cover the big items. The
paid market and Microsoft's reversal measure demand better than the mod counts do.
Second, the counter-current is real but small: Hide Top Bar (2.1M EGO installs) and Unite
(0.75M) remove chrome for content area.

The Windows note's own reading generalises: **removing an option costs more goodwill
than changing a default.** Microsoft's 2026 changes put the old behaviours back as
options; they did not revert the defaults. This bears on CP-30 (see §6).

### 2.2 What customisers restyle

**Takeaway.** Restyling outnumbers restoration wherever both are measured. Users want
one look across every surface, and they pay real friction to get it.

- **Windows.** The five Windhawk "Styler" mods total about **3.47M** installs: taskbar
  1.21M, Start 1.08M, Notification Center 0.67M, File Explorer 0.40M, Settings 0.12M
  [M]. Each exists because a XAML surface ignores the classic msstyles engine. Dark Win32
  menus (85k) and a Notepad dark-mode mod (22k) patch the remaining gaps. WindowBlinds 11
  is rated "Mostly Negative" on Steam, with 36% of its 139 reviews positive [M]. The old
  paid skinning model has lost to free per-surface hooks.
- **GNOME.** User Themes has 8.0M EGO installs (its own count up 74% since 2023), despite
  GNOME's stance against shell theming [M]. On Flathub, adw-gtk3-dark gets 115k installs
  a month: a patch to make GTK3 apps match libadwaita, i.e. consistency, not decoration
  [M]. Gradience, a libadwaita recolourer, fell to 179 Flathub installs last month; the
  note infers it was archived but does not source that.
- **KDE.** The most-downloaded families are neon-gradient (Sweet: 1.78M as a Plasma
  style), **macOS clones** (WhiteSur up to 1.6M per entry, McMojave), **Windows clones**
  (We10XOS 305k, Win11 icons 1.0M) and dark flat suites (Nordic, Layan, Arc) [M]. The #1
  icon theme, Candy (3.1M), is glossy and gradient; flat Papirus is a close #2 (2.8M). On
  Debian, Papirus is the most-installed theme package (9,473 popcon machines, growing at
  every snapshot since 2018) [M].
- **macOS.** Theming has been effectively closed since System Integrity Protection
  (2015) and the read-only system volume (2019) [E]. Customisation moved to behaviour
  (§2.4, §2.6). The Tahoe icon squircle drew a loud backlash ("bland uniformity",
  Rogue Amoeba), with signs of a turnaround in the macOS 27 betas [E].

Familiarity explains much of the clone traffic: Windows and macOS clones measure where
users came from. Demand explains the stylers: nobody installs five stylers by accident.
The design lesson is the stylers', and it is HIG-D5 and H-15.3 exactly. A platform whose
theme engine reaches every surface removes the whole category of tool.

### 2.3 Shared palettes and colour roles: the Catppuccin lesson

**Takeaway.** The rice era's defining artefact is not a window manager but a palette with
named roles, ported everywhere. KaOS theme data should be shaped so these palettes
import directly.

| Scheme | Core stars | Ports or org repos | GitHub topic repos | Note |
|---|---|---|---|---|
| Dracula (2013) | 23,634 | 524 org repos | 535 | Largest organisation |
| Catppuccin (2021) | 20,041 | **457 ports** (site); 362 org repos | **1,508** | About 3× the next scheme's topic count |
| Gruvbox (2012) | 15,879 | — | 459 | "Retro groove"; GTK theme 151k downloads |
| Tokyo Night | 8,360 | — | 134 | |
| Nord | 6,928 | 37 | 381 | Nordic GTK 1.34M downloads |
| Kanagawa | 6,481 | — | 117 | From Hokusai's *Great Wave* |

Palette-distribution tools are as large: iTerm2-Color-Schemes 27.4k stars, Gogh 10.4k,
pywal (palette from wallpaper) 9.1k, Stylix (one scheme across NixOS) 2.5k, base16 983
[M].

Catppuccin's style guide [E] assigns roles, not just hues: Base, Mantle and Crust for
panes; Surface 0–2 and Overlay 0–2 for elements; Text and Subtext for labels; Blue for
links; Green, Yellow and Red for success, warning and error; Overlay 2 at 20–30% opacity
for selection; Lavender and Overlay 0 for active and inactive window borders; and a full
ANSI 0–15 map. It has four flavours from one role map (Latte light; Frappé, Macchiato and
Mocha dark), and Whiskers templates that generate the ports. Its stated principle:
"Legibility always comes first."

Three lessons follow for KaOS:

1. **Coverage, not hue, won.** A Hacker News sceptic called Catppuccin "a desaturated
   colour wheel" [C], and the sceptic has a point. It won because one scheme already
   covered the terminal, editor, browser, toolkits and bars. KaOS gets coverage for
   free (H-15.3), but only if imported palettes have somewhere to land: a published,
   versioned role schema (RS-1, RS-2).
2. **Generated ports fail at semantic mismatch.** Bozhidar Batsov found that the
   generated Emacs port left variable names in the default text colour, so they were
   "invisible" [E]. Import needs a mapping layer and a contrast check, not a hue copy.
3. **Rice palettes are flat.** They give colour roles but no material. KaOS can import a
   palette and derive bevel highlight and shadow from its surface roles (RS-3). That
   pairs the most popular colour practice with the depth vocabulary (H-8.2). It also
   meets the owner's objection that flat is boring, not only unclear.

Catppuccin's border roles show that in title-bar-less rices, a coloured border is the
main focus cue. In KaOS it can only be an extra cue beside H-4.9, never a replacement.

### 2.4 Tiling, compositors and overlapping windows

**Takeaway.** Tiling is the identity of enthusiast rices and a rounding error in the
mainstream data. What mainstream users install is snap-and-tile *assistance* inside an
overlapping model. That is CP-24 and H-4.20 as written.

| Signal | Figure | Population |
|---|---|---|
| Hyprland | Installed on 0.51% (2023) → **20.81%** (2026-11) of submissions; 41.0k GitHub stars | Opt-in Arch pkgstats submitters |
| niri (scrollable tiling) | Installed on 0.01% (2024) → 8.19% of submissions; 29.7k stars | Opt-in Arch pkgstats submitters |
| Tiling WMs, Debian | Installed on: i3 1.1%, sway 0.8%, Hyprland 0.18% of submissions; niri on 284 machines | Debian popcon submitters |
| Tiling helpers on GNOME | Tiling Shell 0.98M, gTile 0.74M, Tiling Assistant 0.73M: ≈2.4M installs | EGO |
| KWin tiling script | Krohnkite 176k downloads | KDE Store |
| macOS window tools | Rectangle 30.5k stars (20.2M downloads, inflated); yabai 29.9k; AeroSpace 24.2k; Amethyst 16.4k | GitHub |
| Windows tilers | komorebi 15.5k, GlazeWM 13.2k stars | GitHub |
| Even on Arch | KDE Plasma is installed on 44% of submissions, more than any tiling WM | Opt-in Arch pkgstats submitters |

Hyprland's own census explains why its users chose it, and only that. Among respondents
to the self-selected 2022 census, "eye candy (animations and visuals)" was named the best
part, and it remained a stated reason among 2024 respondents [M]. They picked the
compositor for its material and motion, not for tiling as such.

Omarchy, DHH's opinionated Arch-plus-Hyprland setup, has **48.9k stars**, more than
Hyprland itself. Part of Hyprland's 2025–26 climb in Arch pkgstats is Omarchy installs,
which the note could not separate.

Two refinements for H-4.20. Apple's 2024 built-in tiling offers halves and quarters;
reviewers preferred Rectangle's thirds and sixths [E]. So a Tile ▸ menu with only
halves will look thin (RS-9). niri's scrolling strip of columns is the one genuinely new
window model of the period; it is worth watching, not adopting.

The X11-to-Wayland transition moved effects into the compositor. On Arch, picom fell
from 22.4% to 9.3% of pkgstats submissions, and conky from 21.0% to 6.4%. Programmable
widget shells rose: Quickshell went from 0 to 7.4% of Arch submissions [M]. On KaOS, the
app_server already owns both roles: compositor effects (HLD-07) and replicants as the
widget layer (H-3.16 to H-3.18).

### 2.5 Retro and character followings

**Takeaway.** Bevelled 9x/2000 revivals are the best-proven classic look; Aero is the
growing one. BeOS, Amiga and CDE followings are small for lineage reasons. The best
character signal is a total conversion, not a skin.

| Style | Strongest measured items | Familiarity | Lineage note |
|---|---|---|---|
| Windows 95/98/2000 | Chicago95 6,065 stars; Reactionary Plus 100k downloads; Psion 137k; SE98 icons 41k; 98.css 11.7k stars; new Plasma 6 Win95 ports 8–13k each within a month | **High** (first desktop for most) | Living platform |
| Windows 7 Aero | Se7en Aero decoration 167k (the only retro item in the KDE Store's top 10 Plasma 6 decorations); AeroThemePlasma 1,123 stars in 17 months; 7.css 2.5k | **High** | Living |
| Frutiger Aero (cultural) | 28M TikTok views (Dazed, 2023-02); its subreddit grew over 400% in one month; "100k members" from an undated mod post, **unverified**; largest desktop rice 521 stars | High (2004–13 childhood) | Movement, not a platform |
| Mac OS 8/9 Platinum | Decoration 13.5k; Platinum9 553 stars; system.css 4.0k | Low–moderate | Small Mac base in the 1990s |
| CDE/Motif | NsCDE 2,427 stars, packaged in Fedora and openSUSE; CDE/Motif GTK theme 34.9k, **Pling score 87/100** | Low | Dead Unix-workstation base |
| BeOS/Haiku | Haiku icon theme 19.2k (score 78); Besot Haiku 5–9.5k per entry; GTK ports 7–40 stars | Low | **Dead install base; not held against it** |
| Amiga Workbench | Amiga icons 9.3k; AmigaBuntu 6.6k; amiwm 46 stars; AmiKit XE still sold | Low | **Dead install base; not held against it** |
| Whole retro OS | SerenityOS 34.1k stars | — | "A love letter to '90s user interfaces" |
| Cyberpunk/synthwave | Synthwave '84 5.3k stars; cyberpunk icons 56.7k; GRUB themes 14–58k | — | Mostly palettes, boot screens and icons |
| CRT terminal | cool-retro-term 26.6k stars | — | Cassette-futurist |
| Neumorphism | CSS generator 6.2k stars; essentially no desktop themes | — | Web fad |

For scale, the top flat or modern-macOS themes reach 1–1.8M downloads per store entry.
The classic revivals reach roughly 5–15% of that per entry.

Five readings:

1. **The bevel grammar has the best-proven retro following.** Light-source bevels, always
   visible scroll bars, title-bar gadgets and menu bars recur in every popular revival.
   All of them fit H-8.1, H-8.2, H-7.5 and H-4.8. Discount the 9x numbers for
   familiarity and the grammar still carries Platinum, CDE and Workbench, none of which
   rides on Windows nostalgia.
2. **Totality drives the appeal.** Chicago95's author was "unhappy with" themes that
   stopped at one toolkit. Chicago95 themes GTK2–4, icons, the window manager, the boot
   splash, the shell prompt and sounds. Cyberpunk rices reach GRUB. This is HIG-D5 seen
   from the user's side (RS-7).
3. **The practical failure is HiDPI.** Chicago95 lists "partial support for HiDPI
   monitors". Redmond97 documents 4K icon-scaling overrides. Bitmap assets are the
   most-cited cost of retro themes [E, C]. Fixed structure and vector theme data
   (CP-23, H-9.1) solve it at the platform level.
4. **For BeOS, the icons are the portable part.** The Haiku icon set outperforms every
   Haiku widget theme. Coloured, vector, isometric icons are the BeOS asset with the
   widest appeal. This fits H-15.15: don't recreate the 1990s look, but keep its icons'
   spirit.
5. **Look-appeal exceeds daily use.** Retro web kits (98.css 11.7k stars) out-star
   desktop themes. Many people like the aesthetic as a novelty. KaOS's default needs
   character that survives daily use (CP-21), not a costume.

Critics' points also land on the HIG's side. "Sad cosplay of 1990s unix" (MetaFilter, on
SerenityOS) [C] is the H-15.15 risk. Liquid Glass "fails basic readability" (Web
Designer Depot) [E] is the CP-20 risk. On neumorphism, Simone Marzulli observed that
"almost everything looked ridiculously like buttons, even static divs" [C]. That is a
direct violation of CP-22.

### 2.6 Menu bars and status items: the status-crowding lesson

**Takeaway.** On macOS, users spend heavily to tame a single global bar that mixes app
menus with unbounded third-party status items. Outside macOS, users who want a global bar
are a minority, but a real one. Whatever form Q-07.10 takes, status items need a bounded
place of their own.

| Signal | Figure | Reading |
|---|---|---|
| Ice (menu-bar manager) | 30.3k stars, 803k release downloads | Crowding is a mass problem on macOS |
| Hidden Bar; Dozer (dead) | 15.9k; 8.7k stars | Same |
| Bartender (paid) | Sold silently in 2024; users left over trust | Users pay to manage the status area |
| SketchyBar (replaces the bar) | 12.7k stars | Some replace it entirely |
| Stats (status-area monitor) | 44.2k stars | Status items are wanted; the problem is room |
| Ice "app menu overlap correction" | Feature | Status items collide with app menus, worse with the notch |
| KDE macOS-style top-bar applets | Window Title 151k, kpple menu 111k, Window Title Fork 98k, Window Buttons 89k downloads: ≈0.3M+ | A minority deliberately builds a global bar |
| Windhawk global menu bars | "Mac OS 27 Finder Bar" 4.1k; "Top Bar" 2.0k installs | Windows users barely seek one |
| GNOME top-bar status extensions | Several million EGO installs each (§2.1) | Mainstream users want status visible |

The failure is not the global bar as such. It is one strip shared, at the same time, by
the focused program's menus and an open-ended set of status items from every installed
program. The Amiga's form avoided the collision by alternating: the strip showed status,
and showed menus only while the menu button was held. The Mac-style always-visible bar
does not alternate, so it needs the status items elsewhere.

Implications:

- **For the Deskbar.** H-3.11 already limits what a program SHOULD put on the shelf. The
  evidence says the limit needs teeth: a bound the user sets, a visible overflow, and
  user-chosen order (RS-4). Ice and Bartender exist because macOS has none of these.
- **For Q-07.10.** The status-crowding evidence is a point in favour of the on-demand
  strip's *separation* of status and menus. It is not evidence for hiding menus; nothing
  measured shows demand for that beyond Hide Top Bar. The always-visible Mac-style bar
  remains viable if it carries no third-party status items. The question stays open. The
  P6 comparison should load each bar with a realistic status set, say a dozen items, not
  an empty one.
- **For HIG-D1.** The split between a Windows-like majority and a global-bar minority
  matches the reasoning for making menu placement a preference.

### 2.7 Typography

**Takeaway.** Rices are monospace-first, and icon glyphs ride inside fonts.

- Nerd Fonts is the most-starred project across all four notes: **65.5k stars** [M].
- The patched `ttf-jetbrains-mono-nerd` went from 0.64% to **25.32%** of opt-in Arch
  pkgstats submissions, 2023 to 2026-11. It overtook unpatched JetBrains Mono, at 15.09%
  of the same submissions [M]. Iosevka has 23.6k stars and is popular for narrow, dense
  setting.
- No source measured which proportional UI fonts rices use.

Two different things are going on. Nerd Fonts exists to put **icons in text**: glyphs in
bars, prompts and launchers that take the text colour and scale with the font. That fits
KaOS well. It gives a theme a symbol set that follows H-14.1 sizing and §15.3 roles
(RS-6). **Monospace as the UI font** is a terminal aesthetic. It costs width and
readability in dense proportional layouts, so it belongs among user font choices (H-14.1
already allows it; H-9.2 makes layouts hold), not in a default. Like any glyph, a symbol
glyph needs a tooltip and an accessible name (H-4.8, H-7.4).

### 2.8 Effects: blur, glass and motion

**Takeaway.** Blur and motion are mass-market wants, not only rice wants. The critics'
objections are about legibility and latency, and the HIG already has rules for both.

| Effect | Evidence | Population |
|---|---|---|
| Blur | Blur my Shell **6.4M** installs, more than any menu or tray extension | EGO |
| Compiz-style effects | Coverflow, Burn My Windows, magic lamp, wobbly, cube: ≈6M installs | EGO |
| Blur on KDE | Blur-Glassy 391k; Force Blur 335k (score 90); Panel Colorizer 469k downloads | KDE Store |
| Translucency on Windows | Translucent Windows 185k installs; TranslucentTB 21.3k stars; Mica For Everyone 5.3k | Windhawk, GitHub |
| Motion on Windows | Dock magnification 576k; Windows Animations 181k; genie minimise 115k installs | Windhawk |
| Motion on Linux enthusiasts | "Eye candy (animations and visuals)" is the top draw named by Hyprland census respondents | Self-selected Hyprland users |
| Latency complaints | Auto-hide "less sluggish and janky" 44k installs; "removes the delay" | Windhawk [C] |
| Glass critique | Liquid Glass "fails basic readability"; Apple added a contrast control | Press [E] |
| Borders | Invisible Borders 119k against Bring Back the Borders 6.1k installs | Windhawk |

These effects carry little familiarity. Windows 11 users installing genie minimise and
dock magnification are borrowing from macOS, not restoring their own past. That makes
them a cleaner demand signal than the retro themes.

The GNOME numbers and the Hyprland census agree that material and motion are a reason
people choose and change a desktop. That supports HP-8 and CP-21. The HIG already
constrains them: H-15.8 holds the contrast floor over translucency, H-15.14 keeps it off
text in the default, and H-17.5 requires Reduce motion and Reduce transparency. What it
lacks is a statement that motion must explain (where a window went) and must never delay
input. The "janky" mods show that users treat latency as part of the look. RS-5 adds
this.

Users remove borders far more often than they restore them (119k installs against 6k).
This is a conflict, not a refinement. H-4.10 and H-4.9 need visible edges and a strong
active-window cue. A theme may thin the frame, but it may not remove it.

## 3. Trend table

Columns follow §1.4. **Fam.** = familiarity (how much of the signal is inheritance).
**Dem.** = demand. Verdicts: **Adopt**, **Adopt as option**, **Reject**, **Watch**.
"In HIG" means the HIG already says it; the evidence confirms it. "Arch" percentages are
of opt-in Arch pkgstats submissions; "Debian" percentages are of Debian popcon
submissions.

| # | Trend | Evidence | Fam. | Dem. | Fit | Lineage | Verdict |
|---|---|---|---|---|---|---|---|
| T1 | Persistent dock or taskbar | EGO ≈20.3M; Ubuntu ships one; Open-Shell 10.3M; MS 2026 reversal | High | Very high | Fits H-3.8, H-3.9, CP-19 | — | **Adopt** (in HIG) |
| T2 | App bar on any edge, by drag and setting | MS "most requested"; StartAllBack; Windhawk top/vertical 22k/17k | High | High, paid | Fits H-3.8 (drag as well, where MS refused) | — | **Adopt** (in HIG) |
| T3 | Labelled, ungrouped app entries | Windhawk 38k/32k; MS 2026 | High | Moderate, paid | Fits H-3.9 | — | **Adopt** (in HIG) |
| T4 | Full context menus, no "more options" | Windhawk 57k + registry; top press gripe | Moderate | High | Fits CP-1, CP-4 | — | **Adopt** (in HIG) |
| T5 | Denser shell chrome | Taskbar height 337k; tray spacing 50k; MS smaller buttons | Low | High | Fits HIG-D4, H-9.7 | — | **Adopt** (in HIG) |
| T6 | Tray and status indicators | AppIndicator 3.3M EGO, on 7% of Debian GNOME machines; top-bar indicators millions | High | Very high | Fits H-3.11; needs a bound | — | **Adopt** with RS-4 |
| T7 | One theme over every surface | Windhawk stylers ≈3.47M; User Themes 8.0M; adw-gtk3-dark 115k/month | Low | **Very high** | Fits HIG-D5, H-15.3 | — | **Adopt** (core differentiator) |
| T8 | Named-role palettes ported everywhere | Catppuccin 457 ports, 1,508 topic repos; Dracula 524 repos | Low | High (developer-skewed) | Refines §15.3 | — | **Adopt**: RS-1, RS-2 |
| T9 | Light and dark from one role map | Catppuccin flavours; dark Win32 menus 85k | Low | High | Refines §15.3, H-17.4 | — | **Adopt**: RS-1 |
| T10 | Palette from wallpaper | pywal 9.1k stars | Low | Low–moderate | Neutral if held to H-15.8 | — | **Watch** |
| T11 | Glyph icon fonts | Nerd Fonts 65.5k stars; JetBrains Mono Nerd on 25.3% of Arch | Low | High (enthusiast) | Refines §14, §15.1 | — | **Adopt**: RS-6 |
| T12 | Monospace UI text | Same packages | Low | Enthusiast only | Conflicts with dense proportional UI | — | **Adopt as option** (user font; no change) |
| T13 | Blur and translucency | Blur my Shell 6.4M; Translucent Windows 185k; Force Blur 335k | Moderate (Aero) | Very high | Fits as material; conflicts behind text (H-15.14) | — | **Adopt as option**: RS-5 |
| T14 | Purposeful motion | Compiz-style ≈6M; Windows Animations 181k; Hyprland census draw | Low | High | Fits CP-22 if it explains; H-17.5 | — | **Adopt as option**: RS-5 |
| T15 | Transplanted flourishes (dock magnification, genie, islands) | 576k, 115k, 113k | Low (macOS envy) | High | Neutral; not house style | — | **Watch** (RQ-5) |
| T16 | Chrome removal (borderless, hidden bars, merged title bars) | Invisible Borders 119k; Hide Top Bar 2.1M; Unite 0.75M | Low | Moderate | **Conflicts** H-4.5, H-4.9, H-4.10, H-7.4 | — | **Reject** |
| T17 | Large gaps and big corner radii | Rice signature (inference from tooling) | — | Enthusiast | Conflicts CP-6, CP-7 | — | **Reject** |
| T18 | Keyboard-only tiling WM as the desktop | Hyprland on 20.8% of Arch, 0.18% of Debian; no all-Linux share exists | — | Enthusiast | Conflicts CP-24, HP-5 | — | **Reject** as default |
| T19 | Snap and tile assists over overlapping windows | GNOME helpers ≈2.4M; Rectangle 30.5k; Windows tilers 28.6k stars | Low | High | Fits CP-24, H-4.20 | — | **Adopt as option**: RS-9 |
| T20 | Scrollable tiling strip | niri on 8.19% of Arch, 284 Debian machines; 29.7k stars | — | Enthusiast | Untested beside Stack & Tile | — | **Watch** |
| T21 | Menu-bar status managers | Ice 30.3k; Hidden Bar 15.9k; Bartender paid | — | High (macOS) | Evidence for separating status from menus | — | **Adopt** lesson: RS-4 |
| T22 | Global menu bar off macOS | KDE applets ≈0.3M+; Windhawk 4k/2k | Low | Moderate minority | Fits HIG-D1 as a preference | — | **Adopt as option** (in HIG) |
| T23 | Programmable widget layer | Quickshell on 7.4% of Arch; Stats 44.2k; Rainmeter 6.3k; conky declining | — | Moderate | Fits H-3.16 to H-3.18 (replicants) | — | **Adopt as option** (in HIG) |
| T24 | Total-conversion themes | Chicago95 (boot to prompt); cyberpunk GRUB 58k; Reactionary SDDM 36k | — | Moderate | Fits HIG-D5, H-13.12 | — | **Adopt**: RS-7 |
| T25 | Pre-packaged rices ("dots") | Omarchy 48.9k; end-4 16.9k; Caelestia 13.8k stars; breakage complaints | — | High (enthusiast) | Fits as data packages (H-15.2) | — | **Adopt as option**: RS-7 |
| T26 | 9x/2000 bevel grammar | Chicago95 6.1k; Reactionary 100k; RetroBar 965k; 98.css 11.7k | **Very high** | Moderate | Fits H-8.1, H-8.2 | Living | **Adopt** grammar; no period copy (H-15.15) |
| T27 | Aero gloss and Frutiger Aero | Se7en Aero 167k; AeroThemePlasma 1.1k/17 months; 28M TikTok views | **Very high** | Moderate, rising | Partial: gloss on chrome, never behind text | Living | **Adopt as option** (candidate 10) |
| T28 | macOS and Windows clone themes | WhiteSur to 1.6M; We10XOS 305k; Win11 icons 1.0M | **Very high** | High | Neutral: user themes allowed; shipped ones barred from copying | — | **Reject** for shipped themes |
| T29 | Saturated, gradient colour | Sweet 1.78M; Candy icons 3.1M (Papirus 2.8M close) | Low | High | Supports "flat is boring", partly | — | **Adopt** as lesson for defaults |
| T30 | CDE/Motif workstation | NsCDE 2.4k; CDE theme 34.9k, score 87 | Low | Low | Fits bevels, front panel; clutter risk | Dead base | **Watch**: draw in round 2 |
| T31 | BeOS/Haiku and Amiga looks | Haiku icons 19.2k; Besot 5–9.5k; Amiga ≤9.3k | Low | Low | Native conventions | **Dead base: not counted** | Conventions **Adopt** on merit; look per H-15.15 |
| T32 | Neumorphism | Web-only, 6.2k stars | — | Low | **Conflicts** CP-22 | — | **Reject** |
| T33 | Liquid Glass copies | Tahoe GTK 4.7k; Tahoe GNOME 1.1k stars | Moderate | Low | Conflicts H-15.8 behind text | — | **Reject** behind text; **Watch** on chrome |
| T34 | Wheel over chrome adjusts values | Taskbar volume by scroll 189k; per-app 54k | Low | High | Fits HIG-D8 (wheel = scroll/adjust) | — | **Adopt**: RS-8 |
| T35 | Middle-click closes taskbar entries | Windhawk 68k | Moderate | Moderate | **Conflicts** H-7.1, HIG-D8 | — | **Reject** (settled) |
| T36 | Icon homogenisation backlash | Tahoe squircle critique; "Free the icons" | — | High (press) | Supports H-15.6, CP-21 | — | **Adopt** (no forced icon mask) |

## 4. Implications for the round-1 candidates

### 4.1 Backed by a following, or original

"Backed" means an existing, measured following for the look. It is not a verdict on the
design. Original directions are not weaker for having no following; they simply carry
no borrowed evidence, and none of the risks of borrowed familiarity either.

| # | Candidate | Following | Evidence | Lens note |
|---|---|---|---|---|
| 00 | Interim plain | — | — | Not a candidate for character |
| 01 | Graphite Amber | **Backed** (bevel grammar) | Platinum 13.5k, Platinum9 553 stars; the wider bevel revival (T26) | Platinum carries little Windows familiarity, so its support is cleaner |
| 02 | Liquid Light | Partly backed | Modern macOS copies huge (familiarity); Aqua revivals small (26k); translucency demand (T13) | Inherits the Liquid Glass legibility critique |
| 03 | Neon Noir | **Backed** as palette and mood | Synthwave 5.3k; Cyberpunk-Neon 848 stars, 37.8k; cyberpunk icons 56.7k | The following is for palettes and boot screens; bevels on dark neon are original and must keep depth legible (H-8.2) |
| 04 | Workbench Revival | Small, by lineage | Amiga items ≤9.3k | **Lineage**: not held against it. Amiga conventions win ties on merit |
| 05 | Letterpress | Original | No measurable desktop following | — |
| 06 | Instrument | Adjacent | Cassette futurism (cool-retro-term 26.6k) and screen design in games and TV | Few desktop examples |
| 07 | Solar Tab | Original | BeOS tab lineage only | **Lineage** |
| 08 | Nocturne | **Backed** | Dark themes lead the flat baselines (Sweet, Nordic); Catppuccin Mocha | — |
| 09 | Riso Pop | Original | None for risograph desktops | Flat-but-outlined; closest to the flat style the owner finds boring |
| 10 | Daylight Aero | **Backed**, high familiarity | Se7en Aero 167k; AeroThemePlasma; Frutiger Aero wave with thin desktop supply | Strong demand with few full themes: an opening, but discount for familiarity |
| 11 | Blueprint | Original | None | — |
| 12 | Atomic | Adjacent | Retro-futurism; few desktop examples | — |

### 4.2 Styles not yet tried

| Style | Why it is worth drawing | Evidence | Risk |
|---|---|---|---|
| **CDE/Motif workstation** | Dense bevels, a strong front panel, saturated slate and teal; high rating | NsCDE 2,427 stars; CDE/Motif theme score 87/100 | "Too cluttered" critique [C]; front panel must not hide menus (CP-1) |
| **Cassette futurism** | Amber or green phosphor, VFD readouts, membrane keys; mainstream in games and TV | cool-retro-term 26.6k; *The Ringer* on sci-fi screens "stuck in the 70s" | Mono-heavy type; scan-line effects behind text breach H-15.8 |
| **Warm "comfy" palette on bevelled widgets** | Gruvbox or Everforest warmth with real depth: almost absent from the stores | Gruvbox 15.9k stars and 151k GTK downloads; Everforest GTK 66.6k | Low-contrast pastels need the non-text floor (Q-HIG.9) |
| **Crisp pixel** | Hard edges, integer-scaled vector drawing, bitmap feel without bitmaps | SerenityOS 34.1k; 98.css 11.7k | Must be vector at every scale; the bitmap HiDPI failure is the most-cited retro cost |
| Redmond grey bevel | The most popular revival | T26 | High familiarity; H-15.15 bars a period copy, so only the grammar transfers |

### 4.3 The market gap

No theme family on any platform combines the four things the evidence values:

1. **Totality**: boot, login, chrome, widgets, icons, pointers, sounds and terminal, as Chicago95 does.
2. **HiDPI vector rendering at every scale**, which Chicago95 and Redmond97 lack.
3. **Honest bevels**: depth that encodes affordance (CP-22), which rice palettes lack.
4. **Portable colour roles**, so Catppuccin or Gruvbox users keep their palette.

Rice culture has (4) without (3). Retro revivals have (1) and (3) without (2). The
platform vendors block (1). KaOS's fixed structure, vector theme data and all-reaching
theme engine (CP-23, HIG-D5) supply (1) and (2) by construction. RS-1 to RS-3 and RS-7
would supply the rest.

## 5. Proposed HIG changes

**Decided 2026-12-21 (HIG-D13): all nine adopted** into [01-hig.md](01-hig.md) as follows. RS-3 is strengthened to MUST, and RS-9's edge drag excludes the edge the Deskbar occupies.

| RS | HIG rule |
|---|---|
| RS-1 | H-15.16 |
| RS-2 | H-15.17 |
| RS-3 | H-15.18 |
| RS-4 | H-3.11, H-3.11a |
| RS-5 | H-15.19 |
| RS-6 | H-15.21 |
| RS-7 | H-15.20 |
| RS-8 | H-7.6 |
| RS-9 | H-4.20 |

The proposals as written, kept for the record. RFC 2119 verbs are used here only.

| # | Proposal | Touches | Evidence |
|---|---|---|---|
| **RS-1** | **A versioned semantic role schema.** Theme data MUST declare the role-schema version it targets. The schema MUST name every role in §15.3 and add: focused and unfocused window border; a 16-slot terminal (ANSI) map; and the symbol-glyph ink (RS-6). A theme SHOULD supply light, dark and high-contrast flavours from one role map. A newer schema MUST be able to load an older theme, filling new roles from documented defaults | §15.3, H-15.7, H-17.4 | Catppuccin, base16 (§2.3) |
| **RS-2** | **Palette import and export.** The theme tool SHOULD import base16/tinted-theming, Catppuccin and iTerm2 palettes, and SHOULD export KaOS roles to the same formats. Import MUST map source colours to KaOS roles through an editable mapping, not by hue alone. It MUST refuse or flag any mapping that breaches H-15.8 or H-15.9, naming the role pairs that fail. The user MAY override any single role afterwards | §15.3, §15.4, H-15.1 | Catppuccin's 457 ports; Batsov's "invisible" variables |
| **RS-3** | **Depth derived from surface roles.** The theme engine SHOULD derive bevel highlight and shadow from each surface role when a theme does not specify them, so a flat imported palette draws all five depth states (§8.1) distinguishably. A theme MAY override the derivation | §8.1, H-8.2, §15.1 | Rice palettes are flat; "flat is boring" |
| **RS-4** | **A bounded status area, separate from program menus.** Status items MUST live on the Deskbar shelf, or in the status state of the on-demand strip if that is adopted. They MUST NOT share a strip with a program's menus at the same moment. The shelf MUST have a capacity the user sets. Items beyond it MUST go to a visible overflow control, never vanish. The user MUST be able to reorder and hide items by dragging. A program SHOULD NOT add more than one shelf item. If the always-visible global bar (HIG-D1) is chosen, it MUST NOT carry third-party status items | §3.2 H-3.11, §5.1, Q-07.10, Q-HIG.3 | Ice 30.3k, Hidden Bar 15.9k, Bartender; Ice's overlap correction |
| **RS-5** | **Blur, translucency and motion as opt-in theme effects.** Each effect MUST be a separate switch in theme data and in Appearance, and MUST obey Reduce motion and Reduce transparency (H-17.5). The contrast floor MUST be measured over the worst region of the backdrop the effect can show (CP-20). Motion MUST show where something came from or went, MUST NOT delay input or the first frame of feedback (H-13.1, H-4.21), and SHOULD be interruptible. The default theme SHOULD NOT blur behind text (H-15.14) | §15.4, §15.5, §17, H-4.21, H-13.1 | Blur my Shell 6.4M; Hyprland census; "janky" mods; Liquid Glass critique |
| **RS-6** | **A symbol font in the theme.** A theme SHOULD supply a vector symbol set (window gadgets, Deskbar status, toolbar and alert glyphs) that is sized from the system font and coloured from roles. Programs MUST request symbols by name, not by code point. A symbol MUST NOT be a control's only signifier where H-4.8 or H-8.9 requires a label, tooltip or accessible name | §14, §15.1, H-4.8, H-15.6 | Nerd Fonts 65.5k stars; JetBrains Mono Nerd on 25.3% of Arch pkgstats submissions; the round-1 gadget-glyph fix |
| **RS-7** | **Total theme packages.** A theme package SHOULD be able to cover chrome, controls, icons, pointers, sounds, symbol font, terminal palette, boot and login screens and the desktop backdrop. It MUST be data only (H-15.2) and MUST carry its schema version (RS-1). Applying one MUST follow Use, Save, Cancel (HIG-D7), so a bad package is one Cancel from undone. Packages SHOULD be shareable as single documents | §15.1, §15.2, H-13.12, §11.2 | Chicago95's completeness; Omarchy and "dots"; breakage complaints |
| **RS-8** | **The wheel adjusts values over the Deskbar.** The wheel over a Deskbar status item that shows a value (volume, brightness) SHOULD adjust that value, with the same modifiers as H-7.6. The middle button gains no new role (H-7.1) | §7.1, §7.2, §3.2 | Taskbar volume by scroll 189k; per-app 54k |
| **RS-9** | **Tile presets beside Stack & Tile.** The window menu's Tile ▸ SHOULD offer halves, thirds and quarters of the screen, by menu and by a drag to an edge with a visible preview. Overlapping windows MUST remain the default (H-4.20) | §4.4 H-4.15, §4.6 H-4.20 | GNOME helpers ≈2.4M; Rectangle over Sequoia's halves |

## 6. Open questions for the owner

| # | Question | Why it is open |
|---|---|---|
| RQ-1 | Should a behaviour KaOS has shipped stay available as a preference when a default changes, even if it fails the 90% test (CP-30)? | Windows's 2026 lesson: removing an option costs more goodwill than changing a default. CP-30 pulls the other way |
| RQ-2 | For RS-4, is the shelf bound a count or a width, and what is the default? | No source measured how many status items users keep |
| RQ-3 | Should the P6 comparison for Q-07.10 load each bar with a realistic status set? | The crowding evidence only shows up under load; an empty bar flatters the global form |
| RQ-4 | Which untried styles go into round 2: CDE/Motif, cassette futurism, warm-on-bevel, crisp pixel? | §4.2; each has some evidence and none is drawn |
| RQ-5 | Should transplanted flourishes (dock magnification, genie, status islands) be possible as user add-ons, and through what extension point, given that themes are data (H-15.2)? | High Windows demand (T15); no fit with house style; no mechanism in the HIG |
| RQ-6 | Should RS-2 include wallpaper-derived palettes (pywal) as a generator held to the contrast floor? | Moderate interest; risk of failing H-15.9 on busy wallpapers |
| RQ-7 | Should the default theme borrow a proven following (bevel grammar, Aero) or be original? | Borrowed looks bring familiarity and evidence; H-15.15 and CP-21 favour an original identity |

## 7. Gaps and limits

- **No source gives any window manager's share of Linux desktops.** Arch pkgstats counts
  installs on an enthusiast distro, Debian popcon counts installs on a server-heavy one,
  the Hyprland census counts its own users' answers, and Steam's survey splits Linux by
  distribution only.
- **Reddit could not be reached.** Every r/unixporn and r/FrutigerAero figure (subscribers,
  top posts, tag counts) is missing. The enthusiast picture rests on Arch pkgstats, GitHub
  stars and the Hyprland census. A Pushshift or Arctic Shift dump would fill this.
- **Lifetime, non-unique counts.** EGO, KDE Store and GitHub release counts include
  reinstalls and updates; ExplorerPatcher's and Rectangle's are inflated by auto-update.
  The KDE Store's counting method is unpublished.
- **Windhawk's `users` field** may count active or lifetime installs; this is unconfirmed.
- **Arch pkgstats** was poisoned in January 2026 and cleaned, and the 2026-11 sample is
  33,571 submissions. Late-2026 values are noisy.
- **No sales data** for StartAllBack, Start11, WindowBlinds, Bartender or Magnet.
- **Unverified claims** not relied on: the 2021 Feedback Hub ranking (BleepingComputer,
  403); r/FrutigerAero's 100k members (undated); TikTok counts after February 2023; a
  blog claim that top Windows rices skew retro; Flathub theme runtimes being
  auto-installed; Gradience's archival.
- **gnome-info-collect** is cited only for "83% of participants had installed
  extensions", and only via Slashdot.
- **No data at all** on persistent scroll bars, minimise-button use, tabbed title bars,
  spatial against list settings, the Amiga menu toggle, or usability studies of rices.
- **No mainstream data for Ubuntu** (no public popcon), for Fedora editions, or for Mint
  after March 2024.
- **Element recurrence** in retro themes (the §2.5 bevel reading) rests on the identity of
  the named themes, not on a content analysis of screenshots.

## 8. Sources

Full citations, with per-figure links, are in the notes. The principal sources, all read
on 2026-12-21 unless dated:

| Source | Date | Used for | Note |
|---|---|---|---|
| [Arch pkgstats API](https://pkgstats.archlinux.de/) | 2026-11 latest month | Arch install shares | [linux_unixporn.md](rice-notes/linux_unixporn.md) |
| [Hyprland forum: pkgstats poisoned](https://forum.hypr.land/t/arch-pkgstats-database-poisoned/1277) | 2026-01 | Data caveat | same |
| [Vaxry, 2022 census](https://blog.vaxry.net/articles/2022-censusResults); [2024 census](https://blog.vaxry.net/articles/2024-fourth-census) | 2022-08; 2024-05 | Hyprland users' stated motives | same |
| [DHH, "Omarchy is out"](https://world.hey.com/dhh/omarchy-is-out-4666dd31) | 2025-06 | Packaged rices | same |
| [Catppuccin ports](https://catppuccin.com/ports); [style guide](https://github.com/catppuccin/catppuccin/blob/main/docs/style-guide.md) | — | Role model | same |
| [Batsov, "Batppuccin"](https://batsov.com/articles/2026/03/29/batppuccin-my-take-on-catppuccin-for-emacs/) | 2026-03-29 | Generated-port failure | same |
| [ryanoasis/nerd-fonts](https://github.com/ryanoasis/nerd-fonts) and other GitHub repos via the API | — | Stars | all notes |
| [extensions.gnome.org API](https://extensions.gnome.org/extension-query/?sort=downloads&n_per_page=40) | — | GNOME extensions | [mainstream_distros.md](rice-notes/mainstream_distros.md) |
| [OMG! Linux, EGO counts](https://www.omglinux.com/gnome-extensions-website-download-count/) | 2023-03-11 | Growth baseline, counting method | same |
| [Slashdot on gnome-info-collect](https://tech.slashdot.org/story/23/01/23/0355247/83-of-gnome-users-installed-extensions-survey-shows) | 2023-01 | 83% figure (secondary) | same |
| [KDE Store OCS API](https://api.kde-look.org/ocs/v1/content/data?categories=722&sortmode=down&format=json); Pling OCS | — | KDE and GTK downloads | mainstream, retro |
| [Debian popcon by_inst](https://popcon.debian.org/by_inst) and Wayback snapshots | 2026-12-21; 2018–2024 | Debian baseline | mainstream |
| [Flathub stats API](https://flathub.org/api/v2/stats/com.mattjakeman.ExtensionManager) | — | Tools and theme runtimes | mainstream |
| [Steam Hardware Survey](https://store.steampowered.com/hwsurvey/Steam-Hardware-Software-Survey-Welcome-to-Steam) | 2026-11 | Distro shares (no WM split) | mainstream |
| [Linux Mint blog](https://blog.linuxmint.com/?m=202404) | 2024-04 | Edition traffic | mainstream |
| [gHacks on Zorin OS 18.1](https://www.ghacks.net/2026/04/18/zorin-os-18-1-released-with-windows-app-detection-expansion-as-downloads-pass-3-3-million/); [TechRepublic](https://www.techrepublic.com/article/news-zorin-os-2m-downloads-windows-10-support-ends/) | 2026-04; 2026-01 | Windows switchers | mainstream |
| [grassmunk/Chicago95](https://github.com/grassmunk/Chicago95) | — | Totality; HiDPI gap | [retro_and_character.md](rice-notes/retro_and_character.md) |
| [NsCDE](https://github.com/NsCDE/NsCDE); [SerenityOS](https://github.com/SerenityOS/serenity) | — | CDE; whole retro OS | same |
| [Dazed on Frutiger Aero](https://www.dazeddigital.com/life-culture/article/58103/1/what-is-frutiger-aero-aesthetic-tiktok-msn-messenger-windows-vista-noughties) | 2023-02-03 | Movement size, motives, critique | same |
| [Marzulli, "Is skeuomorphism back"](https://blog.simone.computer/is-skeumorphism-back); [Web Designer Depot on Liquid Glass](https://webdesignerdepot.com/?p=65137) | 2025-06 | Neumorphism; glass legibility | same |
| [Windhawk catalogue](https://mods.windhawk.net/catalog.json) | — | Windows mods | [windows_macos_customisation.md](rice-notes/windows_macos_customisation.md) |
| [valinet/ExplorerPatcher](https://github.com/valinet/ExplorerPatcher); [Open-Shell](https://github.com/Open-Shell/Open-Shell-Menu) | — | Restorers | same |
| [Tom's Hardware on 24H2 blocks](https://www.tomshardware.com/software/operating-systems/microsoft-stifles-third-party-interface-customization-apps-in-windows-11-version-24h2) | 2024 | Vendor hostility | same |
| [Windows Insider Blog](https://blogs.windows.com/windows-insider/2026/05/15/improving-windows-quality-making-taskbar-and-start-more-personal/) | 2026-05-15 | Microsoft's restoration | same |
| [Steam: WindowBlinds 11](https://store.steampowered.com/app/2294630) | — | Paid skinning reception | same |
| [jordanbaird/Ice](https://github.com/jordanbaird/Ice); [AppleInsider on Bartender](https://appleinsider.com/articles/24/06/05/bartender-apps-new-owner-has-burnt-years-of-good-will-with-a-lack-of-transparency) | 2024-06 | Status crowding | same |
| [MacRumors on Sequoia tiling](https://www.macrumors.com/2024/06/12/macos-sequoia-window-tiling/) | 2024-06-12 | Built-in tiling limits | same |
| [Rogue Amoeba, "Free the icons"](https://weblog.rogueamoeba.com/2026/06/26/free-the-icons/) | 2026-06-26 | Icon homogenisation | same |
| [MakeUseOf on El Capitan](https://www.makeuseof.com/tag/el-capitan-end-mac-customization/) | 2015 | End of macOS theming | same |
