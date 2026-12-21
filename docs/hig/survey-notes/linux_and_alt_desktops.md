<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Linux and alternative desktops, 2011–2026: design choices, rationale and reception

Evidence tags used throughout:
- **[FACT]**: a documented event, release or code change.
- **[DATA]**: measured data, such as telemetry, polls with stated n, ranking counts or bug trackers. Each comes with its sampling caveat.
- **[EXPERT]**: a named designer's or developer's stated reasoning or opinion.
- **[CROWD]**: forum, mailing-list, comment-thread or press-reader sentiment. This is weak evidence on its own, and the notes say how loud or representative it seems.

Research cut-off: 2026-12-21. The survey used about 30 web searches and fetches, so coverage is broad but shallow in places. See each Gaps list.

## 1. GNOME 3 (2011) → GNOME 40+ / libadwaita / GTK4: design choices, designers' reasoning, critics

### Takeaway
GNOME has removed classic WIMP affordances one at a time since 2011:
- minimise and maximise buttons (2011)
- the desktop's role as a workspace (desktop icons, 2018)
- the system tray (3.26, 2017)
- the app menu, after it had itself replaced menu bars (3.32, 2019)
- title bars, which became CSD header bars

Each removal came with a coherent designer rationale. The best measured data available, GNOME's own 2022 telemetry, shows users restoring the removed affordances with extensions in large numbers: 83% run at least one extension, 43.7% add tray icons back and 23% add a dock or panel back. The touch and tablet framing of 2011 and the mobile-adaptive libadwaita era (2018–2022, Librem 5) are documented. The tablet framing drew sustained criticism from desktop users, while the adaptive work is defended by its designers.

### Cited Findings
**Minimise and maximise removal (2011)**
- [FACT/EXPERT] For GNOME 3.0, Allan Day argued that minimise had no purpose because there was "no dock or window list. Where would a window minimize to?" He said maximise was redundant given snapping and title-bar double-click, and that removing both improved balance around the centred title — [OMG! Ubuntu, Mar 2011](https://www.omgubuntu.co.uk/2011/03/just-why-has-gnome-3-removed-window-controls-entirely/amp); [OSNews](https://www.osnews.com/story/24499/gnome-3-removes-minimise-maximise-buttons/); [gnome-shell-list, Feb 2011](https://lists.gnome.org/archives/gnome-shell-list/2011-February/msg00192.html)
- [CROWD] The Slashdot story "GNOME To Lose Minimize, Maximize Buttons" (Mar 2011) drew about 797 comments. Critics called right-click → minimise "a step backwards for those who regularly minimize windows" — [Slashdot](https://tech.slashdot.org/story/11/03/05/1619223/gnome-to-lose-minimize-maximize-buttons); [Techgage](https://techgage.com/news/minimize_and_maximize_buttons_removed_in_gnome_3/)

**Torvalds and the 2011 backlash**
- [EXPERT/CROWD] Linus Torvalds, on Google+ in August 2011, said "I have yet to meet anybody who likes the unholy mess that is gnome-3." He switched to Xfce, which he called a step down from GNOME 2 but "a huge step up from GNOME 3". He said the GNOME 3 user experience was "unacceptable" even without rendering problems, and called for a fork — [The Register, 2011-08-05](https://www.theregister.com/2011/08/05/linus_slams_gnome_three/); [Slashdot](https://linux.slashdot.org/story/11/08/04/0115232/Linus-Torvalds-Ditches-GNOME-3-For-Xfce); [LinuxDevices](https://linuxdevices.org/linux-creator-calls-for-gnome-fork)
- [FACT] Reversal: by 2012–2013 Torvalds had reportedly moved back to GNOME 3, which he said had been "getting less painful" (as reported in a GNOME marketing blog citing The Register) — [blogs.gnome.org/gnomg, Nov 2012](https://blogs.gnome.org/gnomg/?p=537). This came after extensions matured, so it was not a vindication of the defaults.

**Touch and tablet orientation, 2011**
- [CROWD] gnome-list and Phoronix-survey respondents in 2011 complained that GNOME 3 "seems to suffer from the attitude that tablets are the future and desktops and laptops are passe". They said the default configuration "seems to be oriented toward tablets and touch surfaces" and "feels clunky on my desktop". A GNOME community post said, critically, that the approach was "make GNOME touch friendly, but don't test it on touch devices". Some users disagreed and called it "100% suitable" for desktops — [gnome-list Aug 2011](https://lists.gnome.org/archives/gnome-list/2011-August/msg00020.html); [Phoronix GNOME survey pt 3](https://www.phoronix.com/review/gnome_survey_part3/2); [blogs.gnome.org/gnomg](https://blogs.gnome.org/gnomg/?p=537); [LWN comment thread](https://lwn.net/Articles/431330/)

**Tray icon removal (3.26, September 2017)**
- [FACT] GNOME 3.26 removed the "legacy tray", which had been a stop-gap since 3.16 intended to push apps off status icons. Skype, Dropbox and Discord icons vanished, and the TopIcons extension broke at first — [OMG! Ubuntu, Sep 2017](https://www.omgubuntu.co.uk/2017/09/will-you-miss-gnome-legacy-tray); [GNOME bug 785956](https://bugzilla.gnome.org/show_bug.cgi?id=785956); [GNOME StatusIconMigration wiki](https://wiki.gnome.org/Initiatives/StatusIconMigration/FAQ)
- [FACT] Downstream breakage: Red Hat logged a RHEL 7.5 bug in which apps such as Synergy lost their tray icons. openSUSE Factory opened a thread on the implications — [Red Hat KB 3362871](https://access.redhat.com/solutions/3362871); [opensuse-factory](https://lists.opensuse.org/archives/list/factory@lists.opensuse.org/thread/HRCODIRECOUHGLN7YIL5VHPUNJDVGLUS/)
- [DATA] In 2022 telemetry, "AppIndicator support" (status-icon extensions) was the most-enabled extension, on 43.66% of 2,500 systems. See the telemetry entry below.

**Desktop icons removal (Nautilus 3.28, 2018)**
- [FACT/EXPERT] Desktop icons were off by default in upstream GNOME 3 from the start, and Nautilus 3.28 removed the code. The stated reasons were deprecated code that blocked file-manager work, and the view that the desktop "doesn't make sense to be managed in a file manager". Carlos Soriano called the in-app desktop "a big mistake" because it tried to act as part of the compositor. GNOME pointed users to Nemo, Mint's fork. Ubuntu 18.04 shipped the older Nautilus to keep icons, and a GNOME Shell desktop-icons extension followed in 2018 — [OMG! Ubuntu, Jan 2018](https://www.omgubuntu.co.uk/2018/01/gnome-desktop-icons-removed-3-28); [Ubuntu Discourse](https://discourse.ubuntu.com/t/files-nautilus-v3-28-will-lose-the-desktop-icons-capability/3115); [Softpedia](https://news.softpedia.com/news/gnome-to-users-desktop-icons-are-moving-to-gnome-shell-with-gnome-3-28-519405.shtml); [OMG! Ubuntu, Aug 2018](https://www.omgubuntu.co.uk/2018/08/gnomes-new-desktop-icons-extension-enter-beta/amp)

**App menu: introduction (3.0, 2011) and retirement (3.32, 2019)**
- [FACT/EXPERT] The GNOME Goal "App Menu Retirement" says "Application menus have been a source of usability issues since they were introduced, despite attempts to improve them. We are therefore aiming to end their use." Press coverage listed the complaint that "the menu is disconnected from the application window". Allan Day announced the 3.32 retirement plan on desktop-devel on 2018-09-20. Items moved into the per-window "primary menu" (hamburger) — [GNOME wiki](https://wiki.gnome.org/Initiatives/GnomeGoals/AppMenuRetirement); [desktop-devel 2018-06](https://lists.gnome.org/archives/desktop-devel-list/2018-June/msg00021.html); [desktop-devel 2018-09](https://lists.gnome.org/archives/desktop-devel-list/2018-September/msg00015.html); [OMG! Ubuntu, Jun 2018](https://www.omgubuntu.co.uk/2018/06/gnome-app-menu-migration)
- [FACT] This was a self-reversal within eight years: an affordance GNOME invented as the replacement for menu bars was itself withdrawn. LibreOffice had to remove its support — [LibreOffice bug 119996](https://lists.freedesktop.org/archives/libreoffice-bugs/2018-September/126909.html)

**Header bars and CSD**
- [EXPERT] Tobias Bernard's "CSD Initiative" (January 2018) urged all apps to replace title bars with header bars for better integration of app and window chrome — [Slashdot summary of gnome.org post](https://tech.slashdot.org/story/18/01/27/2245240/should-apps-replace-title-bars-with-header-bars?sdsrc=rel)
- Critics' arguments are in §6.

**File chooser**
- [FACT] The GTK file chooser got a thumbnail grid view only in GTK 4.10 / GNOME 44 (March 2023). The GTK blog's own post of 2022-12-15 said "It only took us 18 years!" — [GTK blog](https://blog.gtk.org/2022/12/15/a-grid-for-the-file-chooser/); [GamingOnLinux, 2023-03](https://www.gamingonlinux.com/2023/03/gnome-44-is-out-now-finally-adding-thumbnails-to-the-file-picker/page=3)
- [DATA] Bug tracker: follow-up issues soon appeared. Thumbnails did not show until generated elsewhere (GTK #5663), icon size could not be changed (GTK #5590) and scrolling in the grid was slow (GTK #5614) — [#5663](https://gitlab.gnome.org/GNOME/gtk/-/issues/5663); [#5590](https://gitlab.gnome.org/GNOME/gtk/-/issues/5590); [#5614](https://gitlab.gnome.org/GNOME/gtk/-/issues/5614)

**GNOME 40 (March 2021)**
- [FACT/EXPERT] GNOME 40 moved workspaces from vertical to horizontal. Designers said horizontal is "how every other desktop does it" and how GNOME worked before 3.0, and tied the change to a "film-strip of workspaces" idea. They acknowledged that horizontal workspaces are not as clean on horizontal multi-monitor setups — [GNOME Shell dev blog](https://blogs.gnome.org/shell-dev/?p=1979); [OMG! Ubuntu](https://omgubuntu.co.uk/2021/03/gnome-40-new-features)
- This is a partial reversal of a 2011 decision.

**Adaptive, mobile-first layouts (Librem 5 era, ~2018–2022)**
- [EXPERT/FACT] Tobias Bernard's "Designing for the Librem 5" series and libhandy (Purism) introduced adaptive widgets. Leaflet, for example, collapses a desktop sidebar list into a mobile stack, and view switchers move from the header bar to the bottom bar. libhandy became GNOME's de facto high-level widget library, and its successor libadwaita (GTK4, presented at FOSDEM 2022) "takes it even further". Bernard presented "Adaptive Apps: The Future is Now" at GUADEC and LAS in 2021 — [Bernard blog](https://blogs.gnome.org/tbernard/2019/03/); [Purism, Making a platform adaptive](https://puri.sm/posts/making-a-platform-adaptive-for-everyone/); [FOSDEM 2022](https://archive.fosdem.org/2022/schedule/event/mobile_adwaita/); [LAS 2021](https://conf.linuxappsummit.org/event/3/contributions/49/)

**2019 "Please don't theme our apps" letter**
- [EXPERT] The letter (May 2019, stopthemingmy.app) was signed by independent GNOME app developers, among them Felix Häcker (Gradio), Bilal Elmoussaoui (Authenticator) and Jordan Petridis (Podcasts). Some GNOME Foundation members signed in a personal capacity, and the letter did not speak for GNOME. It asked distributions to stop applying custom GTK stylesheets and icons to third-party apps that had been tested against Adwaita. It did not ask to end theming entirely. Ubuntu and Pop!_OS reportedly stopped theming third-party app icons afterwards — [stopthemingmy.app](https://stopthemingmy.app/); [OMG! Ubuntu, May 2019](https://www.omgubuntu.co.uk/2019/05/open-letter-stop-gtk-theming-distros); [OSNews](https://www.osnews.com/story/130078/please-dont-theme-our-apps/); [LinuxReviews](https://linuxreviews.org/GNOME_Developers_have_Made_Their_Moves_against_Themes)
- [CROWD] Distribution and user forums (Solus, Arch, Ubuntu Discourse) treated the letter as hostile to user control. This later fed the libadwaita "can't recolour apps" dispute — [Solus discuss](https://discuss.getsol.us/d/1201-devs-dont-want-distros-themeing-their-apps); [Ubuntu Discourse](https://discourse.ubuntu.com/t/please-don-t-theme-our-apps-an-open-letter-from-independent-app-developers-to-the-wider-gnome-community/11005)

**Current GNOME HIG principles**
- [FACT] The HIG states four principles: "Design for People" (abilities, cultures and *device form factors*), "Make it Simple" (do one thing well, few elements), "Reduce User Effort" and "Be Considerate" (undo instead of confirmation) — [GNOME HIG principles](https://developer.gnome.org/hig/principles.html)

**Telemetry: gnome-info-collect (August 2022 data, published 2023-01-18)**
- [DATA] Allan Day's post analysed 2,517 valid systems.
  - Distributions: Fedora 54.7%, Arch 18.6%, Ubuntu 10.6%.
  - About 83% had at least one manually installed extension enabled, and 41% had six or more.
  - Top extensions: AppIndicator/status icons 43.66%, GSConnect 26.70%, User Themes 26.46%, Dash to Dock/Panel 23.00%, Sound output chooser 22.88%, Blur my Shell 21.06%, Clipboard manager 20.26%, Caffeine 17.68%, System monitor 13.75%, Just Perfection 12.63%.
  - Dconf Editor was installed on 43.28% of systems and Extension Manager on 38.44%.
  - Workspaces: 89.9% kept dynamic workspaces and 82.6% kept workspaces on the primary display only. Most users keep these defaults.
  - Day's own caveat: respondents were recruited through GNOME channels, were comfortable with a CLI and were not representative.
  - — [Allan Day, "gnome-info-collect: What we learned"](https://blogs.gnome.org/aday/?p=9941); [OMG! Linux coverage](https://www.omglinux.com/gnome-data-collect-tool-results/)

### Inferences
- The telemetry sample was biased toward enthusiasts on Fedora and Arch, the people most likely to accept GNOME's defaults. Even so, the most restored affordances are exactly the WIMP pieces GNOME removed: the status area (tray), a persistent dock or window list, user theming and hidden settings (dconf). This is the strongest available non-anecdotal evidence that those removals cost real users something. Casual users (Ubuntu users on vendor defaults) are under-sampled, so the true share wanting these affordances is probably higher, not lower.
- GNOME's reversals show where the 2011 thesis failed under use: app menu → removed, vertical workspaces → horizontal, file chooser thumbnails → added after 18 years, and Ubuntu keeping a dock by default (§2). The consistent pattern is that a feature was removed for conceptual purity and then partly restored, or replaced by extensions.
- GNOME's design rationale is internally coherent. One idea runs through it: the window and app are the unit, so global chrome (desktop, tray, global menus) goes. A WIMP-first HIG can accept that coherence while rejecting the premise. Status, launch and window-switching are *system* services the user expects to be persistent and spatial.
- "Device form factors" sits in the first GNOME principle, and libadwaita's adaptive widgets build mobile collapse into the toolkit. This is the documented route by which touch and phone layout assumptions reached desktop GNOME apps after 2018.

### Gaps
- I did not retrieve Allan Day's own 2017 tray blog post or Jakub Steiner's statements. Day's quotes come through press.
- I found no measured data on how many users restore minimise and maximise buttons. gnome-info-collect did not report it.
- The Phoronix GNOME survey (2011–2012) is cited only through respondent quotes. I did not obtain its aggregate numbers.
- I did not verify Jon McCann's role in or statements about the touch orientation of GNOME 3. A search returned nothing.
- I did not reach the current GNOME HIG pages on header bars, menus or adaptive layouts in detail.

## 2. Forks and reactions: MATE, Cinnamon, Xfce, LXQt, Budgie, Unity (HUD, global menu), elementary/Pantheon, and usage

### Takeaway
The GNOME 3 and Unity transition of 2011 produced the clearest "revealed preference" evidence in the corpus:
- **MATE** was a fork that kept GNOME 2 alive.
- **Cinnamon** was a GNOME Shell fork built by Linux Mint after extensions proved insufficient.
- **Xfce** became the refuge of Torvalds and many others.

Linux Mint, which made its name on conventional taskbar-and-menu desktops, has topped or nearly topped DistroWatch for much of 2011–2026. Ubuntu's Unity, which tried a HUD instead of menus and a phone/desktop convergence, was abandoned in 2017. Canonical's own stated reason was that the market saw convergence as fragmentation. elementary OS's Mac-like Pantheon has a design-praise and minimise-button-complaint pattern similar to GNOME's.

### Cited Findings
**Cinnamon and MATE (2011–2012)**
- [FACT/EXPERT] In late 2011 Linux Mint first tried to fix GNOME Shell with extensions, the Mint GNOME Shell Extensions (MGSE). Clement Lefebvre said GNOME Shell "wasn't heading somewhere suitable for us", and the team did not want to ship it "as is" or keep stacking hacks and extensions. Cinnamon was announced on about 2011-12-21 as a fork of the shell only, keeping the GNOME 3 internals under a GNOME 2-style layout. Wikipedia notes that GNOME developers were not willing to accommodate Mint's requests — [OSNews](https://www.osnews.com/story/25451/cinnamon-gnome-shell-fork-with-a-gnome2-like-layout/); [Slashdot, 2011-12-21](https://tech.slashdot.org/story/11/12/21/2223251/linux-mint-developer-forks-gnome-3); [Wikipedia: Cinnamon](https://en.wikipedia.org/wiki/Cinnamon_(desktop_environment)); [TechRadar](https://www.techradar.com/news/software/operating-systems/how-mighty-mint-became-one-of-the-most-popular-linux-distros-1146584/4)
- [FACT] Linux Mint 12 (late 2011) shipped both MGSE-on-GNOME-3 and MATE, a GNOME 2 fork. Cinnamon first shipped in Mint 13 (2012) — [TechRadar](https://www.techradar.com/news/software/operating-systems/how-mighty-mint-became-one-of-the-most-popular-linux-distros-1146584/4)

**Mint popularity and DistroWatch**
- [DATA, weak] Linux Mint led the DistroWatch page-hit ranking in the early 2010s (Linux Magazine 2012). It lost the lead to Manjaro and then MX Linux, an Xfce distro, from 2019 to 2024. It regained first place in December 2024, ending MX's roughly five-year run. CachyOS briefly overtook both in August 2025 — [Linux Magazine 2012](https://www.linux-magazine.com/index.php/Issues/2012/135/Comment/(tagID)/339); [Linuxiac](https://linuxiac.com/linux-mint-topped-distrowatch-rankings/); [The Register, 2025-08-20](https://www.theregister.com/2025/08/20/cachyos_distrowatch/)
- Caveat: DistroWatch says it measures page visits, not installs. Alan Pope argues it is easily gamed — [popey.com, 2021](https://blog.popey.com/2021/01/distrowatch-is-not-a-measure-of-popularity/)
- [DATA] In the Steam Hardware Survey for October 2024, Linux Mint 21.3 alone was 2.56% of *Linux* Steam users. This is gamer-biased and gives no desktop-environment breakdown — [GamingOnLinux](https://www.gamingonlinux.com/2024/11/linux-hits-exactly-2-user-share-on-the-october-2024-steam-survey/comment_id=271888)
- [DATA] Mint's own download stats for February 2025: Mint 22.1 70%, LMDE 6 14%, 22 and 21.3 8% each. This is by release, not by desktop — [Linuxiac](https://linuxiac.com/linux-mint-cinnamon-menu-is-getting-a-makeover/)
- [FACT] January 2026: Mint reported $47,312 in monthly donations, its record. The Register (Feb 2026) covered the maintainer strain that popularity brings — [TechEduByte](https://www.techedubyte.com/linux-mint-january-2026-record-donations-cinnamon-screensave/); [The Register, 2026-02-16](https://www.theregister.com/2026/02/16/mints_success_and_stress/)

**LinuxQuestions.org Members Choice, Desktop Environment of the Year**
- [DATA, self-selected poll] Results:
  - 2006: KDE 56.6%, GNOME 30.6%, Xfce 11.7%.
  - 2011: KDE unseated a multi-year GNOME run with 33.0%, and Xfce had "a very strong showing".
  - 2017: Plasma won with 27.8%.
  - 2020: Plasma won with 35.5%.
  - 2021: Plasma won.
  - — [LQ 2011 thoughts](https://jeremy.linuxquestions.org/tag/git); [LQ 2017](https://www.linuxquestions.org/questions/linux-news-59/2017-linuxquestions-org-members-choice-award-winners-4175623289/); [LQ 2020](https://Linuxquestions.org/questions/linux-news-59/2020-linuxquestions-org-members-choice-award-winners-4175690667/?nojs=1); [LQ 2021](https://LinuxQuestions.org/questions/linux-news-59/2021-linuxquestions-org-members-choice-award-winners-4175708100/); [KDE blog on 2005 results](https://blogs.kde.org/2006/03/07/linuxquestionsorg-awards-2005-results/)

**Unity: HUD, global menu, convergence, and its end**
- [EXPERT] Mark Shuttleworth, 2012-01-24: "The HUD replaces traditional menus in applications targeting Unity." The HUD is typed menu search — [Canonical blog](https://canonical.com/blog/introducing-the-hud-say-hello-to-the-future-of-the-menu?format=md)
- [CROWD/EXPERT] Objections on the unity-design list: the HUD "isn't browseable, so you can't discover an application's functionality", and it does nothing if the app has no menu, since it depends on menu data. In 2013 Shuttleworth argued that discoverability would come as users learned to invoke the HUD. Some users said they preferred locally integrated menus (menus in the window title bar) to the global menu — [unity-design msg10221](https://lists.launchpad.net/unity-design/msg10221.html); [msg07810](https://lists.launchpad.net/unity-design/msg07810.html); [msg08538](https://lists.launchpad.net/unity-design/msg08538.html)
- [FACT/EXPERT] On 2017-04-05 Shuttleworth wrote: "we will end our investment in Unity8, the phone and convergence shell… shift our default Ubuntu desktop back to GNOME for Ubuntu 18.04 LTS." He acknowledged that Canonical believed convergence would be appreciated, but "markets and the software community saw it as fragmentation." Ubuntu phones and tablets ended, and the Ubuntu GNOME flavour merged into Ubuntu — [Canonical blog](https://canonical.com/blog/growing-ubuntu-for-cloud-and-iot-rather-than-phone-and-convergence); [eWeek](https://www.eweek.com/enterprise-apps/canonical-ends-ubuntu-unity-linux-desktop-in-favor-of-gnome/); [PCWorld](https://www.pcworld.com/article/3187753/computers/unity-is-dead-ubuntu-ditches-phone-convergence-dreams-and-returns-to-gnome.html)
- [DATA] Canonical ran a 2017 poll on which GNOME extensions to ship. Ubuntu went on to ship a dock and AppIndicators by default on GNOME — [Canonical blog, 2017-06-12](https://canonical.com/blog/2017/06/12/ubuntu-desktop-gnome-extensions-poll-results). (Poll figures were not extracted.)

**elementary OS / Pantheon**
- [CROWD/press] Reviewers repeatedly flag the missing minimise button. There is "no actual button that will do what normal people want to do"; Super+H or Elementary Tweaks is the workaround, and Tweaks "probably should be installed by default". An attempt to restore minimise upstream was rejected, according to a GitHub discussion. Wired called Pantheon close to macOS in visuals and UX. Founder Danielle Foré (credited as Daniel Foré in older posts) replied that "we have less in common with OS X than others would have you believe" — [Make Tech Easier](https://maketecheasier.com/pantheon-desktop-review/); [gHacks 2018](https://www.ghacks.net/2018/03/25/a-look-at-elementary-os-0-4-1-loki/); [elementary GitHub discussion](https://www.github.com/orgs/elementary/discussions/174); [elementary blog, myths](https://blog.elementary.io/busting-major-myths-around-elementary-os/)
- [CROWD/press] Next INpact on elementary 6 (2021): polished details, but "agace par sa rigidité" (irritating for its rigidity) — [next.ink](https://next.ink/article/47824/linux-elementary-os-6-soigne-ses-details-mais-agace-par-sa-rigidite)

### Inferences
- The fork record is costly signalling. Two independent teams, MATE and Mint/Cinnamon, spent years of engineering to preserve a taskbar, an application menu, window buttons and a desktop. Mint then held a top-two DistroWatch position for most of 15 years. Each data source is weak on its own, but they all point the same way, toward conventional WIMP.
- Unity is the cleanest natural experiment on "convergence" and "menus replaced by search". Its sponsor abandoned it, and the HUD was criticised on discoverability grounds that the sponsor never refuted with data. Search as an *accelerator* over a browsable menu is fine. Search *instead of* a menu fails discoverability.
- elementary shows that a highly polished, opinionated Mac-like design still draws the same "where's minimise" complaint. Removing affordances is resented whatever the visual polish.

### Gaps
- I found no reliable figure for Cinnamon's share against Xfce or MATE among Mint users. Mint does not appear to publish one, and searches failed.
- I did not research Budgie (Solus, later Buddies of Budgie) or LXQt reception. They are not covered here.
- I did not obtain MATE's founding announcement (2011).
- I did not extract the numeric results of Canonical's 2017 extensions poll.

## 3. KDE Plasma 4 → 6: instability, configurability vs clutter, KDE HIG, menu bar debates

### Takeaway
KDE 4.0 (January 2008) is the canonical cautionary tale of shipping a rewrite before it is ready. It was billed as a "developer release", but distributions shipped it, and Bruce Byfield wrote that no other FOSS project had seen a comparable backlash. By 2011 KDE had won user polls (LQ 2011 onward), and Plasma 5 and 6 are generally praised as complete, configurable desktops. Reviews of the 6.x series also say "slick, fast and buggy". KDE kept server-side decorations and traditional menu bars as an option. The KHamburgerMenu (2021) made the hamburger the default in some apps, most visibly Dolphin, with Ctrl+M to restore the menu bar, and users keep asking for the reverse default.

### Cited Findings
- [FACT/EXPERT] KDE 4.0 (2008-01) was "repeatedly described as a developer's release" despite its version number. Distributions shipped it anyway, and "the general consensus was that KDE4 ran like an alpha… lagged behind KDE3 in terms of features". Byfield: no other FOSS project had received a backlash like it. Aaron Seigo called it "a wicked problem". The developers' initial reaction was silence, then some anger and blaming of the media — [Linux.com / Linux Today, "What went wrong with the KDE 4 release?"](https://www.linuxtoday.com/infrastructure/what-went-wrong-with-the-kde-4-release/); [Linux Journal](https://www.linuxjournal.com/index%2Ephp/node/1011172); [OSNews](https://www.osnews.com/story/19145/KDE_4.0.0_Released)
- [DATA] KDE nonetheless won LQ Desktop Environment of the Year in 2011, 2017, 2020 and 2021 (see §2).
- [FACT/press] LWN (Joe Brockmeier, February 2024): Plasma 6 differs only modestly from Plasma 5, with some changed defaults, and is "likely to be a little bit rough around the edges for a while" — [LWN](https://lwn.net/SubscriberLink/963851/215cd1074ae9c606/)
- [EXPERT/press] Dedoimedo calls Plasma the best desktop but titles its 6.x reviews "A bit better, not enough" (6.1), "Slowly getting there, but the road is long" (6.2) and "Slick, fast and buggy" (6.3) — [6.1](https://www.dedoimedo.com/computers/plasma-6-1-review.html); [6.2](https://www.dedoimedo.com/computers/plasma-6-2-review.html); [6.3](https://www.dedoimedo.com/computers/plasma-6-3-review.html)
- [FACT] KDE's VDG opened an issue for Plasma 6 to "sunset options that are infrequently-used, hard to support, break a lot". This internal pressure toward reducing settings counters the "configurable to a fault" reputation — [invent.kde.org VDG issue 16](https://invent.kde.org/teams/vdg/issues/-/work_items/16)
- [EXPERT] Nate Graham, "How I learned to stop worrying and love the hamburger menu" (2021-04-03), argued that a well-designed hamburger menu can be pleasant in "moderately powerful QWidgets-based apps like Dolphin". KHamburgerMenu is optional and hides items already on the toolbar — [pointieststick.com](https://pointieststick.com/2021/04/03/how-i-learned-to-stop-worrying-and-love-the-hamburger-menu/)
- [FACT] A KDE Phabricator task lists many app menubar "states" across KDE apps and says Dolphin "has a different default" from everyone else — [Phabricator](https://phabricator.kde.org/transactions/detail/PHID-XACT-TASK-ecdc7updcbkx7gw/)
- [CROWD] A KDE Discuss thread, "Bring back the long menus", asks why the menu bar is not the default with the hamburger as the alternative. Replies cite Ctrl+M and propose a global setting — [discuss.kde.org](https://discuss.kde.org/t/bring-back-the-long-menus/40656)
- [FACT] The KDE HIG frames itself as "not … an ironclad law code". Its principles are to target specific users and use cases and to "under-promise and over-deliver". Its structure is "Simple by default / Powerful when needed" — [KDE HIG](https://develop.kde.org/hig/)

### Inferences
- The KDE 4 lesson for KaOS: an unfinished release that changes the paradigm does lasting reputational damage even when it is labelled as such. The KDE 4.0 and GNOME 3.0 releases, three years apart, together damaged Linux desktop trust in 2008–2012.
- KDE's handling of menus is the most compatible precedent for a WIMP-first HIG. The menu bar remains a first-class, user-restorable surface, with hamburger as an option. KaOS should go further and make the menu bar the default, with any compact menu as the option.
- "Simple by default, powerful when needed" is a defensible principle that does not require removing affordances. KDE's own reviewers locate its weakness in quality and bugs, not in having options.

### Gaps
- No Plasma telemetry (KUserFeedback) aggregate results were found or extracted.
- I did not fetch the KDE HIG sub-pages on menus, Kirigami or convergence, and found no detailed Plasma Mobile and Kirigami reception data.
- I did not confirm Dolphin's current (2026) default menu state.

## 4. Haiku OS: praise and criticism of its interface

### Takeaway
Reviewers from 2018–2026 consistently praise Haiku's *consistency* and *responsiveness*, and describe Tracker and Deskbar as combining the best of classic Mac OS and Windows 95 Explorer. Stack & Tile, built on the yellow tab, is documented, though I found no review singling it out for praise. Criticisms are mostly about maturity rather than design philosophy: small default fonts, rendering glitches, browser gaps and the font-relative scaling model.

### Cited Findings
- [EXPERT/press] Hackaday (Beta 5, 2024-10-30): Haiku is "a breath of fresh air compared to Yet Another Linux Distro (YALD) in the user interface consistency and the sheer snappiness" — [Hackaday](https://hackaday.com/2024/10/30/haiku-oss-beta-5-release-brings-us-into-a-new-beos-era)
- [EXPERT/press] Hackaday, "Jenny's Daily Drivers: Haiku R1/beta5" (2025-12-11): the experience "feels familiar to both old-school BeOS users and the average Windows user". WebPositive was called competent, though with odd font substitution — [Hackaday](https://hackaday.com/2025/12/11/jennys-daily-drivers-haiku-r1-beta5)
- [EXPERT/press] IEEE Spectrum: Haiku's design is "consistent and integrated, from the source code to the kernel to the user interface" — [IEEE Spectrum](https://spectrum.ieee.org/computing/software/the-dawn-of-haiku-os)
- [EXPERT/press] The Register (Beta 6 coverage, 2026-09-03) says the Tracker desktop combines "the best aspects of Classic MacOS with the best aspects of the Windows 95 Explorer" — [The Register](https://theregister.com/os-platforms/2026/09/03/haiku-os-rises-/-beta-6-sails-open-web-/-virtual-winds-fly-fast/5294184); also [The Register on Beta 5, 2025-01-09](https://www.theregister.com/2025/01/09/testing_haiku_beta_5/?td=rt-3a)
- [FACT] Haiku's user guide documents the yellow tab, rather than a full-width title bar, which enables Stack & Tile (tabbed stacking and snapped tiling of windows from different apps). Deskbar is described as an app switcher, launcher and status area that pops forward when the pointer touches its screen edge — [Haiku GUI guide](https://haiku-os.org/docs/userguide/en/gui.html); [Deskbar](https://haiku-os.org/docs/userguide/en/deskbar.html); [Linux Magazine review 2018](https://www.linux-magazine.com/Issues/2018/216/Review-Haiku/(offset)/3)
- [FACT] Haiku scales "everything based on font size", leaving pixels as screen pixels — [R1/beta2 release notes](https://www.haiku-os.org/get-haiku/r1beta2/release-notes)
- [CROWD] Forum complaints include small installer fonts ("Fonts are small and hard to read"), file browser columns that stay small after a system font change, "insane tearing and rendering glitches" on some hardware, and requests to separate UI scale from font size. Defenders reply that it is a beta built with tiny resources — [Haiku discuss, "Notes on confusing things"](https://discuss.haiku-os.org/t/notes-on-confusing-things-improvement-possibilities-possible-bugs/13170); [Ars review discussion](https://discuss.haiku-os.org/t/arstechnica-review-of-r1-beta2/9731?page=2)
- [EXPERT] probonopd (AppImage creator, helloSystem) wrote "My second day with Haiku — still thrilled, but not ready to switch just yet" — [Medium](https://medium.com/@probonopd/my-second-day-with-haiku-still-thrilled-but-not-ready-to-switch-just-yet-2310330d104b)

### Inferences
- In 2024–2026 press, Haiku's distinguishing praise is consistency and snappiness, and critics treat the complaints as fixable polish. For a BeOS-inspired HIG this suggests Haiku's interaction model (Tracker, Deskbar, tabbed windows) is an asset. Its weak points are typography, scaling and HiDPI, which KaOS should specify carefully: font-relative scaling plus a separate scale factor.
- A single toolkit and a single vendor (the Haiku API) is what produces the consistency praise. This contrasts with Linux's GTK/Qt/Electron mix (§6).

### Gaps
- I found no review or study specifically evaluating Stack & Tile usage or popularity, or live queries as a user-facing feature.
- No Haiku usage data, such as download counts, was found.

## 5. Other classic-leaning efforts and the retro/skeuomorphic nostalgia trend

### Takeaway
A vigorous niche keeps building or recreating 1990s–2000s WIMP aesthetics. SerenityOS's stated goal is to marry the late-1990s productivity aesthetic with power-user Unix, and its founder calls it "a classic mouse & keyboard system by design". Chicago95 is a full Windows 95 conversion for Xfce. Window Maker preserves NeXTSTEP and is praised for speed. The Gen-Z "Frutiger Aero" revival is framed by commentators as boredom with flat design and the weak signifiers of ultra-flat UIs. The evidence here is mostly qualitative and self-reported.

### Cited Findings
- [EXPERT] SerenityOS README (Andreas Kling): "a marriage between the aesthetic of late-1990s productivity software and the power-user accessibility of late-2000s *nix", and "a system by us, for us, based on the things we like". Kling on HN: "This is a classic mouse & keyboard system by design." This was read via a fork mirror of the README and Wikipedia, so verify against upstream — [README mirror](https://github.com/cristeigabriel/serenity/blob/master/ReadMe.md); [Wikipedia](https://en.wikipedia.org/wiki/SerenityOS); [Liliputing, 2021](https://liliputing.com/2021/08/serenityos-offers-a-unix-like-experience-with-90s-computing-vibes.html)
- [EXPERT] Chicago95's author built it because existing Windows 95 themes for Xfce/GTK2/GTK3 were not "consistent across the board". It is a total conversion covering GTK2/3, icons, Plymouth, sounds and a "Plus!" theme manager. Chicago95 3.0 was released in November 2024 — [GitHub grassmunk/Chicago95](https://www.Github.com/grassmunk/Chicago95); [BetaNews 2024-11-04](https://betanews.com/2024/11/04/transform-linux-into-windows-95-with-chicago95-3-0-bringing-old-school-cool-to-modern-machines); [Boing Boing 2018](https://boingboing.net/2018/10/24/relive-the-sublime-perfection.html/amp)
- [FACT/CROWD] Window Maker aims to recreate NeXTSTEP "as fully as possible", with a Dock, a per-workspace Clip and dockapps. OSNews readers praised it as "extremely fast, much more responsive" than GNOME and KDE. A LinuxInsider piece in October 2024 covered "Window Maker Live" — [windowmaker.org](https://windowmaker.org/); [OSNews](https://www.osnews.com/story/22570/window-maker-your-next-window-manager/); [Wikipedia](https://en.wikipedia.org/wiki/Window_Maker)
- [EXPERT] NN/g on flat design: stripping all texture and shadow caused "ultra flat interfaces" to have "weak signifiers" — [NN/g, Skeuomorphism](https://www.nngroup.com/articles/skeuomorphism/)
- [CROWD/press] The Frutiger Aero revival (term coined about 2017 by Sofi Lee) is attributed to Gen-Z "boredom with the flat, minimalist style that dominates much of tech" and to the 20-year nostalgia cycle. There is a change.org petition to "revert modern design back to Frutiger Aero", and the University of Waterloo Computer Museum ran an exhibit on it. Several of these sources are marketing or design-tool blogs with a commercial interest — [Creative Bloq](https://creativebloq.com/news/frutiger-aero-aesthetic-resurgance); [Dazed](https://www.dazeddigital.com/life-culture/article/58103/1/what-is-frutiger-aero-aesthetic-tiktok-msn-messenger-windows-vista-noughties); [Waterloo Computer Museum](https://uwaterloo.ca/computer-museum/exhibits/frutiger-aero-future-2000s); [Wikipedia](https://en.wikipedia.org/wiki/Frutiger_Aero); [change.org](https://www.change.org/p/revert-modern-design-back-to-frutiger-aero)

### Inferences
- The recurring stated motive across SerenityOS, Chicago95 and Window Maker is *consistency* and *legibility of affordances*: bevels, visible buttons and clear window chrome, plus speed. Nostalgia alone is not the motive. This links to NN/g's "weak signifiers" critique and supports explicit, visible affordances in the KaOS HIG.
- The aesthetic nostalgia (Frutiger Aero) concerns *visual richness*, not WIMP *behaviour*. A HIG can pursue clear depth cues without adopting glossy decoration wholesale.

### Gaps
- I did not research RISC OS, ToaruOS or ReactOS reception for this note.
- I found no GitHub star counts or download numbers for Chicago95, SerenityOS or Window Maker, so there is no measure of niche size.
- I did not retrieve Andreas Kling's statements directly from his blog or videos.

## 6. Cross-cutting: client-side decoration fights (Wayland), toolkit consistency, Electron

### Takeaway
GNOME's Mutter remains the only major Wayland compositor without the xdg-decoration (server-side decoration) protocol. This forces every toolkit to carry its own CSD fallback on GNOME and creates visual inconsistency for non-GTK apps. KDE, the KWin developers and Nate Graham argued against header bars and CSD on discoverability, drag-space, title-loss and consistency grounds, while conceding their visual cleanliness and the vertical space they save. Electron is widely criticised as non-native and resource-heavy, and defended as the reason many apps exist on Linux at all.

### Cited Findings
- [EXPERT] Nate Graham, "On Headerbars" (2018-12-18, updated 2019):
  - "I feel that the headerbar is a fatally flawed user interface concept."
  - Header bars lose drag space and lose the window title to controls.
  - They have no place for a menubar, and "it's premature to kill the menubar on desktop apps".
  - Their layouts are not user-editable and impose minimum widths.
  - They "destroy visual and behavioral consistency with the operating system's own style."
  - Concessions: header bars are "very visually clean and attractive", save about 44 px (roughly 4–6% of vertical space) and give large close targets.
  - Follow-ups: "More on Headerbars: Rebuttals" (2019-03-06) and "Window decorations revisited" (2021-05-15).
  - — [On Headerbars](https://pointieststick.com/2018/12/18/on-headerbars/); [Rebuttals](https://pointieststick.com/2019/03/06/more-on-headerbars-rebuttals/); [Revisited](https://pointieststick.com/2021/05/15/window-decorations-revisited-or-using-the-right-tool-for-the-job/)
- [EXPERT] Martin Gräßlin (KWin maintainer) argued against CSD from 2010, partly because a client cannot know the WM's button arrangement. In January 2018 he wrote about server-side decorations and Wayland as a KDE–GNOME divergence. In a 2015 GNOME bug, KWin developers' consistent advice was "do not use client-side decorations" — [Gräßlin 2018](https://blog.martin-graesslin.com/blog/2018/01/server-side-decorations-and-wayland/); [unity-design 2010 letter](https://archive.lists.launchpad.net/unity-design/msg02576.html); [GNOME bug 753445](https://bugzilla.gnome.org/show_bug.cgi?id=753445)
- [FACT] Mutter does not implement xdg-decoration. A GNOME Discourse answer says "wayland implementations don't have to provide it (as you noticed mutter doesn't)". Qt and GTK draw CSD on GNOME and use xdg-decoration elsewhere. Blender, among others, had to debate adding its own CSD because GNOME "currently doesn't support server-side-decorations" — [GNOME Discourse](https://discourse.gnome.org/t/proper-way-to-render-window-decorations-on-wayland-for-non-gtk-apps/6734); [Blender #113795](https://projects.blender.org/blender/blender/issues/113795); [Blender T98612](https://developer.blender.org/T98612); [Wikipedia: CSD](https://en.wikipedia.org/wiki/Client-side_decoration)
- [FACT, unverified status] A Mutter merge request of June 2026 proposes a decoration-extents API for compositor- or shell-drawn title bars. Its status is unknown — [Mutter MR 5120](https://gitlab.gnome.org/GNOME/mutter/-/merge_requests/5120.patch)
- [DATA, bug tracker] There are recurring bugs about missing or broken decorations on mixed setups, such as non-GNOME GTK3 apps under Wayland with no decorations on KDE — [KDE bug 389361](https://bugs.kde.org/show_bug.cgi?id=389361); [Red Hat bug 2179566](https://bugzilla.redhat.com/show_bug.cgi?id=2179566)
- [CROWD/EXPERT] Electron:
  - Critics cite failure to follow OS conventions, memory, CPU and disk overhead (each app bundles Chromium and Node), and accessibility that is "custom and different for every program".
  - Defenders, OMG! Ubuntu (2017) and OSNews (2023), say Linux in particular gets apps it otherwise would not.
  - Electron's own Wayland post concedes that details "look noticeably different when you put apps side by side".
  - — [OMG! Ubuntu 2017](https://www.omgubuntu.co.uk/2017/07/why-electron-apps-arent-bad-2); [OSNews 2023](https://www.osnews.com/story/137141/web-apps-are-better-than-no-apps/); [Michael Tsai 2025](https://mjtsai.com/blog/2025/04/25/is-electron-really-that-bad); [Electron blog: Wayland](https://electronjs.org/ru/blog/tech-talk-wayland)

### Inferences
- Choosing server-side or compositor-drawn decorations, with a mandatory title bar and a compositor-controlled button layout, removes a whole class of inconsistency bugs. It also matches BeOS and Haiku practice, where the app_server owns the tab. The vertical-space argument for header bars, about 44 px, can be answered with a compact title tab (the Haiku yellow tab) rather than by merging chrome into content.
- A single native toolkit with strong conventions is the one property that both Haiku's praise and the Linux complaints point to. Plan for a compatibility story for foreign toolkits (Qt, GTK, Electron) that forces system decorations and system menus on them where possible.

### Gaps
- I did not find quantitative user studies (lab or telemetry) comparing header bars and title bars plus menu bars on task time or discoverability. The CSD debate is entirely expert opinion and crowd sentiment.
- There are no measured numbers on Electron app prevalence on Linux desktops beyond gnome-info-collect's app list (VS Code 28.4%, Discord 36.6% of sampled systems — [Allan Day](https://blogs.gnome.org/aday/?p=9941)).
- I did not fully research Tobias Bernard's own written defence of CSD, beyond the Slashdot summary.
