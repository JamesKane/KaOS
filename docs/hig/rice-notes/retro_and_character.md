<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Retro, skeuomorphic and "character" desktop themes and rices, about 2015 to 2026

Compiled 2026-12-21. Evidence grades:

- **[M] measured:** a count read from an API or page on the date given.
- **[E] expert opinion:** a design writer, journalist or project author.
- **[C] crowd sentiment:** forum, Reddit or comment threads, and blog posts by individuals.

**How the numbers were taken.**

- **GitHub stars** were read with `gh api repos/...` on 2026-12-21. Stars are cumulative and cannot be broken down by year.
- **Download counts and scores** for the KDE Store and gnome-look.org come from the shared Pling/OpenDesktop OCS API, read on 2026-12-21. The query was `api.pling.com/ocs/v1/content/data?search=…&sortmode=down`. "Score" is Pling's 0–100 rating, and 50 is the default for an unrated item. Downloads are cumulative from the "created" date. A theme is split into several entries (colours, window decoration, Plasma style and so on), and each entry counts its downloads separately. Compare like with like: a GTK theme against a GTK theme, a Plasma global theme against another.
- **Reddit (r/unixporn, r/FrutigerAero) could not be read.** reddit.com and old.reddit.com refused automated fetches. Upvote counts for retro posts are therefore a gap, not a finding (see the Gaps sections).

**Baselines from the same API on the same day [M].** These put the retro numbers in proportion:

| Theme (style) | Entry type | Downloads | Score | Source |
|---|---|---|---|---|
| Sweet KDE (flat, neon-gradient dark) | Plasma style | 1,781,421 | 89 | [store.kde.org/p/1294174](https://store.kde.org/p/1294174) |
| Nordic (flat dark) | GTK3/4 theme | 1,340,211 | 93 | [gnome-look.org/p/1267246](https://www.gnome-look.org/p/1267246) |
| MacOS Mojave (modern macOS copy) | GTK3/4 theme | 1,339,343 | 93 | [gnome-look.org/p/1275087](https://www.gnome-look.org/p/1275087) |
| Orchis (flat Material) | GTK3/4 theme | 1,014,639 | 94 | [gnome-look.org/p/1357889](https://www.gnome-look.org/p/1357889) |
| Layan | Plasma style | 845,017 | — | [store.kde.org/p/1325241](https://store.kde.org/p/1325241) |
| Gruvbox ("retro groove" palette) | GTK3/4 theme | 151,160 | 89 | [gnome-look.org/p/1681313](https://www.gnome-look.org/p/1681313) |
| Catppuccin | GTK3/4 theme | 99,004 | — | [gnome-look.org/p/1715554](https://www.gnome-look.org/p/1715554) |

The top flat or modern-macOS themes reach about 1–1.8 million downloads per entry. The most-downloaded classic-OS revival entries reach about 30–170 thousand, roughly 5–15 % of the top flat themes. The 2020s pastel-palette themes (Gruvbox, Catppuccin) sit at about 100–150 thousand. On the web-component side, which is not a desktop theme but measures interest in the look, [jdan/98.css](https://github.com/jdan/98.css) has 11,678 stars. That is more than any Linux retro desktop theme [M].

## Classic-OS revivals (Windows, Mac, NeXT/CDE, BeOS/Haiku, Amiga, SerenityOS)

### Takeaway

Measured interest is concentrated in three revivals: Windows 95/98/2000 (Chicago95 has 6,065 stars, Redmond97 32k downloads, the Reactionary family over 100k per entry), Windows 7 Aero (Se7en Aero 155–167k per entry, AeroThemePlasma 1,123 stars in 17 months), and the CDE/Motif revival (NsCDE 2,427 stars). Mac OS 9 Platinum has a modest but steady following (about 10–13k per entry, 553 stars). BeOS/Haiku and Amiga Workbench revivals on Linux are niche: 5–19k downloads and stars in the tens. SerenityOS (34.1k stars) shows that a whole 90s-styled OS draws far more attention than any single theme does.

### Cited findings

**Windows 95/98/2000 ("Chicago"/"Redmond" lineage)**

- **[M] Chicago95** ([grassmunk/Chicago95](https://github.com/grassmunk/Chicago95)): 6,065 stars and 198 forks, last pushed 2026-10-01. It is the most-starred classic-OS desktop theme found. Its original Xfce/XFWM4 store entry has 9,478 downloads and a score of 81 (created 2016-04-15, [gnome-look 1084965](https://www.xfce-look.org/p/1084965)).
- **[E] Chicago95 is a full conversion, not a skin.** It themes GTK2/3/4 (GTK4 including libadwaita), icons, XFWM, Plymouth, an MS-DOS oh-my-zsh prompt and LibreOffice icons, and ships "Chicago95 Plus!" to install Windows 95/98/ME/XP .theme files. The author's stated motive: "I was unhappy with the various XFCE/GTK2/GTK3 Windows 95 based themes", and wanted one theme consistent across toolkits. The README lists "partial support for HiDPI monitors" — [README](https://github.com/grassmunk/Chicago95).
- **[E] Press praise for its fidelity.** Boing Boing (2018-10-24) said it "fastidiously recreates the ineffable beauty of Windows '95 right down to the finest details" ([Boing Boing](https://boingboing.net/2018/10/24/relive-the-sublime-perfection.html/amp)). BetaNews (2024-11-04, on Chicago95 3.0) said it aims to replicate "not only the look but also the feel" ([BetaNews](https://betanews.com/2024/11/04/transform-linux-into-windows-95-with-chicago95-3-0-bringing-old-school-cool-to-modern-machines)).
- **[M] Redmond97** ([gnome-look 1313764](https://www.gnome-look.org/p/1313764)): 32,074 downloads and a score of 88 (created 2019-07-11). RedmondXP has 12,656 downloads and a score of 79. Redmond97 SE (XFWM, created 2025-10-04) already has 7,337. The GitHub repos are small: [matthewmx86/Redmond97](https://github.com/matthewmx86/Redmond97) has 160 stars and RedmondXP has 110.
- **[M] Reactionary (KDE, Win2000/9x-flavoured)** ([store.kde.org 1252412](https://store.kde.org/p/1252412)): the Reactionary Plus Plasma style has 100,067 downloads and a score of 82. The Reactionary global theme has 60,197 (score 81), and its SDDM theme 35,670. Searched by "Retro", Psion (Plasma, 2018) scores 137,203 downloads and its global theme scores 88. These are the highest retro-flavoured KDE numbers found.
- **[M] Windows 9x icon sets.** SE98 icons ([gnome-look 1581320](https://www.gnome-look.org/p/1581320)) have 40,861 downloads and a score of 86, and their GitHub repo [nestoris/Win98SE](https://github.com/nestoris/Win98SE) has 362 stars. Memphis98 icons for KDE have 43,735 downloads. Windows XP SVG icons (blackysgate) have 56,733.
- **[M] Late-2025 KDE Plasma 6 Windows 95 ports** are taking off quickly. "Windows 98 colors" (2025-11-27) has 12,537 downloads, "Windows 95 window decorations" (2025-11-30) has 10,816, and "Reactionary 95" has 7,802. All still carry the default score of 50.
- **[M] Windows XP Luna.** "XP Professional" GTK theme: 35,886 downloads, score 79 (2018). [B00merang-Project/Windows-XP](https://github.com/B00merang-Project/Windows-XP): 501 stars. [botoxparty/XP.css](https://github.com/botoxparty/XP.css) (web): 3,178 stars. [JackTulli/Linux-explorer](https://github.com/JackTulli/Linux-explorer), a Windows 2000-like X11 desktop created 2026-09-03, already has 76 stars.
- **[E] Windows 95 nostalgia without the risk.** How-To Geek, via Yahoo Tech (undated in the result), called the appeal a Windows 95 look "without the crippling security flaws", on a lighter desktop (Xfce) — [Yahoo Tech](https://tech.yahoo.com/general/articles/linux-theme-gave-windows-95-160018289.html).
- **[E] The 9x look as a "familiar interface" for switchers.** Hackaday framed it this way (2022-03-02, headline only; the page could not be fetched) — [Hackaday](https://hackaday.com/2022/03/02/where-do-you-want-to-go-today-perhaps-to-a-linux-with-a-familiar-interface).

**Windows Vista/7 Aero**

- **[M] Se7en Aero (KDE).** Aurorae decoration ([store.kde.org 1406638](https://store.kde.org/p/1406638)): 166,886 downloads, score 74. Global theme: 155,404, score 73. Plasma style: 129,067. All were created in 2020 and updated in 2026. These are the highest download counts for any classic-OS revival found.
- **[M] AeroThemePlasma** ([aeroshell-desktop/aerothemeplasma](https://github.com/aeroshell-desktop/aerothemeplasma)): 1,123 stars, repo created 2025-07-26 and pushed 2026-12-19. It is "an alternative shell for KDE Plasma that aims to replicate the look and feel of Windows 7", going beyond a theme. It is the fastest-growing retro repo in this sample.
- **[M] Other Vista items.** "Vista glass" Plasma theming: 37,156. WVista global theme (2022): 26,642. "Aero" GTK3/4 (2015): 32,558, score 79. Web: [khang-nd/7.css](https://github.com/khang-nd/7.css) has 2,510 stars.

**Mac OS 8/9 Platinum**

- **[M] Platinum on the stores.** Platinum Retro OS9 (Plasma 6 decoration, [store.kde.org 1319936](https://store.kde.org/p/1319936)): 13,480 downloads, score 64. Its global theme: 9,489. QPlatinum colours: 12,474. "Colors Platinum" GTK: 9,702, score 71. NineIcons Redux: 8,135, score 74. "NiceOS9" (Plasma 6 global theme, created 2026-03-31): 6,073 downloads in 9 months.
- **[M] Platinum on GitHub.** [grassmunk/Platinum9](https://github.com/grassmunk/Platinum9) (Xfce, by the Chicago95 author): 553 stars, last pushed 2022. [klotzbrocken/RetroMac](https://github.com/klotzbrocken/RetroMac) (created 2026-05-22; CRT shaders plus a classic desktop theme for macOS): 201 stars. [chromasystemprofessional/Zac-OS-9](https://github.com/chromasystemprofessional/Zac-OS-9) ("a complete Mac OS 8/9-style desktop"): 72 stars, pushed 2026-12-21. [B00merang-Project/Mac-OS-9](https://github.com/B00merang-Project/Mac-OS-9): 113. Web: [sakofchit/system.css](https://github.com/sakofchit/system.css), a System 6 look, has 3,957 stars.
- **[E] Fidelity limits.** A Lunduke piece on Platinum9 notes it is "not quite a perfect recreation" — [Lunduke](https://lunduke.substack.com/p/make-linux-look-like-macos-9).

**Mac OS X Aqua, Leopard and Snow Leopard**

- **[M] Small numbers next to modern macOS copies.** "MacOS-X Aqua Theme" (GTK2, 2004): 26,169 downloads. "Mac OS X Aqua theme – a mix of Cheetah and Leopard" (GTK3, 2021): 10,091. "Mac OS X Cheetah dark" (GTK3, 2022, updated 2026-11): 9,340, score 80. Leopard GTK3: 7,256. Modern-macOS copies dwarf all of these: WhiteSur has 9,516 stars and up to 941k downloads per entry; Mojave GTK has 1.34M.
- **[M] Users want the current Mac look, not the retro one.** The demand for macOS looks on Linux is overwhelmingly for current Apple style.

**NeXTSTEP, Window Maker, GNUstep and CDE**

- **[M] NsCDE** ([NsCDE/NsCDE](https://github.com/NsCDE/NsCDE)): 2,427 stars, pushed 2026-10-13. It is packaged in Fedora and openSUSE ([Fedora](https://packages.fedoraproject.org/pkgs/NsCDE/NsCDE)). "CDE / Motif theme for Xfce/Gtk" ([xfce-look 1231025](https://www.xfce-look.org/p/1231025)): 34,948 downloads, score 87, one of the best-rated retro items found. The "Commonality" KDE family (CDE-flavoured, 2019–2025) has 15–37k per entry.
- **[E] What NsCDE is.** Phoronix described NsCDE 2.3 as "delivering modern features/functionality while resembling that of the Common Desktop Environment" ([Phoronix](https://mail.phoronix.com/news/NsCDE-2.3-Released)). The developer aims it at technical users, "not as something for general public use" ([DebugPoint/Linux Today](https://www.linuxtoday.com/developer/reviving-the-glory-days-nscde-desktop-for-unix-buffs)). The Register's 2022-07-28 "battle of the retro desktops" found real CDE used 892 MiB of RAM from boot, more than three times NsCDE (via search summary; the page itself was paywall-redirected) — [The Register](https://www.theregister.com/2022/07/28/battle_of_the_retro_desktops/).
- **[C] Clutter critique.** An OSNews commenter called CDE-style desktops "too cluttered and all the components are all over the place" ([OSNews](https://www.osnews.com/story/136241/nscde-2-3-released/)).
- **[M] NeXT/GNUstep.** "GNUstep Icons" ([gnome-look 1239539](https://www.gnome-look.org/p/1239539)): 26,499 downloads, score 84. QTStep (KDE decoration, 2017): 12,921. QTStep repo: 44 stars. [window-maker/wmaker](https://github.com/window-maker/wmaker) mirror: 252 stars, active 2026-10.
- **[M] Bluecurve (Red Hat 2002) revival.** Bluecurve icons: 15,553. "Bluecurve GTK 3/4" (2024-08-18): 9,881, score 85.

**BeOS/Haiku on Linux** (directly KaOS's lineage)

- **[M] Small numbers on the stores.** "Haiku OS" full icon theme ([gnome-look 2087825](https://www.gnome-look.org/p/2087825)): 19,201 downloads, score 78 (2023-09). The "Besot Haiku" KDE family (2024-05) has 5–9.5k per entry; its global theme scores 72. The 2009 "Haiku" icons: 7,302.
- **[M] Smaller still on GitHub.** [B00merang-Project/Haiku](https://github.com/B00merang-Project/Haiku) GTK: 40 stars. [B00merang-Project/BeOS](https://github.com/B00merang-Project/BeOS) (R5 look): 18 stars. [bulkware/BeOS_Again](https://github.com/bulkware/BeOS_Again) (Xfce): 8. [mmuman/HaikuThemes](https://github.com/mmuman/HaikuThemes): 7.
- **[M] Interest in the BeOS look is about the icons.** The best-performing Haiku-derived item is an icon set, not a widget theme.

**Amiga Workbench**

- **[M] Store items.** "Amiga OSX" icons: 9,289, score 81. AmigaBuntu Plasma theme: 6,565. AmiTK GTK3: 4,820. "Amiga Workbench 3.1" KDE colours: 1,484. Kickstart/Workbench 1.3 SDDM: 2,017.
- **[M] GitHub.** [sdomi/amiwm](https://github.com/sdomi/amiwm): 46 stars. A newer [amiwm/amiwm](https://github.com/amiwm/amiwm) was pushed 2026-12-18. Two Omarchy Amiga 500 themes from 2026-09 have 3 stars each.
- **[E] AmiKit is a living commercial product.** AmiKit XE 12, a Workbench-style AmigaOS 3.x distribution over emulation, got a Debian-based Raspberry Pi 4/400/5 installer in August 2024 ([amiga-news.de](https://amiga-news.de/en/news/AN-2024-08-00025-EN.html)). No sales or download figures are published.

**SerenityOS**

- **[M] Far more stars than any theme.** [SerenityOS/serenity](https://github.com/SerenityOS/serenity): 34,100 stars and 3,440 forks, pushed 2026-12-21.
- **[E] Its stated goal** is "a love letter to '90s user interfaces" and "a marriage between the aesthetic of late-1990s productivity software and the power-user accessibility of late-2000s *nix" — [README](https://github.com/SerenityOS/serenity). Andreas Kling: "This is a classic mouse & keyboard system by design" ([Liliputing, 2021-08](https://liliputing.com/2021/08/serenityos-offers-a-unix-like-experience-with-90s-computing-vibes.html)).
- **[C] Critique.** A MetaFilter commenter called it "sad cosplay of 1990s unix, without any of the sophistication of that era" ([MetaFilter](https://www.metafilter.com/192407/Serenity-Now)).

**Retro web UI kits as a demand proxy**

- **[M] Stars, from most to fewest:**
  - [jdan/98.css](https://github.com/jdan/98.css): 11,678
  - [sakofchit/system.css](https://github.com/sakofchit/system.css): 3,957
  - [botoxparty/XP.css](https://github.com/botoxparty/XP.css): 3,178
  - [khang-nd/7.css](https://github.com/khang-nd/7.css): 2,510
  - [AlexBSoft/win95.css](https://github.com/AlexBSoft/win95.css): 588
  - [NovusGFX/retro-design-system](https://github.com/NovusGFX/retro-design-system) ("53 retro HTML/CSS UI themes", pushed 2026-10): 87
- **[M] The terminal equivalent.** [Swordfish90/cool-retro-term](https://github.com/Swordfish90/cool-retro-term), a CRT-emulating terminal: 26,639 stars.

### Inferences

- **The bevelled 9x/2000 look is the most-loved classic revival by every measure.** It leads on stars, downloads and new 2025–26 ports. Mac OS 9 Platinum is a distant second among bevelled styles. **Graphite Amber** (Platinum lineage) is therefore on firm ground as a *bevel grammar*. A grey bevelled theme is not niche; it has the best-proven following among retro themes.
- **Windows 7 Aero is the second big pole, and it is growing (AeroThemePlasma in 2025–26).** It supports **Daylight Aero** and, more loosely, **Liquid Light**.
- **NsCDE's 2.4k stars and the CDE/Motif theme's score of 87 point to a CDE/Motif "workstation" direction KaOS has not tried.** That direction has dense bevels, a strong front panel, and saturated slate-and-teal palettes. **Instrument** may overlap with it in spirit.
- **BeOS/Haiku as a *theme* has a small following.** KaOS should not expect "BeOS look" alone to be a draw; its identity has to come from the design system. The one clear signal is that the Haiku icon set outperforms Haiku widget themes. Coloured, vector, isometric-ish icons are the most portable part of the BeOS look.
- **Fidelity is a large part of the appeal.** Chicago95 succeeds because it covers *every* toolkit and surface: boot, login, sounds, terminal. A KaOS theme should be total, not just a window-chrome skin.
- **Retro web kits (98.css and the others) gather more stars than desktop themes.** This suggests the *look* has wider appeal than the willingness to run it daily. Many people like the aesthetic but use it as a novelty.

### Gaps

- **Download counts for Chicago95 itself.** The API search for "Chicago95" returned derivatives, not the current main entry, and Chicago95 is distributed mainly from GitHub. Only the 2016 XFWM entry (9,478) was found.
- **Distro package install counts** (Debian popcon, AUR votes) for Chicago95 and NsCDE were not collected.
- **Hackaday and The Register** could not be fetched; their claims above rest on search summaries.
- **Haiku's own theme add-ons** (HaikuDepot) download data were not found.

## Aesthetic movements (Frutiger Aero, Y2K, vaporwave, cyberpunk/synthwave, cassette futurism, skeuomorphic revival, neu/glassmorphism, pixel art, "comfy")

### Takeaway

- **Frutiger Aero is the largest retro-aesthetic movement of 2023–2025.** It has 28M+ TikTok views by February 2023, a subreddit that grew more than 400 % in one month and reportedly passed 100k members (undated mod post), and a dedicated archive and forum. Its *desktop* themes are still few and small: the top Hyprland rice has 521 stars.
- **Cyberpunk/synthwave has the most mature desktop ecosystem among the "character" styles.** Synthwave '84 for VS Code has 5,298 stars, and cyberpunk icon and GRUB themes have 20–58k downloads, though much of it is boot and terminal dressing rather than widgets.
- **The 2025 Apple Liquid Glass launch made "skeuomorphism is back" a mainstream design-press topic.** Critics focused on legibility.
- **Neumorphism is mainly a web-design generator fad.** It has 6,196 stars as a CSS generator and almost no desktop themes.

### Cited findings

**Frutiger Aero / Y2K**

- **[M/E] Size and origin.** Dazed, by Laura Holliday, 2023-02-03: "#frutigeraero has over 28M views on TikTok", and the subreddit "has grown by over 400 per cent in the past month". The aesthetic spans roughly 2004–2013. The name was coined by Sofi Lee of the Consumer Aesthetics Research Institute (CARI), after the Frutiger typeface and Windows Aero — [Dazed](https://www.dazeddigital.com/life-culture/article/58103/1/what-is-frutiger-aero-aesthetic-tiktok-msn-messenger-windows-vista-noughties). Wikipedia-derived sources give the coining year as 2017 ([Wikiwand](https://wikiwand.com/en/articles/Frutiger_aero)). Name conflict: one search summary said "Sofi Xian", but Dazed's text says "Sofi Lee"; prefer Dazed.
- **[E] Why fans like it.**
  - Amanda Brennan: "there's a lot of hopefulness in this aesthetic that Y2K doesn't have", plus a link to "eco-awareness".
  - Hannah Craggs: "a natural pull towards the comfort of simpler times".
  - Sofi Lee on Vista: "glossy and glowing and just seemed like it represented a huge step forward".
  - Evan Collins (CARI) credits its "glossy, translucent, jelly-like, glowing interfaces" with helping people get used to touchscreens.
  - All from [Dazed](https://www.dazeddigital.com/life-culture/article/58103/1/what-is-frutiger-aero-aesthetic-tiktok-msn-messenger-windows-vista-noughties).
- **[E] Critics, in the same article:** it was "often tied to greenwashing", it could be "a soulless trap to entice us into big tech", some find it "anxiety-inducing", and it "isn't especially cohesive across devices, unlike flat design" ([Dazed](https://www.dazeddigital.com/life-culture/article/58103/1/what-is-frutiger-aero-aesthetic-tiktok-msn-messenger-windows-vista-noughties)).
- **[E] Creative Bloq** (Natalie Fear, 2024-01-04) frames the revival as a reaction against minimalism that feels "predictable and stale", and calls the style "uncomplicated, unfussy and creative without self-consciousness". It cites TikTok users restyling phone home screens with skeuomorphic icons, and admits "it's not entirely clear why Frutiger Aero resonates so strongly with Gen Z" ([Creative Bloq](https://creativebloq.com/news/frutiger-aero-aesthetic-resurgance)).
- **[C] Community size.** A cached r/FrutigerAero mod post reads "We have reached 100,000 members!"; the date is unknown, but the cache is from early 2025. A separate Frutiger Aero Discord was nearing 10,000 members. The Frutiger Aero Archive (2024–present) catalogues design, music and video from about 2004–2013 and runs a forum. Sources: [redlib cache](https://redlib.snake-cloud.ts.net/r/FrutigerAero/hot), [UAL resources list](https://gcdcommunityresourceslist.myblog.arts.ac.uk/?p=2900), [forum](https://forum.frutigeraeroarchive.org/). Treat the 100k figure as unverified.
- **[M] Frutiger Aero desktop themes are small.**
  - [diinki/diinki-aero](https://github.com/diinki/diinki-aero) ("a frutiger aero themed linux rice | Hyprland", 2025-02): 521 stars, the largest found.
  - [jotaperom/hyper-aero](https://github.com/jotaperom/hyper-aero) (Hyprland, pushed 2026-11): 93.
  - [TheAgencyMGE/aero-dock](https://github.com/TheAgencyMGE/aero-dock) (Windows dock, 2026-12): 92.
  - Pling search "Frutiger": the top hit is "Smoother Glass Remaster" at 13,027 downloads. There is no Frutiger Aero GTK or KDE theme with large numbers.

**Cyberpunk / synthwave / retrowave / vaporwave**

- **[M] Cyberpunk/synthwave numbers.**
  - Terminal and editor: [robb0wen/synthwave-vscode](https://github.com/robb0wen/synthwave-vscode) has 5,298 stars.
  - Desktop: [Roboron3042/Cyberpunk-Neon](https://github.com/Roboron3042/Cyberpunk-Neon) (KDE, GTK and apps) has 848 stars; its KDE colour scheme has 37,795 downloads.
  - Icons: "cyberpunk technotronic" icons ([gnome-look 1999292](https://www.gnome-look.org/p/1999292)): 56,741 downloads, score 85.
  - Boot: GRUB themes CyberRe (58,385, score 86), Cyberpunk GRUB (22,738) and CyberGRUB-2077 (13,619).
  - Dock: "cyberpunk Layout for Latte Dock" has 32,424, score 84.
  - "Klorax. Retrofuturism" (2019): 5–10k per entry. "retrowave" GTK (2020): 6,857, score 78.
  - Many new Plasma 6 cyberpunk suites in 2026 have under 20 stars each.
- **[M] Vaporwave as a desktop theme barely exists.** Pling items are mostly wallpapers in the hundreds of downloads. The biggest "vaporwave" repos are an R plotting palette ([moldach/vapoRwave](https://github.com/moldach/vapoRwave), 301) and a Game Boy emulator skin (262).

**Cassette futurism**

- **[E] Definition.** A retro-futurism of about 1970–85 that "envisions a future through utilitarian, analogue technology": tape decks, CRTs, membrane keys, as on the *Alien* Nostromo. Sources: [TV Tropes](https://tvtropes.org/pmwiki/pmwiki.php/Main/CassetteFuturism), [daisyUI trends](https://trends.daisyui.com/trend/cassette-futurism/), [Film Stories](https://filmstories.co.uk/features/cassette-futurism-alternatives-to-the-sci-fi-space-aesthetic-that-almost-every-game-uses/).
- **[E] Mainstream in games and TV.** The Ringer (2025-08-20) argued sci-fi screen design is "stuck in the 70s" ([The Ringer](https://www.theringer.com/2025/08/20/tv/sci-fi-is-stuck-in-the-70s-alien-earth-star-wars-andor-blade-runner)). Starfield and Alien: Isolation are cited exemplars ([Engadget 2014](https://www.engadget.com/2014-10-07-alien-isolation-launch-interview.html)).
- **[M] Desktop examples are few.** Examples: [adainstarks/PioneerVFD](https://github.com/adainstarks/PioneerVFD) (Spotify as a 2000s Pioneer VFD display, 76 stars, pushed 2026-12-21) and the Omarchy "retro Fallout" theme (74 stars). Cool-retro-term (26.6k) is the cassette-futurist terminal.

**Skeuomorphic revival, glassmorphism and neumorphism**

- **[E] The "flat is dying" discourse.** Bloomberg, 2025-06-13: "Big Tech Is Dealing Flat Design a Death Blow", on Apple's and Airbnb's 3D icons ([Bloomberg](https://www.bloomberg.com/news/articles/2025-06-13/apple-airbnb-ditch-flat-app-icons-for-new-3d-ui-design)). TechRadar said Liquid Glass "puts the spotlight on skeuomorphism for the first time since iOS 6" ([TechRadar](https://www.techradar.com/phones/iphone/apples-new-liquid-glass-design-puts-the-spotlight-on-skeuomorphism-for-the-first-time-since-ios-6-and-im-all-for-it)). Creative Bloq: "brands are finally ditching boring icons" ([Creative Bloq](https://www.creativebloq.com/web-design/ux-ui/from-apple-to-airbnb-retro-icon-design-is-making-a-comeback)). Smashing Magazine (2026-12): "Moving Beyond Flat Design" ([Smashing](https://smashingmagazine.com/2026/12/moving-beyond-flat-design-interactive-experiences)).
- **[C] An engineer's view.** Simone Marzulli (2025-06-13) welcomed the return of depth and "clickable" affordance ("Hey, I'm actually a button, click me!") and named Leopard and Lion as Apple's UI peak. On neumorphism: "almost everything looked ridiculously like buttons, even static divs and containers" ([blog.simone.computer](https://blog.simone.computer/is-skeumorphism-back)).
- **[E] Critics of glass.** Web Designer Depot says Liquid Glass "fails basic readability" and is Apple's most controversial pivot since iOS 7 ([WDD](https://webdesignerdepot.com/?p=65137)). Creative Bloq: "time to stop the Apple-inspired obsession with glass UI" ([Creative Bloq](https://www.creativebloq.com/web-design/ux-ui/its-time-to-stop-the-apple-inspired-obsession-with-glass-ui-before-it-starts)). TechRadar and LogRocket note that Vista did glass twenty years earlier ([TechRadar](https://www.techradar.com/phones/apples-new-liquid-glass-ui-design-unveiled-at-wwdc-2025-is-nothing-new-i-can-see-right-through-it), [LogRocket](https://blog.logrocket.com/ux-design/apple-liquid-glass-ui/)).
- **[M] Glass and skeuomorphism on the stores.**
  - "Blur Glassy" Plasma theme (2018): 390,669 downloads, score 81, the largest glass item. "Force Blur" KWin script: 335,100, score 90.
  - Skeuomorphic: Oxylite icons ("skeuomorphic icons using modern SVG", [gnome-look 2055724](https://www.gnome-look.org/p/2055724), 2023): 52,014, score 90. Semabe (Cinnamon): 30,345, score 86. "Skewaita" GTK: 4,510, score 84.
  - Liquid Glass copies on Linux are still small: "Sumac Night Molten Glass" 15,949; "MacOS Tahoe-Glass" GTK 4,687; [kayozxo/GNOME-macOS-Tahoe](https://github.com/kayozxo/GNOME-macOS-Tahoe) 1,139 stars.
- **[M] Neumorphism is web-only.** [adamgiebl/neumorphism](https://github.com/adamgiebl/neumorphism), a CSS generator, has 6,196 stars. On Pling, neumorphic items are a GRUB theme (3,402) and a handful of unrated 2026 Plasma "Tomo/Kokoro" suites. There is essentially no neumorphic desktop-theme following.

**Pixel art, "comfy" and cottagecore**

- **[M] Mostly companions and palettes, not themes.** Pixel-art desktop items are mostly companions and widgets with fewer than 150 stars ([tfuxu/Halftone](https://github.com/tfuxu/Halftone) 147). The "comfy" or warm movement shows up as *palettes*: [morhetz/gruvbox](https://github.com/morhetz/gruvbox) ("Retro groove color scheme") has 15,879 stars and its GTK theme 151,160 downloads; [catppuccin/catppuccin](https://github.com/catppuccin/catppuccin) has 20,041; [rose-pine](https://github.com/rose-pine/rose-pine-theme) 1,643; Everforest GTK 66,613. These are flat palettes, not bevelled themes.
- **[M] The whole rice scene grew fast in 2022–26.** [hyprwm/Hyprland](https://github.com/hyprwm/Hyprland) has 41,030 stars (2022). [omacom/omarchy](https://github.com/omacom/omarchy) has 48,851 stars (created 2025-06-01), and its theme ecosystem spawned retro themes (Amiga 500, Fallout, Platinum "sumi"). Most rice energy is tiling, keyboard-driven and flat-palette.

### Inferences

- **Neon Noir and Atomic are supported by cyberpunk/synthwave and retro-futurism.** These are the *established* character styles, but their desktop followings are mostly palettes, boot screens and icons, not bevelled widget sets. Neon Noir should prove it keeps raised and recessed cues legible on a dark neon palette.
- **Daylight Aero sits on the largest current *cultural* wave (Frutiger Aero), where few full desktop themes exist.** Supply is thin while interest is high: an opening. The critics' points (greenwashing, cohesion, legibility) all fall on decoration, not on structure.
- **Liquid Light (Aqua) inherits the 2025 Liquid Glass legibility critique.** It must keep transparency off text-bearing surfaces.
- **Avoid neumorphism as a widget grammar.** It fails the "raised = actionable" rule by making containers look pressable, as Marzulli observed. That is a direct conflict with the KaOS HIG.
- **Styles KaOS has not tried:**
  - **CDE/Motif workstation:** NsCDE; the CDE theme scores 87.
  - **Cassette futurism:** the amber or green CRT, Nostromo, VFD lineage. Instrument and Graphite Amber touch it, but no candidate commits to it.
  - **Windows 9x/2000 "Redmond" grey-bevel:** the most popular revival. Graphite Amber is the nearest candidate but follows Platinum.
  - **Warm "comfy" palette themes** (Gruvbox, Everforest) applied to a *bevelled* widget set. This combination is almost absent from the stores.
  - **Pixel-art / bitmap-crisp theme:** small following, but consistent with SerenityOS.
  - **Bluecurve-style early-2000s Linux:** small revival, high rating of 85.

### Gaps

- **No r/unixporn upvote data could be collected** (Reddit blocked). Whether retro rices outperform flat ones per post is unmeasured here. The claim in a 2026 blog that top-voted Windows rices include "a surprising number of retro-aesthetic posts" ([themia.app](https://themia.app/blog/ricing-windows-desktop-guide/)) is single-source and unverified.
- **r/FrutigerAero's current exact subscriber count** is unverified; the 100k is from an undated mod post.
- **No CARI pages were fetched directly.** CARI is cited via Dazed only.
- **No TikTok or Instagram counts newer than February 2023** were verified. A French source's claim of 100M+ hashtag posts ([L'ADN](https://www.ladn.eu/?p=692082)) is unverified.

## What draws fans, what critics say, and recurring elements that fit or conflict with the KaOS HIG

### Takeaway

**Fans cite five draws:**
- nostalgia and comfort
- optimism and an era of technology felt as hopeful
- fidelity and completeness, a "total conversion"
- light, fast, keyboard-and-mouse systems
- visible "clickable" affordance and depth as a reaction against stale flat minimalism

**Critics cite four:**
- kitsch or cosplay without substance
- legibility, especially of glass
- HiDPI and toolkit gaps, a practical cost
- greenwashing or "big tech" nostalgia

Bevels, visible scroll bars, gadgets and coloured icons recur in the most popular revivals and fit the KaOS HIG. Transparency on text, neumorphic soft-everything and pixel-fixed assets conflict with it.

### Cited findings

**What fans say draws them**

- **Nostalgia and comfort.** [E] "the comfort of simpler times" (Craggs, [Dazed](https://www.dazeddigital.com/life-culture/article/58103/1/what-is-frutiger-aero-aesthetic-tiktok-msn-messenger-windows-vista-noughties)).
- **Optimism.** [E] "hopefulness" (Brennan, same source).
- **A reaction against stale minimalism.** [E] Minimalism has become "predictable and stale" ([Creative Bloq 2024-01-04](https://creativebloq.com/news/frutiger-aero-aesthetic-resurgance)).
- **Affordance and depth.** [C] "Hey, I'm actually a button, click me!" ([Marzulli 2025](https://blog.simone.computer/is-skeumorphism-back)).
- **Consistency and completeness.** [E] Chicago95's author was "unhappy with" inconsistent themes across toolkits ([README](https://github.com/grassmunk/Chicago95)). Boing Boing praised fidelity "right down to the finest details".
- **Personal taste and identity.** [E] SerenityOS: "a system by us, for us, based on the things we like"; "classic mouse & keyboard system by design" ([README](https://github.com/SerenityOS/serenity); [Liliputing](https://liliputing.com/2021/08/serenityos-offers-a-unix-like-experience-with-90s-computing-vibes.html)).
- **Lightness.** [E] The appeal of an old look on a lighter desktop (Xfce) ([Yahoo/How-To Geek](https://tech.yahoo.com/general/articles/linux-theme-gave-windows-95-160018289.html)). NsCDE uses about a third of real CDE's RAM ([The Register 2022](https://www.theregister.com/2022/07/28/battle_of_the_retro_desktops/)).

**What critics say**

- **Kitsch or cosplay.** [C] "sad cosplay of 1990s unix" ([MetaFilter](https://www.metafilter.com/192407/Serenity-Now)).
- **Clutter.** [C] CDE-style desktops are "too cluttered" ([OSNews](https://www.osnews.com/story/136241/nscde-2-3-released/)).
- **Legibility.** [E] Liquid Glass "fails basic readability" ([WDD](https://webdesignerdepot.com/?p=65137)).
- **Dated, "nothing new".** [E] The Vista comparison ([TechRadar](https://www.techradar.com/phones/apples-new-liquid-glass-ui-design-unveiled-at-wwdc-2025-is-nothing-new-i-can-see-right-through-it)).
- **Ethics.** [E] Frutiger Aero "often tied to greenwashing"; it is not cohesive across devices compared with flat design ([Dazed](https://www.dazeddigital.com/life-culture/article/58103/1/what-is-frutiger-aero-aesthetic-tiktok-msn-messenger-windows-vista-noughties)).
- **Practical costs.**
  - [E] Chicago95 lists only "partial support for HiDPI monitors" and experimental KDE support, and requires specific GTK and Xfce versions ([README](https://github.com/grassmunk/Chicago95)).
  - [C] Third-party guides add: cursors without HiDPI support, Flatpak apps not seeing the theme, and Wayland-native apps and apps with symbolic icons breaking the look (search summary of guides linked from the [Chicago95 INSTALL](https://github.com/grassmunk/Chicago95/blob/master/INSTALL.md)).
  - [E] Redmond97 documents icon-scaling overrides at 4K and tiny Wine text ([Redmond97](https://github.com/matthewmx86/Redmond97)).
- **Narrow audience.** [E] NsCDE "not as something for general public use" ([Linux Today](https://www.linuxtoday.com/developer/reviving-the-glory-days-nscde-desktop-for-unix-buffs)).

**Recurring elements in the popular revivals** (from the themes measured above; [M] for presence and popularity, the observations about each look are general knowledge of the originals)

| Element | Where it recurs | Fit with KaOS HIG |
|---|---|---|
| 1–2 px bevels with one light source (top-left) | Chicago95, Redmond97, Reactionary, Platinum, CDE/NsCDE, Workbench | **Fits.** This is exactly raised = actionable and recessed = read-only. It is the best-proven retro element. |
| Visible, always-on scroll bars with arrow buttons | All 9x, Platinum, CDE, Workbench, SerenityOS | **Fits:** signifiers at rest. |
| Title bars with gadgets (close, zoom, collapse/shade) | Platinum (collapse), Win9x, CDE, Amiga (depth gadget), BeOS tab | **Fits.** |
| Menu bars (global or in-window) | Platinum, Win9x, CDE, Workbench, SerenityOS | **Fits.** |
| Saturated, coloured, often isometric icons | SE98 (score 86), Haiku icons (score 78), GNUstep icons (84), Oxylite (90) | **Fits.** Icon sets often outperform their companion widget themes. |
| Gloss, gradients and translucency | Aero/Se7en, Frutiger Aero, Aqua | **Partly.** Fine on chrome and wallpaper; conflicts when text sits on translucent or blurred surfaces (legibility critique). |
| Neon glow on dark | Cyberpunk Neon, synthwave | **Partly.** Glow can stand in for raised, but low-contrast bevels on black lose the depth cue. |
| Soft extruded shapes on the same colour (neumorphism) | Web kits only | **Conflicts:** containers look pressable. |
| Fixed-pixel bitmaps | Chicago95, Win9x ports, pixel-art rices | **Conflicts with HiDPI** unless redrawn as vectors at several scales. This is the most-cited practical failure. |
| Whole-system coherence (boot, login, sounds, terminal) | Chicago95, Reactionary (SDDM), cyberpunk GRUB | **Fits user-owned themes.** A KaOS theme should be able to reach every surface. |

### Inferences

- **The evidence supports these candidates:**
  - **Graphite Amber** (bevel grammar, the strongest retro following).
  - **Daylight Aero** (largest current cultural wave, few existing themes).
  - **Neon Noir** (most mature character ecosystem).
  - **Workbench Revival**, but only as a minority taste: Amiga items are about 5–9k downloads.
  - **Nocturne.** Dark themes dominate the flat baselines (Sweet, Nordic).
- **Lightly supported or untested by retro-theme data:** Letterpress, Riso Pop, Blueprint, Solar Tab, Instrument and Atomic. There are no measurable followings for letterpress, risograph or blueprint *desktop* themes. They would be original, not revivals. Atomic and Instrument have adjacent support from retro-futurism and cassette-futurism culture, but few desktop examples.
- **The strongest market gap** is a fully coherent, HiDPI-vector, bevel-honest theme family: the Chicago95 level of completeness without the bitmap and toolkit gaps. That is the failure critics cite most, and it fits KaOS's user-owned-theme principle.

### Gaps

- **The element table's "where it recurs" column** rests on the identity of the named themes, not on a systematic content analysis of screenshots. No such study was found.
- **No survey data** (polls of r/unixporn users and the like) on *why* people rice retro was found. Motives come from journalists and project authors.
