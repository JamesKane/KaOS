<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Linux and BSD desktop "rices" (r/unixporn and similar), 2018 to 2026

Compiled 2026-12-21. Evidence grades used throughout:

- **[M] measured**: GitHub API star counts, Arch `pkgstats` install shares, survey percentages.
- **[E] expert opinion**: project maintainers, journalists.
- **[C] crowd sentiment**: forum and Reddit comments.

Method notes:

- **GitHub stars** were read live through the GitHub REST API (`gh api repos/<owner>/<repo>`) on 2026-12-21. Each figure links to its repository page.
- **Arch `pkgstats` figures** come from the public API (`https://pkgstats.archlinux.de/api/packages/<name>` and `/series`). "Popularity" is the percentage of the month's opted-in Arch submissions that have the package installed. The January figure of each year is quoted.
  - The latest month available is 2026-11, with only **33,571 samples**. That base is small, so treat late-2026 values as noisy.
  - In January 2026 the pkgstats database was found "poisoned" with "millions of bogus entries", and the administrators removed them ([Hyprland forum, 2026-01-05/07](https://forum.hypr.land/t/arch-pkgstats-database-poisoned/1277)).
  - pkgstats measures *installed on Arch*, not *shown on r/unixporn*. It is the best long-run proxy I found, but it is a proxy.
- **Reddit was not reachable.** reddit.com JSON returned non-JSON (blocked) and a redlib mirror returned 403. I could not pull r/unixporn subscriber counts or top-post scores directly. See the Gaps sections.

## 1. What dominates r/unixporn over the period: WMs/compositors, bars, visual signatures

### Takeaway
The measured centre of gravity moved twice:

- **2018 to 2022:** X11 tiling. i3 (with gaps), bspwm and awesome, plus polybar, picom and conky.
- **2023 to 2026:** Wayland. Hyprland, with Waybar and then QML/JS shells (AGS, then Quickshell-based shells such as Caelestia and Noctalia). niri is the fastest riser of 2025–26.

Hyprland's own census shows r/unixporn was its launch channel. In 2022, 71% of respondents found it there. By 2024 that had fallen to 32%, with YouTube at 33%. Ricing distribution shifted from screenshots to video and to pre-packaged "dots" and opinionated distros such as Omarchy.

### Cited Findings

**WM/compositor install share on Arch** [M] (pkgstats, % of submissions, January of each year → 2026-11)

- **Hyprland:** 2023 0.51 → 2024 4.74 → 2025 8.23 → 2026 14.84 → Nov 2026 **20.81**. It is now the most-installed standalone WM/compositor on Arch. — [pkgstats hyprland](https://pkgstats.archlinux.de/packages/hyprland)
- **i3-wm:** 2018 15.67 → 2020 10.86 → 2022 8.36 → 2023 14.09 → 2024 14.48 → 2025 14.5 → 2026 12.04 → Nov 2026 **9.59**. — [pkgstats i3-wm](https://pkgstats.archlinux.de/packages/i3-wm)
  - The 2023 jump coincides with the i3-gaps fork being merged into i3, so gaps users moved back into the `i3-wm` package. This explanation is a reader comment [C], not a measured cause. — [Linuxiac, 2025-12-07](https://linuxiac.com/which-desktop-environment-do-arch-linux-users-prefer/)
- **sway:** 2018 4.34 → 2021 9.71 → 2023 12.7 → 2026 11.95 → Nov 2026 **11.83**. Flat since 2023. — [pkgstats sway](https://pkgstats.archlinux.de/packages/sway)
- **niri** (scrollable tiling): 2024 0.01 → 2025 0.74 → 2026 5.07 → Nov 2026 **8.19**. — [pkgstats niri](https://pkgstats.archlinux.de/packages/niri)
- **bspwm:** peaked at 4.26 in 2021, then fell to **1.32** by Nov 2026. — [pkgstats bspwm](https://pkgstats.archlinux.de/packages/bspwm)
- **awesome:** 9.52 in 2019 → **2.62** in Nov 2026. — [pkgstats awesome](https://pkgstats.archlinux.de/packages/awesome)
- **Other Nov 2026 values:**
  - openbox 6.61 ([pkgstats](https://pkgstats.archlinux.de/packages/openbox))
  - qtile 0.96 ([pkgstats](https://pkgstats.archlinux.de/packages/qtile))
  - xmonad 0.85 ([pkgstats](https://pkgstats.archlinux.de/packages/xmonad))
  - river 0.58 ([pkgstats](https://pkgstats.archlinux.de/packages/river))
  - dwm 0.41 ([pkgstats](https://pkgstats.archlinux.de/packages/dwm)). The Arch package undercounts dwm, because most dwm users build it from source.
- **For scale, the full DEs:**
  - KDE `plasma-workspace` was 25.68 in 2018 and **44.01** in Nov 2026 ([pkgstats](https://pkgstats.archlinux.de/packages/plasma-workspace)).
  - `gnome-shell` was **16.28** in Nov 2026 ([pkgstats](https://pkgstats.archlinux.de/packages/gnome-shell)).
  - Linuxiac's December 2025 reading: KDE 38.36%, GNOME 19.84%, Xfce 10.73%; i3 12.75%, Hyprland 12.58%, Sway 12.43%, Openbox 7.9%. — [Linuxiac, 2025-12-07](https://linuxiac.com/which-desktop-environment-do-arch-linux-users-prefer/)

**GitHub stars** [M] (repository creation date in brackets)

| Repository | Stars | Created |
|---|---|---|
| [hyprwm/Hyprland](https://github.com/hyprwm/Hyprland) | 41,030 | 2022-03 |
| [niri-wm/niri](https://github.com/YaLTeR/niri) | 29,676 | 2023-08 |
| [swaywm/sway](https://github.com/swaywm/sway) | 17,645 | 2015-08 |
| [i3/i3](https://github.com/i3/i3) | 10,655 | 2015-02 |
| [baskerville/bspwm](https://github.com/baskerville/bspwm) | 8,358 | 2012-07 |
| [awesomeWM/awesome](https://github.com/awesomeWM/awesome) | 7,017 | 2014-03 |
| [qtile/qtile](https://github.com/qtile/qtile) | 5,324 | 2008-08 |
| [riverwm/river](https://github.com/riverwm/river) | 4,380 | 2020-03 |

**Hyprland census** [M] (self-selected survey)

- **First census (9–12 August 2022):** 106 replies. 71% found Hyprland via r/unixporn. 46% used it as their only environment. "Eye candy (animations and visuals)" was named the best part. — [Vaxry, 2022](https://blog.vaxry.net/articles/2022-censusResults)
- **Fourth census (May 2024):** twice as many replies as the previous census.
  - Discovery: r/unixporn fell from 44% to 32%, while YouTube rose from 22% to 33%.
  - About 70% use Hyprland exclusively, and over 30% use plugins.
  - Arch, Arch-based and Nix make up 85% of respondents.
  - Animations remain a stated reason for choosing it. — [Vaxry, 2024](https://blog.vaxry.net/articles/2024-fourth-census)
- Hyprland first reached #1 on GitHub Trending on 2023-10-17. — [Trendshift](https://trendshift.io/repositories/1676)

**Pre-packaged rices ("dots") and opinionated distros** [M]

| Repository | Stars | Created |
|---|---|---|
| [end-4/dots-hyprland](https://github.com/end-4/dots-hyprland) | 16,933 | 2022-12 |
| [caelestia-dots/shell](https://github.com/caelestia-dots/shell) | 13,838 | 2025-01 |
| [noctalia-dev/noctalia](https://github.com/noctalia-dev/noctalia) | 12,838 | 2025-07 |
| [JaKooLit/Hyprland-Dots](https://github.com/JaKooLit/Hyprland-Dots) | 3,618 | 2023-10 |
| [omacom/omarchy](https://github.com/basecamp/omarchy) | 48,851 | 2025-06 |

- Omarchy has more stars than Hyprland itself.
- DHH announced Omarchy on 2025-06-26 as an opinionated Arch plus Hyprland setup. — [DHH, "Omarchy is out"](https://world.hey.com/dhh/omarchy-is-out-4666dd31)
- It later launched the Omacom foundation with $8M of backing. — [It's FOSS](https://itsfoss.com/news/omarchy-launches-omacom-foundation/)
- Omacom became Hyprland's exclusive sponsor in August 2026. — [omarchy.org, 2026-08](https://omarchy.org/news/2026/08/omacom-foundation-to-be-exclusive-hyprland-sponsor/)
- Inference: part of Hyprland's 2025–26 pkgstats climb is Omarchy installs rather than hand-made rices. I could not separate the two.

**Bars, widgets and shells** [M]

pkgstats, % of Arch submissions:

- **Waybar:** 2020 3.1 → 2022 7.41 → 2024 10.26 → 2025 13.57 → 2026 20.33 → Nov 2026 **22.66**. — [pkgstats waybar](https://pkgstats.archlinux.de/packages/waybar)
- **Polybar:** 2018 2.68 → 2021 **10.12** (peak) → 2024 6.63 → Nov 2026 **4.47**. — [pkgstats polybar](https://pkgstats.archlinux.de/packages/polybar)
- **eww:** **1.21** in Nov 2026 (the AUR/git builds are likely undercounted). — [pkgstats eww](https://pkgstats.archlinux.de/packages/eww)
- **Quickshell:** 2025 0.05 → 2026 2.62 → Nov 2026 **7.42**. — [pkgstats quickshell](https://pkgstats.archlinux.de/packages/quickshell)

GitHub stars:

| Repository | Stars |
|---|---|
| [Alexays/Waybar](https://github.com/Alexays/Waybar) | 12,275 |
| [polybar/polybar](https://github.com/polybar/polybar) | 15,400 |
| [elkowar/eww](https://github.com/elkowar/eww) | 12,804 |
| [Aylur/ags](https://github.com/Aylur/ags) | 3,125 |
| [quickshell mirror](https://github.com/quickshell-mirror/quickshell) | 3,310 |

**Compositor, launcher, notification and terminal tooling** (pkgstats, Nov 2026 unless stated) [M]

- **picom** (the X11 compositor for blur, rounded corners and shadows): 22.43 in 2021 → **9.3**. This tracks the X11 → Wayland move. — [pkgstats picom](https://pkgstats.archlinux.de/packages/picom)
- **conky:** 20.98 in 2019 → 10.39 in 2022 → **6.42**. A measured decline of conky. — [pkgstats conky](https://pkgstats.archlinux.de/packages/conky)
- **Launchers:**
  - rofi 23.29 ([pkgstats](https://pkgstats.archlinux.de/packages/rofi))
  - wofi 12.21 ([pkgstats](https://pkgstats.archlinux.de/packages/wofi))
  - fuzzel 10.99 ([pkgstats](https://pkgstats.archlinux.de/packages/fuzzel))
- **Notification daemons:**
  - mako 14.42 ([pkgstats](https://pkgstats.archlinux.de/packages/mako))
  - dunst 13.94 ([pkgstats](https://pkgstats.archlinux.de/packages/dunst))
- **Terminals:**
  - kitty 32.46 ([pkgstats](https://pkgstats.archlinux.de/packages/kitty))
  - alacritty 26.32 ([pkgstats](https://pkgstats.archlinux.de/packages/alacritty))
  - foot 17.09 ([pkgstats](https://pkgstats.archlinux.de/packages/foot))
  - ghostty 13.07 ([pkgstats](https://pkgstats.archlinux.de/packages/ghostty))
  - wezterm 3.96 ([pkgstats](https://pkgstats.archlinux.de/packages/wezterm))
- **The "fetch" screenshot staple:**
  - neofetch 7.81 (2018) → 44.61 (2023 peak) → **17.9** ([pkgstats](https://pkgstats.archlinux.de/packages/neofetch)). The reason for the fall is not sourced here.
  - fastfetch 0.93 (2023) → **47.72** ([pkgstats](https://pkgstats.archlinux.de/packages/fastfetch)).
  - Together they show how central the terminal-plus-system-info screenshot is.
- **Other tools:**
  - [conky](https://github.com/brndnmtthws/conky) has 8,595 GitHub stars.
  - nwg-look (a GTK theme setter for wlroots) is at 15.12 ([pkgstats](https://pkgstats.archlinux.de/packages/nwg-look)).
  - hyprpaper is at 9.4 ([pkgstats](https://pkgstats.archlinux.de/packages/hyprpaper)).

**The only r/unixporn-specific data I found** [M/C]

- **2017 BigQuery gist:** counts bracketed WM tags such as `[i3]` and `[bspwm]` in post titles, using the 2017-06 dataset. The results themselves are not rendered on the page. — [imxdn gist, 2017-10](https://gist.github.com/imxdn/f64a3b939b092141caeff904d0cedd2e)
- **May 2024 post "I plotted the most common window managers from…":** I found it but could not fetch it (403). A search snippet says a commenter recalled i3 being the most popular when they joined. The thread cautions the sub is "not representative" of real-world WM popularity [C]. — [r/unixporn via redlib](https://redlib.belloworld.it/r/unixporn/comments/1cqg7lj/i_plotted_the_most_common_window_managers_from)
- **dotfiles.lol:** a filterable gallery of "4000+ unique rices scraped from r/unixporn", with filters for distro, WM, colour scheme and utilities. It was shared on 2026-08-17 and publishes no aggregate totals. — [LinuxCommunity.io](https://linuxcommunity.io/t/thus-guy-scraped-the-entire-r-unixporn-and-made-it-filterable-by-distro-wm-and-colorscheme/11160); [dotfiles.lol/rices](https://dotfiles.lol/rices)

**GitHub topic counts** [M] (repository search, 2026-12-21; see [GitHub topics](https://github.com/topics/unixporn))

- `hyprland`: 9,898
- `rice`: 2,303
- `i3wm`: 1,614
- `unixporn`: 1,024
- `bspwm`: 732

### Inferences
- **Visual signatures.** From the tools that rise and fall together, the signatures are:
  - gaps (i3-gaps, then gaps by default in Hyprland, sway and niri);
  - rounded corners, blur, drop shadows and animations (picom on X11, then built into Hyprland);
  - a thin floating top bar (polybar, then Waybar);
  - a terminal grid showing a fetch tool, a TUI file manager and Neovim.

  The packages are measured; their link to *screenshots* is an inference.
- **The motive is aesthetic.** "Eye candy/animations" is the reason Hyprland users give for choosing it ([Vaxry 2022](https://blog.vaxry.net/articles/2022-censusResults), [2024](https://blog.vaxry.net/articles/2024-fourth-census)). Users chose the WM for its visual material (motion, blur, roundness), not for tiling as such.
- **Bespoke widgets came back on Wayland.** Rices moved from config-file bars (polybar, Waybar) to programmable widget shells (eww → AGS → Quickshell/QML). On X11 this niche was conky.
- **Ricing is becoming a product.** Downloadable "dots" (end-4, Caelestia, Noctalia, JaKooLit) and Omarchy have star counts in the same league as the compositors. A large share of users now adopt someone else's rice whole.
- **Tiling is a minority even among enthusiasts.** On Arch, KDE alone (44%) exceeds any tiling WM. Hyprland at about 21% is large for a WM, but it is not the majority.

### Gaps
- I have no direct r/unixporn numbers: subscriber count, top-of-year and top-of-all-time scores, or per-WM post counts. Reddit blocked the fetches. A Pushshift/Arctic Shift dump analysis of title tags such as `[Hyprland]` would answer this.
- I found no Hyprland census after 2024.
- No measured data on BSD rices (FreeBSD/OpenBSD) turned up. pkgstats is Arch-only.
- I could not isolate KDE and GNOME *rices* from KDE/GNOME installs.

## 2. Colour schemes: measured popularity, why they spread, and the lesson for KaOS theme data

### Takeaway
- Catppuccin (2021) is the defining scheme of the 2022–26 period. Its core repository has about 20k stars, its site lists **457 ports**, and its GitHub organisation has **362 repositories**.
- Dracula (2013) has the most core-repository stars (about 23.6k) and the biggest organisation (524 repositories).
- Gruvbox (about 15.9k) is the long-lived retro favourite.

Catppuccin's spread is best explained by three things:

1. one palette with named semantic roles;
2. an organisation that hosts official ports under one style guide;
3. a template generator (Whiskers) that keeps ports in sync.

That is a strong lesson for KaOS: ship *roles*, not just colours.

### Cited Findings

**Core repository stars** [M] (2026-12-21)

| Repository | Stars | Created |
|---|---|---|
| [dracula/dracula-theme](https://github.com/dracula/dracula-theme) | 23,634 | 2013 |
| [catppuccin/catppuccin](https://github.com/catppuccin/catppuccin) | 20,041 | 2021-11 |
| [morhetz/gruvbox](https://github.com/morhetz/gruvbox) | 15,879 | 2012 |
| [folke/tokyonight.nvim](https://github.com/folke/tokyonight.nvim) | 8,360 | 2021-04 |
| [nordtheme/nord](https://github.com/nordtheme/nord) | 6,928 | 2016 |
| [rebelot/kanagawa.nvim](https://github.com/rebelot/kanagawa.nvim) | 6,481 | 2021-12 |
| [sainnhe/everforest](https://github.com/sainnhe/everforest) | 4,306 | 2019 |
| [rose-pine/rose-pine-theme](https://github.com/rose-pine/rose-pine-theme) | 1,643 | 2020 |

Per-app ports with their own counts:

- [catppuccin/nvim](https://github.com/catppuccin/nvim): 7,688
- [rose-pine/neovim](https://github.com/rose-pine/neovim): 3,121

Stars on the core repository understate schemes that live mostly in per-app repositories, as Rosé Pine does.

**Port and organisation counts** [M]

- Catppuccin's ports page states **457 ports**. — [catppuccin.com/ports](https://catppuccin.com/ports)
- Public repositories per GitHub organisation, via the GitHub API on 2026-12-21. Repository count is a proxy for ports.
  - Dracula: 524 ([github.com/dracula](https://github.com/dracula))
  - Catppuccin: 362 ([github.com/catppuccin](https://github.com/catppuccin))
  - Rosé Pine: 165 ([github.com/rose-pine](https://github.com/rose-pine))
  - Nord: 37 ([github.com/nordtheme](https://github.com/nordtheme))
- GitHub repositories tagged with each scheme's topic:
  - catppuccin 1,508
  - dracula 535
  - gruvbox 459
  - nord 381
  - rose-pine 223
  - tokyonight 134
  - kanagawa 117
  - everforest 98

  [Catppuccin's topic count](https://github.com/topics/catppuccin) is about 3× that of the next scheme, a measure of third-party rices built on it.

**Palette-distribution tools** [M]

| Repository | Stars |
|---|---|
| [mbadolato/iTerm2-Color-Schemes](https://github.com/mbadolato/iTerm2-Color-Schemes) | 27,360 |
| [Gogh-Co/Gogh](https://github.com/Gogh-Co/Gogh) | 10,389 |
| [dylanaraps/pywal](https://github.com/dylanaraps/pywal) | 9,050 |
| [nix-community/stylix](https://github.com/danth/stylix) | 2,488 |
| [chriskempson/base16](https://github.com/chriskempson/base16) | 983 |
| [tinted-theming/home](https://github.com/tinted-theming/home) | 476 |

- pywal generates a palette from the wallpaper.
- Stylix applies one scheme system-wide on NixOS.
- base16 and tinted-theming define a standard 16-slot scheme format.

**Catppuccin's structure** [E] (project documentation)

- **Flavours:** four, each with **26 named colours**: Latte (light), Frappé, Macchiato and Mocha (the original, darkest). — [catppuccin.com/palette](https://catppuccin.com/palette/)
- **Semantic roles in the style guide.** — [style-guide.md](https://github.com/catppuccin/catppuccin/blob/main/docs/style-guide.md)
  - **Panes and surfaces:** Base is the background pane. Mantle and Crust are secondary panes. Surface 0–2 are surface elements. Overlay 0–2 are overlays.
  - **Text:** Text for body, Subtext 0–1 for labels, Overlay 1 for subtle text, and Base for text on an accent.
  - **Status and interaction:** links Blue; success Green; warnings Yellow; errors Red; selection Overlay 2 at 20–30% opacity; cursor Rosewater.
  - **Window borders:** active Lavender, inactive Overlay 0, bell Yellow.
  - **Terminal:** a full ANSI 0–15 mapping.
  - **Principle:** "Legibility always comes first."
- **Self-description:** a community-driven pastel theme meant as "the middle ground between low and high contrast themes". — [catppuccin/catppuccin README](https://github.com/catppuccin/catppuccin) (via [search snippet](https://best-of-web.builder.io/library/catppuccin/catppuccin))
- **Whiskers templates and the cost of generated ports.** Ports are generated from `.tera` templates by Whiskers, which keeps editors in sync. One critic says the generated Emacs port breaks Emacs conventions, for example by leaving variable names in the default text colour so they are "invisible", and wrote an alternative port. [E] — [Bozhidar Batsov, 2026-03-29](https://batsov.com/articles/2026/03/29/batppuccin-my-take-on-catppuccin-for-emacs/)
- **Crowd view on Hacker News** [C]:
  - Praise: a "popular coherent colour scheme that's available for a huge number of programs".
  - Sceptic: it is "just four different sets of names for a desaturated colour wheel". — [HN](https://news.ycombinator.com/item?id=50834839)

### Inferences
- **Coverage, not hue, made Catppuccin win.** Its palette is not unusual; the sceptic is right about that. It won on:
  1. **coverage**: one scheme for the terminal, editor, browser, GTK/Qt, Discord, bars and more;
  2. **governance**: an official organisation with a style guide and review, so ports look alike;
  3. **light and dark flavours from one role map**.

  A rice needs dozens of apps to match. Whichever scheme already covers them is the cheapest coherent look.
- **Lesson for KaOS.** Theme data should be a *named-role* palette, in the manner of Catppuccin and base16:
  - **Surfaces:** base, mantle, crust, surface, overlay.
  - **Text:** text, subtext, on-accent.
  - **Status and selection:** link, success, warning, error, selection, cursor.
  - **Window borders:** focused and unfocused.
  - **A 16-slot ANSI map.**

  The theme should be applied by the system to every toolkit surface, not ported per application. Two further points follow:
  - A published, versioned role schema with an import/export format would let the existing palettes (Catppuccin, Gruvbox, Nord and the rest) become KaOS themes on day one. That would be a large "themes the user owns" win.
  - Batsov's Emacs complaint is the warning: roles must map to the target's *own* semantics, with an override layer, or generated themes go illegible.
- **Rices are flat.** Most rice palettes are flat colour fields. Character comes from palette, wallpaper, typography and motion rather than from material such as bevels and depth cues. KaOS can borrow the role model while adding material, such as bevels and lit edges per role.
- **Where the schemes come from.** Gruvbox (retro, warm) and Kanagawa (from Hokusai's "The Great Wave") show that schemes with a cultural or material reference earn loyalty. That fits the owner's "material with meaning".

### Gaps
- I found no measured time series of scheme usage on r/unixporn. dotfiles.lol has colour-scheme filters, but it publishes no counts.
- I found no stars-over-time history. Star-history.com charts exist, but I did not pull them.
- Rosé Pine, Everforest and Kanagawa port counts are only approximated by organisation size and topics.

## 3. Typography: Nerd Fonts, Iosevka, JetBrains Mono, monospace as UI font

### Takeaway
Rices are typographically monospace-first. Bars, launchers and widgets typically use a Nerd Font-patched mono font so that icon glyphs can sit inline with text. Nerd Fonts is the single most-starred project in this survey (about 65.5k stars). On Arch, the patched JetBrains Mono Nerd package went from about 0 to 25% of installs between 2023 and 2026.

### Cited Findings
- GitHub stars [M]:
  - [ryanoasis/nerd-fonts](https://github.com/ryanoasis/nerd-fonts): **65,507**
  - [be5invis/Iosevka](https://github.com/be5invis/Iosevka): 23,561
  - [JetBrains/JetBrainsMono](https://github.com/JetBrains/JetBrainsMono): 13,285
- pkgstats [M]:
  - `ttf-jetbrains-mono-nerd`: 2023 0.64 → 2024 9.98 → 2026 17.21 → Nov 2026 **25.32** ([pkgstats](https://pkgstats.archlinux.de/packages/ttf-jetbrains-mono-nerd))
  - plain `ttf-jetbrains-mono`: 15.09 ([pkgstats](https://pkgstats.archlinux.de/packages/ttf-jetbrains-mono))
  - `ttf-iosevka-nerd`: 8.36 ([pkgstats](https://pkgstats.archlinux.de/packages/ttf-iosevka-nerd))
  - The patched JetBrains Mono Nerd font is installed more than the unpatched upstream.

### Inferences
- **Icon fonts replace icon themes.** Nerd Fonts are used to put icons in bars and prompts as text glyphs. For KaOS: icons and glyphs as a first-class, themable resource (a symbol font in the theme) are popular. Monospace UI text is a terminal-aesthetic choice that conflicts with dense, readable proportional UI. KaOS should offer mono as a theme option, not the default.
- **Iosevka's appeal.** It is narrow and comes in many custom builds. It is popular for density, which is consistent with the HIG's dense-layout goal.

### Gaps
- I found no survey of which UI (proportional) fonts rices use. Inter and SF-like fonts are common by impression only.

## 4. Praise, criticism, and "daily-driven vs screenshot-only"

### Takeaway
The evidence here is thin and mostly crowd sentiment. Hyprland's census is the only measured "daily driver" signal: 46% used it exclusively in 2022, about 70% in 2024. That suggests that by 2024 most surveyed Hyprland users were using it as their real environment and not only for screenshots.

Criticism I could source:

- ricing as a productivity sink;
- maintenance burden and breakage after updates;
- community toxicity around Hyprland;
- homogeneity (Catppuccin everywhere). The homogeneity point is an impression; I found no sourced quote.

### Cited Findings
- Hyprland exclusive use [M]: 46% in 2022 ([Vaxry 2022](https://blog.vaxry.net/articles/2022-censusResults)); about 70% in 2024 ([Vaxry 2024](https://blog.vaxry.net/articles/2024-fourth-census)).
- An r/archlinux thread titled "ricing backfired on productivity" (August 2024) [C]. One commenter jokes that ricing never stops, because tinkering leads to endless theme switching. — [r/archlinux via mirror](https://red.127.pp.ua/r/archlinux/comments/1eyigdr/ricing_backfired_on_productivity)
- A Debian daily-driver ricer says the setup can't improve further without hyper-specific mods that "may break after an update" [C]. — [Stormux communities](https://communities.stormux.org/post/25369)
- Drew DeVault's "Hyprland is a toxic community" (2023) is an expert-opinion critique of the project's culture, not its visuals [E]. — [drewdevault.com](https://drewdevault.com/blog/Hyprland-toxicity/)
- 9% of 2024 census respondents said "drama" negatively affected their view of Hyprland [M]. — [Vaxry 2024](https://blog.vaxry.net/articles/2024-fourth-census)
- r/UsabilityPorn existed as a counter-sub focused on usable setups. The mirrors show activity dated June 2018; its size is unknown [C]. — [r/UsabilityPorn mirror](https://redlib.hbubli.cc/r/UsabilityPorn)

### Inferences
- **Two kinds of rice.** Screenshot rices and daily-driven rices are different artefacts. The measured trend toward exclusive use and toward packaged "dots"/Omarchy suggests that the 2024–26 audience wants a *usable* opinionated desktop with character. That is KaOS's target too.
- **Character versus density.** The recurring "pretty but impractical" complaint is aimed at large gaps, huge rounded corners and screens filled with idle terminals. These trade density for atmosphere, so KaOS should take the *character* and not the *waste*. This is an inference from the general discourse; no quantified source was found.

### Gaps
- I could not retrieve r/unixporn comment threads with phrases like "unusable but pretty", "only terminals" or "gaps waste space". Reddit blocked access, and search engines surfaced nothing quotable.
- I found no sourced statement of the r/unixporn rules (screenshot, flair and details requirements).
- I found no data on the share of r/unixporn posts that include a "daily driver" claim.

## 5. Measurable shifts over time

### Takeaway
Clear measured shifts on Arch, 2018 → 2026:

- X11 tiling (i3, bspwm, awesome) gave way to Wayland (Hyprland, sway, niri).
- polybar gave way to Waybar and Quickshell.
- picom and conky declined steadily.
- neofetch gave way to fastfetch.
- Nerd-patched mono fonts went mainstream.
- KDE grew.

Hyprland's discovery channel moved from r/unixporn to YouTube.

### Cited Findings
- **Summary of the January-of-year series above** [M] (pkgstats, see section 1):

  | Package | Movement (popularity %) | Period |
  |---|---|---|
  | Hyprland | 0.5 → 20.8 | 2023 → 2026-11 |
  | niri | 0 → 8.2 | 2024 → 2026-11 |
  | Waybar | 3.1 → 22.7 | 2020 → 2026-11 |
  | Quickshell | 0 → 7.4 | 2025 → 2026-11 |
  | polybar | peak 10.1 → 4.5 | peak 2021 |
  | conky | 21.0 → 6.4 | 2019 → 2026-11 |
  | picom | 22.4 → 9.3 | 2021 → 2026-11 |
  | bspwm | 4.3 → 1.3 | 2021 → 2026-11 |
  | awesome | 9.5 → 2.6 | 2019 → 2026-11 |
  | i3 | 15.7 → 8.4 (trough) → 14.5 (after the gaps merge) → 9.6 | 2018 → 2022 → 2025 → 2026-11 |
  | fastfetch | 0.9 → 47.7 | 2023 → 2026-11 |
  | neofetch | 44.6 → 17.9 | 2023 peak → 2026-11 |
  | KDE Plasma | 25.7 → 44.0 | 2018 → 2026-11 |

- **Discovery channel** [M]: r/unixporn → YouTube for Hyprland, 71% (2022) → 44% → 32% (2024), with YouTube at 33%. — [Vaxry 2022](https://blog.vaxry.net/articles/2022-censusResults), [Vaxry 2024](https://blog.vaxry.net/articles/2024-fourth-census)
- **Omarchy** (June 2025, 48.9k stars) [M/E]. DHH described Hyprland as "a sensation". — [DHH](https://world.hey.com/dhh/omarchy-is-out-4666dd31); [It's FOSS interview](https://itsfoss.com/interview/dhh-asahi-omarchy-take/)

### Inferences
- **The Wayland transition drove most of this.** Eye-candy features moved from a separate compositor (picom) into the WM itself, and widgets moved from conky to shells written in QML/JS.
- **niri's rise.** Its scrollable-tiling model (columns on an infinite strip) is a second, distinct tiling idea gaining ground fast. If KaOS offers tiling beside overlapping windows, niri's model is worth noting.

### Gaps
- Because of the January 2026 pkgstats poisoning and the small late-2026 sample, recent month-to-month values are uncertain.
- I did not extract GitHub star-history curves.

## 6. Fit with the KaOS WIMP HIG

### Takeaway
Rice culture supplies a lot of *character*: palette, motion, blur and translucency, distinctive borders, wallpaper-led theming, glyph icons and bespoke widgets. Much of its *interaction* model conflicts with the KaOS HIG: keyboard-only tiling, no title bars, hidden or minimal menus, status-only bars and icon-only buttons. KaOS should adopt the material and theme infrastructure and reject the hidden-affordance interaction patterns.

### Cited Findings (supporting facts; the fit analysis itself is inference)
- Users pick Hyprland for its "eye candy (animations and visuals)", not only for tiling [M]. — [Vaxry 2022](https://blog.vaxry.net/articles/2022-censusResults)
- Catppuccin's style guide already specifies focused and unfocused border colours as roles. Borders are the main focus signifier in title-bar-less rices [E]. — [style-guide.md](https://github.com/catppuccin/catppuccin/blob/main/docs/style-guide.md)
- Even among Arch enthusiasts, KDE (a WIMP DE with menus and title bars) is installed on 44% of systems, more than any tiling WM [M]. — [pkgstats plasma-workspace](https://pkgstats.archlinux.de/packages/plasma-workspace)

### Inferences

**Fits the HIG** (adopt):

- A user-owned, role-based palette that is portable across apps (Catppuccin, base16, Stylix).
- Wallpaper-derived palettes (pywal) as an *optional* theme generator.
- Light and dark flavours from one role map.
- Coloured focus borders as an *extra* signifier, alongside title bars.
- Purposeful motion, such as open/close and workspace transitions that show where things went, as long as it can be turned off.
- Translucency and blur on panels and menus as *material*: depth cues that say "this floats above".
- Glyph or symbol fonts in the theme.
- Dense mono options such as Iosevka for terminals and code.
- Programmable desktop widgets (the conky/eww/Quickshell niche) as a sanctioned replicant-style layer.
- Tiling offered *as an option* beside overlapping windows (niri's scrolling model is one candidate).
- Shareable theme packages, the "dots" phenomenon done safely.

**Conflicts with the HIG** (reject or confine to opt-in):

- No title bars and borderless windows: they lose the drag handle, close/zoom controls and window identity.
- Keyboard-only tiling with no pointer path.
- Bars that hide menus or show only status, with no application menu.
- Icon-only glyph buttons with no label or tooltip.
- Auto-hiding panels, which remove signifiers at rest.
- Large gaps and extreme corner radii, which waste density.
- Monospace as the global UI font.
- Heavy blur behind text, which hurts legibility. Catppuccin's own rule is "legibility always comes first".
- Rices that depend on copying someone's config repo, so updates break them; the Stormux complaint above is an example.

**Owner's flat-design view.** Rice palettes are mostly flat colour fields, so the owner's critique applies. Where rices *do* have material (blur, glow, the neon of cyberpunk-styled rices, retro Gruvbox warmth), the depth or texture carries the identity. KaOS can pair the rice palette roles with real material per role, such as bevel highlights and shadows derived from surface/overlay colours. That gives character that also signifies.

### Gaps
- I found no user research on the usability of rices.
