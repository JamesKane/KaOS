<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Counter-evidence: steelmanning post-2012 desktop design, and the failures of classic WIMP

Scope: stop the KaOS HIG over-correcting. Pointer-and-keyboard first is not in question here. The questions are what the modern era got right, what the classic era got wrong, and how much of the backlash is real.

Evidence strength scale used throughout:
- **Strong (measured):** controlled study or large-scale telemetry with stated method.
- **Moderate:** vendor-reported data without full method, a single case study, or a consistent pattern across several independent reports.
- **Weak (opinion):** a named expert's opinion or reasoning, no data.
- **Crowd:** forum, comment-thread or social-media sentiment. Useful for spotting problems, useless for judging how common they are.

Research budget note: this was a time-boxed pass (about 16 tool calls). Several items in the brief (HiDPI, dark mode, accessibility APIs, settings search, Chromebook share, Fluent rationale, command palettes) were **not** verified this session. They are listed under Gaps, not presented as findings.

## 1. Post-2012 gains worth keeping

### Takeaway
The strongest measured case for the modern era is not visual flatness. It is (a) search and command entry replacing deep menu navigation, (b) autosave replacing the explicit Save model, and (c) the finding that flat design is not inherently harmful. NN/g's own flat-design study found no penalty on low-density, high-contrast, conventional layouts. The harm comes from *weak signifiers*, not from the absence of skeuomorphic chrome.

### Cited Findings
- **Flat design is not harmful in itself (Strong, measured; the most important single finding).** NN/g eyetracking study by Kate Moran, 3 Sep 2017. 71 users, 9 live-site pages, each made in a strong-signifier and a weak-signifier version. Weak signifiers cost about 22% more time and about 25% more fixations. But **3 of the 9 pairs showed no meaningful difference**. Those pages had low information density, traditional layouts, and high-contrast, well-spaced targets. In-line links shown in a contrasting colour, without underlines, were recognised about as well as traditional links. The author says flat-ish designs "can work better in certain conditions than others", and that the 22% figure likely overstates the slowdown in real, whole tasks. — [NN/g, Flat UI Elements Attract Less Attention and Cause Uncertainty](https://www.nngroup.com/articles/flat-ui-less-attention-cause-uncertainty/)
- NN/g's response to critics of that study: it compared *strong against weak* signifiers. Weak signifiers are common in flat UIs, but not inherent to flat design. — [NN/g, Response to criticisms of flat design study](https://www.nngroup.com/articles/response-criticisms-flat-design/) (Moderate: expert clarification of a measured study)
- A related NN/g long-term finding: absent or weak signifiers condition users over time to click and hover uncertainly across pages. This is the real anti-pattern KaOS should name. — [NN/g flat design topic page](https://www.nngroup.com/topic/flat-design/?asset=articles) (Moderate; I did not read the underlying article)
- **"Flat 2.0" put signifiers back.** Material Design (Google, 2014) brought back shadow and depth explicitly as meaning. Matías Duarte: "What if pixels didn't just have color, but also depth?" He said seams and shadows give meaning about what you can touch. The spec governs when and where shadows appear. — [Wikipedia, Material Design](https://www.wikipedia.org/wiki/Material_You); [Android Developers Blog, Aug 2014](https://android-developers.googleblog.com/2014/08/material-design-in-2014-google-io-app.html?hl=de) (Weak/Moderate: design rationale, not a study). *Implication:* the industry itself treated pure 2012–13 flatness (iOS 7, Metro) as an overshoot within two years. KaOS is not alone in that view. The point is that the fix was **signifiers**, not ornament.
- **Autosave and Versions (Mac OS X Lion, July 2011): a real safety gain, badly executed (Moderate).** TidBITS (2011) called Auto Save a feature that "will prevent people from losing work because they forget to save regularly". Engadget's writer "loved the idea of consumer-grade version control" but disliked the interface. — [TidBITS on Siracusa's Lion review](https://tidbits.com/2011/07/21/siracusas-lion-assessment-brilliant-as-usual/); [Engadget, 27 Jul 2011](https://www.engadget.com/2011-07-27-os-x-lion-version-control-the-file-menu-and-me.html); [MacDailyNews/TechRadar, Nov 2011](https://techradar.com/news/software/operating-systems/how-os-x-lion-helps-keep-your-files-safe-1041230)
- Lion's execution failures (Crowd and expert): Save As was removed for "Duplicate". There was no opt-out. Revisions piled up (one user reported about 300 revisions in a week, against about 3 before). The model fitted badly for scratch documents. TidBITS argued that OS X still relied too much on file-system organisation for the single-document model to replace folders. Apple brought Save As back in Mountain Lion (2012). — [TidBITS, The Problem with Lion's Duplicate Command, Oct 2011](https://tidbits.com/2011/10/27/the-problem-with-lions-duplicate-command/); [TidBITS, Mountain Lion document model, Aug 2012](https://tidbits.com/2012/08/07/the-very-model-of-a-modern-mountain-lion-document/); [Apple Discussions thread](https://discussions.apple.com/thread/3216589?page=3); [Michel Fortin, Thoughts on Auto Save, 2014](https://michelf.ca/blog/2014/thoughts-on-autosave/)
- **Search-based command and file access fits how people now think (Moderate, anecdotal).** The Verge (Monica Chin, 22 Sep 2021, "File Not Found") reported professors whose students did not understand where files were saved. Engineering professor Catherine Garland's students did not understand the question. Sussex psychology lecturer Lincoln Colling got "blank stares" when he asked students to get a file from a directory. Coverage tied this to search and cloud storage. — [PC Gamer summary](https://www.pcgamer.com/students-dont-know-what-files-and-folders-are-professors-say); [Jorge Arango on The Verge piece](https://jarango.com/2021/09/22/the-waning-filefolder-mental-model/); original at theverge.com/22684730 (not fetched). Strength: professors' anecdotes, no survey. Commenters noted that older cohorts also struggle with hierarchies — [TechSpot](https://www.techspot.com/news/91434-students-dont-understand-concept-computer-files-folders.html) (Crowd).

### Inferences
- Steelman: much of 2012-era flatness was *right about removing ornament* (fake leather, stitched paper). It was wrong only where it removed *signifiers* (button bounds, link styling, scrollbars, focus). A KaOS HIG that requires signifiers, and does not require bevels or ornament, gets nearly all the benefit and pays nearly none of the NN/g penalty.
- Autosave plus version history is the correct default. Lion failed on *control and transparency*: no Save As, no opt-out, hidden revisions. It did not fail on concept. KaOS should keep autosave and keep explicit "Save a copy / Save As / Revert", not choose one or the other.
- Search is now the primary path for many users into apps, files and commands. A menu bar plus a type-to-search command palette (menus as the discoverable index, search as the fast path) is consistent with both the classic and the modern evidence.

### Gaps
- Not verified this session, and needing sources before use in the HIG: HiDPI and vector-icon adoption data; dark-mode evidence (readability studies are mixed as far as I know, but unverified); accessibility API improvements (UIA, AT-SPI, NSAccessibility) and screen-reader usage surveys (the WebAIM survey is the obvious source); window-snapping usage; touchpad-gesture usage; notification-centre outcomes; settings-search telemetry; sandbox permission-prompt habituation research; command-palette origins (Sublime Text 2, VS Code, Ubuntu Unity HUD 2012, macOS Help-menu search since 10.5).
- I did not read John Siracusa's Ars Technica Lion review directly. It is only reported second-hand above.

## 2. Failures of the classic WIMP era

### Takeaway
The classic desktop was not a golden age. Microsoft's own telemetry showed menu and toolbar UIs could not expose a large feature set. Skeuomorphic excess was rejected inside Apple, by its own design chief. Tiny targets measurably disadvantage older users. "Dense and visible" must not become "a nested menu and toolbar museum".

### Cited Findings
- **Featuritis and command-surface overload (Moderate: vendor telemetry, not fully published).** Jensen Harris's "Why the UI" series (2005–06) described Customer Experience Improvement Program (CEIP) data. A few commands account for many clicks, followed by a long tail. Paste alone was more than 11% of all Word 2003 commands, over twice #2 (Save). The team's goal was to surface desirable features with low usage, because "people really do use a lot of the breadth of Office" beyond the top 10. — [Jensen Harris, No Distaste for Paste (Part 7)](https://learn.microsoft.com/en-us/archive/blogs/jensenh/no-distaste-for-paste-why-the-ui-part-7); [Grading on the Curve (Part 8)](https://learn.microsoft.com/en-us/archive/blogs/jensenh/grading-on-the-curve-why-the-ui-part-8); [Why of the New UI Part 1, Mar 2006](https://learn.microsoft.com/en-us/archive/blogs/jensenh/the-why-of-the-new-ui-part-1)
- Microsoft was willing to reverse its own design assumptions on data: a long-term Beta 1 study showed that status-bar View commands were *not* learnable, as the team had assumed. — [Harris, Be Willing to Be Wrong](https://learn.microsoft.com/en-us/archive/blogs/jensenh/be-willing-to-be-wrong) (Moderate)
- **The ribbon's outcome is less well evidenced than its rationale.** One claim says satisfaction was in the "mid-80s" with negatives in the mid-single digits; it appears in a blog comment thread whose author I could not confirm. A claim of "4×/5× more features used" is attributed to a Microsoft executive, and the blogger relaying it doubted it. A Computerworld reviewer still could not find features after a year. — [Harris, Let's Mix It Up (comments)](https://learn.microsoft.com/en-my/archive/blogs/jensenh/lets-mix-it-up); [John D. Cook](https://www.johndcook.com/blog/?p=3948); [Computerworld](https://www.computerworld.com/article/1477318/migration-productivity-and-sine-language.html). Strength: **Weak.** Treat "the ribbon proved menus fail" as rationale plus vendor claims, not established fact.
- **Skeuomorphic excess was rejected internally.** Apple's Calendar, Notes and Game Center skeuomorphism was attributed to Scott Forstall. Jony Ive "winced" when asked about Calendar's fake-leather stitching. Forstall left in October 2012, Ive took over Human Interface, and iOS 7 (WWDC, June 2013) followed. — [TechRadar](https://www.techradar.com/news/mobile-computing/why-heads-are-rolling-at-apple-hq-1108652); [Dezeen](https://www.dezeen.com/?p=259944); [The Next Web, 29 Oct 2012](https://thenextweb.com/news/jony-ive-becomes-apples-chief-of-all-human-interface-could-mean-no-more-stitched-leather-in-ios); [Gruber, Daring Fireball](https://daringfireball.net/2012/10/forstall_out) (Weak/Moderate: insider reporting). Forstall did not recant in 2017, and he rejected the label "skeuomorphism" — [9to5Mac, Jun 2017](https://9to5mac.com/2017/06/22/scott-forstall-skeuomorphism-opinion/). I found nothing specific on Find My Friends.
- **Tiny targets hurt older users (Strong, measured).** Worden & Walker, CHI '97: area cursors and sticky icons cut older adults' selection times by up to 50% on the smallest targets. The default target sizes were a real barrier. — [CHI 97 paper](https://sites.cc.gatech.edu/gvu/people/faculty/hudson/papers/older_adults/cursors_paper.html)
- **Touch helps older adults more than mouse (Strong, measured; inconvenient for an anti-touch stance).** Findlater, Wobbrock et al., CHI 2013: touchscreen gave older adults a 35% movement-time reduction over mouse, against 16% for younger adults. — [CHI 2013 paper (PDF)](https://faculty.washington.edu/wobbrock/pubs/chi-13.04.pdf)
- **Hierarchical file systems confuse many users.** See the Verge 2021 evidence under §1 (Moderate/anecdotal).

### Inferences
- A HIG that bans touch-sized targets everywhere would repeat the classic era's accessibility failure. Fix it with a **minimum pointer target size** that is larger than classic (roughly 16 px) defaults, plus scaling, not with finger sizing.
- "Dense layout" needs a discipline that classic UIs lacked. That means a command hierarchy grounded in usage data, a search fallback for the long tail, and no 30-toolbar sprawl.
- Rejecting skeuomorphism was justified. KaOS's BeOS-style look should have *structural* signifiers (borders, tabs, bevel-as-affordance), not material imitation.

### Gaps
- I did not retrieve primary data on Windows XP/Vista tray balloons, UAC prompt habituation, or modal-dialog interruption costs. Microsoft's own UAC data (Vista's prompt-reduction telemetry for Windows 7) would be the source.
- Nothing measured on deep nested menus beyond Fitts/steering-law literature, which was not fetched.
- No primary Office 2007 post-launch study was found.

## 3. Touch on laptops and convertibles

### Takeaway
Windows 8 shows that touch-first on the desktop failed commercially. But Apple's reported move toward a touch MacBook Pro (2026), together with the measured benefit of touch for older users, means a pointer-first HIG should still **degrade gracefully to touch**. It should not size everything for fingers.

### Cited Findings
- At the Windows 8 launch (late 2012), only 1.1% of Windows 8 portables selling through distribution were touch-enabled (Context). IDC (2013) projected only about 10% of laptops sold that year would have touch. Buyers rejected touch notebooks over price and doubts about the value of the touch UI. — [ITPro](https://www.itpro.com/tablets/19302/windows-8-touchscreen-notebook-sales-stumble-pc-buyers-flock-tablets); [TechCrunch, Aug 2013](https://techcrunch.com/2013/08/12/weak-touch-based-laptop-sales-harming-windows-8s-shot-at-being-the-next-big-platform); [Computerworld](https://www.computerworld.com/article/2483582/microsoft-s-bet-on-touch-pcs-fails-to-pay-off.html) (Moderate: analyst data)
- Soluto telemetry (2013): most Windows 8 PC owners launched fewer than one Modern (touch-first) app a day. This measures launches, not touch input. — [Computerworld](https://www.computerworld.com/article/2710734/windows-8-users-snub--modern--apps--stick-to-desktop.html) (Moderate)
- Apple: Mark Gurman and Ming-Chi Kuo reported OLED touch MacBook Pros (codenames K114/K116). The reports describe a reinforced hinge for touch and a "dynamic interface" that adapts to touch rather than resizing all of macOS. As of a September 2026 report, launch was expected in October or November 2026; I could not confirm whether it has shipped (today: 2026-12-21). — [MacRumors, Oct 2025](https://www.macrumors.com/2025/10/16/macbook-pro-oled-touch-screen/); [MacRumors, Oct 2026](https://macrumors.com/2026/10/01/oled-macbook-pro-release-date); [Kuo via MacRumors](https://macrumors.com/2025/09/17/kuo-2026-oled-macbook-pro-touch-panel/); [Hypebeast, Feb 2026](https://hypebeast.com/2026/2/apple-macbook-pro-touchscreen-dynamic-interface-reports) (Moderate: credible rumours, not announced as of the sources)
- Older adults benefit more from touch than younger adults (CHI 2013, see §2). (Strong)

### Inferences
- Defensible stance: **pointer-first, touch-tolerant.**
  - Size controls for a precise pointer, with a minimum target well above classic defaults.
  - Make every action reachable without hover-only reveals or right-click-only paths.
  - Support direct manipulation by touch (scroll, drag, tap-to-activate) without layout change.
  - Optionally offer a per-display "comfortable" density. This mirrors the reported Apple approach of *adapting* a pointer UI rather than replacing it, which is the opposite of Windows 8.
- The Windows 8 failure is evidence against *touch-first replacement*, not against touch support.

### Gaps
- No current (2020s) share of touch-capable Windows devices or touch-use telemetry was found. Microsoft does not appear to publish it.
- Chromebook education share and iPad-with-keyboard usage were not researched this session.

## 4. How to weigh vocal criticism

### Takeaway
Redesign backlash is predictable, loud and usually short-lived. Some of it is right, though, as Lion's Save As and Windows 8's Start menu show. Separate *change aversion* (fades) from *real regressions* (persists, shows up in task data). Weigh by measured task outcomes and by the novice/expert split, not by volume.

### Cited Findings
- Change aversion: "the negative short-term reaction to changes in a product or service", which is expected when advanced users suddenly become novices. — [Aaron Sedley, GV Library](https://library.gv.com/change-aversion-why-users-hate-what-you-launched-and-what-to-do-about-it-2fb94ce65766) (Weak/Moderate: practitioner)
- Sedley & Müller, CHI '13 Extended Abstracts (pp. 2351–2354), on the Google Drive launch. A change-management framework (staged launch, impact assessment, priming users, letting the old UI coexist) gave significantly more positive perceptions than other redesigns. — [Google Research](https://research.google/pubs/minimizing-change-aversion-for-the-google-drive-launch/); [PDF](https://research.google.com/pubs/archive/41221.pdf) (Moderate: single case study)
- Counterpoint, Jared Spool (2012): framing complaints as "aversion" can excuse bad design; often "the design team simply did it wrong". — [UIE Brainsparks](https://archive.uie.com/brainsparks/2012/07/16/googles-take-on-change-aversion-misses-the-point/) (Weak: expert opinion)
- Jakob Nielsen: any new UI draws complaints. — [NN/g video, Users Hate Change](https://www.nngroup.com/videos/users-hate-change/) (Weak). Note that NN/g's "Users Love Change" is an April Fool's hoax; do not cite it — [NN/g](https://www.nngroup.com/articles/users-love-change/).
- **The canonical example of backlash later reversed by behaviour:** Facebook News Feed, September 2006. The "Students Against Facebook News Feed" group passed 700,000 members (ABC News: over 744,000 by 8 Sep 2006). Zuckerberg replied "Calm down. Breathe. We hear you." and added privacy controls. The feed was kept and became the core of the product. — [ABC News](https://abcnews.com/Technology/story?id=2409970); [Cornell Sun, 14 Sep 2006](https://cornellsun.com/2006/09/14/c-u-students-upset-at-facebook); [Fortune, 2016](https://fortune.com/2016/09/06/facebook-news-feed-anniversary/); [Schneier](https://www.schneier.com/?p=8748) (Moderate). Caveat: the complaint was partly about *privacy*, and it got a real fix (controls). Backlash pointed at a real defect even while rejecting a feature that later succeeded.
- **Backlash that was right:** Lion's removal of Save As was reversed within a year (§1). Windows 8's touch-first desktop drew both user rejection and weak touch-laptop sales (§3). These show that crowd complaints sometimes predict measured failure.

### Inferences
- Triage rule for the HIG process:
  1. Does the complaint persist after 4–8 weeks?
  2. Does it show up in novice task success or time, or only in expert speed?
  3. Is it about *lost capability* (Save As, Start menu, keyboard path)? If so, take it seriously. If it is about *unfamiliar appearance*, discount it.
- The flat-design backlash came mainly from designers, power users and the tech press, which this pass found as Crowd and Weak evidence. The measured evidence (NN/g 2017) supports a narrower claim, *weak signifiers cost time*, than the broad "flat was a mistake". KaOS should adopt the narrower claim.
- Nostalgia risk: classic UIs are remembered by experts who had already paid the learning cost. Novice evidence (tiny targets, file-hierarchy confusion, unfindable features in Office 2003) is worse than memory suggests.

### Gaps
- No measured study was found that splits flat-design complaints by user expertise.
- No measured nostalgia or survivorship-bias study for UI was found. The inference above is reasoning, not data.

## 5. Modern designers' defences and concessions

### Takeaway
The flat movement conceded within about two years. Material (2014) brought back shadow and elevation as meaning, and NN/g (2017) narrowed the critique to signifiers. Fluent's rationale was not verified this session.

### Cited Findings
- Material Design (2014): depth and shadow as functional cues, "seams and shadows provide meaning about what you can touch" (Duarte). — [Wikipedia](https://www.wikipedia.org/wiki/Material_You); [Android Developers Blog](https://android-developers.googleblog.com/2014/08/material-design-in-2014-google-io-app.html?hl=de) (Weak: design rationale)
- iOS 7 reception (2013) was mixed. Later commentary (9to5Mac, 2017) wanted "an end to this boring flat design phase". — [9to5Mac](https://9to5mac.com/2017/06/21/scott-forstall-design-debate/) (Crowd/Weak)
- NN/g's concession that flat design is fine on low-density, high-contrast, conventional layouts (§1). (Strong)

### Inferences
- The modern design languages themselves, from Material elevation to later Fluent depth and Apple's 2025 translucency era, show the vendors still searching for signifiers. KaOS's "visible affordances" goal agrees with where the evidence points. KaOS's distinct position should be **density and keyboard/menu completeness**, not "anti-flat".

### Gaps
- Microsoft Fluent Design System (Build 2017) rationale, Apple's WWDC talks on HIG changes, and Metro (2010–12) post-mortems were not fetched.
- Smashing Magazine and UX Collective named-practitioner defences of flat design were not surveyed.
