<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Aesthetics and character: the case against flat design as boring, and for expressive, material desktop UI

Scope note: this file covers design values: character, delight, material and homogenisation. Signifier and task-time evidence is covered elsewhere, in `academic_evidence.md` and `counter_evidence.md`. Each finding carries an evidence-type tag: **[measured]** for empirical data, **[academic theory]**, **[expert opinion]** for named designers, critics and journalists, and **[crowd sentiment]** for forums, social media and fan sites. On aesthetics, informed opinion counts as evidence, so it is kept rather than discarded. Research date: 21 Dec 2026.

## 1. Academic work on aesthetics and emotion in interfaces

### Takeaway
A 30-year line of HCI research shows four things. Perceived beauty is judged within 50 to 500 ms. It colours later judgements of the whole system. It is a distinct dimension of product quality ("hedonic" quality, tied to identity and stimulation), not a garnish on usability. The appeal-maximising level of visual complexity and colourfulness is moderate and varies by population, which is not the same as "as little as possible". None of this research says flat equals optimal. If anything, it says a product with no visceral or identity appeal gives up a measurable dimension of quality.

### Cited Findings
- **Kurosu & Kashimura (1995)** found that perceived aesthetics of ATM layouts correlated with perceived ease of use in Japan. This is the origin study of the "aesthetic-usability effect" in HCI. [measured] — [Wikipedia summary](https://en.wikipedia.org/wiki/Aesthetic%E2%80%93usability_effect); [NN/g, Kate Moran](https://www.nngroup.com/articles/aesthetic-usability-effect/)
- **Tractinsky (CHI 1997)** replicated Kurosu & Kashimura in Israel, using the same 26 ATM layouts in three experiments "designed to test the robustness… to cultural and methodological bias". The correlation held. [measured] — [CHI 97 paper](https://chi1997.acm.org/proceedings/paper/nt.html)
- **Tractinsky, Katz & Ikar (2000), "What is beautiful is usable"**, *Interacting with Computers* 13(2):127–145. Participants actually used an ATM simulation. A MANCOVA showed that "the degree of system's aesthetics affected the post-use perceptions of both aesthetics and usability, whereas the degree of actual usability had no such effect." [measured] — [Aalto-hosted PDF](https://mycourses.aalto.fi/pluginfile.php/1645430/mod_folder/content/0/Tractinsky%20%282000%29.pdf); [OUP abstract](https://academic.oup.com/iwc/article-abstract/13/2/127/898608)
- NN/g's practitioner summary: users judge attractive products as more usable, and a pleasing design makes users more forgiving of *minor* usability problems but not of large ones. [expert opinion, drawing on measured work] — [NN/g, "The Aesthetic-Usability Effect", Kate Moran](https://www.nngroup.com/articles/aesthetic-usability-effect/). The article date is not shown in search results; it is commonly cited as 2017 but this is unverified.
- **Hassenzahl (2004), "The Interplay of Beauty, Goodness, and Usability in Interactive Products"**, *HCI* 19:319–349. The stimuli were four MP3-player *skins*. "Goodness" depended on perceived usability and hedonic attributes, with usability dominating after use. "Beauty" depended largely on *identification*, meaning how well the product communicates the user's values and identity to others, and stayed stable over time. [measured] — [Scilit record](https://scilit.com/publications/d6511a1f44e4a339d6bb8f48af3a275c); summarised at [Monk & Lelos, York](https://www-users.york.ac.uk/~am1/HOIT07MonkLelos.pdf). A partial replication exists; see the same York paper.
- **AttrakDiff** (Hassenzahl) is a 28-item semantic differential. It separates *pragmatic* quality (task) from *hedonic* quality, and splits hedonic quality into **stimulation** (novelty, interest) and **identification** (self-expression). [academic theory / instrument] — [MeasuringU](https://measuringu.com/?p=582); [Diefenbach dissertation](https://uko.opus.hbz-nrw.de/files/604/Diefenbach_Dissertation.pdf)
- **Norman, *Emotional Design* (2004, Basic Books).** Chapter 1 is "Attractive things work better". Three levels: *visceral* (immediate impact of appearance), *behavioural* (pleasure and effectiveness of use, "look and feel") and *reflective* (meaning, self-image, prestige). Norman argues positive affect broadens thinking and makes people more creative and tolerant of minor difficulties. [academic theory] — [jnd.org essay](https://jnd.org/emotional-design/); [NN/g book page](https://www.nngroup.com/books/emotional-design/); [Wikipedia](https://en.wikipedia.org/wiki/Emotional_Design)
- **Lindgaard et al. (2006), "Attention web designers: You have 50 milliseconds to make a good first impression!"**, *Behaviour & Information Technology* 25:115–126. Visual-appeal ratings at 50 ms correlated highly with ratings at 500 ms, so appeal is judged almost pre-attentively. [measured] — [T&F](https://tandfonline.com/doi/abs/10.1080/01449290500330448); [Nature news, 13 Jan 2006](https://www.nature.com/news/2006/060109/full/news060109-13.html). Caveat: Digital Trends notes this shows people *can* judge in 50 ms, not that they decide in 50 ms — [Digital Trends](https://www.digitaltrends.com/home/surfers-judge-web-pages-seen-for-only-50ms/)
- A Google follow-up using the same paradigm confirmed stable attractiveness judgements of website screenshots within 50 ms, and linked appeal to visual complexity and prototypicality. [measured] — [Google Research PDF (Tuch et al.)](https://research.google.com/pubs/archive/38315.pdf)
- **Reinecke et al. (CHI 2013), "Predicting users' first impressions of website aesthetics"**, used 450 websites and 548 volunteers. Computational models of colourfulness and visual complexity explained about half the variance in appeal after 500 ms exposure. Colourfulness "plays a role, but is not nearly as important as overall visual complexity". [measured] — [PDF](https://kgajos.seas.harvard.edu/papers/reinecke13aesthetics.pdf)
- **Reinecke & Gajos (CHI 2014), "Quantifying Visual Preferences Around the World"**, collected about 2.4 M ratings from about 40 k participants. The level of colourfulness and complexity at which appeal peaks "strongly varies across groups": higher education lowers preference for colourfulness, Russians preferred lower complexity, and Macedonians liked high colourfulness most. [measured] — [PDF](https://kgajos.seas.harvard.edu/papers/reinecke14visual.pdf)

### Inferences
- Hassenzahl's finding that beauty is driven by *identification* is the strongest academic support for the owner's position. Character and self-expression are a measurable axis of quality, and a UI built to be maximally neutral scores low on it by construction. A KaOS visual language should be designed to be identifiable: a user should recognise a KaOS screenshot at a glance, as people recognise BeOS's yellow tabs.
- The Reinecke results argue for **moderate, tunable** richness rather than maximal ornament. Appeal is an inverted-U over complexity and the peak shifts between populations. That supports theming and density or richness knobs (see section 5).
- The visceral level (Norman) and the 50 ms result (Lindgaard) say the first glance at a desktop is judged aesthetically before any task begins. A "boring" first impression is a real cost, not a matter of taste.

### Gaps
- I found no peer-reviewed study that directly measures "boredom" or "character" of flat versus skeuomorphic OS UIs. The academic base is general (websites, ATMs, MP3 skins), so applying it to OS chrome is inference.
- I did not retrieve academic work specifically on "delight" or playfulness in UI, for example Desmet's product-emotion work or the CHI "playful interaction" literature. Follow up if needed.
- Full texts were not read beyond abstracts and summaries. Sample sizes for the 1995, 1997 and 2000 studies are unverified here.

## 2. Homogenisation: flat design and "everything looks the same"

### Takeaway
There is measured evidence that mainstream web design converged after about 2010, with diversity peaking 2008–2010. Shared frameworks (Bootstrap and similar) are the measured driver rather than "flat" per se. There is also measured evidence that flattened, simplified logos lost brand recognition. Critics across branding and UI describe the same phenomenon as "blanding". Flat design is the visual vocabulary of the convergence: it gave everyone the same small set of primitives (solid fills, sans-serif, outline icons, rounded rectangles).

### Cited Findings
- **Goree, Doosti, Crandall & Su (CHI 2021), "Investigating the Homogenization of Web Design: A Mixed-Methods Approach."** The study used about 200 k images of 10 k sites (Russell 1000 corporate sites, via the Internet Archive). Visual distance between sites peaked **2008–2010 and decreased 2010–2016** across colour, layout and learned features. Average layout distance fell **>30 %**. Code similarity *fell* while shared-library use rose, and Bootstrap, FontAwesome and jQuery UI sites looked markedly more alike. The authors note familiarity can aid usability, but also suggest homogenisation signals "a few corporations have gained influence over what constitutes proper design". [measured] — [CHI paper PDF](https://vision.soic.indiana.edu/papers/websimilarity2021chi.pdf); [project page](https://vision.soic.indiana.edu/web-project); [Fast Company, "Science confirms it: websites really do all look the same"](https://www.fastcompany.com/90501691/science-confirms-it-web-sites-really-do-all-look-the-same)
- The timing matters for KaOS. The divergence peak (2008–2010) coincides with the late skeuomorphic and Aero era. Convergence tracks the 2010–2013 flat turn (Metro 2010–12, iOS 7 2013). This is my correlation, not the authors' causal claim. [inference from measured]
- **Logo flattening and recognition:** Distinctive BAT surveyed 750 UK consumers on old and new logos with brand names removed. Peugeot (lion reduced to its head), Warner Bros (flattened shield monogram) and Intel (swoosh removed) showed "a drop in brand recognition and attribution". Exact figures are only in chart images and fieldwork dates are not stated. [measured, trade research] — [Creative Bloq, Joe Foley, 21 Mar 2023](https://www.creativebloq.com/news/debranding-minimalist-logos)
- Burberry's 2018 sans-serif logo was called no different from "any other fashion sans-serif logo". Balenciaga, Berluti and Balmain went the same way, and Burberry later restored its knight emblem and a serif mark. [expert opinion] — [The Fashion Law, "Blanding"](https://www.thefashionlaw.com/blanding-what-is-it-how-did-we-get-here-and-what-does-it-mean-going-forward/); [Quartz, "Every brand logo looks the same now"](https://qz.com/quartzy/1507040/every-brand-logo-looks-the-same-now)
- A "serif redux" counter-trend: D&AD's awards commentary asks how type can "move on from blanding". [expert opinion] — [D&AD](https://www.dandad.org/insights/features/beyond-sans-serif-how-type-can-move-blanding-awards-insights); [Marketing Brew on PayPal, Oct 2024](https://www.marketingbrew.com/stories/2024/10/02/paypal-simple-brand-refreshes-blanding); [Base Design, "Blanding, or the Branding Paradox"](https://basedesign.com/opinions/blanding-branding-paradox)
- A dissent: some agency creative directors argue sans-serif is not itself blanding; the problem is sameness, not the typeface. [expert opinion] — [Barrett Media, Jul 2025](https://barrettmedia.com/2025/07/10/blanding-the-trend-thats-erasing-brand-identity/); [D&AD](https://www.dandad.org/insights/features/beyond-sans-serif-how-type-can-move-blanding-awards-insights)
- Nothing (the phone maker) explicitly positioned itself against "the monochromatic landscape of smartphones". [expert opinion] — [Design Milk](https://design-milk.com/nothing-says-something-about-the-monochromatic-landscape-of-smartphones/)
- Riccardo Mori (morrick.me) has long argued Apple's post-flat Mac UI reflects "iOS-first" thinking and "arbitrary design decisions that prioritise looks over function", e.g. Safari 15. This is a function critique, but it shows the Mac losing its own identity to iOS. [expert opinion] — [morrick.me, Safari 15 post](https://morrick.me/page/22); [site](https://morrick.me/en)
- After iOS 7, "the Mac and iOS drift in parallel worlds", ending a shared visual language. [expert / crowd opinion] — [Medium, "Why iOS7 was a bad move"](https://medium.com/apple-computer/56f5586c192e)

### Inferences
- Homogenisation is driven by *shared component kits with defaults*. A desktop OS ships the defaults for every app, so KaOS's toolkit defaults will decide whether KaOS apps look characterful or generic. Character must be *in the default widgets*, not left as an option apps can opt into.
- The brand-recognition data argues that distinctiveness is a functional asset (recognition and attribution), not only decoration. That helps justify character to sceptics.

### Gaps
- No measured study of *OS* or *app UI* homogenisation comparable to Goree et al. I found only web and logo studies.
- Exact Distinctive BAT figures not retrieved.

## 3. What made skeuomorphic and other expressive eras interesting

### Takeaway
The memorable eras share a few qualities. **Light and material** (Aqua's lickable gel, Aero glass). **A signature identity element** (BeOS yellow tabs). **Optimism and a sense of a future** (Frutiger Aero). **Craft visible at the pixel level** (Iconfactory and Mantia icons). **User authorship** (Winamp skins, Kaleidoscope). The 2020s nostalgia is about mood and character more than usability. Practitioners compare skeuomorphism to classic cars: beautiful, crafted and of a period.

### Cited Findings
- **Aqua (Macworld, Jan 2000).** Jobs: "We made the buttons on the screen look so good you'll want to lick them" (attributed to *Fortune*, 24 Jan 2000; the original was not retrieved, so wording is secondary-sourced). [expert opinion] — [AZ Quotes](https://www.azquotes.com/quote/147188); [Think Marketing](https://thinkmarketingmagazine.com/steve-jobs-best-quotes-ever/). Aqua was described as "a huge leap over the classic MacOS' Platinum appearance, and far richer than anything on Windows at the time". [expert opinion] — [512 Pixels / Pixel Envy, "Aqua turns 20"](https://pxlnv.com/linklog/aqua-turns-20/)
- **Neven Mrgan** (Panic designer) compares skeuomorphism to 1940s and 1950s classic cars, in the documentary *App: The Human Story* (2015 clip). Gruber: "So true." [expert opinion] — [Daring Fireball, 5 Jun 2025](https://daringfireball.net/linked/2025/06/05/neven-mrgan-on-why-skeuomorphism-is-like-a-classic-car); [original clip](https://appdocumentary.com/2015/01/08/neven-mrgan-on-why-skeuomorphism-is-like-a-classic-car/)
- **Sebastiaan de With / Lux, "Physicality: the new age of UI" (3 Jun 2025)** gives a three-era model:
  - *Shaded Age* (iOS 1–6) used gradients, shadows and textures to make an unfamiliar medium approachable. "Skeuomorphic" was a misnomer: these were surface treatments that never "behaved like the object" they mimicked.
  - *Flat Age* (iOS 7) signalled interactivity with "blue text on a white background", and depth was the real loss.
  - *Age of Physicality* uses materials that "respond dynamically to light, and cast shadows", e.g. the Dynamic Island behaving like liquid.
  - He proposes "Living Glass": controls that pick up HDR highlights, cast caustics ("casting light, not shadow"), take colour from their surroundings, and shift warm when elevated and cool in the background.
  
  He argues this would make flat interfaces feel "lifeless by comparison". [expert opinion] — [lux.camera](https://www.lux.camera/physicality-the-new-age-of-ui/). De With joined Apple's HI design team in Jan 2026 — [Daring Fireball, 11 Mar 2026](https://daringfireball.net/linked/2026/03/11/de-with-apple-design-team)
- **BeOS.** Launch press praised its "clean and uncluttered interface" and "cute and uncomplicated" icons. The yellow tab "immediately sets BeOS apart from all the grays and blues of other operating systems", and HN calls the tabs "the signature look". A 2020 commentator argues Platinum and BeOS/Haiku "aged remarkably well" compared with XP and early OS X. [expert + crowd opinion] — [LowEndMac, "User interface: Mac vs BeOS" (2001)](https://lowendmac.com/2001/user-interface-mac-vs-beos/); [How-To Geek, "What was BeOS and why did people love it"](https://www.howtogeek.com/696193/what-was-beos-and-why-did-people-love-it/amp/); [Michael Tsai, "25 years ago: BeOS" (30 Oct 2020)](https://mjtsai.com/blog/2020/10/30/25-years-ago-beos); [OSNews, "What makes BeOS and Haiku unique"](https://www.osnews.com/story/30907/what-makes-beos-and-haiku-unique/)
- **Haiku** is praised for modernising (Noto Sans, "subtle yellow gradients") "but also kept it true to its roots". Fans resist losing the yellow tabs. [crowd sentiment] — [Haiku forum](https://discuss.haiku-os.org/t/post-r1-ideas-from-others-systems/584); [HN](https://news.ycombinator.com/item?id=50832087)
- **Frutiger Aero** (about 2004–2013) was named retrospectively in 2017 by Sofi Xian/Lee of the Consumer Aesthetics Research Institute (CARI), and went viral with Gen Z around 2022–2023. CARI co-founder Evan Collins coined "Y2K aesthetic" (research from 2014). [expert documentation] — [CARI: Frutiger Aero](https://cari.institute/aesthetics/frutiger-aero); [CARI: Y2K](https://cari.institute/aesthetics/y2k-aesthetic); [Wikipedia](https://en.wikipedia.org/wiki/Frutiger_Aero); [It's Nice That on CARI](https://www.itsnicethat.com/features/the-consumer-aesthetics-research-institute-spotlight-creative-industry-121125); [Frutiger Aero Archive history](https://frutigeraeroarchive.org/history.html)
- Why Frutiger Aero is missed (commentary, not empirical):
  - nostalgia for a "future that never came";
  - optimism as an escape from "permacrisis";
  - a "deeply sensory" aesthetic that "evokes a sense of control over technology";
  - nature imagery (water, bubbles, sky, grass).
  
  Sceptics call it the standard 20-year nostalgia cycle. [crowd sentiment / journalism] — [Dazed](https://dazeddigital.com/life-culture/article/58103/1/what-is-frutiger-aero-aesthetic-tiktok-msn-messenger-windows-vista-noughties); [Creative Bloq, "Why Gen Z is infatuated…"](https://creativebloq.com/news/frutiger-aero-aesthetic-resurgance); [Substack, "The Future We Were Promised"](https://oneinalillian1.substack.com/p/the-future-we-were-promised); [DEV, "Frutiger Aero and the future that never came"](https://dev.to/bordercansado/frutiger-aero-and-the-future-that-never-came-ppg)
- **Winamp skins.** About 65,000 skins are preserved (Jordan Eldredge's Winamp Skin Museum, built on Jason Scott's Internet Archive collection, 2018–2020). The Archive calls them "artistic re-imaginings… that allowed all sorts of neat creative works on what could have been a basic media player". Eldredge credits the "many artists who… forged an iconic moment in internet art history". [expert + crowd] — [Internet Archive blog, 2 Oct 2018](https://blog.archive.org/2018/10/02/dont-click-on-the-llama/); [Gizmodo](https://gizmodo.com/the-winamp-skin-museum-is-x-tremely-gnarly-1844958728); [PC Gamer](https://www.pcgamer.com/heres-an-interactive-archive-of-65000-winamp-skins-for-you-to-browse-forever)
- **Kaleidoscope** (Arlo Rose and Greg Landweber, System 7/Mac OS 8 era, development ended about 2001). It produced "thousands" of schemes (about 4,000 archived), versus a handful of Apple Appearance Manager themes. Apple beta-tested three Mac OS 8 themes (Hi-Tech, Drawing Board, Gizmo), and Jobs reportedly killed theme support "to force a consistent user interface". In 2025 Damien Erambert's Mac Themes Garden archived about 4,000 schemes "celebrating the customization and expressiveness it enabled". [documentation + expert] — [Wikipedia: Kaleidoscope](https://en.wikipedia.org/wiki/Kaleidoscope_(software)); [Wikipedia: Appearance Manager](https://en.wikipedia.org/wiki/Appearance_Manager); [9to5Mac, 18 May 2025](https://9to5mac.com/2025/05/18/mac-themes-garden-kaleidoscope-archive/); [Michael Tsai, 9 May 2025](https://mjtsai.com/blog/2025/05/09/mac-themes-garden); [LowEndMac, 2001](https://lowendmac.com/2001/change-your-classic-macs-appearance-with-kaleidoscope-and-custom-icons/)
- **iOS 7 reaction (2013).** Yahoo reported that "nobody in the design-geek set really likes it", calling it "ugly", "harsh" and "blinding". Susan Kare, however, called the icons "a good direction". A 14-year Apple UI veteran called flat "a fad". [expert opinion] — [Yahoo News](https://news.yahoo.com/designers-think-apples-flat-ios-look-ugly-harsh-145334967.html); [Computerworld](https://www.computerworld.com/article/1534897/usability-not-flat-design-key-to-monday-s-ios-refresh.html); [TNW, 25 Jun 2013](https://thenextweb.com/news/ios-7-apples-new-design-is-no-longer-about-making-it-work-and-thats-too-bad)
- **Louie Mantia** (ex-Iconfactory, Apple, Parakeet) is a key figure in Mac icon craft. His Overtime podcast (2017) covered "bringing fun back to app icons", and his essays on the Iconfactory and Apple are at lmnt.me. [expert opinion; specific quotes not retrieved] — [Overtime ep. 22](https://dribbble.com/overtime/2017/09/26/episode-22-louie-mantia); [lmnt.me: Iconfactory](https://lmnt.me/blog/iconfactory.html); [MacStories interview, 2009](https://www.macstories.net/stories/louie-mantia-interview/)

### Inferences
- The recurring qualities that made eras memorable, which can serve as KaOS principles:
  1. **Light** that behaves consistently (specular highlights, glows).
  2. **Material** with a believable physics rather than borrowed textures.
  3. **One or two signature elements** that make the OS instantly recognisable (BeOS tabs, Aqua pinstripes and gel, the Aero glass taskbar).
  4. **Mood/optimism**, especially colour and nature imagery in Frutiger Aero.
  5. **Visible craft** in icons at every size.
  6. **User authorship** (skins and schemes).
- De With's distinction between *imitating material appearance* (leather, felt) and *simulating material behaviour* (light, refraction, response) is the key conceptual move for KaOS. It gives richness without the "fake leather" kitsch.
- BeOS is a natural precedent for KaOS's own identity. Its charm came from a single bold, slightly odd signature element over an otherwise restrained, legible base, not from rich textures.

### Gaps
- Not researched in depth: Windows XP Luna, Vista/7 Aero specifics, NeXTSTEP's greyscale bevel aesthetic, Kai's Power Tools/Bryce (Kai Krause's organic UIs), video-game UI, and the iPhone OS 1–6 bundled apps (Notes' leather, Game Center felt). No sourced findings retrieved; the next pass should consult Marcin Wichary's GUIdebook and Toastytech.
- No primary Fortune text for the "lick" quote.
- Riccardo Mori's specific flat-design essays were not retrieved.

## 4. Contemporary reactions and revivals

### Takeaway
Revivals since 2019 show a strong appetite for richness after a decade of flat. The ones treated as gimmicks were **surface fashions without a reason or system**: neumorphism (failed on contrast and consistency within about a year) and, for many critics, Liquid Glass's first release (pretty but "no answer to the question of why"). The ones praised as interesting have **a point of view and a coherent world**: Nothing/Teenage Engineering, Playdate and Poolsuite, SerenityOS and Haiku. They are deliberate, opinionated, often playful, and hardware or brand-integrated.

### Cited Findings
- **Neumorphism (2019–2020).** The term was coined by Jason Kelley and popularised by Michal Malewicz (UX Collective, "Neumorphism in user interfaces"), who "immediately laid bare its flaws". It failed on accessibility (low contrast), on unclear clickability because effects applied inconsistently to clickable and non-clickable elements, on poor fit with platform components, and on hype amplifying its faults. Designer uptake had "quickly declined by 2021". [expert opinion] — [Built In](https://builtin.com/design-ux/neumorphism-accessibility); [Webflow, "rise and fall"](https://webflow.com/blog/neumorphism); [UX Planet](https://uxplanet.org/the-rise-and-fall-of-neumorphism-613795fc6f8d); [Wikipedia](https://en.wikipedia.org/wiki/Neumorphism). The successor "claymorphism" (2022) was treated as another micro-trend — [Smashing Magazine, Mar 2022](https://smashingmagazine.com/2022/03/claymorphism-css-ui-design-trend/)
- **Liquid Glass (WWDC, June 2025).**
  - Northeastern's Paolo Ciuccarelli said Apple's flat design "had become a bit stale" after 10+ years, and called the experiment a positive sign. [expert opinion] — [Northeastern News, 9 Oct 2025](https://news.northeastern.edu/2025/10/09/liquid-glass-texture-flat-design-apple-tech)
  - Users defended it as "new dimension to the boring, flat UI we've been stuck with since iOS 7". [crowd] — [MacRumors forum](https://forums.macrumors.com/threads/apple-shares-liquid-glass-design-gallery.2470647/page-2)
  - Critiques:
    - "No answer to the question of why… what's missing is conviction" — [UX Collective](https://uxdesign.cc/liquid-glass-fragile-ux-and-why-i-wanted-2-weeks-before-writing-about-it-5dccafb5c28f)
    - "a sorry version of Aero Glass", "trying too hard to be realistic" — [Windows Central](https://windowscentral.com/apple/apple-liquid-glass-wwdc-sorry-imitation-of-windows-vista-aero)
    - "far worse than I first thought" — [TechRadar on macOS 26](https://www.techradar.com/computing/i-was-wrong-about-macos-26-its-design-is-far-worse-than-i-first-thought)
    - "way too loud and bright" — [Tom's Guide](https://www.tomsguide.com/phones/iphones/ios-26s-biggest-selling-point-is-the-one-thing-i-dislike-the-most)
    - a cultural-problems-at-Apple reading — [RTÉ Brainstorm, Jan 2026](https://rte.ie/brainstorm/2026/0130/1555904-liquid-glass-apple-design-user-experience-ux-problems-issues/)
  - Apple reduced transparency in betas.
  - Defence: "Apple's most tactile digital future yet" — [UX Collective](https://uxdesign.cc/liquid-glass-isnt-a-design-failure-it-is-apple-s-most-tactile-digital-future-yet-091abade02b3)
  - Gruber holds that transparency suits windowed macOS poorly — [Daring Fireball](https://daringfireball.net/linked/2026/03/11/de-with-apple-design-team). [expert opinion]
- **Nothing + Teenage Engineering.** The Phone (1) took "a different design direction to 99 per cent of its competitors", with 8-bit ringtones evoking TE Pocket Operators. "The aesthetic is really driven by the engineering" (Chris Weightman). Creative Bloq: "finally, an Android phone that looks good", "breaks the mould". A TechRadar sceptic turned believer called the Phone (4a) Pro "just flat out fun", with customisation that feels "trivial yet joyful". Dissent: a blog called the TE tie-in a gimmick, and TechRadar felt it didn't match the "whole new direction" hype. [expert opinion] — [Wallpaper*](https://wallpaper.com/technology/nothing-phone-1-review); [Dezeen, Aug 2022](https://www.dezeen.com/2022/08/19/nothing-phone-1-design/); [Creative Bloq review](https://www.creativebloq.com/reviews/nothing-phone-1); [TechRadar](https://www.techradar.com/phones/nothing-phones/just-flat-out-fun-i-was-a-nothing-design-skeptic-but-3-things-i-found-when-reviewing-the-phone-4a-pro-turned-me-into-a-believer); [Creative Bloq, "designs its phones like logos"](https://www.creativebloq.com/design/product-design/why-nothing-designs-its-phones-like-logos); [Dom Alhambra (dissent)](https://world.hey.com/domalhambra/technological-wheel-spinning-9587ab78); [London Design Festival, "How to bring the fun back to technology"](https://londondesignfestival.com/stories/how-to-bring-the-fun-back-to-technology/)
- **Playdate (Panic, 2022).** Its 1-bit UI was called "exceptionally good… full of charming visual cues", "whimsy", "playful, creative feel". Custom sounds play when the crank is docked and undocked. Critics: price, an unlit screen, the crank as novelty. [expert opinion] — [Kelleher Bros](https://kelleherbros.squarespace.com/blog/2024/7/30/playdate-review); [Wireframe, "how the Playdate injects whimsy"](https://wireframe.raspberrypi.com/articles/dont-panic-how-the-playdate-injects-a-bit-of-whimsy-into-handheld-gaming); [Input](https://www.inverse.com/input/reviews/playdate-review-crank-fun-quirkly-lovable-handheld); [Engadget](https://www.engadget.com/playdate-review-indie-games-crank-170054294.html); [NPR, Apr 2022](https://www.npr.org/2022/04/18/1093100893/playdate-review)
- **Poolsuite (formerly Poolside FM, 2019–).** Designer Niek Dekker named Mac OS 9 as the main inspiration, plus early Windows and Xerox, with "extra effort into typography and pixel rendering", and set the goal of going "beyond simple nostalgia". [expert opinion] — [TNW, 26 Jul 2019](https://thenextweb.com/news/retro-os-mac-windows-music-poolside); [Communication Arts](https://www.commarts.com/webpicks/poolside-fm); [Boing Boing, Oct 2021](https://boingboing.net/2021/10/28/poolsuite-conjures-the-perfect-1990s-desktop-environment.html/amp). The Mac OS 9 UI Kit and "Macostalgia" reimaginings of modern apps in OS 9 style (Dec 2021) show the same appetite — [Michael Tsai](https://mjtsai.com/blog/2021/12/23/macostalgia/); [MacRumors](https://www.macrumors.com/2021/12/24/mac-apps-reimagined-in-mac-os-9)
- "Using the old Mac OS is pure zen" — [Fast Company](https://www.fastcompany.com/90170255/using-the-old-mac-os-is-pure-zen) [expert opinion]
- **SerenityOS** is "a love letter to '90s user interfaces", a classic mouse-and-keyboard system drawing on Windows, Mac OS and NeXT, with no attempt at touchscreen support. It has a unified style and a "flexible theming system" with custom bitmap and vector fonts. [documentation / journalism] — [Liliputing, Aug 2021](https://liliputing.com/2021/08/serenityos-offers-a-unix-like-experience-with-90s-computing-vibes.html); [README](https://cdn.jsdelivr.net/gh/SerenityOS/serenity@master/README.md); [Wikipedia](https://wikipedia.com/wiki/SerenityOS)

### Inferences
- **Gimmick versus interesting**: the failures (neumorphism, early Liquid Glass) applied an effect *uniformly and for its own sake* and cost contrast. The successes have a coherent world-model (Playdate's 1-bit plus crank, Nothing's dot-matrix and transparency, SerenityOS's '90s chrome), sound and motion to match, and humour. KaOS should design a *world* (material, light, sound, motion, type, icons as one system), not apply an effect.
- Liquid Glass is evidence that even Apple judged flat had become dull. It is also a warning that richness without conviction or legibility discipline gets read as a gimmick.
- SerenityOS is a precedent for a hobby OS winning affection mainly through committed aesthetic identity and refusing touch affordances, which aligns with KaOS's anti-tabletisation mission.

### Gaps
- No sourced findings on Chicago95, ToaruOS, macOS Aqua-revival themes (e.g. GNOME/KDE Aqua themes), The Iconfactory's or Panic's app craft specifically (beyond Mrgan and Playdate), or Teenage Engineering's own OP-1 UI. Worth a dedicated pass.
- Malewicz's original neumorphism article was not read first-hand.

## 5. Getting richness without harming legibility or density; theming as a source of interest

### Takeaway
The evidence and expert opinion converge on a few rules:
- Richness is safest when materials **carry meaning**: depth means layering, light means focus or elevation, and warm versus cool means near versus far (de With).
- Contrast is non-negotiable; neumorphism died on it.
- Complexity should sit near the middle of the inverted-U and be **tunable**, because preferences vary by population (Reinecke & Gajos).
- **User theming** is one of the richest sources of interest in desktop history: thousands of Kaleidoscope schemes and about 65 k Winamp skins, against a handful of first-party themes.

### Cited Findings
- De With proposes mapping material to meaning: elevated controls warmer, background cooler for depth; light reflected from content as HDR highlights; caustics instead of drop-shadows. [expert opinion] — [lux.camera](https://www.lux.camera/physicality-the-new-age-of-ui/)
- Neumorphism's failure modes were low contrast and effects applied indiscriminately to clickable and non-clickable elements. Richness must be differential (applied to things that mean something), not ambient. [expert opinion] — [Built In](https://builtin.com/design-ux/neumorphism-accessibility)
- Liquid Glass betas had to cut transparency for notification legibility, and critics see translucent layers as poorly suited to dense, windowed desktops. [expert opinion] — [Northeastern News](https://news.northeastern.edu/2025/10/09/liquid-glass-texture-flat-design-apple-tech); [Daring Fireball](https://daringfireball.net/linked/2026/03/11/de-with-apple-design-team)
- Appeal peaks at different complexity and colourfulness levels across demographics. [measured] — [Reinecke & Gajos 2014](https://kgajos.seas.harvard.edu/papers/reinecke14visual.pdf)
- Personality via **sound and haptic or mechanical detail**: Playdate's crank sounds and Nothing's 8-bit ringtones are singled out by reviewers as delightful. [expert opinion] — [Input](https://www.inverse.com/input/reviews/playdate-review-crank-fun-quirkly-lovable-handheld); [Wallpaper*](https://wallpaper.com/technology/nothing-phone-1-review)
- Customisation as joy: Nothing's customisation "feel[s] trivial yet joyful". [expert opinion] — [TechRadar](https://www.techradar.com/phones/nothing-phones/just-flat-out-fun-i-was-a-nothing-design-skeptic-but-3-things-i-found-when-reviewing-the-phone-4a-pro-turned-me-into-a-believer)
- **Kaleidoscope versus Appearance Manager:**
  - a third-party engine produced thousands of schemes;
  - Apple shipped Platinum only, and its three beta themes never shipped;
  - Jobs reportedly removed theming to force consistency;
  - an announced importer for Kaleidoscope schemes never shipped.
  
  [documentation] — [Wikipedia: Kaleidoscope](https://en.wikipedia.org/wiki/Kaleidoscope_(software)); [Wikipedia: Appearance Manager](https://en.wikipedia.org/wiki/Appearance_Manager); [ATPM, "GUI Junkie"](https://www.atpm.com/6.08/gui-junkie.shtml)
- Hassenzahl's beauty-as-identification result was obtained *on skins*: skins are an established vehicle for hedonic, identity value. [measured] — [Scilit](https://scilit.com/publications/d6511a1f44e4a339d6bb8f48af3a275c)
- SerenityOS ships theming as a first-class feature alongside a unified default style. [documentation] — [README](https://cdn.jsdelivr.net/gh/SerenityOS/serenity@master/README.md)

### Inferences
- Proposed KaOS rule set:
  1. A strong, opinionated **default** with signature elements, since defaults drive homogeneity or character (Goree).
  2. **Semantic materials**, where every effect encodes layer, focus, state or ownership.
  3. A **contrast floor** that no theme may breach, which protects legibility while allowing ornament.
  4. **Richness is spent on chrome edges, icons, cursors, sounds and motion**, not on content areas, which preserves density.
  5. A **theme engine as a first-class API** (Kaleidoscope- or Winamp-level), with the default and contrast floor enforced by the toolkit, so users supply variety without breaking apps.
- Kaleidoscope's history shows the tension: Apple chose consistency over expressiveness. KaOS can have both by making the *structure* (metrics, hit targets, contrast) fixed and the *surface* (material, colour, sound, icon set) themable.

### Gaps
- WindowBlinds (Stardock) history and reception not retrieved.
- No measured data on whether theming increases satisfaction or attachment on desktops specifically.

## 6. What the expressive eras got wrong aesthetically

### Takeaway
The failures were:
- **Kitsch and literalism**: materials that looked like objects but didn't behave like them.
- **Inconsistency**: patched-together looks, mixed metaphors.
- **Overload**: too much yellow, gloss everywhere, "unattractive" skins.
- **Rapid dating**: trend effects such as neumorphism, and Aero gloss read as period pieces.

The lasting expressive systems (Platinum, BeOS) are restrained bases with one or two bold signatures.

### Cited Findings
- De With: early-iOS "skeuomorphism" was surface lacquer that never "behaved like the object it mimicked", which explains why it read as fake. [expert opinion] — [lux.camera](https://www.lux.camera/physicality-the-new-age-of-ui/)
- Late Aqua "suffers from too many inconsistencies" (mixed brushed metal, pinstripes, unified styles). Aqua's grey gradients were "quite pleasing". [crowd sentiment] — [OSNews, "Destroying Apple's legacy or saving it"](https://www.osnews.com/story/28834/destroying-apples-legacy-or-saving-it/); [OSNews, "The Apple goes mushy"](https://www.osnews.com/story/29318/The_Apple_goes_mushy_OS_X_s_inter)
- BeOS critique: "somewhat patched together", lacking "years of minor refining". Yellow can be "overwhelming", "overdone and far too distracting". [expert + crowd] — [LowEndMac](https://lowendmac.com/2001/user-interface-mac-vs-beos/); [Haiku forum](https://discuss.haiku-os.org/t/post-r1-ideas-from-others-systems/584)
- Platinum and BeOS/Haiku "aged remarkably well" versus XP and early OS X. The restrained styles dated least and the glossy ones most. [expert opinion] — [Michael Tsai, 2020](https://mjtsai.com/blog/2020/10/30/25-years-ago-beos)
- The Winamp Skin Museum shows "quite clearly how unattractive most skins ultimately were": unconstrained user expression produces much kitsch. [expert opinion] — [PC Gamer](https://www.pcgamer.com/heres-an-interactive-archive-of-65000-winamp-skins-for-you-to-browse-forever)
- Liquid Glass critics say it is "trying too hard to be realistic" and "too loud and bright". [expert opinion] — [Windows Central](https://windowscentral.com/apple/apple-liquid-glass-wwdc-sorry-imitation-of-windows-vista-aero); [Tom's Guide](https://www.tomsguide.com/phones/iphones/ios-26s-biggest-selling-point-is-the-one-thing-i-dislike-the-most)
- Neumorphism: "sacrificed function for form" and hype exposed its faults "in a flash". [expert opinion] — [Webflow](https://webflow.com/blog/neumorphism)
- Frutiger Aero sceptics read the revival as a 20-year nostalgia cycle, a warning that period effects date. [crowd / journalism] — [Creative Bloq](https://creativebloq.com/news/frutiger-aero-aesthetic-resurgance)

### Inferences
- What KaOS should avoid:
  - literal textures with no behavioural truth (leather, felt, torn paper);
  - effects applied everywhere rather than semantically;
  - a single global gloss that dates as a period piece;
  - mixing several material metaphors in one system;
  - letting the signature colour dominate content areas (BeOS's yellow is loved on tabs and disliked in bulk).
- Durable expressive character seems to come from: restrained, legible structure; one or two unmistakable signatures; craft in icons and type; light and material that behave consistently; and room for the user to make it theirs.
- Candidate directions for the 12 prototypes, as a seed only:
  1. BeOS-descended signature tabs with modern light;
  2. "Living Glass" desktop with semantic warm/cool depth;
  3. Platinum-precise bevel with rich icons;
  4. Frutiger-optimistic (nature, sky, water) with high contrast;
  5. Teenage Engineering/Nothing industrial (dot-matrix, monochrome plus one accent, mechanical sound);
  6. 1-bit Playdate-like whimsy;
  7. NeXT greyscale sculpted;
  8. Y2K chrome and translucent plastic (iMac G3);
  9. Kai-style organic tool UI;
  10. game-HUD-inspired;
  11. print and editorial (serif, ink, paper behaviour rather than paper texture);
  12. a skinnable "Winamp/Kaleidoscope-first" base.
  
  These are my synthesis, not sourced.

### Gaps
- No systematic or measured study of how quickly UI styles "date". The claim rests on expert opinion.
- Vista Aero's aesthetic criticisms (glare, busy-ness) and Windows XP Luna's "Fisher-Price" critique were not retrieved with sources in this pass, though both are well-known.
