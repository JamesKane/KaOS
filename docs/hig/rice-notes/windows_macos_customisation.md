<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Windows and macOS desktop customisation, 2015–2026, as evidence for the KaOS HIG

Compiled 2026-12-21. Evidence grades: **[M]** measured (counts pulled from a primary data source), **[E]** expert or press opinion and vendor statements, **[C]** crowd sentiment (forums, comments, votes).

Notes on the measurements:
- The GitHub stars and release-asset download totals were pulled with the GitHub API on 2026-12-21. The download totals cover the newest 100 releases only. They include auto-update fetches and Homebrew-cask fetches, so they count downloads, not distinct users.
- The Windhawk figures come from the live mod catalogue, https://mods.windhawk.net/catalog.json, fetched 2026-12-21. Each mod has a `users` field. Counts are per mod, so one person running five mods counts five times.

## Q1. Windows restoration tools: what they restore, how widely they are used, and which removed features people most want back

### Takeaway
Restoring what Windows 11 removed is a large, paid and long-lived market:
- ExplorerPatcher: about 34.6k stars and about 80M release downloads.
- Open-Shell: about 10M downloads.
- StartAllBack: paid.
- Start11: paid, and at v3 by November 2026.
- Windhawk: 1,112 mods and 8.37M mod installs in total.

The demand is so persistent that Microsoft started restoring taskbar positions, labels, ungrouping and a smaller taskbar in May 2026, calling repositioning "one of the most requested features."

Windhawk's install counts carry the clearest single lesson: **restyling beats strict restoration.** The five "Styler" mods alone have about 3.47M installs, against tens of thousands for each single restoration.

### Cited Findings

**ExplorerPatcher (valinet)**
- [M] 34,606 stars. The repo was created 2021-08-09 and last pushed 2026-11-20. Its newest 100 releases have 80,012,196 asset downloads. EP updates itself, so this total is inflated by update fetches. — [GitHub API, valinet/ExplorerPatcher](https://github.com/valinet/ExplorerPatcher)
- [E] What it restores: the Windows 10 taskbar and Start menu on Windows 11. That brings back taskbar position, ungrouping, labels and the classic context menu. Third-party guides list EP as a way to put the taskbar on top. — [pureinfotech](https://pureinfotech.com/move-taskbar-top-side-windows-11/)
- [E] Microsoft pushed back on these tools. Windows 11 24H2 (RTM build 26100) hard-blocked StartAllBack's executable name and flagged EP as incompatible, citing "security or performance issues". Defender then labelled EP `HackTool:Win64/ExplorerPatcher!MTB`. EP worked around the upgrade block by renaming a component. All of this was in 2024. — [Tom's Hardware](https://www.tomshardware.com/software/operating-systems/microsoft-stifles-third-party-interface-customization-apps-in-windows-11-version-24h2); [Neowin](https://www.neowin.net/news/microsoft-blocks-even-more-customization-apps-in-windows-11-version-24h2/); [Windows Report](https://windowsreport.com/why-is-windows-defender-blocking-explorerpatcher/); [Neowin, EP fix](https://www.neowin.net/news/explorerpatcher-fix-bypasses-windows-11-24h2-upgrade-block-and-squashes-two-major-bugs/)

**Open-Shell (the fork of Classic Shell)**
- [M] 9,562 stars. The repo was created 2018-02-07 and is still active (last pushed 2026-11-07). It has 10,252,657 release downloads. It restores the Windows 7, XP and classic Start menu. — [GitHub API, Open-Shell/Open-Shell-Menu](https://github.com/Open-Shell/Open-Shell-Menu)

**StartAllBack (successor to StartIsBack)**
- [E] Price: $4.99 one-time for one PC, with a 100-day trial according to one guide. It restores the Windows 10 or 7 style taskbar, with labels, ungrouped buttons and placement on any screen edge, and it adds Explorer and Start changes. — [MajorGeeks](https://www.majorgeeks.com/files/details/startallback.html); [win-tipps-tweaks](https://www.win-tipps-tweaks.de/en/cms/windows-11-tips-tricks/Windows-11-Start-Menu-Upgrade-with-StartAllBack.html); [Neowin, v3.9](https://www.neowin.net/news/startallback-39-is-out-with-new-taskbar-options-and-file-explorer-grouping-improvements/)
- [E] The ElevenForum StartAllBack thread runs past 100 pages, which shows a sustained community. — [ElevenForum](https://www.elevenforum.com/t/startallback.1239/page-105)

**Stardock: Start11 and WindowBlinds**
- [E] Start11 v2.5 (January 2025) added vertical taskbar support on Windows 11. Start11 v3 was announced 2026-11-04 at $10, or $8 during preview, and it is also part of Object Desktop. — [PR Newswire, v2.5](https://prnewswire.com/news-releases/stardock-releases-start11-v2-5-with-vertical-taskbar-support-on-windows-11--302352106.html); [Morningstar/PRN, v3](https://www.morningstar.com/news/pr-newswire/20261104de86791/stardock-announces-start11-v3)
- [E] Object Desktop costs $49.99, or $39.99 on sale. — [Windows Central](https://www.windowscentral.com/software-apps/windows-11/windows-11s-best-alternative-apps-are-25-off-its-like-getting-the-next-version-of-windows-today)
- [M] WindowBlinds 11 on Steam (released 2023-02-15, $29.99) is rated "Mostly Negative": 36% positive across 139 reviews. — [Steam](https://store.steampowered.com/app/2294630)
- [E] Wikipedia calls WindowBlinds the most popular component of Object Desktop. Its stable release was 11.07 on 2025-09-10. — [Wikipedia](https://en.wikipedia.org/wiki/WindowBlinds)

**Windhawk (Ramen Software)**
- [M] Engine repo: 10,695 stars and 8,681,896 release downloads. Mods repo: 1,245 stars. The catalogue lists 1,112 mods with 8,369,455 summed installs. — [GitHub API](https://github.com/ramensoftware/windhawk); [catalog.json](https://mods.windhawk.net/catalog.json)
- [M] Top Windhawk mods by installs (2026-12-21):

| Rank | Mod | Installs | What it does |
|---|---|---|---|
| 1 | Windows 11 Taskbar Styler | 1,208,536 | Taskbar themes |
| 2 | Start Menu Styler | 1,080,831 | Start menu themes |
| 3 | Notification Center Styler | 666,665 | Notification Center themes |
| 4 | Taskbar Dock Animation | 575,855 | macOS-style icon magnification |
| 5 | File Explorer Styler | 400,947 | Explorer themes |
| 6 | Taskbar height and icon size | 337,058 | Density control |
| 7 | Better file sizes in Explorer details | 252,839 | Folder sizes, MB/GB units |
| 8 | Taskbar Volume Control | 189,253 | Scroll the wheel over the taskbar to change volume |
| 9 | Translucent Windows | 184,756 | Translucency effects |
| 10 | Windows Animations | 181,297 | Window animations |
| 11 | Taskbar Clock Customization | 129,473 | Clock format and extra readouts |
| 12 | Taskbar auto-hide when maximized | 128,895 | Hides the taskbar only for maximized windows |
| 13 | Invisible Window Borders | 119,443 | Removes visible borders |
| 14 | Settings Styler | 118,248 | Settings app themes |
| 15 | macOS Minimize Animation | 115,494 | Genie-style minimize |
| 16 | Dynamic Island for Windows | 113,020 | iPhone-style status pill |

[windhawk.net/mods](https://windhawk.net/mods); [catalog.json](https://mods.windhawk.net/catalog.json)
- [M] Windhawk mods that strictly restore removed features, by installs:

| Mod | Installs |
|---|---|
| Middle click to close on the taskbar | 68,147 |
| Classic context menu on Windows 11 | 57,010 |
| Taskbar Labels | 38,424 |
| Disable grouping on the taskbar | 32,188 |
| Taskbar on top | 21,972 |
| Start button always on the left | 20,208 |
| Vertical Taskbar | 16,746 |
| Aero Peek on Show desktop | 10,391 |
| Always show all tray icons | 9,601 |
| Disable rounded corners | 9,597 |
| Logon/Logoff/Shutdown sounds restored | 7,722 |
| Classic Explorer navigation bar (pre-"Moments 4") | 7,222 |
| Bring Back the Borders | 6,100 |
| Legacy (Windows 7) file copy dialog | 4,952 |
| Windows 11 Custom Title Bar Colours | 4,178 |
| Aerexplorer | 3,921 |
| Force thick frames | 3,315 |
| Message Box Fix (pre-1709) | 2,515 |
| Aero Tray | 2,323 |
| Old Task Manager | 2,108 |
| Windows 7 Command Bar | 2,082 |
| Windows 10 taskbar on Windows 11 | 1,955 |

The accent-border-not-title-bar mod has 10,431 installs. — [catalog.json](https://mods.windhawk.net/catalog.json)
- [M] Pointer and wheel behaviour mods are heavily installed:
  - Taskbar volume by scroll: 189,253
  - Per-app volume by scrolling over taskbar buttons: 53,878
  - Middle-click close: 68,147
  - Scroll wheel over Chrome/Edge tabs: 32,006
  - Taskbar thumbnail reorder: 27,578
  - Alt+Tab per monitor: 29,250
  - AltDrag (Alt+drag to move or resize anywhere): 4,166
  - Explorer double-click empty space to go up: 3,472
  - Taskbar minimize/restore on scroll: 3,385

  — [catalog.json](https://mods.windhawk.net/catalog.json)
- [M] Global menu bars ported to Windows draw little demand:
  - "Mac OS 27 Finder Bar" (global app menus at the top of the screen): 4,142
  - "Top Bar for Windows": 2,020
  - "Mac Island & Dock", mainly an island-and-dock status bar: 44,656

  — [catalog.json](https://mods.windhawk.net/catalog.json)

**Classic context menu**
- [E] Windows 11 needs an extra click ("Show more options") or Shift+F10 to reach the full context menu. The press calls it the most common gripe. — [Tom's Hardware](https://www.tomshardware.com/how-to/worst-windows-11-features-fix-them); [Neowin](https://www.neowin.net/editorials/5-smaller-things-i-dislike-about-windows-11/)
- [E] In 2026 Insider builds the menus are being made "more lightweight, with fewer options available upfront", which is the opposite of what users asked for. — [BGR](https://www.bgr.com/2253194/microsoft-windows-11-update-brings-back-right-click-feature/)
- I found no measured count for the registry-key method (the `{86ca1aa0-…}` InprocServer32 tweak). Its reach is likely far larger than the Windhawk mod's 57k, but that is unmeasured.

**Microsoft's own restoration (2026)**
- [E] A Windows Insider post on 2026-05-15 brings back four things:
  - **any-edge taskbar positioning**: top, bottom, left and right
  - **"Never combine" plus labels**
  - **"Show smaller taskbar buttons: Always"**, which gives "smaller icons, a shorter taskbar, and more vertical space for your apps"
  - flyouts that open relative to the taskbar

  Repositioning is called "one of the most requested features." Drag-to-move and per-monitor positions are "under evaluation, not committed". — [Windows Insider Blog](https://blogs.windows.com/windows-insider/2026/05/15/improving-windows-quality-making-taskbar-and-start-more-personal/)
- [E] Reported to ship with the September 2026 Patch Tuesday update. Microsoft's design chief said you will not be able to drag the taskbar to move it; the setting is in Settings only. — [pureinfotech](https://pureinfotech.com/?p=188325); [Windows Central](https://www.windowscentral.com/microsoft/windows-11/windows-11-is-dangerously-close-to-letting-you-move-the-taskbar); [HelpDeskGeek](https://helpdeskgeek.com/microsoft-confirms-windows-11-will-not-support-freely-moving-taskbar/)
- [C] In 2021 Feedback Hub, moving the taskbar to the top or sides was the second most upvoted request. Restoring Task Manager to the taskbar right-click menu was third, with 7,580 upvotes. These figures come from a search-result summary of BleepingComputer; the article itself returned 403, so I could not verify them. — [BleepingComputer](https://www.bleepingcomputer.com/news/microsoft/windows-11-is-coming-soon-but-users-want-these-features-back/)

**Other Windows taskbar tools**
- [M] TranslucentTB: 21,253 stars. Mica For Everyone: 5,306. TaskbarX (centred icons, abandoned 2024): 7,950. RetroBar (Win95/98/XP-style taskbar): 4,518 stars and 965,289 downloads. Tiling window managers: komorebi 15,496 stars, GlazeWM 13,153. — [GitHub API](https://github.com/TranslucentTB/TranslucentTB); [RetroBar](https://github.com/dremin/RetroBar); [komorebi](https://github.com/LGUG2Z/komorebi); [GlazeWM](https://github.com/glzr-io/glazewm)

### Inferences
- **Ranking of removed features people want back**, judged across paid tools, Windhawk counts and Microsoft's own response:
  1. **Taskbar position.** Windhawk installs are modest (top 22k, vertical 17k) because StartAllBack, ExplorerPatcher and Start11 already cover it. Microsoft itself conceded the point.
  2. **Taskbar density and size**: 337k for icon size, 50k for tray spacing, and Microsoft's "smaller taskbar".
  3. **The full context menu**: the most-cited press gripe, 57k on Windhawk, plus untracked registry-tweak use.
  4. **Ungrouped, labelled taskbar buttons**: labels 38k, grouping 32k, also covered by paid tools and conceded by Microsoft.
  5. **The Start button and Start menu** restored to the left or in classic form: Open-Shell's 10M downloads, Start11, StartAllBack.
  6. **Explorer chrome**: navigation bar, command bar, ribbon, file-copy dialog. Each is a niche of 2–7k installs.
  7. **Title bar colour and borders**: accent border 10k, title bar colours 4k, thick frames 3k.
- The headline number is not restoration. It is **restyling every surface the system's own theme engine no longer reaches.** Windows 11 surfaces built with XAML ignore msstyles, so users install a separate styler for each surface: taskbar, Start, Notification Center, Explorer and Settings. That is about 3.47M installs.
- Borrowing from macOS and iPhone is a major trend in its own right: dock animation 576k, genie minimize 115k, Dynamic Island 113k. "Retro restoration" is only part of the picture. Polish, animation and transplanted ideas also rank high.
- The pointer-and-wheel mods total over 400k installs. Users want the wheel and the middle button to do things over chrome.
- Vendor hostility (the 24H2 blocks, the Defender flag) did not kill these tools. EP still had commits in November 2026.

### Gaps
- No public user counts or sales figures for StartAllBack, Start11 or WindowBlinds.
- I could not verify the BleepingComputer article (403) or find a current Feedback Hub ranking.
- Usage of the registry-tweak classic context menu is unmeasured.
- Windhawk's `users` field may count active rather than lifetime installs; I could not confirm its exact definition.

## Q2. Windows theming and widgets: Rainmeter, WindowBlinds, custom visual styles, popular aesthetics

### Takeaway
Classic skinning has moved from the commercial WindowBlinds model and patched msstyles to free Windhawk mods. Patched msstyles works through SecureUxTheme and UltraUXThemePatcher; Windhawk does the same job with its UXTheme hook and the XAML stylers. Rainmeter remains the widget layer, but it has no fresh public usage numbers. Translucency, the Aero look and macOS mimicry are the dominant aesthetics measurable from installs.

### Cited Findings
- [M] Rainmeter: 6,257 stars, active through 2026-12-21. — [GitHub API](https://github.com/rainmeter/rainmeter)
- [E] The official Rainmeter DeviantArt group has 42.9K members and 55.2K watchers. The only download figure I found is "over 3 million", from the Rainmeter 2.0 announcement around 2011. — [DeviantArt, Rainmeter](https://www.deviantart.com/rainmeter); [Rainmeter 2.0 announcement](https://emperor22.deviantart.com/favourites/)
- [M] SecureUxTheme: 3,167 stars, last pushed 2025-06-30, so it appears to be stalling. The Windhawk "UXTheme hook" mod ("Allows you to apply custom themes") has 39,110 installs. "Resource Redirect", which swaps icons without patching system files, has 87,287 installs. — [GitHub API, namazso/SecureUxTheme](https://github.com/namazso/SecureUxTheme); [catalog.json](https://mods.windhawk.net/catalog.json)
- [M] WindowBlinds 11 is rated "Mostly Negative" on Steam: 36% positive of 139 reviews. — [Steam](https://store.steampowered.com/app/2294630)
- [M] The aesthetics that install counts show:
  - **Translucency and Mica**: Translucent Windows 184,756; Dynamic Taskbar Transparency 18,915; TranslucentTB 21k stars; Mica For Everyone 5.3k stars.
  - **Dark mode everywhere**: dark Win32 menus 84,548; Notepad dark mode 22,261.
  - **Accent colour pushed through**: accent highlight colour in Win32 apps 1,009; Accent Color Sync 1,032; Start button colourizer 30,473.
  - **Borders and corners**: borders removed (Invisible Borders 119,443) versus restored (Bring Back the Borders 6,100; disable rounded corners 9,597); custom corner radius 25,092.
  - **Nostalgia for Vista and 7**: Alt+Tab Flip 3D 30,403; Aero Peek 10,391; Vista/7 button pulse 3,658; Windows 7 UAC dim 3,357.
  - **Retro taskbars**: RetroBar, about 1M downloads.

  — [catalog.json](https://mods.windhawk.net/catalog.json); [GitHub API](https://github.com/MicaForEveryone/MicaForEveryone)

### Inferences
- Users theme per surface, piecemeal, because there is no single theme engine that reaches everything: one tool for Win32 (msstyles or the UXTheme hook), another for XAML (the stylers), another for Win32 menus (dark-menus), and the Notepad dark-mode mod. This is the fragmentation KaOS's "themes reach every app" rule is designed to prevent.
- Aesthetic demand pulls two ways. **Borders gone** (119k) beats **borders back** (6k), and translucency is popular, which leans toward minimal chrome. Yet Aero, Flip 3D and the retro taskbars have steady demand. An HIG that lets the user own the theme fits this split better than any single house style.

### Gaps
- No current Rainmeter download or active-user figure, and no r/Rainmeter subscriber count gathered.
- No DeviantArt numbers for msstyles or WindowBlinds categories.
- UltraUXThemePatcher has no public download counter.

## Q3. macOS: menu bar tools, window managers, Übersicht, theming limits, nostalgia, restoration apps

### Takeaway
macOS customisation has moved away from theming, which is locked down since SIP in El Capitan (2015) and the read-only system volume in Catalina (2019). What is left is behaviour:
- **Window management**: Rectangle 30.5k stars and 20M downloads; yabai 30k; AeroSpace 24k; Amethyst 16k.
- **Taming an overcrowded menu bar's status area**: Ice 30k; Hidden Bar 16k; Bartender, paid.
- **Replacing the menu bar**: SketchyBar 12.7k.
- **Restoring Windows-style or missing behaviour**: alt-tab-macos 16.7k; MonitorControl 35k.

Icon homogenisation in Tahoe (2025) produced a loud backlash.

### Cited Findings

**Window managers and switching** [M] (GitHub API, 2026-12-21)
- Rectangle: 30,542 stars and 20,244,240 release downloads, the latter inflated by Sparkle updates and Homebrew. — [rxhanson/Rectangle](https://github.com/rxhanson/Rectangle)
- yabai: 29,924 stars. — [asmvik/yabai](https://github.com/asmvik/yabai)
- AeroSpace: 24,176 stars. — [nikitabobko/AeroSpace](https://github.com/nikitabobko/AeroSpace)
- Amethyst: 16,371 stars. — [ianyh/Amethyst](https://github.com/ianyh/Amethyst)
- alt-tab-macos, which brings Windows-style per-window Alt-Tab to macOS: 16,675 stars. — [lwouis/alt-tab-macos](https://github.com/lwouis/alt-tab-macos)
- [E] Apple shipped its own tiling in macOS Sequoia (2024), widely framed as "sherlocking" these apps. Reviewers found it limited: halves and quarters only, where Rectangle offers thirds, fourths and sixths. Magnet is the popular paid alternative. — [MacRumors](https://www.macrumors.com/2024/06/12/macos-sequoia-window-tiling/); [Digital Trends](https://www.digitaltrends.com/computing/apple-macos-sequoia-window-tiling-sherlocked/); [Michael Tsai](https://mjtsai.com/blog/2024/06/11/window-tiling-and-snapping-in-sequoia)
- [E] yabai's advanced features need System Integrity Protection partially disabled. — [yabai wiki](https://github.com/asmvik/yabai/wiki/)

**Menu bar tools**
- [M] Stars: Ice 30,278 (last pushed 2026-10-06; Ice's own releases have 802,778 downloads); Hidden Bar 15,916; Dozer 8,716 (dead since 2023); SketchyBar 12,704. — [jordanbaird/Ice](https://github.com/jordanbaird/Ice); [dwarvesf/hidden](https://github.com/dwarvesf/hidden); [Mortennn/Dozer](https://github.com/Mortennn/Dozer); [FelixKratz/SketchyBar](https://github.com/FelixKratz/SketchyBar)
- [E] Bartender, the paid app, was quietly sold to Applause in 2024. The undisclosed sale and re-signing burned goodwill and drove users to Ice, Hidden Bar, Vanilla and Barbee ($3.99). — [MacRumors](https://www.macrumors.com/2024/06/04/bartender-mac-app-new-owner/); [9to5Mac](https://9to5mac.com/2024/06/06/bartenders-developer-confirms-apps-acquisition/); [AppleInsider](https://appleinsider.com/articles/24/06/05/bartender-apps-new-owner-has-burnt-years-of-good-will-with-a-lack-of-transparency); [MacRumors forum, alternatives](https://forums.macrumors.com/threads/six-bartender-alternatives-to-manage-your-macs-menu-bar.2428286)
- [C] Forum users disagree on whether Tahoe's built-in menu bar controls make these apps redundant. Some say Tahoe only hides items outright, with no reveal on hover or trigger. Reports also conflict on whether Ice works fully on Tahoe. — [MacRumors forum, 2026](https://spy.macrumors.com/threads/best-bartender-replacement-fur-2026.2476628)

**Widgets and system readouts** [M]
- Übersicht: 5,036 stars, last pushed 2025-06-28, so stagnating. — [felixhageloh/uebersicht](https://github.com/felixhageloh/uebersicht)
- Stats (menu bar system monitor): 44,161 stars. — [exelban/stats](https://github.com/exelban/stats)
- Maccy (clipboard history): 22,760 stars. — [p0deje/Maccy](https://github.com/p0deje/Maccy)
- MonitorControl (restores brightness and volume keys for external displays over DDC): 35,068 stars. — [MonitorControl/MonitorControl](https://github.com/MonitorControl/MonitorControl)

**Theming limits**
- [E] El Capitan's SIP "means the end of Mac themes and deep system tweaks". Flavours worked only up to 10.10, and ThemeEngine needs SIP disabled. Catalina added a read-only `/System` volume. — [MakeUseOf](https://www.makeuseof.com/tag/el-capitan-end-mac-customization/); [ThemeKit wiki](https://github.com/ThemeKitApp/ThemeKit/wiki); [Beebom](https://beebom.com/how-customize-mac-guide-advanced-users/amp); [MacRumors theming wikipost](https://spy.macrumors.com/threads/the-mac-os-x-theming-wikipost.2395294)
- [C] The surviving macOS theming community is a forum wikipost devoted to restoring older looks, such as Snow Leopard and Leopard themes on El Capitan and later. — [MacRumors, Snow Leopard theme for El Capitan](https://forums.macrumors.com/threads/snow-leopard-theme-for-el-capitan-ongoing-project.1956681); [MacRumors, Leopard-esque look](https://forums.macrumors.com/threads/obsolete-exploring-the-leopard-esque-look.1983798/)

**Icon backlash and nostalgia**
- [E] Critics called the macOS 26 Tahoe icons "dumbed down" with "a loss of detail". Every icon is forced into one squircle, and non-conforming icons are boxed in grey, which Rogue Amoeba calls "bland uniformity". In 2026-06 Rogue Amoeba ("Free the icons") reported that the first macOS 27 betas show "signs of a turnaround". — [Rogue Amoeba](https://weblog.rogueamoeba.com/2026/06/26/free-the-icons/); [9to5Mac poll](https://9to5mac.com/2025/11/10/are-the-macos-26-tahoe-icons-terrible-and-objectively-bad-poll/); [9to5Mac, Jan 2026](https://9to5mac.com/2026/01/06/macos-tahoe-icons-do-exactly-what-apple-said-designers-should-never-do/); [Michael Tsai](https://mjtsai.com/blog/2025/11/11/tahoes-terrible-icons/)
- [C] Commenters prefer "lickable" Aqua to "UI slop" minimalism. Others defend Liquid Glass as "right behind Aqua". — [MacRumors forum](https://forums.macrumors.com/threads/tahoes-terrible-icons.2470563/page-6)
- [E] Retro Mac icon packs exist, but I found only small and older ones:
  - Ben Vessey's "OS (Old School)": 166 icons, £5.99, 2022.
  - Mac OS 9 and 7 icon sets on TinkerDifferent.
  - A Leopard CoreTypes icon pack for Tahoe on unsupported Macs (2025).
  - Platinum9, a Mac OS 9 theme for Linux desktops.

  — [designboom](https://www.designboom.com/design/ben-vessey-os-old-school-05-19-2022/); [TinkerDifferent](https://tinkerdifferent.com/resources/macos-9-and-macos-7-icon-sets-for-macos-macos-9-and-macos-7-classic-icon-sets.129); [Low End Mac](https://lowendmac.com/2025/icon-pack-macos-tahoe-on-unsupported-macs/); [Platinum9](https://github.com/shadyproject/Platinum9)

### Inferences
- With theming closed off, Mac users spend their customisation effort on behaviour: windows, keys and menu bar order. Behaviour tools reach roughly 30k stars each, while theming has nothing comparable.
- The menu bar tools exist because a single global bar mixes app menus with an unbounded set of third-party status items. The notch makes this worse. The bar overflows, and items hide behind the app's menus (Ice's "app menu overlap correction"). This is direct evidence about the cost of a macOS-style bar, which the HIG treats as unsettled. The Amiga Workbench toggle, where the app's menus and the status and Workbench items share one bar in turn (the user's correction), avoids exactly that collision.
- The popularity of alt-tab-macos and Rectangle shows macOS users importing Windows conventions: per-window switching and snapping. Ports run in both directions; users want a good mechanism whichever platform it came from.

### Gaps
- No download or sales figures for Bartender, Magnet, Rectangle Pro or Moom. No Mac App Store rankings collected.
- The "Mac OS 9 / Aqua nostalgia icon trend" is anecdotal. I found no measured trend data, such as Gumroad sales or r/MacOS post counts.
- I did not verify Ice's maintenance status beyond its last-push date (2026-10-06).
- No r/macOS sentiment was sampled directly.

## Q4. What the communities say they want, in their own words, weighted as crowd sentiment

### Takeaway
Ranked by how often and how widely each appears across tools, votes and press summaries:
1. **"Let me put it where I want"**: taskbar position, Start on the left, notification placement.
2. **"Stop hiding things behind an extra click"**: the context menu, the tray overflow, the Task Manager entry on the taskbar menu.
3. **"Make it denser or smaller"**: taskbar height, icon spacing, Start size.
4. **"Let me theme all of it"**: per-surface stylers, dark menus everywhere.
5. **"Give back the clear labels and separate windows"**: labels and ungrouping.
6. **"Don't homogenise"**: Tahoe icons, rounded corners.

### Cited Findings
- [C] Windows: "Show more options" is the most common right-click gripe. One Microsoft Q&A poster asked Microsoft to drop the button or let people turn it off. — [Microsoft Q&A](https://learn.microsoft.com/en-us/answers/a/7669852); [Tom's Hardware](https://www.tomshardware.com/how-to/worst-windows-11-features-fix-them)
- [E] Ghacks' 2021 headline: "Microsoft crippled the Windows 11 Taskbar." — [Ghacks](https://www.ghacks.net/2021/07/24/microsoft-crippled-the-windows-11-taskbar/)
- [E] Windows Central's 2026 reading: Microsoft is "finally fixing the customization problems that held Windows 11 back." — [Windows Central](https://www.windowscentral.com/microsoft/windows-11/i-think-microsoft-finally-understands-what-windows-11-got-wrong-about-customization)
- [E] PCWorld describes Windows 11 as "finally fixing two of its most hated design choices". — [PCWorld](https://www.pcworld.com/article/3094026/windows-11-is-finally-fixing-two-of-its-most-hated-design-choices.html)
- [C] Windows Central collected a list of what people hate most about Windows 11. — [Windows Central](https://www.windowscentral.com/software-apps/windows-11/people-share-what-they-hate-most-about-windows-11)
- [C] Mod descriptions are written in the community's own voice:
  - "Finally, the missing vertical taskbar option for Windows 11!"
  - "Restore the missing Windows option to always show all tray icons"
  - "Reverts message boxes to their behavior from before Windows 10 1709"
  - "Removes the delay before the taskbar appears"
  - "make it… less sluggish and janky" (auto-hide speed, 44,277 installs)

  — [catalog.json](https://mods.windhawk.net/catalog.json)
- [C] Mac: Bartender buyers complained about trust and transparency, not features ("burnt years of good-will"). Tahoe icon threads use "terrible", "amateurish" and "UI slop". — [AppleInsider](https://appleinsider.com/articles/24/06/05/bartender-apps-new-owner-has-burnt-years-of-good-will-with-a-lack-of-transparency); [MacRumors forum](https://forums.macrumors.com/threads/tahoes-terrible-icons.2470563/page-2)

### Inferences
- A recurring complaint under the specific requests is that **removing options looks like contempt.** Users accept new defaults, but they object when the old choice is taken away. Microsoft's 2026 reversal puts the old behaviours back as options; it did not revert the defaults.
- **Speed and latency** are a quieter but recurring theme: "sluggish", "janky", delays on auto-hide and Alt+Tab. Responsiveness is part of what users want back.
- Trust matters. Users left a paid tool (Bartender) over a silent ownership change. Open-source restoration tools (EP, Open-Shell, Ice, Rectangle) dominate the star counts.

### Gaps
- I did not sample Hacker News or Reddit threads directly with vote counts, so the crowd weighting rests on Windhawk installs, Feedback Hub figures (2021, unverified) and forum and press summaries.
- No subscriber counts for r/Windows11, r/Rainmeter or r/macOS.

## Q5. Mapping to the KaOS HIG positions

### Takeaway
The evidence strongly supports **user-preference placement**, **density tied to scale or user choice**, **themes reaching every app** and **pointer- and wheel-first interaction**. It refines the **menu bar question**: a global bar works only if status items are kept apart from app menus, as in the Amiga toggle. It adds a caution to strict **BeOS/Amiga orthodoxy**: users also want polish, animation and borrowed ideas, so the conventions should be defaults, not locks.

### Cited Findings and mapping
- **User-preference placement (menus, taskbar or Deskbar, Start):** **Supports, strongly.** Paid and free restorers all offer edge placement. Microsoft restored any-edge taskbar positioning in 2026 as "one of the most requested features", though without drag. Users also install mods for Start on the left (20k), shell flyout positions (12k) and notification placement (18k). — [Windows Insider Blog](https://blogs.windows.com/windows-insider/2026/05/15/improving-windows-quality-making-taskbar-and-start-more-personal/); [catalog.json](https://mods.windhawk.net/catalog.json)
  - *Refinement:* Microsoft refused drag-to-move. KaOS can expose both the setting and a direct drag; the Deskbar can already be dragged to any corner.
- **Global or on-demand menu bar (the open question):** **Refines.**
  - Windows users barely seek global menu bars: about 4k and 2k installs.
  - Mac users spend heavily to manage a crowded global bar: Ice 30k stars, Hidden Bar 16k, paid Bartender, SketchyBar 12.7k.
  - The failure mode is status items colliding with app menus.

  Either menu bar style needs a bounded, separate place for status items: the Deskbar tray, or the Amiga toggle between the app's menus and the Workbench and status items. — [Ice](https://github.com/jordanbaird/Ice); [MacRumors](https://forums.macrumors.com/threads/six-bartender-alternatives-to-manage-your-macs-menu-bar.2428286)
- **Title bar or tab (the BeOS yellow tab):**
  - **Weakly supported.** Users act on title bar colour and borders: accent border 10k, title bar colours 4k, thick frames 3k, caption buttons moved left or macOS-style 3.4k.
  - **Mixed.** Invisible Borders, at 119k, shows many people want less frame.

  No measured demand for tabbed title bars specifically was found. — [catalog.json](https://mods.windhawk.net/catalog.json)
- **BeOS/Amiga conventions, pointer-and-keyboard-first:**
  - **Supports.** Wheel and middle-button mods total more than 400k installs. Users want the wheel over chrome to act (volume, tabs), and the middle button to close or act rather than spawn. This matches the user's decision that the middle button and wheel are for scrolling and related actions.
  - Keyboard tiling managers are large on both platforms: yabai, AeroSpace, Amethyst, komorebi and GlazeWM total about 99k stars.
  - Per-window switching is popular: alt-tab-macos 16.7k, Alt+Tab per monitor 29k.

  — [catalog.json](https://mods.windhawk.net/catalog.json); [GitHub API](https://github.com/LGUG2Z/komorebi)
  - **Contradicts** a purist reading: macOS-style dock magnification (576k) and genie minimize (115k) outrank every strict restoration on Windhawk.
- **Density tied to scale:**
  - **Supports.** Taskbar height and icon size has 337k installs, tray spacing 50k, Start size 36k, and Microsoft shipped "smaller taskbar buttons" to give "more vertical space".
  - Explorer "better file sizes" (253k) shows appetite for denser, more informative file lists, which suits Tracker attribute columns.

  — [catalog.json](https://mods.windhawk.net/catalog.json); [Windows Insider Blog](https://blogs.windows.com/windows-insider/2026/05/15/improving-windows-quality-making-taskbar-and-start-more-personal/)
- **Themes reaching every app:** **Supports, strongly. This is the single largest measured signal.** Users run a separate styler for each surface: taskbar 1.21M, Start 1.08M, Notification Center 0.67M, Explorer 0.40M, Settings 0.12M. They add separate fixes for dark Win32 menus (85k), Notepad (22k) and the accent colour in Win32 (1k). On macOS, theming has been impossible since 2015, so the work goes into behaviour instead. — [catalog.json](https://mods.windhawk.net/catalog.json); [MakeUseOf](https://www.makeuseof.com/tag/el-capitan-end-mac-customization/)
- **Rejection of flattening, homogenisation and tabletisation:**
  - **Supports, with nuance.** The Tahoe icon backlash, Rogue Amoeba's "Free the icons" and the 2026 Windows reversal all support it. Microsoft's note that the "tablet-optimized taskbar" is unsupported in alternate positions shows tablet design constraining the desktop.
  - The nuance: users like translucency (185k) and rounded or removed borders (119k). What they reject is lost function and forced uniformity. Visual softness alone is not the problem.

  — [Rogue Amoeba](https://weblog.rogueamoeba.com/2026/06/26/free-the-icons/); [Windows Insider Blog](https://blogs.windows.com/windows-insider/2026/05/15/improving-windows-quality-making-taskbar-and-start-more-personal/)
- **Spatial settings:** **No direct evidence found.** Neither scene produced measurable demand for spatial or object-based settings, as opposed to list-and-page settings. The Settings Styler (118k) shows people want to *restyle* Settings, which says nothing about its structure.

### Inferences
- The strongest design lesson is that **removing an option costs more goodwill than changing a default.** KaOS should treat every removed or hidden behaviour as a preference, keep the classic one available, and route themes through one engine that every toolkit honours.
- Plan for transplanted ideas. Users will want dock magnification, islands and other borrowed behaviour, so the HIG's extension points should accept them as user choices without making them part of the house style.

### Gaps
- No evidence collected on spatial settings, tabbed title bars, or the Amiga-style menu toggle as such.
- The menu bar inference rests on indirect evidence: tool popularity, not user testing.
