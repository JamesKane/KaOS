<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Mainstream (non-Arch) Linux desktop customisation, measured

Compiled 2026-12-21. Companion to [linux_unixporn.md](linux_unixporn.md), which covered r/unixporn and Arch `pkgstats`. This note uses no Arch or Arch-derived data, except as a labelled contrast.

Evidence grades:

- **[M] measured**: counts read from an API or a published statistic.
- **[E] expert opinion**: maintainers, distributors, journalists.
- **[C] crowd sentiment**: forums and comments.

Where each number comes from, and the bias of each dataset:

| Dataset | How read | What it counts | Bias |
|---|---|---|---|
| **extensions.gnome.org (EGO)** | JSON API `extension-query/?sort=downloads`, 2026-12-21 | Lifetime, non-unique installs made *through the site* (reinstalls count again) ([OMG! Linux, 2023-03-11](https://www.omglinux.com/gnome-extensions-website-download-count/)) | Excludes copies that distros ship from their own archives, such as Ubuntu's Dash-to-Dock fork and AppIndicator. Favours old extensions. Counts what people *tried*, not what they kept. |
| **KDE Store** (store.kde.org, OCS API `api.kde-look.org/ocs/v1/content/data?sortmode=down`) | Read 2026-12-21 | Lifetime "downloads" per entry. This most likely includes fetches from Plasma's built-in "Get New…" dialogs; I could not confirm that. | Same as EGO: not unique, and favours old entries. Entries re-tagged "Plasma 6" keep their Plasma 5 history. Possibly bot-inflated (not verified). |
| **Debian popcon** | `popcon.debian.org/by_inst`, generated 2026-12-21 14:13 UTC, **297,944 submissions**. History from Wayback snapshots of the same file (2018-03-04, 2019-11-21, 2021-12-04, 2024-01-06). | `inst` = machines with the package installed | Opt-in at install time. Debian only (Ubuntu and Mint are not in it). Mixes servers and desktops: only 140,411 submitters (47%) have `xserver-xorg-core`. Long-lived machines are over-represented. `task-*` metapackages have no usage vote, so I use `inst`. |
| **Flathub** | `flathub.org/api/v2/stats/<app-id>`, 2026-12-21 | Flathub's install count (total and last month) | Flatpak users only. Theme runtimes can be pulled in automatically to match the host theme (inference, see §4), so a theme count is not always a choice. |
| **Steam Hardware Survey** | [store.steampowered.com/hwsurvey](https://store.steampowered.com/hwsurvey/Steam-Hardware-Software-Survey-Welcome-to-Steam), November 2026 | Sampled Steam clients | Gamers only. Steam Deck handhelds dominate the SteamOS row. Only the largest distros are listed. It is the least self-selected *desktop-enthusiast* population available. |

## 1. GNOME extensions: what ordinary GNOME users add back

### Takeaway
GNOME's most-installed extensions put back what GNOME removed:

- a permanent dock or taskbar: about 20M site installs;
- a tray, indicators and panel menus;
- an application menu: about 6.8M;
- desktop icons: about 2.6M;
- user theming: about 8M for User Themes;
- blur and Compiz-style effects: about 12M combined.

Dash to Dock alone (12.7M) roughly doubled in 3¾ years. The pattern is restoring classic WIMP furniture plus adding visual material, not minimalism.

### Cited Findings

**Top EGO extensions by lifetime downloads** [M] (2026-12-21; source: [EGO API, sorted by downloads](https://extensions.gnome.org/extension-query/?sort=downloads&n_per_page=40); each extension's page is at `extensions.gnome.org/extension/<id>/`). Grouped by what they restore or add:

| Group | Extension | Downloads |
|---|---|---|
| **Dock / taskbar / panel** | [Dash to Dock](https://extensions.gnome.org/extension/307/dash-to-dock/) | 12,731,644 |
| | [Dash to Panel](https://extensions.gnome.org/extension/1160/dash-to-panel/) (Windows-style single bottom taskbar) | 5,455,229 |
| | Window List (GNOME's own bottom taskbar, part of GNOME Classic) | 1,241,546 |
| | Dash2Dock Animated | 875,702 |
| | *Group total* | **≈20.3M** |
| **Tray / status indicators** | [AppIndicator and KStatusNotifierItem Support](https://extensions.gnome.org/extension/615/appindicator-support/) | 3,302,841 |
| | Tray Icons: Reloaded | 840,069 |
| | TopIcons Plus | 830,552 |
| | *Tray subtotal* | **≈4.97M** |
| **Panel indicators** (put status, menus and commands back in the top bar) | Argos (script output as panel menus; stale since GNOME 3.32) | 13,832,602 |
| | Vitals | 3,352,617 |
| | Caffeine | 3,245,380 |
| | Clipboard Indicator | 2,711,506 |
| | OpenWeather | 2,561,721 |
| | Sound Input & Output Device Chooser | 2,051,545 |
| | Removable Drive Menu | 2,005,954 |
| | Places Status Indicator | 1,907,584 |
| | system-monitor | 1,306,131 |
| | Lock Keys | 920,615 |
| | Freon | 880,557 |
| | NetSpeed | 801,550 |
| **Start / app menu** | Apps Menu (GNOME's own, part of GNOME Classic) | 3,082,564 |
| | [ArcMenu](https://extensions.gnome.org/extension/3628/arcmenu/) | 2,975,400 |
| | Arc Menu (legacy entry) | 724,063 |
| | *Group total* | **≈6.78M** |
| **Desktop icons** | Desktop Icons NG (DING) | 1,950,457 |
| | Gtk4 DING | 638,224 |
| | *Group total* | **≈2.59M** |
| **Theming / shell tweaks** | User Themes (load a user shell theme) | 7,964,355 |
| | Just Perfection (show or hide and resize shell elements) | 2,380,161 |
| **Blur / effects** | [Blur my Shell](https://extensions.gnome.org/extension/3193/blur-my-shell/) | 6,389,407 |
| | Coverflow Alt-Tab | 1,673,969 |
| | Burn My Windows | 1,382,902 |
| | Compiz alike magic lamp effect | 1,212,585 |
| | Compiz windows effect (wobbly) | 1,124,810 |
| | Desktop Cube | 681,795 |
| | *Group total* | **≈12.5M** |
| **Window management** | Launch New Instance | 1,084,933 |
| | Workspace Indicator | 997,129 |
| | Tiling Shell | 980,934 |
| | Auto Move Windows | 971,122 |
| | Native Window Placement | 750,072 |
| | gTile | 735,584 |
| | Tiling Assistant | 733,698 |
| | AlternateTab | 682,924 |
| **Removing chrome** (contrary to the HIG) | Hide Top Bar | 2,067,112 |
| | Unite (merges title bars into the top bar) | 745,079 |

**Growth since March 2023** [M]

| Extension | 2023-03-11 ([OMG! Linux](https://www.omglinux.com/gnome-extensions-website-download-count/)) | 2026-12-21 |
|---|---|---|
| Dash to Dock | 6,278,600 | 12,731,644 (**+103%**) |
| User Themes | 4,568,838 | 7,964,355 (+74%) |
| GSConnect | 1,364,359 | 2,855,560 (+109%) |
| OpenWeather | 2,278,285 | 2,561,721 (+12%) |
| Argos | 13,823,836 | 13,832,602 (flat) |

Argos's flat count shows that a dead extension keeps its rank on a lifetime metric.

**Distro defaults confirm the dock and tray demand** [E]

- Ubuntu has shipped a customised fork of Dash to Dock ("Ubuntu Dock") and a light fork of the AppIndicator extension by default since 17.10 (2017). — [OMG! Ubuntu, 2017-08](https://www.omgubuntu.co.uk/2017/08/new-ubuntu-dock-first-look?noamp=mobile); [OMG! Ubuntu, 2017-08](https://www.omgubuntu.co.uk/2017/08/ubuntu-sees-sense-will-support-indicator-applets-ubuntu-17-10); [ubuntu-desktop list, 2017-10](https://lists.ubuntu.com/archives/ubuntu-desktop/2017-October/005231.html)
- These copies are **not** in EGO counts ([OMG! Linux](https://www.omglinux.com/gnome-extensions-website-download-count/)), so EGO undercounts dock and tray demand.
- Canonical's June 2017 extensions poll had **18,330 respondents**. Users were "split nearly evenly" on window-control placement, slightly favouring the right [M]. The per-extension numbers were in an image I could not read. — [Canonical blog, 2017-06-12](https://canonical.com/blog/ubuntu-desktop-gnome-extensions-poll-results)

**Debian packages of the same extensions** [M] (popcon `inst`, 2026-12-21; share of the 56,067 `task-gnome-desktop` machines in brackets) — [popcon by_inst](https://popcon.debian.org/by_inst)

| Package | Installs |
|---|---|
| gnome-shell-extension-appindicator | 3,936 (7.0%) |
| gnome-shell-extension-dashtodock | 2,663 (4.7%) |
| gnome-shell-extension-desktop-icons-ng | 1,653 (2.9%) |
| gnome-shell-extension-dash-to-panel | 998 (1.8%) |
| gnome-shell-extension-arc-menu | 347 |
| gnome-shell-extension-blur-my-shell | 316 |
| gnome-shell-extension-just-perfection | 49 |

- Debian `dashtodock` grew 433 (2018-03) → 1,243 (2024-01) → 2,663. `appindicator` grew 1,874 (2024-01) → 3,936.
- `gnome-tweaks` is installed on 67,890 machines but "voted" (used regularly) on only **4,552**. Most get it via the GNOME metapackage and rarely open it.

**Pointer:** Allan Day's gnome-info-collect results (January 2023) are cited elsewhere in the HIG work. They found that 83% of participants had installed extensions, with docks and AppIndicator near the top. — [Slashdot summary of the OMG! Linux report](https://tech.slashdot.org/story/23/01/23/0355247/83-of-gnome-users-installed-extensions-survey-shows)

**Extension managers on Flathub** [M] (2026-12-21)

| App | Installs | Last month |
|---|---|---|
| Extension Manager (`com.mattjakeman.ExtensionManager`) | 3,469,407 | 65,601 |
| GNOME's own Extensions app | 559,311 | |
| Refine (GNOME tweak tool) | 234,664 | |
| GDM Settings | 300,924 | |

Extension Manager is the third-party EGO browser. Its installs probably also add to EGO's counts (inference). — [Flathub API](https://flathub.org/api/v2/stats/com.mattjakeman.ExtensionManager)

### Inferences
- **The top extensions undo GNOME's 3.x design choices.**
  - always-visible app switching (dock or taskbar);
  - tray icons;
  - a categorised app menu;
  - desktop icons;
  - top-bar status menus.

  This is direct mainstream evidence for the HIG's "visible signifiers at rest". Users install software to bring persistent controls back. Hide Top Bar (2.1M) and Unite (0.75M) are the counter-current, wanting maximal content area.
- **Blur and effects are not niche.** Blur my Shell (6.4M) alone outranks every menu or tray extension. Material and motion are mainstream wants, not only r/unixporn ones.
- **User Themes (8M) shows that theming the shell matters.** GNOME's stance against user theming has not stopped users.

### Gaps
- EGO publishes no active-install or unique-user numbers. EGO itself has an [open issue on data transparency](https://gitlab.gnome.org/Infrastructure/extensions-web/-/issues/145).
- The per-extension shares in Canonical's 2017 poll were not machine-readable.
- I found no download time series beyond the March 2023 snapshot.

## 2. KDE Store and KDE telemetry

### Takeaway
The most-downloaded KDE content falls into three families:

1. high-colour "Sweet" neon gradient themes;
2. **macOS clones** (WhiteSur, McMojave, Mkos-BigSur) and **Windows clones** (We10XOS, Win11 and We10X icons);
3. dark flat suites (Nordic, Layan, Ant, Arc).

Retro and skeuomorphic themes sit 1–3 orders of magnitude lower. The one exception is the glossy **Se7en Aero** window decoration (167k, #8 in Plasma 6 decorations). Panel applets that rebuild a **macOS-style global top bar** (window title, window buttons, an Apple-style menu) have 90k–150k downloads each. KDE publishes no aggregate telemetry.

### Cited Findings

**Top entries per category, lifetime downloads, 2026-12-21** [M] ([KDE Store OCS API](https://api.kde-look.org/ocs/v1/content/data?categories=722&sortmode=down&format=json))

- **Global Themes (Plasma 6)**, 376 entries:
  - [Sweet KDE](https://store.kde.org/p/1294729) 1,524,901
  - [WhiteSur-Dark (Apple macOS)](https://store.kde.org/p/1400424) 830,610
  - Layan 764,660
  - Nordic 597,801
  - McMojave 466,868
  - Ant-Dark 444,668
  - Sweet Ambar Blue 442,423
  - [ChromeOS](https://store.kde.org/p/1354062) 385,246
  - WhiteSur (light) 380,348
  - Otto 322,720
  - [We10XOS-dark](https://store.kde.org/p/1368860) 305,045
- **Global Themes (Plasma 5)**:
  - Sweet Mars 643,969
  - [Arc Dark](https://store.kde.org/p/1167640) 590,451
  - Aritim-Dark 369,101
  - Dracula 268,013
  - …
  - [Blur-Glassy](https://store.kde.org/p/1306014) 148,032
- **Plasma Styles ("Plasma Themes")**, 954 entries:
  - Sweet 1,781,421
  - Sweet Mars 1,189,479
  - WhiteSur-dark 941,685
  - Layan 845,017
  - Arc Dark 781,244
  - …
  - [Apple-Dark](https://store.kde.org/p/1975770) 455,055
- **Window decorations, Plasma 6** (253 entries):
  - [Layan](https://store.kde.org/p/1325238) 701,709
  - Edna 354,347
  - ChromeOS 321,075
  - Otto 319,982
  - Nothing 249,663
  - MoeDark 202,657
  - Utterly Round Dark 185,536
  - **[Se7en Aero](https://store.kde.org/p/1406638) 166,886**
- **Window decorations, Plasma 5**:
  - [Sweet](https://store.kde.org/p/1286856) 1,441,262
  - Sweet Mars 852,830
  - WhiteSur 752,928
  - Arc Dark 642,480
  - Nordic 543,059
  - McMojave 464,313
  - Mkos-BigSur 393,785
- **Full icon themes** (1,288 entries):
  - [Candy icons](https://store.kde.org/p/1305251) 3,118,105
  - [Papirus](https://store.kde.org/p/1166289) 2,786,767
  - Tela 2,235,524
  - WhiteSur 1,838,613
  - McMojave-circle 1,660,812
  - Breeze Chameleon 1,392,308
  - Mkos-Big-Sur 1,288,821
  - Tela circle 1,104,918
  - [Win11](https://store.kde.org/p/1546069) 1,036,135
  - We10X 965,173
- **GTK3/4 themes hosted there:**
  - [WhiteSur](https://store.kde.org/p/1403328) 1,619,209
  - Nordic 1,340,211
  - MacOS Mojave 1,339,343
  - Orchis 1,014,639
  - Sweet 990,228
  - McOS 833,269
  - McHigh Sierra 633,049
- **Kvantum:** the API exposes no Kvantum category, and searching "Kvantum" returns the Sweet suite, which ships Kvantum variants. Debian has `qt5-style-kvantum` on 676 machines and `qt6-style-kvantum` on 341 ([popcon](https://popcon.debian.org/by_inst)). Flathub's Kvantum style runtime has 147,746 installs ([Flathub API](https://flathub.org/api/v2/stats/org.kde.KStyle.Kvantum)).

**Retro and skeuomorphic entries (search results, lifetime downloads)** [M]

- Glossy (Aero/Vista):
  - Se7en Aero decoration 166,886
  - [Vista glass](https://store.kde.org/p/1234543) 37,156
  - WVista global theme 26,642
- Windows 9x:
  - [Memphis98 icons](https://store.kde.org/p/1483944) 43,735
  - SE98 icons 40,861
  - [Redmond97 GTK](https://store.kde.org/p/1313764) 32,074
  - [Windows 95 decorations (2025)](https://store.kde.org/p/2331477) 10,816
  - Windows 98 colours 12,537
  - Reactionary 95 global theme 7,802
- Motif / CDE:
  - [CDE/Motif theme for Xfce/GTK](https://store.kde.org/p/1231025) 34,948
  - CDE-Reborn icons 6,694
  - CDE/COPPER global theme (2026-10) 1,397
  - The "Commonality" suite (36.8k plasma style) also matched the search "CDE".
- Mac OS 9 Platinum:
  - [Platinum Retro OS9 decoration](https://store.kde.org/p/1319936) 13,480
  - QPlatinum colours 12,474
- BeOS / Haiku:
  - [Haiku OS icons](https://store.kde.org/p/2087825) 19,201
  - [Besot Haiku](https://store.kde.org/p/2158622) suite: 9,505 icons, 7,094 decoration, 5,841 global theme
- Aqua:
  - [MacOS-X Aqua GTK2](https://store.kde.org/p/1079061) 26,169
  - Mac OS X Aqua GTK3 10,091

**Plasma 6 applets: building a macOS-style or "control centre" panel** [M] (category 706, 829 entries)

- [KDE Control Station](https://store.kde.org/p/2196105) 993,145
- [Panel Colorizer](https://store.kde.org/p/2130967) (panel colour, transparency and blur) 468,726
- Plasma Flex Hub 267,808
- Simple Separator 254,638
- Plasma Control Hub 236,717
- **[Window Title Applet 6](https://store.kde.org/p/2129423) 150,754**
- **[kpple menu (Apple-style menu)](https://store.kde.org/p/2138251) 111,189**
- **Window Title Fork 98,047**
- **[Window Buttons Applet 6](https://store.kde.org/p/2151931) 89,034**

**Other KDE add-ons** [M]

- Menus (category 709): [Andromeda Launcher](https://store.kde.org/p/2144212) 968,885; [Tahoe Launcher](https://store.kde.org/p/2325705) (macOS 26 style) 35,983.
- KWin scripts: [Force Blur](https://store.kde.org/p/1294604) 335,100; [Krohnkite](https://store.kde.org/p/2144146) (tiling) 176,169.

**KDE telemetry** [E/M]

- KUserFeedback telemetry is opt-in and forbids unique identification. — [KDE Telemetry Use](https://community.kde.org/Telemetry_Use); [KUserFeedback docs](https://api.kde.org/frameworks/kuserfeedback/html)
- **2020 results** (David Edmundson, 2020-09-11): about 100,000 submissions. About 93% ran the latest stable Plasma and 5% the LTS. Intel GPUs led, and the NVIDIA proprietary driver had about ¼ of users. "800x600 setups are still a thing"; ultrawide monitors were "surprisingly unpopular". No panel, layout, theme or scale data was published. — [Edmundson, 2020](https://blog.davidedmundson.co.uk/blog/what-we-can-learn-from-plasma-telemetry/)
- **2024 follow-up:** "hard to call our telemetry a staggering success". One feature-removal check found it would affect "nearly 5%" of users. — [Edmundson, 2024-08](https://blog.davidedmundson.co.uk/?p=518)
- Users on KDE Discuss ask where aggregate results are published. There is no public dashboard [C]. — [KDE Discuss](https://discuss.kde.org/t/kde-user-feedback-and-gnome-telemetry/51145)

### Inferences
- **Mainstream KDE theming is imitation plus saturation.** The biggest families copy macOS or Windows, or are vivid neon-gradient (Sweet, Candy icons). The #1 icon set, Candy, is a glossy gradient set, not a flat one, which supports the owner's view that flat is not what people choose when free to choose. Papirus (flat) is a close #2, so the evidence is mixed.
- **Retro is a cult niche.** Retro and skeuomorphic themes are a cult niche of 10k–45k downloads, against 0.5M–3M for the leaders. The exception is glossy Aero, which reaches the top 10 of decorations. **BeOS/Haiku-styled KDE themes total only about 30k downloads.** KaOS cannot rely on nostalgia alone for appeal; the look must stand on its own.
- **A global menu bar has real demand.** About 0.3M combined downloads for Window Title, Window Buttons and kpple menu show that a minority deliberately builds a macOS-style top bar on KDE. This is evidence relevant to HIG-D9..D11 (menu bar placement by preference).

### Gaps
- I could not separate downloads made through the Plasma "Get New" dialog from web downloads, and found no published counting method.
- No Kvantum-specific category exists in the API.
- KDE publishes no aggregate layout, theme or scale telemetry.

## 3. Debian popcon: desktops, WMs and themes

### Takeaway
Among Debian popcon submitters (a server-heavy, long-lived population), the desktop-task shares of all submissions have been stable since 2018:

- GNOME about 19–21%;
- Xfce about 9–11%, slowly falling;
- **KDE rising from 7.1% to 9.2%** (absolute installs nearly doubled since late 2021);
- MATE falling from 5.3% to 2.9%;
- Cinnamon about 3.4–4.2%.

Tiling and rice WMs are tiny: i3 1.1%, sway 0.8%, **Hyprland 0.18%**, against about 21% of Arch submissions. Debian users theme lightly: Papirus icons are on about 3.2% of machines and growing; Arc, Numix and Plank are fading or tiny.

### Cited Findings

**Desktop `task-*` installs as a share of all submissions** [M] — current: [popcon by_inst](https://popcon.debian.org/by_inst); history: Wayback snapshots [2018-03-04](https://web.archive.org/web/20180304193158/http://popcon.debian.org/by_inst), [2019-11-21](https://web.archive.org/web/20191121044947/https://popcon.debian.org/by_inst), [2021-12-04](https://web.archive.org/web/20211204144039/https://popcon.debian.org/by_inst), [2024-01-06](https://web.archive.org/web/20240106053312/https://popcon.debian.org/by_inst). For the historical snapshots, the denominator is the inst count of the rank-1 package, a close proxy for submissions.

| Snapshot | Submissions | GNOME | KDE | Xfce | Cinnamon | MATE | LXQt | LXDE |
|---|---|---|---|---|---|---|---|---|
| 2018-03 | ≈204,724 | 43,789 (21.4%) | 14,534 (7.1%) | 22,061 (10.8%) | 8,283 (4.0%) | 10,828 (5.3%) | 304 (0.1%) | 9,463 (4.6%) |
| 2019-11 | ≈202,800 | 39,854 (19.7%) | 14,309 (7.1%) | 22,847 (11.3%) | 8,584 (4.2%) | 10,704 (5.3%) | 1,977 (1.0%) | 8,324 (4.1%) |
| 2021-12 | ≈209,977 | 38,310 (18.2%) | 14,218 (6.8%) | 21,860 (10.4%) | 7,968 (3.8%) | 10,245 (4.9%) | 3,164 (1.5%) | 6,972 (3.3%) |
| 2024-01 | ≈227,165 | 43,417 (19.1%) | 18,070 (8.0%) | 21,667 (9.5%) | 9,123 (4.0%) | 9,608 (4.2%) | 3,975 (1.7%) | n/a |
| 2026-12 | 297,944 | 56,067 (18.8%) | 27,484 (9.2%) | 26,363 (8.8%) | 10,202 (3.4%) | 8,725 (2.9%) | 4,713 (1.6%) | 5,431 (1.8%) |

**Share among desktop tasks only, 2026-12** (total 138,985):

- GNOME 40.3%
- KDE 19.8%
- Xfce 19.0%
- Cinnamon 7.3%
- MATE 6.3%
- LXDE 3.9%
- LXQt 3.4%

`task-desktop` (any desktop) is on 123,329 machines.

**Session and compositor binaries, 2026-12** [M] (`inst`, with `vote` = regular use where meaningful)

- `gnome-shell`: 70,834 installs, 61,126 regular use.
- `plasma-workspace`: 34,516 installs.
  - `kwin-wayland` has 27,474 regular users against `kwin-x11`'s 9,857.
- `xfwm4`: 38,270 installs.
- `cinnamon`: 11,815 installs.
- `mate-session-manager`: 10,400 installs.
- `lxqt-session`: 6,166 installs.
- GNOME Flashback (classic GNOME-2 layout): `gnome-flashback` 5,234, `gnome-panel` 4,998.

**Standalone WMs and compositors, 2026-12** [M] (`inst`; share of submissions)

- openbox 10,497 (3.5%)
- i3-wm 3,300 (1.1%)
- sway 2,317 (0.8%)
- fluxbox 1,198
- awesome 1,017
- twm 1,010
- icewm 982
- fvwm 673
- labwc 649
- xmonad 624
- **hyprland 537 (0.18%)**
- niri 284 (not in sid)
- enlightenment 282
- wayfire 248
- bspwm 143
- ctwm 69
- cde 17

Trends since 2018-03:

- **i3:** 3,921 → 3,300.
- **sway:** 31 → 1,153 (2024-01) → 2,317.
- **Contrast with Arch** (from the companion note): Hyprland 20.8%, sway 11.8% and i3 9.6% of Arch submissions.

**Bars, docks and compositors, 2026-12** [M]

- rofi 2,356
- waybar 1,664
- tint2 1,416
- polybar 722
- picom 2,768 (Arch: 9.3%)
- compton 606
- conky-std 844

Docks:

- **plank:** 594 (2018-03) → 795 (2024-01) → **868**.
- cairo-dock 205.
- docky 11 (removed from Debian).
- latte-dock 83 (removed).

**Themes, 2026-12** [M]

- **papirus-icon-theme:** 367 (2018-03) → 3,883 → 6,118 → 7,031 → **9,473**.
- **arc-theme:** 1,951 → 2,093 → 1,839 → 1,393 → **1,730**.
- numix-icon-theme 894; numix-gtk-theme 748.
- greybird-gtk-theme 2,434 (Xfce default).
- yaru-theme-gtk 987.
- materia-gtk-theme 320 (not in sid).
- adwaita-qt 3,769.
- breeze-gtk-theme 34,473 (pulled in by KDE).
- xfce4-whiskermenu-plugin 30,755 (Xfce's classic start menu, installed by default with the Xfce task).

**Population bias** [M/E]

- About 53% of submitters lack an X server ([popcon by_inst](https://popcon.debian.org/by_inst)), so desktop shares of *all* submissions understate desktop users' choices.
- Submission is opt-in at install time.
- Ubuntu, Mint and other derivatives do not report here.

### Inferences
- **Debian desktop users are conservative and classic-layout heavy.** About 60% of desktop tasks are DEs with a persistent taskbar, menu and tray by default: KDE, Xfce, Cinnamon, MATE, LXDE and LXQt. GNOME's 40% includes Flashback and extension users.
- **KDE is the growth story in mainstream Linux too, not only on Arch.**
- **The tiling-and-rice stack measured on Arch barely exists here.** Hyprland at 0.18% against about 21% on Arch is a roughly 100× difference. This confirms the owner's suspicion that Arch data overstates rice culture.
- **Plain theming wins over full makeovers.** An icon-theme swap (Papirus) is the most common theming act. Full GTK theme packs (Arc, Numix) are declining. That is consistent with GTK4/libadwaita making GTK themes harder to apply.

### Gaps
- `qa.debian.org/popcon-graph` refused automated access (403), so the history is limited to five Wayback snapshots.
- Ubuntu's popcon is not used here; I found no current public Ubuntu equivalent.

## 4. Flathub: customisation apps and theme runtimes

### Takeaway
Customisation tools have large Flathub installs:

- Extension Manager: 3.47M;
- adw-gtk3 theme runtimes: 3.36M combined, used to make old GTK3 apps match GNOME's libadwaita look;
- Refine: 0.23M;
- Gradience: 0.15M, with only 179 installs in the last month after the project was archived.

Theme-runtime counts mostly show **consistency** demand: users want themes to reach *every* app, including sandboxed ones.

### Cited Findings
Source: [Flathub stats API](https://flathub.org/api/v2/stats/com.mattjakeman.ExtensionManager), 2026-12-21 [M].

| App / runtime | Total installs | Last month |
|---|---|---|
| Extension Manager | 3,469,407 | 65,601 |
| GNOME Extensions | 559,311 | 6,116 |
| GDM Settings | 300,924 | 4,659 |
| Refine | 234,664 | 7,994 |
| Gradience (archived theming tool) | 146,208 | 179 |
| PinApp (menu-entry editor) | 71,557 | 1,316 |
| `org.gtk.Gtk3theme.Breeze` | 22,154,493 | 430,611 |
| `org.gtk.Gtk3theme.Yaru` | 2,839,974 | 61,410 |
| `org.gtk.Gtk3theme.adw-gtk3-dark` | 2,604,857 | 115,142 |
| `org.gtk.Gtk3theme.adw-gtk3` | 756,675 | 39,208 |
| `org.gtk.Gtk3theme.Arc-Dark` | 213,072 | 4,165 |
| `org.kde.KStyle.Kvantum` | 147,746 | 2,588 |
| *For scale:* Flatseal | 4,397,055 | 84,549 |
| *For scale:* Bazaar | 697,500 | 109,611 |

GNOME Tweaks is not on Flathub; the API returned nothing.

### Inferences
- **Breeze GTK's 22M and Yaru's 2.8M are mostly automatic.** Flatpak can install the GTK theme runtime matching the host theme. So these figures show that the *system* wants sandboxed apps to follow the user's theme. That is the HIG's "themes reach every app", here bolted on after the fact. Not verified from Flatpak documentation in this pass.
- **adw-gtk3-dark at 115k/month is a deliberate install.** It is a consistency patch, not decoration.
- **Gradience's collapse.** It recoloured libadwaita apps and was archived. Its collapse shows how fragile third-party theming is without platform support. This is an inference; its archival is not sourced here.

### Gaps
- Flathub does not document whether "installs" counts updates or reinstalls; treat the figures as an upper bound.

## 5. Distribution-level evidence

### Takeaway
The large non-enthusiast populations choose classic layouts and KDE:

- Mint's own traffic is two-thirds Cinnamon, a third Xfce and MATE.
- Zorin OS 18, sold to Windows switchers, reached 1M downloads in about five weeks and 3.3M by April 2026, with more than 75% from Windows machines.
- Fedora promoted KDE to a full Edition in Fedora 42. In Steam's November 2026 survey, Fedora KDE (0.11%) is nearly twice Fedora Workstation (0.06%).
- SteamOS is the largest single Linux row: 0.91% of all Steam, about 22% of Steam's Linux users. Its desktop mode is KDE Plasma.

### Cited Findings

**Linux Mint** [M/E]

- Website download-page traffic for March 2024 (via Datadog), posted 2024-04-01:
  - "Cinnamon (also represented by EDGE and LMDE 6) represents 2/3 of our audience";
  - "Xfce is a solid second with a 1/5 share";
  - "MATE sits in third at 13%". — [Linux Mint blog, 2024-04](https://blog.linuxmint.com/?m=202404)
- Mint 22.1 had 70% of recent downloads and LMDE 6 had 14%. — [Linuxiac](https://linuxiac.com/linux-mint-cinnamon-menu-is-getting-a-makeover/)
- In Steam's survey, Mint 22.3 is the third-largest Linux row at 0.34%, ahead of Arch Linux at 0.31%. — [Steam HW survey, 2026-11](https://store.steampowered.com/hwsurvey/Steam-Hardware-Software-Survey-Welcome-to-Steam)
- An older Mint blog poll (undated, around Mint 12, 2011–12) had Cinnamon about 42%, and GNOME Shell and MATE about 20% each. This comes from a search snippet and is unverified. — [blog.linuxmint.com](https://blog.linuxmint.com/?p=1985)

**Zorin OS** [M, self-reported]

- 1M downloads of Zorin OS 18 in about five weeks after release (October 2025). Over 78% came from Windows machines, by Zorin's telemetry. — [Tom's Hardware](https://www.tomshardware.com/software/linux/in-the-wake-of-windows-10-eol-over-780-000-windows-users-skip-11-for-linux-says-zorin-os-developers-distro-hits-unprecedented-1-million-downloads-in-five-weeks); [Linux Magazine](https://www.linux-magazine.com/Online/News/Zorin-OS-18-Hits-over-a-Million-Downloads)
- 2M by January 2026, more than ¾ from Windows. — [TechRepublic](https://www.techrepublic.com/article/news-zorin-os-2m-downloads-windows-10-support-ends/); [Windows Central](https://www.windowscentral.com/microsoft/windows/zorin-os-18-has-reached-2-million-downloads-with-1m-windows-defections-fueling-one-of-linuxs-biggest-growth-stories-in-2026)
- 3.3M by 2026-04-18 (Zorin OS 18.1). — [gHacks, 2026-04-18](https://www.ghacks.net/2026/04/18/zorin-os-18-1-released-with-windows-app-detection-expansion-as-downloads-pass-3-3-million/)
- Caveat [E]: downloads are not switchers. — [TechRadar](https://www.techradar.com/computing/windows/this-linux-os-has-got-a-million-downloads-since-windows-10-support-ended-should-microsoft-start-worrying-now)

**Fedora** [E]

- The KDE Plasma Desktop spin was promoted to Edition status beside Workstation for Fedora 42 (2025). A proposal to make Plasma the Workstation default was not adopted. — [Fedora Change page](https://fedoraproject.org/wiki/Changes/Promote_KDE_Plasma_Desktop_variant_to_Edition); [Phoronix](https://phoronix.com/news/Fedora-KDE-Desktop-Promoted); [heise](https://heise.de/-10353059)
- I found no published Fedora download counts per edition.

**Steam Hardware Survey, November 2026** [M] (share of all Steam users; Linux total 4.18%, +0.23) — [Steam](https://store.steampowered.com/hwsurvey/Steam-Hardware-Software-Survey-Welcome-to-Steam)

| Distro | Share | Change |
|---|---|---|
| SteamOS | 0.91% | +0.59 |
| CachyOS (Arch-derived; contrast only) | 0.67% | |
| Linux Mint 22.3 | 0.34% | |
| Bazzite | 0.32% | |
| Arch (contrast only) | 0.31% | |
| Ubuntu 26.04.1 | 0.17% | |
| Freedesktop SDK (Flatpak Steam) | 0.12% | |
| Fedora 44 KDE Plasma Desktop Edition | 0.11% | |
| Ubuntu Core 24 | 0.09% | |
| Debian 13 | 0.09% | |
| Nobara 44 KDE | 0.07% | |
| Fedora 44 Workstation (GNOME) | 0.06% | |
| Ubuntu 24.04.5 | 0.06% | |
| Pop!_OS 24.04 | 0.05% | |

Of the Linux rows listed, the explicitly KDE ones are Fedora KDE and Nobara KDE, together 0.18%. The explicitly GNOME one is Fedora Workstation, 0.06%. Ubuntu rows (0.23% plus Core) are GNOME-with-dock by default.

### Inferences
- **The two biggest Windows-switcher populations both get a taskbar, start menu and tray desktop.** Mint (Cinnamon) and Zorin (a Windows-like layout by default, from general knowledge; layout options not sourced here) both do. Where users choose GNOME, through Ubuntu, the distributor pre-adds a dock and tray.
- **SteamOS makes KDE Plasma the desktop most new non-enthusiast Linux users meet,** through Steam Deck desktop mode. That SteamOS's desktop mode is Plasma is well known but was not re-sourced in this pass.
- **Arch-derived rows are a minority even among gamers.** CachyOS plus Arch is about 23% of the Linux rows. Mainstream non-Arch is the majority.

### Gaps
- No Mint figures after March 2024, and Mint has published no survey of its users' *reasons* for choosing Cinnamon.
- Zorin's layout menu (Windows-like, macOS-like, GNOME-like, Classic) and per-layout usage are unpublished. blog.zorin.com could not be fetched.
- There is no Canonical survey after 2017, and no Fedora per-edition downloads.
- Bazzite's default desktop split (KDE against GNOME images) is not sourced.

## 6. What this mainstream data says about the HIG positions

### Takeaway
Mainstream data supports the HIG more strongly than the rice data did.

- **What users add back:** persistent docks and taskbars, trays, app menus, desktop icons and shell theming. These are the largest categories of add-ons.
- **What users choose:** classic-layout desktops, KDE rising, and Cinnamon and Xfce steady.
- **Blur and effects** are mass-market wants.
- **Tiling and borderless rice stacks** are about 1% phenomena outside Arch.
- **Mainstream taste** in themes runs to imitation of macOS and Windows and to saturated gradients, not flat grey. Explicitly retro or BeOS themes are niche.

### Cited Findings
These are pointers to the sections above.

- Docks, taskbars, tray and menus are the dominant GNOME add-ons:
  - dock and taskbar about 20.3M;
  - tray about 5.0M;
  - app menus about 6.8M;
  - desktop icons about 2.6M (§1, EGO API).
- Ubuntu ships a dock and AppIndicator by default (§1).
- Desktop tasks on Debian: about 60% classic-layout DEs; KDE up from 6.8% to 9.2% of submissions, 2021 → 2026 (§3).
- Mint is two-thirds Cinnamon (§5).
- Blur my Shell 6.4M; Compiz-style effects about 6M; KWin Force Blur 335k; Panel Colorizer 469k (§1–2).
- Hyprland 0.18% of Debian submissions against about 21% on Arch (§3).
- The top KDE themes are Sweet, WhiteSur, Layan, Nordic, McMojave and the Win10/11 clones. Retro themes sit at 10k–45k (§2).
- macOS top-bar applets have about 0.3M combined downloads (§2).
- Theme runtimes for Flatpak apps: Breeze GTK 22M, adw-gtk3 3.4M (§4).

### Inferences

| HIG position | Mainstream evidence | Verdict |
|---|---|---|
| **Menu bars that show every command; placement by preference** | GNOME users re-add top-bar menus: Apps Menu, ArcMenu, Places, Removable Drives, and Argos as script menus. KDE users rebuild a macOS global bar. Mint and Zorin users keep a start menu. Nothing measured shows demand for *hiding* menus beyond Hide Top Bar (2.1M). | **Supported.** Offering both a per-window bar and a screen-edge bar matches a real split: Windows-like majority, macOS-bar minority. It is relevant to the open on-demand-menu question in HIG-D9..D11. The evidence favours a *persistent* bar, either style, over an on-demand one. |
| **Visible signifiers at rest** | The most-installed GNOME extensions restore permanently visible controls: dock, tray, desktop icons, minimise buttons via Tweaks. Hide Top Bar and Unite are the minority counter-trend. | **Strongly supported.** |
| **Overlapping windows with title bars or tabs** | Tiling WMs are 1–2% on Debian. Tiling *helpers* on GNOME (Tiling Shell, gTile, Tiling Assistant) total about 2.4M, an add-on to overlapping windows. | **Supported.** Offer snap and tile assists inside an overlapping model. |
| **Persistent scroll bars** | No measured data found. | Gap. |
| **Density tied to display scale** | Only the 2020 KDE telemetry anecdote: 800×600 still present, ultrawides rare. | Weak; no contrary evidence. |
| **User-owned themes that reach every app** | User Themes 8M; Flatpak theme runtimes 22M+; adw-gtk3 exists purely to restore consistency; Gradience died; Papirus is the most-installed theme package on Debian. | **Strongly supported.** Users pay real friction to get one look everywhere. KaOS solving this at the platform level is a differentiator. |
| **Blur and material** | Blur my Shell 6.4M; Compiz effects about 6M; Force Blur 335k; Blur-Glassy and Aero themes. | **Supported as an option.** Blur is wanted, though not by everyone. |
| **The flat design is boring position** | The top KDE icon set, Candy, is gradient. Sweet's neon gradients lead global themes. Aero is the only retro decoration in the top 10. Papirus, flat, is #2 and growing on Debian. | **Partly supported.** Users want colour and gloss more than grey flat. Skeuomorphic *retro* reproductions, Haiku and BeOS included, do not draw mainstream numbers. KaOS should look new-with-depth, not like a period recreation. |
| **Docks** | Dash to Dock is the #1 maintained extension; Ubuntu ships one; Plank is tiny on Debian. | Docks are wanted *as the default app switcher*, not as an extra standalone app. A Deskbar-equivalent should be first-class and placeable. |

### Gaps
- I found no mainstream measured data on persistent scroll bars, minimise-button use, or density and scale preferences.
- There is no per-user "why" data for Mint or Zorin choices beyond self-reported traffic and downloads.
