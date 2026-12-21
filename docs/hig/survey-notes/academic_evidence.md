<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Academic and empirical HCI evidence on post-2012 desktop design choices

Scope: controlled studies and measured data relevant to a pointer-and-keyboard (WIMP) desktop HIG. Evidence grades: **strong** (replicated, or well-powered controlled study), **moderate** (one decent controlled study, or consistent smaller studies), **weak** (small/confounded/single study, or vendor-reported without method), **opinion** (expert argument, no data).

Verification note: items marked *[verified]* were checked against the primary text or its abstract in this session. Items marked *[not verified this session]* are well-known results cited from prior knowledge with a canonical link; the numbers should be checked against the paper before they go into the HIG text.

## Flat design and signifiers

### Takeaway
The best-controlled evidence (NN/g 2017, n=71; Burmistrov et al. 2015, n=20) shows weak signifiers cost time and cause clickability errors. Flat icons took about twice as long to find in one study. Other small studies found no performance difference, and users often *rate* flat UIs as easier. The problem is weak signifiers, not flatness itself: flat pages with high-contrast, conventionally placed targets performed the same as strong-signifier versions. Overall grade: **moderate** for "weak signifiers hurt", **weak-to-moderate** for "flat icons are harder to recognise".

### Cited Findings
- **NN/g, Kate Moran (2017), "Flat UI Elements Attract Less Attention and Cause Uncertainty"**. Quantitative desktop eye-tracking study, **71 general web users**, between-subjects. 9 live-site pages, each built in a strong-signifier and a weak/absent-signifier version (18 designs). Findability task ("I found it").
  - Weak-signifier pages took **22% longer** and had **25% more fixations** (paired t-test with sites as the random factor, p<0.05).
  - 6 of 9 pairs showed broader fixation spread on the weak version. The reverse never happened.
  - Brilliant Earth pair: 86% (25/29) of strong-version users went from the heading to the target link, against 50% (12/24) on the weak version (p<0.005).
  - **3 of 9 pairs showed no difference**: pages with low density, traditional layout and high-contrast targets.
  - Caveats stated by the author: only short findability tasks; not a usability study, so no wrong clicks were measured; the effect may be smaller over full tasks.
  - Grade: **moderate**. *[verified]* — [NN/g](https://www.nngroup.com/articles/flat-ui-less-attention-cause-uncertainty/)
- **NN/g's follow-up response to critics**: the authors say flat design is "not the enemy", weak or absent signifiers are, and that experienced designers who test can build flat UIs that work. Grade: **opinion**, from the study authors. — [NN/g response](https://www.nngroup.com/articles/response-criticisms-flat-design/)
- **Burmistrov, Zlokazova, Izmalkova & Leonova (2015), "Flat Design vs Traditional Design: Comparative Experimental Study", INTERACT 2015, LNCS 9297, pp.106–114**. **n=20** (19 female, 1 male; Moscow university students aged 18–28, all familiar with flat design). Within-subjects, counterbalanced. EyeLink 1000 eye tracker. Three task types, 27 trials per series. *[verified from full text]* — [PDF](https://flatisbad.com/publications/Burmistrov-INTERACT15.pdf), [Springer DOI](https://doi.org/10.1007/978-3-319-22668-2_10)
  - **Icon search** (9×9 matrix): realistic icons **8.0 s (σ 2.2)** against flat **15.4 s (σ 4.6)**, t=5.61, p<0.001, so flat took nearly twice as long. Flat also gave smaller saccadic amplitude (4.6° against 3.2°), which the authors read as higher cognitive load.
  - **Clickability on website screenshots**: miss errors **26.0% traditional against 35.8% flat**, false alarms **16.6% against 28.0%** (both p<0.001). Time per screen area was 1.45 s against 1.65 s (p=0.002). The flat false-alarm rate (28%) matches Idler's earlier 29%.
  - **Text search with thin or condensed fonts** (Helvetica Neue Light, UltraLight and Condensed, against Helvetica/Arial/Tahoma): **no significant time difference** (46.0 s against 42.7 s, p=0.215). Flat fonts did give longer fixations (256 against 266 ms) and shorter saccades (both p=0.001), read as higher cognitive load.
  - Caveats: tiny, homogeneous sample. The flat icon set differs from the realistic set in more than style. The flat site screenshots were less dense (132 against 174 areas), which confounds whole-page time.
  - Grade: **moderate** for the icon and clickability effects, **weak** for the font load inference.
- **Spiliotopoulos, Rigou & Sirmakessis (2018), "A Comparative Study of Skeuomorphic and Flat Design from a UX Perspective", Multimodal Technologies and Interaction 2(2):31**. **n=20** (aged 20–41, half novices), Tobii T120.
  - **No significant effect** of style on icon recognisability, time to first fixation, time to click, scenario time or errors. All performance hypotheses were rejected.
  - Users rated the flat designs **easier to use** (p=0.0003 and p=0.02). In one site pair, SUS was 81 for flat against 61 (p=0.035).
  - Skeuomorphic recall was directionally better (7/10 against 5/10 got all three icons correct; not significant).
  - The authors built the flat variants themselves and acknowledge the study is underpowered.
  - Grade: **weak**. Cuts against the WIMP position on preference. *[verified]* — [MDPI](https://www.mdpi.com/2414-4088/2/2/31)
- **Chen et al. (2020), Applied Ergonomics**: younger participants used skeuomorphic icons more quickly and accurately than flat icons, and preferred them aesthetically. Grade: **weak-moderate** (sample size not retrieved). *[abstract-level only]* — [PDF](https://flatisbad.com/publications/Chen-ApplErgon20.pdf)
- **Urbano et al. (2022), Behaviour & Information Technology 41(3):452–467**: for **older adults**, flat design was slower or less accurate than skeuomorphic design across visual search, identifying clickable objects, and multi-page navigation. Grade: **moderate** on direction. Sample size not retrieved. *[abstract-level only]* — [IDEAS/RePEc](https://ideas.repec.org/a/taf/tbitxx/v41y2022i3p452-467.html), [PDF](https://internet.psych.wisc.edu/wp-content/uploads/532-Master/532-UnitPages/Unit-09/Urbano_BIT_2020.pdf)
- **Conflicting eye-movement study (cited in search summaries)**: abstract line-style and Metro-style icons had the *highest* search efficiency, flat icons came second and skeuomorphic icons last. Venue and n were not confirmed, so treat it as **weak** evidence against the pro-skeuomorphic reading. *[not verified]* — [Displays 2024 entry, "Skeuomorphic or flat?"](https://ouci.dntb.gov.ua/works/4Vj1Vd54)

### Inferences
- The defensible HIG rule is "every interactive element must carry a signifier at rest (border, fill, underline or bevel), not only on hover". The rule is not "no flat". The NN/g null pairs show that flat plus conventional placement plus high contrast works.
- Burmistrov's 26% and 36% miss rates show that "what is clickable?" is a real failure mode even for young, flat-literate users. Ghost and borderless buttons are the most exposed.
- Icon detail and colour seem to help visual search (Burmistrov; Chen; the older-adult study), but the evidence is mixed. A HIG should require coloured, distinguishable icon silhouettes rather than mandate skeuomorphism.
- Preference and performance diverge: users often *like* flat UIs. A HIG based on performance should say so openly.

### Gaps
- No well-powered study isolates ghost buttons or borderless toolbar buttons on a *desktop application* (as against a web page). NN/g and Burmistrov used web pages.
- The sample sizes for Chen 2020 and Urbano 2022 were not retrieved.
- No controlled study found on monochrome symbolic icons (GNOME/Adwaita-style) against full-colour application icons in desktop toolbars.

## Fitts's law, menus and target size

### Takeaway
The screen-edge ("infinitely tall") menu-bar advantage is a solid Fitts's-law prediction, supported by a 1990 study. Its size in modern multi-monitor setups is not well measured. Pie and marking menus are faster than linear menus in lab studies. Touch-target minimums of 7–10 mm come from thumb or finger studies and have no basis for mouse use. Applying them to a pointer desktop costs density without a measured benefit.

### Cited Findings
- **Walker & Smelcer (1990), "A comparison of selection time from walking and pull-down menus", CHI '90, pp.221–226**; **Walker, Smelcer & Nilsen (1991, IJMMS)** on impermeable edges. A menu bar at the screen edge cannot be overshot, so it behaves like an "infinitely tall" target. *[bibliography verified; the timing figures were not retrieved]* — [researchr](https://researchr.org/publication/WalkerS90), [TidBITS 1992 summary](https://tidbits.com/1992/06/15/menu-usage/). Grade: **moderate**. The theory is strong, but the effect size has not been verified here.
- Fitts's law itself is among the most replicated results in HCI. MacKenzie's review covers its use for pointing and menus. Grade: **strong**. — [MacKenzie 1992](https://www.yorku.ca/mack/gi92.pdf)
- **Callahan, Hopkins, Weiser & Shneiderman (1988), "An empirical comparison of pie vs. linear menus", CHI '88**. Pie menus were faster with fewer errors (about 15% faster in a small within-subjects study). Grade: **moderate**. *[not verified this session]* — [ACM DOI 10.1145/57167.57182](https://doi.org/10.1145/57167.57182)
- **Kurtenbach & Buxton (1994), "User learning and performance with marking menus", CHI '94**. In a longitudinal field study with a few expert users, marking was several times faster than selecting from the visible menu ("up to 3.5×"). Grade: **moderate**, because the n is small. *[not verified this session]* — [ACM DOI 10.1145/191666.191759](https://doi.org/10.1145/191666.191759)
- **Parhi, Karlson & Bederson (2006), "Target Size Study for One-Handed Thumb Use on Small Touchscreen Devices", MobileHCI '06, pp.203–210**: **9.2 mm** for discrete targets and **9.6 mm** for serial targets for one-handed *thumb* use on handhelds. A student replication (Univ. Bremen) proposed 6.8 mm. Grade: **moderate** for thumb on phone. **Not applicable** to mouse. *[verified]* — [Microsoft Research](https://www.microsoft.com/en-us/research/?p=155150), [DOI](https://dx.doi.org/10.1145/1152215.1152260), [replication](https://issuu.com/denytodorova5/docs/target_size_study-anna_sergeeva-den)
- Vendor touch minimums (Apple 44×44 pt; Google 48×48 dp, about 9 mm; Microsoft about 7–9 mm, 40×40 effective px recommended) derive from finger and thumb studies like the one above. Grade: **opinion/guideline**. *[not re-verified this session]*

### Inferences
- A 44 pt or 48 dp minimum is roughly 1.5–2× the height of a classic 22–24 px desktop menu or list row. At equal content, that halves the rows visible per screen and makes scrolling and long pointer travel more common. That is a pure cost on a precise pointer with no published benefit. (Arithmetic inference, not a measured result.)
- A per-window menu bar loses the edge advantage. A global top-edge bar keeps it but adds travel distance on large and multi-monitor screens. This trade-off is not well quantified. Prototype both.
- Marking or pie menus are a strong candidate for context menus, with a novice-to-expert path from browsing to gesturing (see the expertise section).

### Gaps
- No modern (post-2010) controlled study was found of a global edge menu bar against in-window menus on large or multiple displays.
- No study was found that measures pointer-task cost when touch-sized targets are used with a mouse on a desktop.
- No controlled evidence was found on menu search (for example macOS Help search or Unity HUD) against browsing.

## Hidden navigation (hamburger, kebab, hidden gestures)

### Takeaway
NN/g's 2016 quantitative study (n=179) is the main evidence. On **desktop**, hidden navigation was used about half as often as visible navigation (27% against 48–50%), made tasks at least 39% slower, and cut content discoverability by more than 20%. The study is site-confounded, and the task did not require navigation. Grade: **moderate**.

### Cited Findings
- **Pernice & Budiu, NN/g (2016), "Hamburger Menus and Hidden Navigation Hurt UX Metrics"**: **179 participants**, remote quantitative testing with WhatUsersDo. 6 live sites, each on desktop and smartphone, 2 tasks per site. *[verified]* — [NN/g](https://www.nngroup.com/articles/hamburger-menus/)
  - Navigation use on **desktop: hidden 27%, visible 48%, combo 50%**. On mobile: hidden 57%, combo 86%.
  - Content discoverability was more than 20% lower with hidden navigation, on both devices.
  - Task time on desktop: hidden was **at least 39% slower** than visible or combo. On mobile, hidden was 15% slower than combo.
  - Difficulty (1–7): hidden 2.6, combo 2.3, visible 2.1, so hidden was 21% higher than visible.
  - Time to first navigation use: hidden 31 s, combo 23 s, visible 26 s. This difference was only marginally significant (p<0.1).
  - Caveats: tasks did not require navigation; navigation type is confounded with site design; the mobile visible condition was not tested.
- In the companion mobile article from the same dataset, sites with combo navigation (SupermarketHQ, BBC) performed best. — [NN/g mobile](https://www.nngroup.com/articles/find-navigation-mobile-even-hamburger/)

### Inferences
- On desktop there is rarely a space constraint that justifies hiding navigation. The measured cost is large, and the benefit of hiding is mainly aesthetic.
- Kebab or overflow menus that hold primary commands probably carry similar costs, but this is inferred, not measured (see Gaps).

### Gaps
- No published company A/B test with method details was found in this session. Widely circulated claims (for example, about a Spotify navigation redesign) were not verified.
- No controlled study was found on kebab or overflow menus in desktop applications, or on the discoverability of desktop hidden gestures such as hot corners or trackpad gestures.

## Ribbon against menus and toolbars

### Takeaway
Microsoft's case for the Ribbon rested on large pre-Ribbon telemetry showing that features were not being discovered. No independent, peer-reviewed evaluation of post-launch outcomes was found. Independent lab work (CommandMaps) found the Ribbon gives *no* novice advantage over a spatially stable flat layout and is slower than it for experts.

### Cited Findings
- **Microsoft Office telemetry (Jensen Harris, "An Office User Interface Blog", 2005–06; UX Week 2008)**: billions of sessions (figures cited as over 3 billion, with about 6,000 data points). The findings: new features were rarely found; Paste was the top command in every app except Outlook; about 80% of Save clicks came from the toolbar. Grade: **weak** as a public record, because the method and denominators were never peer-reviewed. — [Jensen Harris blog](https://jensenharris.com/blog), [UX Week notes](https://www.jurecuhalev.com/blog/jensen-harris-the-story-of-the-ribbon-office-2007-uxweek08-notes/), [XDA retrospective](https://www.xda-developers.com/offices-ribbon-was-hated-when-it-arrived-in-2007-but-its-an-unsung-hero-of-data-driven-design/)
- **Scarr, Cockburn, Gutwin & Bunt (2012), "Improving Command Selection with CommandMaps", CHI '12 (Best Paper)**. Two studies compared CommandMaps (all commands spatially stable on one full-screen surface) with menus and the Ribbon. **Novices: no significant difference.** **Experienced users: CommandMaps significantly faster than both, about 25% faster than the Ribbon.** The menu-against-Ribbon comparison in secondary snippets was garbled, so check the paper. Grade: **moderate**. *[abstract-level]* — [ACM](https://dl.acm.org/doi/10.1145/2207676.2207713), [author PDF](https://www.csse.canterbury.ac.nz/andrew.cockburn/papers/commandMap-finalCamera.pdf)

### Inferences
- The Ribbon's tabbed, mode-switched layout undermines spatial memory, which drives expert speed in Scarr et al. Classic menus combined with a stable, customisable toolbar plus keyboard shortcuts is a defensible baseline. A stable "all commands" surface is a research-backed option.

### Gaps
- No independent post-launch study of Ribbon productivity was found. The "Dostal" study named in the brief could not be identified.
- Microsoft's post-launch claims (for example, increased feature use) were not found in a primary source.

## Expertise and the transition to expert performance (shortcuts, menus, command palettes)

### Takeaway
This is the most robust area. Experienced users routinely fail to move from menus to faster keyboard shortcuts. Simple interface interventions roughly double shortcut adoption. The UI must make the expert path visible inside the novice path (shortcuts shown in menus, rehearsal). Grade: **strong** for the phenomenon, **moderate** for specific remedies.

### Cited Findings
- **Lane, Napier, Peres & Sándor (2005), "Hidden Costs of Graphical User Interfaces: Failure to Make the Transition from Menus and Icon Toolbars to Keyboard Shortcuts", IJHCI 18(2):133–144**. Two studies.
  - Keyboard shortcuts were the most efficient method.
  - In a survey of **251 experienced Word users**, most rarely used shortcuts. Only **6.37%** named shortcuts as their preferred method for all commands.
  - Grade: **moderate-strong**. *[abstract and secondary summaries]* — [Semantic Scholar](https://www.semanticscholar.org/paper/Hidden-Costs-of-Graphical-User-Interfaces:-Failure-Lane-Napier/e0f2731275341810adac620533ff527600d777c1)
- **Grossman, Dragicevic & Balakrishnan (2007), "Strategies for Accelerating On-line Learning of Hotkeys", CHI '07, pp.1591–1600**. *[verified from full text]* — [PDF](https://www.dgp.toronto.edu/~ravin/papers/chi2007_learninghotkeys.pdf)
  - Main study: between-subjects, **14 participants per condition** (aged 18–28).
  - Hotkey use: **control 28.9%, audio feedback 66.6%, menu disabled (forced hotkey) 72.8%**. Control was significantly lower than both (p<.001). In the control condition, **7 of 14 participants never used hotkeys at all**.
  - Audio and disabled conditions became significantly faster than control from block 4 onward (p<.005).
  - Pilot (n=5, within-subjects): audio 70%, disabled 69.2%, delay 59.1%, control 57.1%, visual 50%.
  - Grade: **moderate**. The lab setting used artificial items.
- **Scarr, Cockburn, Gutwin & Quinn (2011), "Dips and ceilings", CHI '11**: switching modality (menu to hotkey) causes an initial performance dip that deters users. Without support, users plateau at a "ceiling". — [researchr](https://researchr.org/publication/ScarrCGQ11)
- **Cockburn, Gutwin, Scarr & Malacria (2014), "Supporting Novice to Expert Transitions in User Interfaces", ACM Computing Surveys 47(2):31**. The survey frames four performance domains for designs that support expertise: intramodal improvement (for example spatial stability), intermodal switching (menu to hotkey or gesture), vocabulary extension, and task mapping. Grade: **strong** (review). *[citation verified; content from prior knowledge]* — [DOI 10.1145/2659796](https://doi.org/10.1145/2659796)
- Related techniques: **ExposeHK** (Malacria et al., CHI 2013) shows hotkey labels on a modifier press and increased hotkey use. Skillometers (Malacria et al., 2013) is also relevant. — [ResearchGate ExposeHK](https://www.researchgate.net/publication/262273487_Promoting_Hotkey_use_through_rehearsal_with_ExposeHK)

### Inferences
- HIG requirements this supports:
  - Every command reachable from a menu shows its accelerator next to it.
  - Holding a modifier reveals accelerators (ExposeHK-style).
  - Menus and toolbars stay spatially stable: no adaptive reordering, no hiding of "unused" items.
  - A command palette or menu search is a vocabulary aid and must show the command's menu path and shortcut, so it teaches rather than replaces those routes.
- Touch-first UIs that drop menus and visible shortcuts remove the intermodal rehearsal path. That is a principled, evidence-backed objection, not taste.

### Gaps
- No controlled study was found specifically on command palettes (VS Code style) against menus. The evidence is indirect, via menu-search and hotkey research.

## Overlay / auto-hiding scrollbars

### Takeaway
No peer-reviewed controlled study of overlay scrollbars on desktop was found. The evidence is guideline-level (NN/g), e-commerce testing (Baymard, inline scroll areas on touch devices), and vendor claims (Canonical) that conflict with user bug reports. Grade: **weak** throughout.

### Cited Findings
- NN/g's scrollbar guidelines: a visible scrollbar signals that there is more content, and built-in scrollbars beat custom ones. Grade: **opinion/guideline**, based on observation. — [NN/g](https://www.nngroup.com/articles/scrolling-and-scrollbars/)
- Baymard e-commerce testing: most tablet and phone users could not tell where inline scrollable areas were. Some abandoned sites, believing options were not offered. Grade: **weak-moderate**, because it covers a touch context. — [Baymard](https://baymard.com/blog/inline-scroll-areas)
- Canonical (Ubuntu Unity, 2011) said informal testing found overlay scrollbars "intuitive". That is vendor-reported, small and informal. Launchpad bug reports describe difficulty for users with slow hand movement. Grade: **weak**, conflicting. — [Canonical blog](https://canonical.com/blog/introducing-overlay-scrollbars-in-unity), [Launchpad bug 1264760](https://bugs.qastaging.launchpad.net/bugs/1264760)

### Inferences
- A persistent scrollbar gives position and extent information at a glance, at no interaction cost. Overlay scrollbars remove this and shrink the target. On a pointer desktop, persistent scrollbars should be the default. (Reasoning from first principles plus the Fitts's-law section, not measured.)

### Gaps
- No controlled study was found on overlay against persistent scrollbars for awareness of position in a document, or for scrollbar targeting time.

## Information density and whitespace

### Takeaway
No controlled evidence specific to modern padding inflation was found in this session. The older literature (Tullis, 1980s) is often summarised as "moderate density is best", with search time rising at very high local density. That supports neither extreme.

### Cited Findings
- Burmistrov et al. (2015) noted incidentally that the traditional site screenshots were denser (174 against 132 screen areas). Even so, users processed each area faster and with fewer errors on the denser traditional pages. Grade: **weak**, because density was confounded. — [PDF](https://flatisbad.com/publications/Burmistrov-INTERACT15.pdf)
- NN/g 2017: the 3 page pairs with *no* signifier effect were low-density pages. Density moderates how much signifier strength matters. Grade: **weak-moderate**. — [NN/g](https://www.nngroup.com/articles/flat-ui-less-attention-cause-uncertainty/)

### Inferences
- Signifier strength matters more as density rises. A dense expert UI therefore needs *stronger* signifiers, not fewer.

### Gaps
- Tullis's display-density studies (1983 and later) and any study of padding against scroll and task time were not retrieved. Search ACM DL for "Tullis screen density" before citing.
- No study was found comparing expert performance in "compact" and "comfortable" density modes (for example Gmail, Office or IDEs).

## Low-contrast text and thin fonts

### Takeaway
WCAG contrast thresholds have an explicit vision-science rationale tied to age-related contrast-sensitivity loss. Direct performance evidence on thin system fonts is thin: one study found no reading-time penalty but did find eye-movement signs of higher load.

### Cited Findings
- WCAG SC 1.4.3 rationale: the 4.5:1 ratio compensates for contrast-sensitivity loss equivalent to about 20/40 acuity, typical around age 80. The 3:1 baseline comes from ISO-9241-3. Grade: **strong** as an accessibility standard; the derivation is reasoned rather than a single experiment. *[not re-fetched this session]* — [W3C Understanding 1.4.3](https://www.w3.org/WAI/WCAG21/Understanding/contrast-minimum.html)
- Burmistrov et al. (2015): Helvetica Neue Light, UltraLight and Condensed against Helvetica, Arial and Tahoma, with young readers. **No significant search-time difference** (p=0.215). Fixations were longer and saccades shorter (p=0.001), consistent with higher cognitive load. Grade: **weak**. — [PDF](https://flatisbad.com/publications/Burmistrov-INTERACT15.pdf)
- Older users perform worse with flat interfaces (Urbano et al. 2022, above). Grade: **moderate** on direction. — [RePEc](https://ideas.repec.org/a/taf/tbitxx/v41y2022i3p452-467.html)

### Gaps
- No controlled study was found on light-grey-on-white body text (for example #999 on #FFF) against WCAG-compliant text, measuring reading speed in older adults. This is a known gap, not proof of no effect.

## Header bars / client-side decorations and window management (tiled against overlapping)

### Takeaway
Old evidence says tiled windows beat overlapping windows for some tasks and users, not universally. No controlled study of header bars or client-side decorations against traditional title bars was found. Arguments there rest on Fitts's law (drag area) and consistency.

### Cited Findings
- **Bly & Rosenberg (1986), "A comparison of tiled and overlapping windows", CHI '86, pp.101–106** (Xerox). Overlapping windows were assumed to be better with little evidence. The experiment found tasks and users for which **tiled windows gave faster performance**; overlapping was favoured where tasks needed window manipulation. Grade: **moderate but dated** (1986 hardware, small n). *[abstract verified; details not retrieved]* — [researchr](https://researchr.org/publication/BlyR86), [abstract](https://www.springerprofessional.de/doi/abs/10.1145/22627.22356)
- **Kandogan & Shneiderman (1997), "Elastic Windows", CHI '97**: a hierarchical, tiled-like window organisation was faster than independent overlapping windows for multi-window task environments. Grade: **moderate, dated**. *[not verified this session]* — [CHI 97](https://chi1997.acm.org/proceedings/paper/ek.html)

### Inferences
- Tiling should be a first-class option, alongside overlapping windows rather than replacing them. A header bar that mixes controls into the drag area shrinks the drag target and makes "where can I grab this window?" uncertain. This is a signifier problem in the same family as the flat-design evidence. It is inferred, not measured.

### Gaps
- No empirical study was found on client-side decorations or header bars: drag-target errors, title visibility, or consistency across toolkits.
- No modern study was found of window switching (Alt-Tab against overview/Exposé against taskbar) with effect sizes.

## Consistency across applications

### Takeaway
Cognitive-science transfer studies from the 1980s show that consistent procedures transfer and speed learning. This is the theoretical basis for a single cross-app HIG. Grade: **moderate-strong**, though dated.

### Cited Findings
- **Polson, Muncher & Engelbeck (1986), "A test of a common elements theory of transfer", CHI '86**, and Kieras & Polson's cognitive complexity theory. Learning time for a new application falls with the number of shared production rules with an application already known. Grade: **moderate-strong**. *[not verified this session]* — [ACM DOI 10.1145/22627.22340](https://doi.org/10.1145/22627.22340)
- **Nielsen (ed.) (1989), *Coordinating User Interfaces for Consistency*** (Academic Press). An edited volume of chapters with case studies and arguments; mixed evidence quality. Grade: **moderate/opinion**. *[not verified this session]*

### Gaps
- No modern study was found on the measured cost of inconsistency between toolkits on one desktop (for example GTK4/libadwaita against Qt apps on Linux).

## Touch on laptops and desktops

### Takeaway
The case for touch rests on weak evidence. Biomechanical work finds that touching a vertical screen is tiring. The fair reading is that touch can be an occasional supplement on laptops; it is no reason to size the whole interface for fingers.

### Cited Findings
- **Intel (Daria Loi, 2012) laptop touch study: EXCLUDED by the project owner (2026-12-21).** Intel commissioned it, it used a simulated Windows 8 interface with short sessions, and it was reported only in the press. The method is judged flawed. Do not cite it in the survey or the HIG.
- **Bachynskyi et al. (2015), CHI '15** (MPI/Saarland): biomechanical simulation from motion capture across six touch surfaces, including laptops. Vertical and distant surfaces impose higher shoulder load, which treats "gorilla arm" as a real ergonomic cost. Grade: **moderate**. — [PDF](https://resources.mpi-inf.mpg.de/touchbiomechanics/CHI15Surfaces.pdf)
- Purdue (2017): mid-air arm fatigue work states "gorilla arm" is already an issue with vertical touchscreens. Grade: **weak** for laptops, since the study is about mid-air interaction. — [Purdue](https://engineering.purdue.edu/cdesign/wp/study-researches-gorilla-arm-fatigue-in-mid-air-computer-usage)
- **Hincapié-Ramos et al. (2014), "Consumed Endurance", CHI '14**: a metric for mid-air arm fatigue. Relevant by analogy only. *[not verified this session]* — [ACM DOI 10.1145/2556288.2557130](https://doi.org/10.1145/2556288.2557130)

### Inferences
- The correct HIG target: pointer-first density, with touch *tolerated* through hit-area padding that is invisible and does not change layout, plus touch-specific gestures. Do not use a finger-sized visual layout. Users do touch laptop screens when they can, so refusing touch entirely is not supported by the evidence.

### Gaps
- **No published Microsoft telemetry on the share of Windows 8/10 interactions made by touch on convertibles** was found. Claims in either direction are unsourced.
- No longitudinal (weeks-long) field study of touch use on laptops was found.
