<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Classic (pre-2012) Desktop HIG Canon: what the guides prescribed

Scope: 1984–2011 desktop guidelines (Apple 1987/1992/Aqua, IBM CUA, Microsoft Win95→Win7, GNOME 2, KDE, NeXT/BeOS/RISC OS/Amiga, Java L&F, Motif). The source versions are noted for each rule. Source quality: the Microsoft Win7 UX Guide (still on Microsoft Learn) and the GNOME 2.2.1 HIG book (archived mirror) were read in full. Apple 1992 principles were read partly, from the 1996/98 Apple Developer CD HTML. Most other material comes from secondary sources. web.archive.org could not be fetched from this environment, and the 2008 Apple HIG PDF was over the fetch size limit.

---

## 1. Apple: 1987 *Human Interface Guidelines: The Apple Desktop Interface*, 1992 *Macintosh HIG*, Aqua HIG (2001–2011)

### Takeaway
Apple's canon is a principle-first document: 11 named principles in 1992, kept with small changes in the Aqua-era HIG. A Toolbox made compliance the cheapest path, and Apple evangelists enforced it. The principles that matter most for KaOS are **perceived stability** (dim unavailable actions, don't remove them), **modelessness**, **see-and-point** and **user control**. All of them are explicitly WIMP- and pointer-centric.

### Cited Findings
- The 1992 *Macintosh HIG* Chapter 1 "Human Interface Principles" lists these principles in this order: Metaphors, Direct Manipulation, See-and-Point, Consistency, WYSIWYG, User Control, Feedback and Dialog, Forgiveness, Perceived Stability, Aesthetic Integrity, Modelessness, then "Additional Issues" (Knowledge of Your Audience, Accessibility). — [Apple Developer CD 1998 copy of Mac HIG, ch.1 TOC](https://discmaster.textfiles.com/file/32775/Dev.CD%20Jun%2098%20RL2.toast/Technical%20Documentation/Technical%20Publications/mac/HIGuidelines/HIGuidelines-15.html?html=true)
- The guide admits that principles conflict and must be traded off: "You'll undoubtedly find out that you can't design in accordance with all of the principles all of the time… you'll have to make a decision based on which principle or set of principles is most important." — [Mac HIG 1992, ch.1 intro](https://discmaster.textfiles.com/file/32775/Dev.CD%20Jun%2098%20RL2.toast/Technical%20Documentation/Technical%20Publications/mac/HIGuidelines/HIGuidelines-16.html?html=true)
- **Perceived Stability (1992):** "The Macintosh interface is designed to provide a computer environment that is understandable, familiar, and predictable." The desktop is "a two-dimensional space on which objects are placed", and the consistent menu bar and window border reinforce stability. "It is the perception of stability that you want to preserve, not stability in any strict physical sense." "Even when particular actions are unavailable, they are not eliminated from a display but are merely dimmed." — [Mac HIG 1992, Perceived Stability](https://discmaster.textfiles.com/file/32775/Dev.CD%20Jun%2098%20RL2.toast/Technical%20Documentation/Technical%20Publications/mac/HIGuidelines/HIGuidelines-25.html?html=true)
- **Modelessness (1992):** "try to create modeless features that allow people to do whatever they want when they want to"; "a mode typically restricts the operations that the user can perform while it is in effect"; "preserve the user's ability to be in control of the task and the order of operations." Acceptable modes are long-term modes, spring-loaded (short-term) modes and alert modes. A mode must have a clear visual indicator near the affected object. — [Mac HIG 1992, Modelessness](https://discmaster.textfiles.com/file/32775/Dev.CD%20Jun%2098%20RL2.toast/Technical%20Documentation/Technical%20Publications/mac/HIGuidelines/HIGuidelines-27.html?html=true)
- **History and enforcement (1987):** Apple published *Human Interface Guidelines: The Apple Desktop Interface* in 1987. Evangelists such as Bruce Tognazzini used it to persuade developers to build "the Macintosh way". A Toolbox made compliance easy, so violating a guideline required "extra programming". Winograd credits the HIG's cross-application consistency (standard menu names, a universal clipboard, standard dialogs and window management) as a "critical" but "subtle" reason for the Mac's success: a user who knew a few Mac apps could approach a new one with confidence. "The correspondence of look and behavior is the key to a working design language." — [Winograd, *Bringing Design to Software* (1996), Apple HIG profile](https://hci.stanford.edu/publications/bds/4p-guidelines.html)
- **Criticism in its time:** there was early debate over cut/paste versus dedicated move/copy keys, and some argued the Mac chose "a less functional alternative". The WIMP model was "tied to the hardware and systems tradeoffs that prevailed in the 1980s". — [Winograd 1996](https://hci.stanford.edu/publications/bds/4p-guidelines.html). Gentner and Nielsen's "Anti-Mac Interface" (1996) systematically asked what would follow from violating each Mac principle. — [NN/g, Anti-Mac](https://www.nngroup.com/articles/anti-mac-interface)
- **Mac OS 8 HIG (1997–99) layout numbers:** leave 12 px between horizontally placed push buttons and 12 px between a push button and the dialog edge. Standard push-button height is 20 px. Clickable items need a minimum of 4 px between them. If the default choice is "Cancel", the default button sits on the left. These are Mac OS 8 values, not Aqua values. — [Mac OS 8 HIG "Control Layout Guidelines", Apple Dev CD 1999](https://discmaster.textfiles.com/file/31888/Apple%20Developer%20CD%20Series%20Reference%20Library%20(Apple,%20Inc.)%20(September%201999)(Disk%202).iso/Technical%20Publications/mac/HIGOS8Guide/thig-52.html?html=true) (from search-result summary; page not fetched directly)
- **Aqua-era layout conventions** (as summarised by a third party for modern macOS, in points; these descend from the Aqua HIG): 20 pt margins on the left, right and bottom; 14 pt below the title bar; at least 6 pt between stacked regular controls; 12 pt above and below separators; at least 16 pt of padding inside group boxes; 12 pt between the bottom controls and the button row. Help button at bottom left. The OK/default button sits to the right of Cancel, is at least as wide, and is triggered by Return. Section labels are right-aligned with right-aligned colons and the controls left-aligned, so the layout is "center-equalized". Controls in a row are first-baseline aligned. — [Mario Guzman, macOS Layout Guidelines](https://marioaguzman.github.io/design/layoutguidelines) (secondary source; not an Apple document)
- Apple HIG editions exist as dated PDFs: the 2002 *Aqua Human Interface Guidelines* (Ch.7 Controls → Push Buttons; Ch.8 Layout Guidelines) and the 2008-06-09 *Apple Human Interface Guidelines* (© 1992, 2001–2003, 2008). — [2002 Aqua HIG PDF (Daring Fireball mirror)](https://daringfireball.net/misc/2026/07/2002%20Aqua%20Human%20Interface%20Guidelines.pdf); [2008 HIG PDF](https://acko.net/files/zoomer/apple-hig-2008.pdf); [1987 HIG PDF](https://andymatuschak.org/files/papers/Apple%20Human%20Interface%20Guidelines%201987.pdf); [1992 HIG PDF](https://www.vintageapple.org/macprogramming/pdf/Macintosh_Human_Interface_Guidelines_1992.pdf)
- **Menu bar at the screen top (Fitts's law):** Tognazzini argues that Mac menu acquisition "should be approximately five times faster than Windows menu acquisition" because the screen-edge bar has effectively infinite height. — [Coding Horror quoting AskTog](https://blog.codinghorror.com/fitts-law-and-infinite-width/); [AskTog, "A Quiz Designed to Give You Fitts"](https://asktog.com/columns/022DesignedToGiveFitts.html). Counterpoint: a 1999 AskTog reader disliked the always-present global bar for reasons other than speed. — [AskTog reader mail 1999-04](https://asktog.com/readerMail/1999-04ReaderMail.html). Canonical (2010) added a space-saving argument: one bar at a time. A per-window bar's target size depends on its height, not on an infinite edge. — [Canonical blog, "Menu bar" (2010)](https://canonical.com/blog/menu-bar?format=md)

### Inferences
- "Perceived stability", with its dim-don't-hide rule, is the cleanest canonical counter-argument to adaptive and hiding chrome. Microsoft's Win7 guide states the same rule for menu bars (§3), so it is cross-vendor canon.
- The Mac's enforcement model (a Toolbox that makes compliance free) was as important as the text. KaOS's toolkit should make HIG-compliant layout the default, not an extra effort.

### Gaps
- I could not retrieve full text for the 1992 principles other than Perceived Stability and Modelessness (pages HIGuidelines-17 to -24 and -26 exist at the same discmaster path; they were not fetched for lack of budget).
- I could not extract the exact Aqua 2002/2008 rules on the ellipsis convention, standard menu order (Apple / app menu / File / Edit / Format / View / Window / Help), reserved Cmd shortcuts, "Don't Save" button placement, and preferences applying immediately. The 2008 PDF exceeded the fetch limit. These are widely known but unverified here and need a direct read of the PDF.
- The exact contents of the 1987 book (standard Apple/File/Edit menus, Undo/Cut/Copy/Paste on Cmd-Z/X/C/V) were not verified from the primary source in this pass.

---

## 2. IBM CUA (1987 / 1989 / 1991) and OS/2 Presentation Manager / Workplace Shell

### Takeaway
CUA is the origin of the PC keyboard model that Windows, Motif, KDE and GNOME inherited: F10/Alt to the menu bar, Alt+underlined mnemonic, Shift+Del/Ctrl+Ins/Shift+Ins for the clipboard, and the OK-left/Cancel-right button order. The 1987 primary document is not online.

### Cited Findings
- Primary source: IBM, *Systems Application Architecture: Common User Access: Panel Design and User Interaction*, SC26-4351-0, 1987. It is "not currently known to be on the web". — [Toastytech CUA 1987 page](https://toastytech.com/guis/cua1987.html) (via search summary)
- CUA clipboard keys: Cut = Shift+Del, Copy = Ctrl+Ins, Paste = Shift+Ins. Menus are toggled with F10, and Alt+underlined letter opens a menu. — [Wikipedia, IBM Common User Access](https://en.wikipedia.org/wiki/IBM_Common_User_Access)
- The 1987 clipboard keys were chosen partly to avoid clashing with Ctrl+C as a break character. — [Hackaday, "The origin of cut copy and paste" (2021)](https://hackaday.com/2021/01/20/the-origin-of-cut-copy-and-paste/)
- CDE (Motif) inherited CUA: Ctrl+V or Shift+Insert paste, F10 to the menu bar. — [Oracle CDE Style Guide and Certification Checklist](https://docs.oracle.com/cd/E19620-01/805-3913/6j3negm52/index.html) (search summary)
- The Windows OK/Cancel order derives from "the 'CUA' guidelines that came from IBM back in the 1980's". — [LWN comment](https://lwn.net/Articles/256039) (user comment; low-authority)
- An IBM Systems Journal paper on CUA, vol. 27 no. 3 (1988), is archived. — [IBM SJ 27-3 PDF](https://ia800200.us.archive.org/0/items/ibmsj2703E/ibmsj2703E.pdf) (not read)

### Inferences
- The CUA keyboard model (every command reachable by keyboard, with a predictable F10/Alt entry point) is the strongest "keyboard-complete WIMP" tradition. KaOS should treat full keyboard operability of menus as canon. Both Microsoft ("Assign access keys to all menu items. No exceptions.") and CUA require it.

### Gaps
- No primary text on CUA 1989/1991 (the Workplace object model), the standard menu set (File/Edit/View/Options/Help), or Workplace Shell conventions (drag with mouse button 2, object context menus, templates) was retrieved. The Register's 2024 "Rise and fall of CUA" article redirected to a paywall/tollbit host and was not read.

---

## 3. Microsoft: Windows 95 *Windows Interface Guidelines for Software Design*, XP, Vista/7 *UX Guidelines*

### Takeaway
The Win7 UX Guide (2007–2010) is the most concrete classic HIG still available. It specifies DLU/pixel metrics, a full standard menu bar, ellipsis semantics, access-key and shortcut rules, and a complete error-message doctrine. It already contains tablet/touch accommodations, such as the 16×16 minimum and "pen or finger", but they stay subordinate to pointer and keyboard.

### Cited Findings: layout (Win7 UX Guide, "Layout")
- Metrics are in dialog units (DLUs) and relative pixels at 9 pt Segoe UI and 96 dpi: dialog margins 7 DLU / 11 px; label to control 3 DLU / 5 px; related controls 4 DLU / 7 px; unrelated controls 7 DLU / 11 px; between buttons 4 DLU / 7 px; first control in a group box 11 DLU / 16 px from the top; the smallest gap between interactive controls 3 DLU / 5 px or touching; dependent controls indented 12 DLU / 18 px. — [Microsoft Learn, Win7 UX Guide: Layout](https://learn.microsoft.com/en-us/windows/win32/uxguide/vis-layout)
- Control sizes: command button 50×14 DLU (75×23 px); check box and radio button 10 DLU (17 px); text box height 14 DLU (23 px), +10 DLU per extra line; static text 8 DLU (13 px); list box at least 3 items; tree view at least 5 items. "Make all interactive controls at least relative 16x16 pixels." Add 30% (up to 200% for short text) for localisation. Use no more than three command-button widths per surface. — [Win7 UX: Layout](https://learn.microsoft.com/en-us/windows/win32/uxguide/vis-layout)
- Placement: "Place UI elements that initiate a task in the upper-left corner or upper-center"; "Place UI elements that complete a task in the lower-right corner"; right-align commit buttons. Windows should have at most 7 groups. Window aspect ratio should be between 3:5 and 5:3. Text should be at most 80 characters per line. Keep the upper-left origin fixed on resize. "If the first thing users do is resize a window… its size is wrong." Support 800×600 (640×480 in safe mode) and optimise for 1024×768. — [Win7 UX: Layout](https://learn.microsoft.com/en-us/windows/win32/uxguide/vis-layout)
- Prefer the lightest grouping: layout spacing, then separators, aggregators, group boxes, backgrounds. — [Win7 UX: Layout](https://learn.microsoft.com/en-us/windows/win32/uxguide/vis-layout)

### Cited Findings: menus (Win7 UX Guide, "Menus")
- Standard menu bar for document programs: **File** (New Ctrl+N, Open… Ctrl+O, Close, Save Ctrl+S, Save as…, Send to, Print… Ctrl+P, Print preview, Page setup, MRU list 1..n, Exit), **Edit** (Undo Ctrl+Z, Redo Ctrl+Y | Cut Ctrl+X, Copy Ctrl+C, Paste Ctrl+V | Select all Ctrl+A | Delete | Find… Ctrl+F, Find next F3, Replace… Ctrl+H, Go to… Ctrl+G), **View** (Toolbars, Status bar | Zoom | Full screen F11, Refresh F5), **Tools** (Options), **Help** (help F1 | About). — [Win7 UX: Menus](https://learn.microsoft.com/en-us/windows/win32/uxguide/cmd-menus)
- Ellipsis: "Indicate a command that needs additional information (including a confirmation) by adding an ellipsis." Not for About, Options or Properties, which merely open a window. Never on submenu items. Elevation is not a reason for an ellipsis. Ellipses let "users… explore your software without fear." — [Win7 UX: Menus](https://learn.microsoft.com/en-us/windows/win32/uxguide/cmd-menus)
- Structure: at most 10 menu categories; consider eliminating menu bars with 3 or fewer. Single-word category names. Groups of 7 or fewer separated by separators. At most 25 items per level. At most 3 menu levels. Context menus have at most 15 items, avoid submenus, show the default command in bold, and use a fixed order (primary | cut/copy/paste | delete/rename | Properties). — [Win7 UX: Menus](https://learn.microsoft.com/en-us/windows/win32/uxguide/cmd-menus)
- "**Disable menu items that don't apply to the current context,** instead of removing them. Doing so makes menu bar contents stable." Context menus remove, rather than disable, inapplicable items, but always keep complete sets such as Cut/Copy/Paste. — [Win7 UX: Menus](https://learn.microsoft.com/en-us/windows/win32/uxguide/cmd-menus)
- "Don't change menu item names dynamically"; use check marks or bullets for modes. "Don't make commands only available through context menus." — [Win7 UX: Menus](https://learn.microsoft.com/en-us/windows/win32/uxguide/cmd-menus)
- Keyboard: "Assign access keys to all menu items. No exceptions." Access keys are unique within a menu level and prefer wide letters, avoiding i/l and descenders. Shortcuts are for frequent commands only. Never reassign standard shortcuts. Use function keys for small-scope commands (F2 rename) and Ctrl for document-scope commands (Ctrl+S). Shift extends or reverses. Avoid Ctrl+Alt because of the AltGr clash. Don't make a shortcut the only way to do something. Allow customisation if there are many shortcuts. — [Win7 UX: Menus](https://learn.microsoft.com/en-us/windows/win32/uxguide/cmd-menus)
- Menu-bar hiding (Vista/7 era): a menu bar may be hidden if the toolbar is sufficient, but it should be hidden rather than removed "because menu bars are more accessible for keyboard users". — [Win7 UX: Menus](https://learn.microsoft.com/en-us/windows/win32/uxguide/cmd-menus)

### Cited Findings: errors (Win7 UX Guide, "Error Messages")
- A good error message has a problem, a cause and a solution. It is relevant, actionable, user-centred, brief, clear, specific, courteous and "**Rare**. Frequently displayed error messages are a sign of bad design." "Often the best error message is no error message." Prevent errors with constrained controls, good defaults and disabling. — [Win7 UX: Error Messages](https://learn.microsoft.com/en-us/windows/win32/uxguide/mess-error)
- Presentation: use the lightest-weight method. Balloons for single-field input problems. In-place errors for problems detected at commit. Modal dialogs only otherwise. Focus the first bad field and select its contents. "Don't clear incorrect input" (except passwords). No beeps. Default to the "safest, least destructive" response. Use Close, not OK, because OK "implies that problems are OK". — [Win7 UX: Error Messages](https://learn.microsoft.com/en-us/windows/win32/uxguide/mess-error)
- Wording: banned words are error/failure (use "problem"), illegal/invalid/bad (use "incorrect"), abort/kill (use "stop"), and catastrophic/fatal (use "serious"). Avoid blaming the user and use the passive voice when needed. No exclamation marks or all caps. Put "results before the action" ("To restart Windows, click OK."). Error codes appear as 0x-prefixed uppercase hex, behind Show details. — [Win7 UX: Error Messages](https://learn.microsoft.com/en-us/windows/win32/uxguide/mess-error)

### Inferences
- The Win7 guide already shows the touch creep the user objects to: the 16×16 minimum is justified by "pen or finger", the 3-DLU spacing by "tapping outside the intended target", and the "optimize for 120 dpi" rule by touch PCs. Still, its metrics remain pointer-dense (23 px buttons, 5–7 px gaps). It is a good baseline for KaOS density before the 2012 inflation.
- The Win7 "remove from context menus, disable in menu bars" split is a useful refinement of Apple's dim-don't-hide rule.

### Gaps
- I did not retrieve the Windows 95 *Windows Interface Guidelines for Software Design* (1995) or the XP guidelines directly. Their 7-DLU margin and 4-DLU spacing figures are believed to match Win7's DLU values, but that is unverified here. Contemporary reception of the Win95 guide was not found.
- The Win7 Dialog Boxes and Keyboard articles (commit-button order OK/Cancel/Apply, tab order rules) were not fetched. Win7's dialog article states commit buttons in the order OK, Cancel, Apply, right-aligned; this is from memory and needs verification at learn.microsoft.com/windows/win32/uxguide/win-dialog-box.

---

## 4. GNOME 2 HIG (1.0 2002 → 2.2.1, 2002–2010) and KDE HIG

### Takeaway
GNOME 2 contributed the 6/12/18 px spacing grid, alert anatomy (bold primary text + secondary text, no title), **instant-apply preferences with a Close button**, and the Mac-style **affirmative-button-rightmost** order. That order caused the canon's best-documented dispute: GNOME/Mac on one side, Windows/KDE/CUA on the other.

### Cited Findings
- **GNOME HIG 2.2.1 window layout:** "Leave a 12-pixel border between the edge of the window and the nearest controls." "Leave a 12-pixel horizontal gap between a control and its label." Space components "in increments of 6 pixels". Icon label to graphic is 6 px. The vertical gap between groups is 18 px. "Indent group members 12 pixels to denote hierarchy." Left-align similar-length labels and right-align them if their lengths differ greatly. "Minimize the number of alignment points." "Using frames with visible borders to separate groups within a window is deprecated." Windows may not be more than 50% longer in one dimension than the other. Mirror the layout for RTL. — [GNOME 2 HIG book 2.2.1 (from GNOME 2.32), Window Layout](https://bluesabre.github.io/gnome-2-hig-book/design-window.html)
- **Alerts (GNOME 2.2.1):** alerts have no title, are not resizable and are object-modal. The primary text is a one-sentence summary in bold and larger type, with no terminal period. Secondary text sits one line below. All text is selectable. The affirmative button is bottom right, Cancel is "immediately to the left of the affirmative button", alternates go further left, and Help is bottom left. Buttons use imperative verbs ("Save", "Print"); use OK only if the verb phrase would exceed 3 words. 12 px border and icon-text gap; 6 px between buttons. — [GNOME 2 HIG, Alerts](https://bluesabre.github.io/gnome-2-hig-book/windows-alert.html)
- **Instant apply (GNOME 2.2.1):** property and preference windows "update those values or settings immediately". The exceptions are changes taking more than about 1 s, or settings that must change together to avoid an unstable state; group those with a local Apply button. Instant-apply windows have a Close button at bottom right and optional Help at bottom left. It is "currently not recommended to make the Close button the default". In explicit-apply windows (Apply/Cancel/OK), Cancel must revert *all* changes applied since the window opened. Never make an irreversible or destructive button the default. — [GNOME 2 HIG, Utility Windows](https://bluesabre.github.io/gnome-2-hig-book/windows-utility.html)
- **Button-order dispute (Feb 2002):** GNOME 2 reversed GNOME 1's OK–Cancel. KDE kept OK–Cancel. Seth Nickell's justification: (a) LTR readers finish at the lower right (he concedes this is "contentious" and untested); (b) corners are easy to find, so the most common answer goes in a corner; (c) Windows needs exceptions (wizards put Next on the right), and "Rules with lots of exceptions tend not to be learned very well"; (d) users adapt to surface differences, and GNOME 1 had no consistent order to break. He also argued that if Windows conformance were the goal, GNOME should copy Windows everywhere. — [GNOME HIG list, Nickell, "Justification for the button order change"](https://lists.gnome.org/archives/hig/2002-February/msg00037.html). Nickell also cited studies "one at Apple, one at Stanford", and Mac OS X was cited as precedent. — [GNOME HIG list thread](https://mail.gnome.org/archives/hig/2002-February/msg00032.html); [LWN comment](https://lwn.net/Articles/256039)
- **Reception:** Red Hat users filed "Yes/No and OK/Cancel Dialogs backwards". Havoc Pennington closed it WONTFIX ("this isn't something we can patch on the Red Hat level"). — [Red Hat Bugzilla 70401](https://bugzilla.redhat.com/show_bug.cgi?id=70401). Critics called it a disservice to free desktops, while a KDE commenter judged the GNOME/Mac order most natural for both LTR and RTL. — [OSNews, "On the button order of GNOME 2"](https://www.osnews.com/story/6429/on-the-button-order-of-gnome-2/); [dot.kde.org comment](https://dot.kde.org/comment/2246)
- The newer GNOME HIG raised dialog padding to 18 px and kept a 12 px label gap; this was a later change. — [gnome-devel-docs visual-layout.page](https://sources.debian.org/src/gnome-devel-docs/40.3-1/hig/C/visual-layout.page)

### Inferences
- The button-order argument was never settled empirically: both sides cite consistency. For KaOS the decisive factor is consistency *within* the platform plus a verb-labelled affirmative button, which makes the order less critical. GNOME's own rule ("imperative verbs") is the real usability fix.
- Instant apply plus Close is canonical in Mac, GNOME 2 and later KDE, but it requires a reliable undo/revert path. GNOME 2's "Cancel reverts all changes since open" rule for explicit-apply windows is a good safety pattern to borrow.

### Gaps
- No primary KDE 3/4 HIG text was retrieved (the KDE 4 HIG at techbase/wiki is believed to have specified OK/Apply/Cancel order and KDE's own spacing; unverified). KDE's Kiosk, Settings dialogs with Defaults/Reset buttons, and KStandardAction shortcut sets were not researched.

---

## 5. NeXTSTEP/OPENSTEP, BeOS, RISC OS, Amiga

### Takeaway
The non-mainstream systems contributed distinctive pointer-first ideas: NeXT's floating vertical menu that can pop up at the pointer on right-click, RISC OS's dedicated menu button (middle) with menus that stay open, the Amiga's right-button-shows-the-menu-bar, and BeOS's compact yellow window tab with tab-based stacking. Primary style guides were mostly not retrievable.

### Cited Findings
- **NeXTSTEP:** the main menu was a floating vertical "menu palette" at the top left. Power users often hid it and summoned it at the pointer with the right mouse button. One account says the palette design avoided an Apple patent on pull-down menus. — [Wikipedia, Menu bar](https://en.wikipedia.org/wiki/Menu_bar); [GNUstep discuss list 2017](https://lists.gnu.org/archive/html/discuss-gnustep/2017-11/msg00135.html)
- **RISC OS:** the middle button is reserved for menus. Menus are context-sensitive and stay open when an item is chosen with the right (Adjust) button. A RISC OS Style Guide (3rd ed., updated by RISC OS Open 2015) exists. — [Deskthority, Mouse button](https://deskthority.net/wiki/Mouse_button); [RISC OS Style Guide PDF](https://riscosopen.org:8443/zipfiles/platform/common/StyleGuide.3.pdf?1460488686) (not read); [RISC OS WindowManager Menus](https://riscosopen.org/wiki/documentation/source/WindowManager%20Menus)
- **Amiga:** the menu bar appears at the top of the screen only while the right button is held, covering the screen title, and an item is chosen on release. Amiga published menu-design standards. — [AmigaOS wiki, Using the Workbench menus](https://wiki.amigaos.net/wiki/Using_the_Workbench_menus); [Amiga ROM Kernel Libraries manual](https://discmaster.textfiles.com/file/18/Amiga%20Developer%20CD%20v2.1.iso/Reference/HTML/Libraries_Manual_guide/node017B.html?html=true)
- **BeOS/Haiku:** windows have a yellow tab instead of a full-width title bar. Double-clicking the tab minimises the window and right-clicking it sends the window to the back. Opt-dragging a tab stacks or tiles windows (Haiku's Stack & Tile). The Deskbar always stays above other windows. — [Haiku user guide, GUI](https://haiku-os.org/docs/userguide/en/gui.html); [Haiku quick tour](https://haiku-os.org/docs/welcome/en/quicktour.html); [Haiku Deskbar](https://haiku-os.org/docs/userguide/en/deskbar.html). Haiku developers also wrote on spatial file management and document-centred interfaces. — [Haiku blog, "On spatial mode and the document-centered interface" (2011)](https://www.haiku-os.org/blog/pulkomandy/2011-07-27_spatial_mode_and_documentcentered_interface)

### Inferences
- These systems all give menus to a dedicated mouse button or a pointer-local invocation. That is a pointer-first idiom with no touch analogue, and worth evaluating for KaOS among the 12 candidate designs.

### Gaps
- The Haiku interface_guidelines source in git returned 403. The BeBook interface-kit chapters were not fetched, so BeOS rules on alerts, default buttons and Alt-as-command-key are unverified. No NeXTSTEP HIG text was retrieved (tear-off submenus, the 1990s NeXT interface guide). The Amiga *User Interface Style Guide* (1991) and the RISC OS Style Guide were not read.

---

## 6. Java Look and Feel Design Guidelines (Sun, 1999/2001) and Motif / CDE Style Guide

### Takeaway
Both are derivatives: Java L&F (Metal) used a 6-px multiple grid with 12-px dialog margins and CUA mnemonics, and Motif/CDE carried the CUA keyboard model to Unix.

### Cited Findings
- Java L&F: 12 px between the top and left dialog borders and the contents; "multiples of 6 pixels for perceived spacing". — [WPI CS338 guidelines handout](https://users.wpi.edu/~esolovey/courses/CS338-W16/supplements/guidelines.html); [KappaLayout guidelines summary](https://kappalayout.sourceforge.net/guidelines.html) (both secondary)
- Java L&F menus: Alt + underlined character activates the item. Sun published ordered suggested mnemonics to avoid conflicts. The look and feel is called "Metal" in code. — [Java L&F Design Guidelines: Menus (InformIT excerpt)](https://informit.com/articles/article.aspx?p=26686); [Oracle Java L&F Graphics Repository](https://www.oracle.com/java/technologies/java-look-and-feel-graphics-repository.html). Full book PDF: [JLFDG (Northeastern course copy)](https://course.khoury.northeastern.edu/is4300f16/ssl/JLFDG.pdf) (not read)
- CDE/Motif: F10 moves to the menu bar; Shift+Insert pastes. — [Oracle CDE Style Guide](https://docs.oracle.com/cd/E19620-01/805-3913/6j3negm52/index.html)

### Gaps
- The Java L&F's 11-px/12-px button-row rules and button order, and the Motif Style Guide (OSF 1989/1993) specifics, were not verified.

---

## 7. Where the guides agreed (de facto canon) and disagreed

### Takeaway
The cross-vendor canon is clear: a menu bar holding every command, keyboard access to all of it, an ellipsis meaning "more input needed", disable-rather-than-hide, standard File/Edit/View/Help and clipboard shortcuts, a default button plus Cancel, the lower right as the place where a task completes, and a 6-px-family spacing grid. The persistent disagreements were button order, a global versus per-window menu bar, and instant versus explicit apply.

### Cited Findings (agreement)
- Dim, don't remove: Apple 1992 ("not eliminated… merely dimmed") and Win7 ("Disable… instead of removing them… makes menu bar contents stable"). — [Mac HIG 1992](https://discmaster.textfiles.com/file/32775/Dev.CD%20Jun%2098%20RL2.toast/Technical%20Documentation/Technical%20Publications/mac/HIGuidelines/HIGuidelines-25.html?html=true); [Win7 Menus](https://learn.microsoft.com/en-us/windows/win32/uxguide/cmd-menus)
- The task completes at the lower right: Win7 ("Place UI elements that complete a task in the lower-right corner") and GNOME 2.2.1 (OK/Cancel "exactly 12… pixels" from the lower-right corner). — [Win7 Layout](https://learn.microsoft.com/en-us/windows/win32/uxguide/vis-layout); [GNOME 2 Layout](https://bluesabre.github.io/gnome-2-hig-book/design-window.html)
- 12-unit spacing family: Mac OS 8 uses 12 px between buttons and to the edge; GNOME uses 12/6/18; Java uses a 12-px margin with 6-px multiples; Win7 indents 18 px with 11-px margins. — sources above.
- Keyboard completeness: CUA's F10 and mnemonics, Win7's "access keys to all menu items. No exceptions", Java's Alt+mnemonic, and CDE's F10. — sources above.

### Cited Findings (disagreement)
- **Button order:** Mac/GNOME 2 put the affirmative button rightmost and Cancel to its left. Windows/KDE/CUA put OK then Cancel. — [Nickell 2002](https://lists.gnome.org/archives/hig/2002-February/msg00037.html); [GNOME 2 Alerts](https://bluesabre.github.io/gnome-2-hig-book/windows-alert.html); [LWN](https://lwn.net/Articles/256039)
- **Menu bar placement:** Mac and NeXT use a global bar (or palette), and Tognazzini makes the Fitts case for it. Windows, CUA, Motif and GNOME/KDE use a bar per window. — [Coding Horror](https://blog.codinghorror.com/fitts-law-and-infinite-width/); [Canonical 2010](https://canonical.com/blog/menu-bar?format=md)
- **Apply model:** GNOME 2 defaults to instant apply with Close. Windows dialogs use OK/Cancel/Apply. — [GNOME 2 Utility Windows](https://bluesabre.github.io/gnome-2-hig-book/windows-utility.html); [Win7 Menus](https://learn.microsoft.com/en-us/windows/win32/uxguide/cmd-menus) (Options/Properties naming)
- **Menu bar hideability:** Win7 already allowed hiding the menu bar behind a toolbar, a precursor of the post-2012 removal, but it insisted on keeping it restorable for keyboard users. — [Win7 Menus](https://learn.microsoft.com/en-us/windows/win32/uxguide/cmd-menus)

### Inferences
- A KaOS HIG can adopt nearly all of the agreed canon directly. The three disputed areas need an explicit, justified decision each. The best-documented argument favours one rule with no exceptions (Nickell), whichever order is chosen.
- Classic HIG density baseline for KaOS: buttons about 20–23 px high, 5–7 px between related controls, 11–12 px dialog margins at 96 dpi. Post-2012 guides inflated these numbers for touch.

### Gaps
- No quantitative study comparing the two button orders was located; Nickell's "Apple and Stanford studies" are uncited.
- Contemporary press reception (Siracusa's Ars Technica reviews of the Aqua HIG drift, Gruber on HIG decline before 2012) was not gathered in this pass.
