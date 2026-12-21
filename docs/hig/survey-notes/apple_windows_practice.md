<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Apple and Windows desktop UI 2012–2026: practice survey of flattening and tablet influence

Scope: macOS (10.10 Yosemite 2014 → 26 Tahoe 2025 → 27 "Golden Gate" beta, June 2026) and Windows (8 2012 → 11 through late 2026). Survey date 2026-12-21. About 25 search/fetch calls. Evidence tiers used throughout:
**[F]** = documented fact (release, vendor statement); **[M]** = measured data (study, telemetry, market share); **[E]** = named expert or reviewer opinion; **[C]** = crowd sentiment (forums, HN, Reddit, MacRumors). A vendor **reversal** is tagged **[REV]** and is the strongest evidence in this file.

---

## 1. Windows 8 / 8.1 (2012–2013): Metro, Start screen, charms, hidden corners

### Takeaway
Windows 8 is the clearest natural experiment in this survey. Microsoft cited Windows 7 telemetry to justify replacing the Start menu with a full-screen touch Start screen. A small qualitative study by an independent expert (Nielsen) and weak adoption numbers went against it, and Microsoft reversed course in two steps: Start button and boot-to-desktop in 8.1 (Oct 2013), then the Start menu proper in Windows 10 (2015). The telemetry argument was weak. Lower Start-menu use reflected users pinning to the taskbar, not a wish for a full-screen launcher.

### Cited Findings
- [F] Microsoft's rationale (June 2012): principal program manager Chaitanya Sareen told PC Pro that telemetry gathered from Windows 7 showed people were using the taskbar instead of the Start menu, which convinced Microsoft to overhaul it. — [Yahoo/PC Pro coverage](https://ca.news.yahoo.com/blogs/right-click/why-microsoft-removed-start-button-windows-8-182855686.html); [TechSpot](https://www.techspot.com/news/49187-microsoft-employee-explains-decision-to-scrap-the-startbutton.html)
- [F] The "Building Windows 8" blog said telemetry showed Start menu use falling from Vista to Windows 7, because people pinned frequently used apps to the taskbar. — [Neowin](https://www.neowin.net/news/microsoft-explains-decisions-behind-windows-8s-start-screen); [VentureBeat](https://venturebeat.com/technology/microsoft-explains-start-button-windows-8)
- [E/C] The B8 blog drew heavy backlash in its comments. One critic said its long posts "simply defended what they were doing and made no substantial changes." — [Thurrott, "Reimagining Feedback"](https://www.thurrott.com/dev/266134/programming-windows-reimagining-feedback). Forum users disputed what "telemetry" meant: the data came from the opt-in CEIP, so the sample was self-selected. [C] — [CodeProject thread](https://forum.codeproject.com/topic/507345/microsoft-explains-why-it-killed-the-windows-8-start-button?page=2)
- [M/E] Jakob Nielsen (NN/g, Nov 2012) ran a qualitative study with 12 experienced PC users on desktop PCs and Surface RT. Headline: "weak on tablets, terrible for PCs." Specific findings:
  - The dual environment (Metro plus desktop) adds cognitive load.
  - The single-window main UI makes "Windows" a misnomer.
  - Flat styling made "Change PC settings" read as a label, not a command.
  - Charms hide generic commands ("out of sight, out of mind," worst for novices).
  - Live tiles are too busy to scan.
  - Nielsen called "one Windows" across tablets and PCs "the true strategic mistake." — [NN/g original](https://www.nngroup.com/articles/windows-8-disappointing-usability/); [Computerworld](https://www.computerworld.com/article/2493321/windows-8-ui--strategic-mistake---argues-design-guru.html); [PCWorld](https://www.pcworld.com/article/2015073/windows-8-interface-called-disappointing-by-usability-expert.html)
- [F] Microsoft's reply (Tami Reller, Windows CFO): it had run "hundreds" of lab and real-world usability tests. — [Computerworld](https://www.computerworld.com/article/2493321/windows-8-ui--strategic-mistake---argues-design-guru.html)
- [M] Adoption. Windows 8 began 2013 at 2.26% (Net Applications) and peaked at 8.02% in Sep 2013. StatCounter put it 5th for 2013 at 5.75%. Windows 8 plus 8.1 together reached 9.30% by Nov 2013, with combined share up only 0.05 pt from Oct to Nov. Windows 8.1 peaked at 13.12% (June 2015) while Windows 7 peaked at 60.98%; in Oct 2014 the figures were 10.92% vs 53.05%. Market share mixes UI, hardware cycles and enterprise inertia, so it is not a clean UI measure. — [Softpedia](https://news.softpedia.com/news/Windows-8-in-2013-Widespread-Criticism-but-Still-Better-than-Vista-412331.shtml); [OnMSFT](https://onmsft.com/news/start-menus-return-windows-82-threshold-doesnt-mean-windows-8-was-flop/); [ITPro](https://www.itpro.com/uk/operating-systems/21138/windows-8-adoption-remains-sluggish); [Softpedia chart](https://www.softpedia.com/blog/windows-7-vs-windows-8-1-in-just-a-single-chart-485776.shtml)
- [F][REV] May 2013: Microsoft announced that 8.1 would restore a visible Start button (it still opened the Start screen, not a menu) and add a boot-to-desktop option. Both shipped in Oct 2013. — [TechCrunch](https://techcrunch.com/2013/05/30/windows-8-1-to-get-start-button-boot-to-desktop-option/amp/); [Al Jazeera, "Start button back… after backlash"](https://www.aljazeera.com/amp/news/2013/5/30/start-button-back-for-windows-after-backlash); [Softpedia](https://news.softpedia.com/news/Best-of-2013-Windows-8-1-Launched-with-a-New-Start-Button-Boot-to-Desktop-413363.shtml)
- [E] Reviewers of 8.1 said the core problems remained ("new features, but same problems"). — [Scientific American](https://www.scientificamerican.com/article/windows-81-new-features-but-same-pr-2013-10/)

### Inferences
- "Usage of X fell, so remove X" is a weak telemetry argument. The data showed that users moved launch actions to a better pointer affordance (taskbar pinning). It did not show a demand for a full-screen touch launcher. HIG lesson: telemetry must be read against the reason behind the behaviour. Microsoft's "hundreds of usability tests" did not stop a reversal, while a 12-person independent study predicted it.
- Hidden hot corners and edge-swipe charms suit touch-edge gestures. On a pointer they fail discoverability, because there is no visible signifier. They are the archetypal "touch affordance on WIMP" anti-pattern, and Microsoft dropped charms in Windows 10. (The Win10 removal is well known, but I did not fetch a source for it this session.)

### Gaps
- I did not retrieve the primary "Evolving the Start menu" post from the B8 blog (blogs.msdn.com/b8, Oct 2011). Its telemetry figures (share of launches via Start, etc.) are known only second-hand here.
- No public A/B or controlled data from Microsoft on Win8 vs Win7 task efficiency was found.
- Windows 10's 2015 Start menu return, the removal of charms, and Continuum/tablet mode (later removed in Windows 11) were not fetched this session. They are widely documented but need sources before the final report cites them.

---

## 2. Windows 10 and 11: Settings split, taskbar, context menu, touch spacing, 2026 "fix Windows" campaign

### Takeaway
Windows 11 (Oct 2021) repeated the Windows 8 pattern on a smaller scale. It shipped a simplified, centred, touch-and-tablet-influenced taskbar and shell, removing:
- taskbar drag-and-drop
- "never combine" (ungrouped buttons)
- taskbar repositioning
- the full context menu.

It added touch-sized padding as the default. Each removal was then restored over 2022–2026 after sustained feedback:
- drag-and-drop in 22H2
- never-combine in late 2023
- the movable taskbar in 2026
- "Show more options" off by default in Aug 2026.

The Control Panel → Settings migration that began in Windows 8 (2012) was still unfinished in April 2026, after 14 years.

### Cited Findings
- [F] Drag-and-drop of files onto taskbar buttons was missing at Windows 11's launch. In July 2021 Microsoft's Feedback Hub reply said this was not a "known issue" but a feature not present "at least for now." In Sep 2021 Microsoft asked users to upvote a Feedback Hub item to get it back. — [Windows Latest, Jul 2021](https://windowslatest.com/2021/07/22/windows-11-kills-drop-drop-feature-for-taskbar-and-users-are-not-happy); [Winaero](https://winaero.com/microsoft-confirms-taskbar-in-windows-11-no-longer-supports-drag-and-drop)
- [F] Microsoft's explicit tie to tablet work (2022): "With the updates we made for the new tablet-optimized taskbar in Build 22563, we're no longer supporting dragging icons in the system tray…" Microsoft later rolled those tablet taskbar changes back. — [Windows Latest, May 2022, "Microsoft backtracks"](https://windowslatest.com/2022/05/06/microsoft-backtracks-on-windows-11s-unwanted-taskbar-changes)
- [F][REV] Taskbar drag-and-drop returned in builds 22557+ and shipped in 22H2 (Sept 2022). It only works for programs that are already running. — [gHacks, Aug 2022](https://www.ghacks.net/2022/08/21/windows-11-version-22h2-taskbar-changes/); [MS Tech Community](https://techcommunity.microsoft.com/discussions/windowsinsiderprogram/drag-and-drop---windows-11/3294348/replies/3750303)
- [F][REV] "Never combine taskbar buttons / show labels" returned in the Nov 2023 update (Settings > Personalization > Taskbar > Taskbar behaviors). The evidence is a forum reply, not an MS doc, though the feature itself is widely known. Until then users relied on the third-party ExplorerPatcher. — [MS Tech Community](https://techcommunity.microsoft.com/discussions/windowsinsiderprogram/how-to-let-windows-11-never-combine-taskbar-buttons/2513043/replies/3326037)
- [F] Context menu. Windows 11 shipped a shortened modern menu, with legacy and third-party (registry) verbs behind "Show more options," which costs an extra click. [C] A Tech Community thread is titled "'Show More Options' is usability in reverse." — [PCWorld](https://www.pcworld.com/article/2964382/windows-11s-decluttered-right-click-menu-draws-criticism-for-one-big-flaw.html); [MS Tech Community](https://techcommunity.microsoft.com/discussions/windows11/show-more-options-is-usability-in-reverse/4507783)
- [F][REV, partial] 17 Aug 2026 Windows Insider blog: Microsoft admitted the menu had become "cluttered and sluggish" and promised to dramatically cut time-to-ready. Changes:
  - customisation added
  - "Show more options" off by default (a setting for users with legacy extensions)
  - the legacy menu kept because enterprises and old extensions depend on it.

  Windows Latest benchmarks put the new menu's speed close to Windows 10's. — [Windows Latest, 20 Aug 2026](https://windowslatest.com/2026/08/20/will-windows-11-remove-the-windows-10-era-right-click-menu-microsoft-reveals-whats-next/); [Windows Central](https://www.windowscentral.com/microsoft/windows-11/windows-11s-cluttered-and-controversial-context-menus-are-going-away)
- [F/C] File Explorer density. Windows 11 defaults to touch-friendly padding, with a "Compact view" toggle to restore density. One user's technical analysis (Dec 2025, Microsoft Q&A, not official) argues that even Compact view's row height is taller than Windows 10's, because the WinUI framework enforces larger hit targets and padding. Treat this as an unverified single source. — [gHacks, Sep 2021, "File Explorer has serious usability issues"](https://www.ghacks.net/2021/09/10/windows-11s-file-explorer-has-serious-usability-issues/); [Microsoft Q&A](https://learn.microsoft.com/en-us/answers/a/12443348)
- [F] Settings vs Control Panel. In April 2026 Microsoft said it intends to move all remaining Control Panel settings into Settings, but gave no timeline. Network adapter settings and Device Manager still live in Control Panel. The press calls the pace "painfully slow" and a matter of "occasional drips." Items still awaiting migration include File Explorer Options, Sound, Device/Disk Management, and Recovery. — [Windows Latest, 7 Apr 2026](https://windowslatest.com/2026/04/07/microsoft-explains-why-it-still-cant-fully-kill-control-panel-in-windows-11); [TweakTown](https://www.tweaktown.com/news/97801/windows-11-settings-gets-another-control-panel-feature-as-painfully-slow-migration-continues/); [BetaNews, Aug 2025](https://betanews.com/2025/08/22/microsoft-is-still-slowly-chipping-away-at-the-control-panel-in-windows-11/); [Neowin](https://www.neowin.net/news/microsoft-it-is-time-to-move-these-five-parts-of-control-panel-to-windows-11s-settings-app/)
- [F] Nov 2025: Windows chief Pavan Davuluri posted about Windows becoming an "agentic OS" and met a wave of unhappy replies. No counts were published; The Register notes the sample is self-selecting. — [The Register, 24 Mar 2026](https://www.theregister.com/2026/03/24/windows_boss_promises/)
- [F][REV] 20 Mar 2026 Windows Insider blog (Davuluri): the "fix Windows 11" plan for 2026. Items:
  - the movable taskbar dropped from Windows 11 returns
  - File Explorer "will work as it should"
  - fewer Copilot entry points (Snipping Tool, Photos, Widgets, Notepad)
  - fewer forced update restarts
  - better performance
  - "a more consistent search experience across the Taskbar, Start, File Explorer and Settings"
  - Start menu section toggles and size settings.

  Davuluri said Insider feedback had been "loud and clear." — [The Register](https://www.theregister.com/2026/03/24/windows_boss_promises/); [Windows Central](https://www.windowscentral.com/microsoft/windows-11/windows-11-to-bring-major-changes-to-start-menu-and-taskbar-in-2026); [TechRadar](https://www.techradar.com/computing/windows/its-actually-happening-microsoft-promises-to-fix-the-biggest-issues-in-windows-11-from-ai-slop-to-pushy-windows-updates)
- [F] 31 Oct 2026: the movable taskbar (top/sides via Settings) had shipped "earlier this year." Microsoft VP of Design Diego Baca said that dragging the taskbar to move it, and dragging its edge to resize it, will not return. He called this "a deliberate design decision, not a missing capability," citing accidental moves, and said a setting "one right-click away" is more predictable. — [Windows Central, 31 Oct 2026](https://www.windowscentral.com/microsoft/windows-11/its-a-deliberate-design-decision-not-a-missing-capability-microsoft-confirms-windows-11-wont-ever-let-you-move-the-taskbar-by-dragging-it-like-on-windows-10)
- [E] Commentators note Microsoft made similar promises in 2025 before "a disastrous start to 2026," so the follow-through is not yet proven. — [Tom's Hardware](https://www.tomshardware.com/software/windows/microsoft-is-reportedly-working-to-fix-windows-11s-most-annoying-flaws-wants-to-rebuild-trust-in-the-os); [TechRadar](https://www.techradar.com/uk/computing/windows/is-this-a-whole-new-microsoft-the-fix-windows-11-campaign-is-already-in-high-gear-and-im-loving-that-execs-are-seriously-engaging-with-users)

### Inferences
- Pattern: tablet-motivated removals of direct-manipulation pointer features each came back within 1–5 years:
  - drag-onto-taskbar
  - tray-icon dragging
  - ungrouped labelled buttons
  - edge positioning
  - the full verb menu.

  Every one is a [REV]. Restoring the same feature over years is strong evidence that the original removal was wrong for desktop users, beyond forum noise.
- The Baca statement is a defensible nuance, not just stubbornness: rarely used, destructive spatial drags (moving the whole taskbar) can sit behind a setting. A HIG can separate frequent direct manipulation, which must be preserved, from rare layout reconfiguration, which may be a setting.
- A two-tier settings UI kept for 14 years is a cautionary tale. KaOS should have a single settings authority from day one, with no "simplified" layer over a "real" one.
- "Show more options" shows that splitting a menu into simple and full tiers punishes power users and third-party extenders. Microsoft's eventual fix was customisation plus speed, not hiding.

### Gaps
- No public Feedback Hub vote counts were found for any of these items. Microsoft did not publish them in the articles reviewed.
- Mica/Fluent material reception, Office ribbon "simplified ribbon" reception, and Snap Layouts/PowerToys praise were not covered in depth this session (see section 5).
- I did not confirm the exact build or month in which the movable taskbar shipped in 2026.

---

## 3. macOS: Yosemite (2014) → Big Sur (2020) → Ventura System Settings (2022)

### Takeaway
Apple's flattening (Yosemite) and iOS convergence (Big Sur) drew sustained expert criticism focused on lost signifiers, extra padding and borderless toolbar buttons. Big Sur also drew genuine praise from mainstream reviewers who found it familiar over time. Ventura's System Settings (iOS-style sidebar and forms) was criticised by nearly every serious Mac reviewer on findability, keyboard navigation and polish. Federighi denied it was "largely inspired by iOS."

### Cited Findings
- [E] Yosemite (Oct 2014): John Siracusa's ~26,000-word Ars Technica review, his last OS X review. — [TidBITS](https://tidbits.com/2014/10/17/john-siracusas-review-of-os-x-10-10-yosemite/); [MacDailyNews](https://macdailynews.com/2015/04/16/after-fifteen-years-ars-technica-says-goodbye-to-john-siracusas-os-x-reviews/). (I could not fetch his exact text on Helvetica and translucency; see Gaps.) Khoi Vinh's essay on Yosemite's look and feel is a designer's balanced read. — [Subtraction, 21 Oct 2014](https://subtraction.com/2014/10/21/thoughts-on-yosemites-look-and-feel). Stephen Hackett's view was "Aqua's all grown up" (positive). — [512 Pixels](https://512pixels.net/?p=5722)
- [C] Yosemite forum complaints: low contrast and definition, Helvetica Neue in the menu bar, translucent sidebars making Xcode harder to use. Some users found the translucency milder than they expected. — [MacRumors](https://forums.macrumors.com/showthread.php?p=20135071); [MacRumors font thread](https://forums.macrumors.com/threads/rationale-for-typeface-change.1740968)
- [E] Norman and Tognazzini, "How Apple Is Giving Design a Bad Name" (Fast Company Design, Nov 2015). Apple's products became more beautiful "at a great price": loss of discoverability, feedback, recovery and consistency, with design treated as "making things look pretty." Tognazzini was Apple's Human Interface Evangelist for 14 years; Norman wrote Apple HI principles material. Reception was mixed, and some outlets called the piece "screamingly bad, in places." — [Fast Company](https://www.fastcompany.com/3053406/how-apple-is-giving-design-a-bad-name); [jnd.org](https://jnd.org/how-apple-is-giving-design-a-bad-name/); [The Register](https://www.theregister.com/2015/11/18/tog_norman_apple_design_fails); [Fortune](https://fortune.com/2015/11/16/apple-design-fail/); [OSNews](https://www.osnews.com/story/28954/how-apple-is-giving-design-a-bad-name/)
- [M] NN/g eyetracking study (2017), "Flat UI Elements Attract Less Attention and Cause Uncertainty":
  - Pages differed only in strong, weak or absent signifiers for links, tabs, buttons and sliders.
  - Weak-signifier versions drew less attention to targets and made users consider more candidates.
  - Tasks were 22% slower on average.

  The authors caution that this measured element-finding, not whole-task usability, so full tasks would usually see a smaller slowdown. Their definition: flat design "almost always mean[s] subtler, less noticeable visual cues." — [NN/g](https://nngroup.com/articles/flat-ui-less-attention-cause-uncertainty); [NN/g response to criticisms](https://www.nngroup.com/articles/response-criticisms-flat-design/)
- [F] Big Sur (macOS 11, Nov 2020):
  - taller unified toolbars
  - borderless toolbar buttons
  - more padding in many places (but less in notifications and tab controls)
  - iOS-derived styling.

  Apple's WWDC20 session "Adopt the new look of macOS" laid out the rationale. — [Apple WWDC20 session 10104](https://developer.apple.com/videos/play/wwdc2020/10104/); [MacStories review](https://www.macstories.net/stories/macos-big-sur-the-macstories-review/7); [Pixel Envy, design observations](https://pxlnv.com/blog/big-sur-design-observations/)
- [E] Big Sur: Riccardo Mori said Finder's new toolbar had "too much padding between icons, similar to the menu bar problem." — [morrick.me](https://morrick.me/archives/8979). Jason Snell (Six Colors) called it the "third age of Mac": changes borrowed from iPhone and iPad that felt familiar over time (positive). — [Six Colors](https://sixcolors.com/post/2020/11/macos-big-sur-review-third-age-of-mac/). Engadget said it "looks different yet still feels like a Mac." — [Engadget](https://www.engadget.com/macos-big-sur-review-180036335.html). Sketch documented redesigning its toolbar icons for borderless buttons, a third-party cost. — [Sketch blog](https://sketch.com/blog/how-we-redesigned-our-toolbar-icons-for-big-sur-and-monterey)
- [C] The MacRumors "Why is Big Sur so ugly" thread ran to 47+ pages. That is volume, not representativeness. — [MacRumors](https://forums.macrumors.com/threads/why-is-big-sur-so-ugly.2243081/page-47)
- [F] Ventura (macOS 13, 2022) replaced System Preferences with System Settings: an iOS-style sidebar and grouped centred forms. — [Michael Tsai roundup, 8 Jun 2022](https://mjtsai.com/blog/2022/06/08/system-settings/)
- [E] Ventura critics:
  - Nikita Tonsky catalogued beta UI defects; Gruber called the fit and finish "just bad." — [Daring Fireball, Aug 2022](https://daringfireball.net/linked/2022/08/15/ventura-system-settings-tonsky); [MacRumors](https://www.macrumors.com/2022/08/16/system-settings-macos-ventura-beta-ui-issues)
  - Mori: the Notifications app list "cannot be navigated by keyboard at all," and System Settings "seems to be allergic to tabs."
  - MacStories: "We needed an update to System Preferences, but System Settings isn't it."
  - Six Colors: it "rearranges the proverbial deck chairs." — [Six Colors](https://sixcolors.com/post/2022/08/ways-to-make-macos-ventura-system-settings-better/); [MacStories](https://www.macstories.net/stories/macos-ventura-the-macstories-review/8)
  - Howard Oakley: "a turn for the worse?" — [Eclectic Light](https://eclecticlight.co/2022/09/20/system-settings-in-ventura-a-turn-for-the-worse/)
  - Tsai disputes that SwiftUI is to blame for the design. — [mjtsai](https://mjtsai.com/blog/?p=39561)
- [F] Craig Federighi said the redesign was not largely inspired by iOS and that the goal was consistency for users. — [Creative Bloq](https://www.creativebloq.com/news/macos-system-settings)

### Inferences
- The expert consensus (Norman/Tog, Mori, Gruber, Tsai's aggregation, NN/g data) is consistent over 2014–2022. Flattening removes signifiers. Touch-grade padding cuts information density. Borderless buttons hurt affordance. Mainstream reviewers (Snell, Engadget) tended to accept the look after acclimatisation. KaOS should weigh the measured NN/g 22% element-finding slowdown above both camps' aesthetics.
- Settings redesigns modelled on phones lose keyboard navigation, tabs and density. A HIG should require full keyboard traversal and search for any settings surface.

### Gaps
- Siracusa's own Yosemite text (Helvetica legibility on non-Retina, translucency) was not retrieved. Ars Technica's archive should be read directly.
- No Apple telemetry on Reduce Transparency or Increase Contrast adoption was found. Apple does not publish it.
- El Capitan (2015) and the switch to San Francisco were not researched individually.

---

## 4. macOS 26 Tahoe "Liquid Glass" (Sept 2025) and the 2025–2026 corrections

### Takeaway
Tahoe drew the most broad-based expert criticism of any Mac release in this survey, from Gruber, Six Colors, Eclectic Light, Tonsky, Rogue Amoeba, TidBITS and MacStories. Apple reversed course fast:
- a Clear/Tinted toggle in 26.1 (Oct–Nov 2025)
- the design chief's departure (Dec 2025)
- at WWDC June 2026, macOS 27 "Golden Gate" rolled back menu icons and inset sidebars, normalised window corners, added a translucency slider, and improved contrast and active-window distinction.

### Cited Findings
- [F] Oct 2025: the 26.1 betas added a Clear/Tinted Liquid Glass appearance option across iOS, iPadOS and macOS, widely framed as a response to legibility backlash. — [TidBITS](https://tidbits.com/2025/10/21/ios-26-1-to-add-optional-opacity-to-liquid-glass/); [mjtsai](https://mjtsai.com/blog/2025/10/21/liquid-glass-toggle-in-appleos-26-1-beta/); [9to5Mac](https://9to5mac.com/2025/10/21/ios-26-1s-new-liquid-glass-setting-is-a-win-for-apple-and-users-alike/)
- [E] Tinted made little difference on the Mac:
  - Six Colors: far less difference in Tahoe, and Liquid Glass makes the Dock's outline illegible; only Increase Contrast fixes it. — [Six Colors, Nov 2025](https://sixcolors.com/post/2025/11/soaping-up-liquid-glass-less-transparency-more-contrast/)
  - Eclectic Light: Tinted does not remove optical interference between layers. — [Eclectic Light, Nov 2025](https://eclecticlight.co/2025/11/09/last-week-on-my-mac-tahoe-26-1-disappointments/)
  - Eclectic Light (May 2026): still cannot see the difference in general use. — [Eclectic Light](https://eclecticlight.co/2026/05/31/last-week-on-my-mac-razzle-and-dazzle/)
- [E] Gruber, "Bad Dye Job" (Dec 2025):
  - "MacOS 26 Tahoe is a mess, visually."
  - He is "not sure there's a single thing about its UI that is better than MacOS 15 Sequoia."
  - Liquid Glass is "a lightweight poorly considered design system as a whole," especially on the Mac, whose complexity "demands more nuanced, more expert, interaction design skills."
  - The Clear/Tinted toggle should never have been needed.

  Balance: he says iOS 26 is better and more usable than iOS 18, and that he is "not a Liquid Glass hater." — [Daring Fireball](https://daringfireball.net/2025/12/bad_dye_job)
- [F] 3 Dec 2025: Alan Dye (head of Human Interface Design since about 2015) left for Meta, and Stephen Lemay (Apple interface designer since 1999) replaced him. Gruber reported that Apple insiders were "giddy." AppleInsider argued Liquid Glass stays but evolves; Six Colors predicted "less liquid-y and less glass-y." — [MacRumors](https://www.macrumors.com/2025/12/03/apple-alan-dye-joining-meta/); [AppleInsider](https://appleinsider.com/articles/25/12/04/dyes-departure-doesnt-mean-liquid-glass-is-going-anywhere); [Six Colors](https://sixcolors.com/post/2025/12/in-a-major-coup-for-someone-alan-dye-leaves-apple/)
- [E] Menu icons (Jan 2026). Tonsky's "It's hard to justify Tahoe icons" (5 Jan 2026) cites Apple's 1992 HIG warning against overloading users with icons. He documents Tahoe putting about 12×12 pt icons on nearly every menu item: over ten different "New" icons across apps, and the same icon used for different actions. He calls icon-on-every-item "an impossible task." Gruber: "glaringly inconsistent and often utterly inscrutable." Rogue Amoeba shipped a way to remove them ("doesn't scale"). TidBITS: "How Tahoe's menu icons undermine usability." — [tonsky.me](https://tonsky.me/blog/tahoe-icons/); [Daring Fireball](https://daringfireball.net/linked/2026/01/05/hard-to-justify-tahoe-icons); [Rogue Amoeba](https://weblog.rogueamoeba.com/2026/01/10/removing-tahoes-unwanted-menu-icons/); [TidBITS](https://tidbits.com/2026/01/06/how-tahoes-menu-icons-undermine-usability/); [9to5Mac](https://9to5mac.com/2026/01/06/macos-tahoe-icons-do-exactly-what-apple-said-designers-should-never-do/)
- [M] Window resizing (Jan 2026). Developer Norbert Heger measured the resize hit target as still about 19×19 px. Tahoe's larger corner radius puts about 75% of it outside the visible window, against about 62% inside in earlier macOS. The most reliable grab point is outside the visible corner, which is "unintuitive and error-prone." Gruber advised not upgrading. — [9to5Mac, 13 Jan 2026](https://9to5mac.com/2026/01/13/macos-26-windows-are-hard-to-resize-because-they-arent-really-rounded/); [Daring Fireball](https://daringfireball.net/2026/01/resizing_windows_macos_26); [heise](https://heise.de/-11137659); [mjtsai roundup](https://mjtsai.com/blog/2026/01/12/the-struggle-of-resizing-windows-on-tahoe/)
- [F][REV] WWDC, 8–9 June 2026: macOS 27 "Golden Gate" developer beta, release expected in the fall. Changes:
  1. A Clear↔Tinted slider ("from ultraclear to fully tinted").
  2. "More uniform refraction and improved contrast."
  3. One window shape across all apps. Tahoe's shape applied only to apps built against 26; Macworld reports a 20-pt radius, but its date is inconsistent.
  4. Far fewer menu-item icons, used "selectively." NSMenu now hides symbol images by default.
  5. Edge-to-edge sidebars replace Tahoe's inset floating sidebars.
  6. Colored sidebar icons restored.
  7. "Uniform toolbars," with better legibility of toolbar controls.
  8. A more prominent active/inactive window distinction.

  App-icon "jail" (forced squircle) remains. — [9to5Mac, 9 Jun 2026](https://9to5mac.com/2026/06/09/macos-27-golden-gate-includes-these-changes-that-tahoe-critics-will-appreciate/); [MacRumors](https://macrumors.com/2026/06/11/macos-27-golden-gate-menu-items/); [TechCrunch](https://techcrunch.com/2026/06/08/apple-is-tweaking-its-controversial-liquid-glass-design); [Gizmodo](https://gizmodo.com/apple-fixes-the-illegible-liquid-glass-elements-on-macos-2000768705); [mjtsai](https://mjtsai.com/blog/2026/06/09/liquid-glass-27-icons/); [Macworld](https://www.macworld.com/article/3296283/macos-tahoes-enormous-window-corner-radii-make-so-much-sense-now.html)
- [E] A partial-fix caveat: commentary linked from MacStories says Apple put a semi-transparent bar behind toolbar buttons rather than fully fixing NSToolbar. — [MacStories linked](https://www.macstories.net/linked/wwdc-2026-macos-27-icon-refinements/)

### Inferences
- Within 9 months Apple reversed or tuned nearly every Mac-specific Tahoe complaint:
  - translucency and contrast
  - menu icons
  - inset sidebars
  - window corners and resize
  - active-window cue.

  This is the strongest evidence in the survey that a design system built for glass and touch-first devices (visionOS/iOS) fails on a dense pointer desktop. Gruber's split verdict (iOS 26 fine, macOS 26 bad) supports platform-specific design over cross-device "consistency."
- Hit targets must match visible geometry. A radius that pushes the grab zone outside the drawn shape is a measurable defect, and corner radius is therefore a functional parameter, not just aesthetic.
- The active vs inactive window distinction resurfaced as a fix. A WIMP HIG should treat key-window salience (title bar, controls, shadow) as mandatory.
- Translucency should be an opt-in effect with a contrast floor, not an opt-out. Apple's slider-as-fix shows the default was wrong.

### Gaps
- No quantitative legibility audit (WCAG contrast measurements across Tahoe surfaces) by an independent accessibility body was found. Six Colors and Eclectic Light give qualitative evidence only.
- I did not verify whether macOS 27 has shipped (expected fall 2026) or what changed between the beta and release.
- No Apple data on how many users enabled Tinted, Reduce Transparency or Increase Contrast.

---

## 5. Stated rationales vs outcome; what was praised

### Takeaway
The vendors' stated rationales were:
- Microsoft 2012: telemetry and "one Windows" convergence
- Microsoft 2021: a simplified, touch-friendly shell
- Apple 2020: iOS familiarity, and 2022: "consistency"
- Apple 2025: a unified Liquid Glass language across devices.

Each was walked back for desktop, in part or in full. Features that strengthen keyboard and pointer workflows were praised consistently and never reversed.

### Cited Findings
- [F/E] Nielsen called "one Windows" on tablets and PCs "the true strategic mistake," and Windows 8.1/10 walked it back. — [Computerworld](https://www.computerworld.com/article/2493321/windows-8-ui--strategic-mistake---argues-design-guru.html)
- [F] Microsoft's 2022 note tied the taskbar regressions to a "tablet-optimized taskbar," later rolled back. — [Windows Latest](https://windowslatest.com/2022/05/06/microsoft-backtracks-on-windows-11s-unwanted-taskbar-changes)
- [F] Federighi framed Ventura's Settings as consistency, not iOS imitation. — [Creative Bloq](https://www.creativebloq.com/news/macos-system-settings)
- [E] Snell: Big Sur's iOS borrowings felt familiar over time. This is the main defence on record from a respected reviewer. — [Six Colors](https://sixcolors.com/post/2020/11/macos-big-sur-review-third-age-of-mac/)
- [E] Gruber: iOS 26 is a better UI than iOS 18, so Liquid Glass "works" on touch and fails on Mac. — [Daring Fireball](https://daringfireball.net/2025/12/bad_dye_job)
- [F] Microsoft's 2026 plan promised unified search across Taskbar, Start, Explorer and Settings. Search-first launching is something vendors invest in, not retreat from. — [Windows Central](https://www.windowscentral.com/microsoft/windows-11/windows-11-to-bring-major-changes-to-start-menu-and-taskbar-in-2026)

### Inferences
- Features that were consistently praised and not reversed:
  - search-first launchers (Spotlight, Start search, PowerToys Run/Command Palette)
  - Mission Control and Exposé
  - Snap Layouts
  - dark mode
  - HiDPI scaling.

  All add keyboard or pointer power without removing WIMP affordances. They are well known, but **this session did not gather primary citations for them**; the final report must source them before stating them as findings.
- A useful KaOS HIG test: does a change add a faster path while keeping the visible one (keep it), or replace a visible pointer affordance with a hidden or touch-sized one (reject it)? Every [REV] in this file fails the second test.

### Gaps
- Not sourced this session, and needed for a full record:
  - Windows 10 Start menu return (2015) and the removal of charms
  - Windows 11 dropping tablet mode
  - Fluent/Mica reception
  - Office Simplified Ribbon reception
  - Snap Layouts and PowerToys praise
  - Mission Control, Spotlight and dark mode reception (Mojave 2018)
  - Ars Technica reviews of Windows 11 (Andrew Cunningham)
  - Paul Thurrott's and Mary Jo Foley's specific verdicts
  - Riccardo Mori's Tahoe posts.
- No crowd-sentiment volume metrics (e.g., HN points, Reddit vote counts) were gathered systematically. MacRumors thread length is the only volume signal recorded, and it is not representative.
