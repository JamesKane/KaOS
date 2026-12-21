<!-- SPDX-License-Identifier: BSD-2-Clause -->
# AmigaOS: the 1991 *Amiga User Interface Style Guide*, and how the Amiga interface was received

Scope: the Amiga as a wild card in the KaOS desktop survey. The primary source is the *Amiga User Interface Style Guide* (Commodore-Amiga, Inc., Addison-Wesley, first printing February 1991, ISBN 0-201-57757-7; writers Dan Baker, Mark Green and David Junod). It was written for Release 2 (AmigaOS 2.0) and was read in full from an OCR text of the book. Page numbers below are the book's printed page numbers. Two pages were checked against the scanned PDF where the OCR was doubtful (pp. 59 and 144). The guide's reception, and the later history (MUI, ReAction, AmigaOS 4, MorphOS, AROS), come from a web pass and are graded as the survey grades evidence.

`classic_hig_canon.md` §5 already records that the Amiga shows the menu bar only while the right button is held, and that the 1991 guide had not been read. These notes do not repeat that.

---

## Takeaway

The Amiga guide is the only classic HIG in the survey whose stated philosophy is **"Power to the User"** (pp. 6, 8, 141), and it means it concretely. The user, not the application, chooses the screen an application opens on, its fonts, its palette, its pointer, its default icons, its key bindings and its ARexx port name; applications must adapt their layout to the user's font and re-map their colours to the user's palette. The guide also makes the GUI one of **three equal interfaces**: the GUI, the Shell and ARexx. An application "should support all three" (p. 10), and if it supports scripting at all it must do so through ARexx, the system-wide scripting and inter-application port, with a reserved standard command set (ch. 9).

For KaOS this matters in four places. First, it is the strongest classic precedent for HIG-D5 (the user owns the presentation), and it also shows the failure mode: the guide asked for font-sensitive layout without giving developers a layout engine, so its own fallback rule was "revert to the Topaz 8 font" (pp. 54, 73), and it took MUI, a third-party toolkit, to deliver what the guide asked for. Second, ARexx shows what a *required* application scripting port with a *standard verb set* buys; BeOS scripting already gives KaOS the mechanism, but not the requirement or the vocabulary. Third, screens are a distinct idea, a whole presentation context with its own resolution, palette and fonts, chosen per application by the user, and BeOS/Haiku workspaces are already halfway there. Fourth, the Amiga disagrees with KaOS on two settled points, button order and the Return key, and its reasons are worth recording because one of them (no keyboard default on an alert the user did not cause) is sound and transferable.

The reception evidence is all opinion and crowd; no study exists. The pattern is still consistent. Users kept the hold-to-show menu bar's idea and fixed its faults with MagicMenu: sticky menus, menus at the pointer, no system freeze. AmigaOS 4 later adopted pointer menus. ARexx is the most praised feature, but its command sets were incompatible until the guide standardised them. Screens are admired more than they were used. MUI won two of the three successor systems by giving users per-application control of the look, at a cost in speed that its author admitted. What Amiga users miss is control and glue, not a look.

---

## Cited findings: the 1991 Style Guide

### Principles (ch. 1–2)

- **Non-stifling standards.** "The aim of this book is to establish standards for Amiga applications without stifling creativity." No penalties are proposed except market ones (p. 2). The rules "describe an idealized application not yet created … like a point on the horizon you keep in sight" (p. 3).
- **The user's needs:** predictability, intuitiveness (easy learning), scannability, consistency, feedback, and "the software should adapt to the user's level of experience" (p. 4). "The user's needs listed above really all combine into one: consistency" (p. 4). Multitasking makes consistency "even more important because the user can easily switch from one application to another" (pp. 4–5).
- **Three interfaces.** "The Amiga is a true multitasking system with three built-in interfaces": a GUI, the Shell, and ARexx (p. 9). "Many users consider the choice of interfaces to be one of the best features of the Amiga … your application should support all three interfaces in the manner described in this manual" (p. 10). The design philosophy "might be 'Power to the User'" (p. 6; restated p. 8 and p. 141).
- **Design for the novice; "Conserve the user's energy for creative tasks"** (p. 10). **Let the system work for you**: use GadTools, Intuition and DOS `ReadArgs` rather than custom code (p. 11, p. 22).
- **Shared resources.** An application must let the user suspend its use of a non-sharable resource (a MIDI program releasing the serial port so a terminal can use it) without quitting (p. 11).
- **Sound** is never the only cue, and the user must be able to turn it off (pp. 11–12).
- **Basename.** One short name derives every user-visible name: the executable, the ARexx port, the public screen and the settings files (pp. 12–13).
- **Object–action** is preferred "mainly to prevent modality … any mode is limiting and should be avoided if possible" (p. 14).
- **Feedback** at the user's focus: the wait pointer works because it is where the user is looking (pp. 14–15). Surrogate feedback (dragging a window outline, redrawing only the current line) gives "the illusion of responsiveness, which from the user's point of view is as good as the real thing" (p. 15).

### Colour, the 3D look, ghosting and the pointer (ch. 2)

- **Colour:** subdued, not saturated, colours; avoid blue/yellow, red/green, red/blue and green/blue pairs; the mood should be "one that the user can live with for extended periods of time" (pp. 15–16).
- **The user owns the palette:** "For all the screens you set up within your application, provide the user with the ability to load, edit and save the color palette. When the user makes a change to the color palette, examine the new palette to assign the appropriate colors for rendering" (p. 16).
- **Colour is never the only cue**, because some users work in monochrome or are colour blind. Check that the interface reads on a monochrome or grey-scale display: "make sure that all your functionally significant colors contrast with adjacent functionally significant colors. It's more a matter of the color's brightness or luminance than the actual color itself" (pp. 16–17). This is a luminance-contrast floor stated in 1991, and it had to hold under any palette the user chose.
- **The 3D look (Release 2):** "light appears to come from the upper left of the display with shadows cast to the lower right." A raised object has light top and left edges and dark bottom and right edges; reverse them for recessed (p. 20). Depth carries meaning: "If an icon or gadget appears raised, this means it is available for use or modifiable. If its default appearance is recessed, this means it is unmodifiable or for display purposes only." A clicked button changes from raised to recessed and highlighted (p. 21). Read-only display boxes are recessed (p. 68).
- **Ghosting:** an unavailable control is overlaid with "a grid of dots in the 'shadow' color"; "Do not allow the user to select something that does nothing in response" (p. 22; repeated for gadgets p. 55 and menus p. 76).
- **Pointer:** the system pointer is user-redesignable (Pointer preferences, p. 165); a custom application pointer must keep the same arrangement of colour intensities so it stays visible on any screen (p. 28).
- **Progress:** use a progress requester with a Stop gadget, not an animated pointer, because the pointer leaves with the user when they click into another application on the same screen; never refill one bar for successive phases (pp. 29–30).

### Fonts and resolution (ch. 2, 4, 5, 6)

- The user chooses three fonts in Font preferences: the Workbench icon font, the screen font ("the preferred system font") and the system default font (monospaced). "Your application should try to adjust itself to whatever size the user may select. Menus, windows, requesters and gadgets must all be adjusted to allow the various text sizes to fit" (p. 17). Applications that can handle proportional text should honour the screen font (p. 18).
- **The least-common-denominator test:** design on a 640 × 200 non-interlaced NTSC screen with Topaz 8 (p. 31; windows p. 40; gadgets p. 54; menus p. 73). "Respect the choices the user has made in his Preferences setup for resolution" (p. 31).
- **The weak point:** at run time, "check the size of the font and the screen resolution to determine if the gadgets used will fit in the window with the user's preferred settings. If not, revert to the Topaz 8 font" (p. 54; the same for menus, p. 73). The guide asks for font-sensitive layout but its toolkit, GadTools, had no layout engine, so the sanctioned fallback overrides the user.
- **Localisation:** keep text in a central, replaceable table; allow 30–50% growth for German; but "if your application incorporates a procedural language or ARexx keywords, do not allow these special words to be localized. To do so would severely hurt the ability to share scripts between international users" (p. 18).

### Screens (ch. 3)

- "Screens are unique to the Amiga … a user can have multiple screens, each an environment unto itself with its own palette, resolution and fonts — running at the same time." A screen has one title bar shared by every application on it; screens may be larger than the display (virtual, with auto-scroll) or shorter than it, for control panels in a different resolution (p. 34).
- "Screens cannot be resized. New screens usually appear in front of existing screens. The user can access screens in the back by dragging the front screen down or flipping through the screens by using the screen depth gadget or keyboard combinations" (p. 35). Left-Amiga + the selection button drags a screen from anywhere (p. 144).
- **Three kinds:** the Workbench screen (public), a public custom screen that other applications may share, and a private custom screen. Public is preferred "so users can access other, perhaps supportive, applications without having to flip your application to the rear"; private only for "unusual rendering or resolution requirements", such as animation (pp. 35–36).
- **"Respect user choice."** "Let the user decide, if possible, whether to open your application on Workbench or on another screen. If he chooses to open it on a custom public screen, let him choose whether it will be a new screen or one that has already been created by a different application." Custom screens default to the Workbench preferences (p. 37). The standard argument and Tool Type for this is `PUBSCREEN=<name>` (pp. 96, 108).
- Every screen has a depth gadget, which windows should not cover; public screens are named `BASENAME.n` in capitals (pp. 37–38).

### Windows (ch. 4)

- **A safe place to click:** activating a window must not alter work; the title bar serves; a window without one should treat the first click as activation only (pp. 39–40).
- **The user overrides size and position, temporarily and permanently.** A moved or resized window reopens where the user left it within the session; **Save Settings** makes it permanent, storing the screen size so the window can be moved, then scaled, on a different screen (pp. 40–41). On a virtual screen, respect a saved off-display position: "He may have a reason" (p. 42). Successive windows cascade by the title-bar height plus one pixel so depth gadgets stay visible (p. 42).
- Windows should be draggable; requesters and support windows "should always have a title bar that can be used to drag the window" (p. 43).
- **System gadgets** (p. 53): close at upper left (closes the window and the program or file it runs); depth at upper right (toggles front and back, for windows and screens); sizing at lower right ("strongly encouraged"); zoom beside the depth gadget, toggling between the current size and an application-set alternate size (p. 44).

### Requesters (ch. 4–5)

- **Non-modal by default:** "Modal requesters confine the user's movements — that is always something to avoid if possible." Modal only for cases such as HDToolbox's partition write. A modal requester sets a wait pointer on its parent (p. 45).
- A **modified-project requester** on New, Open and Quit, one per unsaved project (pp. 46, 80–81).
- Use the standard ASL requesters: "a user shouldn't have to learn new requester operations with each new software package" (p. 47). Requesters are draggable and open adjoining or inside the parent window, which matters on large and virtual screens (pp. 48–49).
- **"Always give a safe way out"**, normally "a 'Cancel' action gadget in the lower right of the requester" (p. 49). An error requester's title names the program and its text names the file (pp. 49–50). Never two identical buttons, such as OK and OK (p. 50).
- **Button order: the positive choice at lower left, the negative at lower right** (p. 59, Fig. 5.7, "Retry … Cancel"; checked against the scan). This is the CUA and Windows family, the opposite of the Mac, GNOME 2 and BeOS order that KaOS adopted (HIG-D3).
- **Labels:** descriptive, one to three words; "'OK' and 'Cancel' may not always be the best choice. Use friendly, less technical terms (i.e., 'Stop,' rather than 'Abort')" (p. 58). "Cancel" only if it leaves the application "exactly as it was before the requester appeared"; otherwise "Stop" (p. 59). An ellipsis marks a button that opens another window (p. 59).
- **Keyboard and requesters:** "Never provide keyboard equivalents for asynchronous requesters", those the application raises on its own (a backup program asking for a disk), because the user may be typing into another program when it appears. And "don't use the Return key to activate the OK gadget. This applies to both synchronous and asynchronous requesters" (p. 56). Chapter 10 repeats: "Avoid assigning the Enter key to a gadget" (p. 145). The system provides Left-Amiga+V and Left-Amiga+B for the extreme left and right requester buttons (p. 56). **The guide contradicts itself here**: p. 144's table gives Left-Amiga+B as "Requester OK (leftmost gadget)" and Left-Amiga+V as "cancel (rightmost gadget)" (checked against the scan). Which one shipped was not verified this session.

### Gadgets (ch. 5)

- Group by function; common controls within easy reach; "Don't put dangerous controls, such as Delete or Format, near commonly used controls"; order from upper left to lower right following the work flow (p. 57). "Do not make gadgets that look like these standard gadgets but act differently" (p. 57).
- Mouse actions fire on release, so the user can roll off (pp. 24, 58). Every gadget may have a key: an underlined letter from its label (pp. 55–56, 145). Keyboard activation acts on key-down and shows the same pressed-in feedback as the mouse (pp. 56, 60, 145). Shift reverses the direction of cycle, radio, list and slider keys, but "Using the Shift key in tandem with another key should never be the only way to do things" (p. 63).
- Text gadgets activate automatically when a requester the user asked for has no other keyboard-driven gadgets; Tab and Shift-Tab cycle and wrap (pp. 67–68).
- A cycle gadget sets attributes, never actions, and never an on/off choice (use a check box); more than "about a dozen" options call for a scrolling list (pp. 64–65). Clicking in a scroll track moves one viewful, leaving one line of overlap; the view updates live while dragging (pp. 61–62).
- Custom gadgets need normal, selected and disabled images, all "usable on a monochrome screen" (p. 69). Where movable objects (a note in a music program) sit beside graphical buttons, the user must be able to tell "at a glance which is which" (p. 70).

### Menus (ch. 6)

- **Why menus:** novices understand them; they "allow the user to browse through the set of possible actions … an outline-like overview of what functions are offered by a program"; "They give the user familiar landmarks that can always be brought into view by pressing the menu button"; and they keep the screen uncluttered "since menus stay neatly tucked away until the user wants to see them" (p. 71). The glossary defines the menu bar as "the list of headings that appears across the top of the screen when the menu button is held down. When the menu button is not depressed, the visible bar is called the title bar" (glossary, "menu bar"). The chapter's epigraph is "Remove not the ancient landmark" (p. 71).
- **Multiple selection in one pass:** "The user should be able to select a number of menu items at one time by clicking the multiple items with the selection button before releasing the menu button"; a later conflicting choice overrides an earlier one (p. 73).
- **Fixed menus.** Large variable sets such as fonts belong in a requester or list, with the User menu as the exception (p. 73).
- **Limits:** "about a dozen" items per menu, "about a half dozen items at most" per submenu (p. 75). Group by function with separator bars; separate toggles from commands; frequent items at the top; "separate commonly used items from dangerous ones" (p. 75).
- **Menu-bar order by Fitts-like reasoning:** "the user can most easily access the outside menus. Put menus that are used less towards the middle" (p. 75).
- Dark text on a light background (p. 74). Toggles use a check mark, indented, never an on/off submenu (p. 74), and may end in a question mark ("Create Icons?", p. 77). Ellipsis for items that open a window; » flush right for submenus (p. 77). Labels are verbs where they are actions ("Print", not "Printer") and do not repeat the menu title (p. 76). Ghost unavailable menus and items (p. 76).
- **Standard menus, whose order "is an important part of the specification"** (p. 78): **Project** first (New, Open…, Save, Save As…, Print, Print As…, Hide, Reveal…, Close…, About…, Exit [Level], Quit [Program]…; About shows at least the version and suggests the ARexx port name; Quit is "available at any level") (pp. 79–81); **Edit** second (Cut, Copy, Paste, Erase, Undo, Redo; the clipboard is shared between applications) (pp. 81–83); **Macros** (Start Learning, Stop Learning, Assign Macro…, Load…, Save…), recorded as ARexx (pp. 83–84); **Settings** second from the right ([options], Save Settings, Save Settings As…, Load Settings…, Create Icons?) (pp. 85–87); and the **User** menu at the far right, "a variable-length menu that contains user-defined macros and any other optional features a user may want to add" (p. 87).
- **Default shortcuts** use Right-Amiga: N, O, S, A (Save As), P, Q; X, C, V, Z; to be localised (p. 147).

### Workbench (ch. 7)

- Workbench "is just another program" (p. 89). Every user-accessible file gets an icon in a `.info` file: tools (executables) and projects (data), plus disk, drawer and trashcan (pp. 90–91). Icons should be small (at most 80 × 40), lit from the upper left, readable in one bitplane as well as two, and should communicate through symbols, not words (pp. 90–91).
- Create a project's icon only after a successful save, and let the user turn icon creation off with **Create Icons?** (p. 92). Never save a new icon at a fixed position; let Workbench place it (p. 92).
- **Default Tool and Tool Types.** A project icon's *Default Tool* names the program that opens it. *Tool Types* are user-editable `KEYWORD=value` arguments in the icon's Information requester. Tool Types on a project override those on the tool, so networked users can override defaults "set for the least common denominator" (pp. 93–96). An application changing an icon must change only what it means to, and must preserve Tool Types entries it does not recognise (pp. 95–96). Standard Tool Types include `PUBSCREEN`, `STARTUP` (an ARexx script), `PORTNAME`, `SETTINGS`, `TOOLPRI` and the Commodities keys `CX_POPUP`, `CX_POPKEY`, `CX_PRIORITY` (pp. 96–97).
- **AppWindow, AppIcon, AppMenu** (Release 2) bring argument passing "more into line with the 'point-and-click' metaphor": drop an icon on a window or an icon, or add an item to Workbench's Tools menu (pp. 97–99). AppWindows work only on the Workbench screen, since icons cannot be dragged across screens; elsewhere they should fall back to AppMenus (p. 98).

### The Shell (ch. 8)

- "While the rest of the personal computing community continues to argue about the best type of interface, Amiga users have both." "Virtually anything that can be done through Workbench can also be done through the Shell" (p. 101).
- **One argument parser for everything.** Before Release 2 "each application designer had to manage his own parsing. This resulted in a variety of command styles"; Release 2 made the `ReadArgs` command template the standard for Shell commands *and* ARexx commands (pp. 103–104). Typing `COMMAND ?` shows the template, such as `ANIM/A,LOOPS/K/N`, as built-in help (pp. 106–107). Standard argument names: `FILES/M`, `PUBSCREEN/K`, `PORTNAME/K`, `STARTUP/K`, `NOGUI/S`, `SETTINGS/K` (p. 108).
- Pattern matching (`#?`) in the Shell and inside applications' Find, through the system routines (pp. 108–110). A `$VER:` string in every program, script and settings file (pp. 110–111).

### ARexx (ch. 9)

- ARexx is both a scripting language and "the standard hub for programs to communicate with each other". The Shell acts on programs from outside; ARexx "can operate internally with programs" (p. 113).
- **One macro language for the platform:** if every vendor creates its own, "the user will have to learn several macro languages instead of just one" (p. 114). "ARexx is like an open door on your application. Supporting it leaves the user free to combine your application with others — as a result, buyers of your program could end up using it in ways you never imagined" (p. 115). It is not only for power users: an office manager can combine off-the-shelf programs into a system novices then use (pp. 114–115).
- **The requirement:** "If your application supports scripts, it should do so via ARexx. Even if your program doesn't use macros, you are urged to add an ARexx interface." Programs without it are "the brick wall" that frustrates users learning ARexx (p. 115). The cost is "about as much programming effort as supporting menus" (p. 116).
- **The scripting surface covers the GUI:** "Your application should provide, through ARexx, a subset, or even a superset, of the commands available through the GUI" (p. 116).
- **Style:** AmigaDOS template syntax; `#?` patterns; case-insensitive; no spaces in keywords; quoted arguments; "verbose rather than terse (… OPEN versus O)"; abbreviations accepted (pp. 116–117). Return codes 0 (ok), 5 (warning, e.g. cancelled by user), 10 (error), 20 (failure) in `RC`; data in `RESULT`, or a named `VAR` or `STEM` variable (pp. 117–120).
- **Ports:** `BASENAME.n` in capitals, one per project and per instance, shown in the About window, and renameable by the user through `PORTNAME` (pp. 120–121).
- **A command shell inside every application:** "Your application should allow the user to open a console window or command shell within your application's environment", for "quick access to infrequently used functions or macros that are not bound to a key, menu or button" (pp. 121, 135).
- **Reserved standard commands**, "reserved across all applications": the minimum fifteen are `NEW`, `CLEAR`, `OPEN`, `SAVE`, `SAVEAS`, `CLOSE`, `PRINT`, `QUIT`, `CUT`, `COPY`, `PASTE`, `ERASE`, `HELP` (from a non-graphical interface it lists every command), `FAULT` and `RX` (pp. 122–125). Optional standard sets cover cursor movement, find and replace, text, `UNDO`/`REDO`, windows (`MOVEWINDOW`, `SIZEWINDOW`, `CHANGEWINDOW`, `WINDOWTOFRONT`, `ZOOMWINDOW` …), telecoms, `LOCKGUI`, `GETATTR`/`SETATTR` on `APPLICATION`, `PROJECTS`, `PROJECT`, `WINDOWS` and `WINDOW` objects, `ACTIVATE`/`DEACTIVATE`, `DISABLE`/`ENABLE` (which also ghost the bound GUI items), `LEARN`, `ALIAS` and `SELECT` (pp. 126–137). A project's process priority is a settable attribute (p. 134).
- **The user rebuilds the interface through scripting:** the "advanced" commands `BUTTON`, `KEYBOARD` (per window, global to the application, or a system-wide hotkey) and `MENU` let users "add their own ARexx scripts or even to modify the program's interface" (pp. 137–138). Programmable requesters (`REQUESTFILE`, `REQUESTSTRING`, `REQUESTNUMBER`, `REQUESTRESPONSE`, `REQUESTNOTIFY`) let a script ask the user something in the application's own style (pp. 139–140).

### Keyboard (ch. 10)

- "Your application should make gadget and menu items selectable with the keyboard as well as with the mouse … this conforms to the Amiga credo: 'Power to the User'" (p. 141). Keymaps per country, with dead keys (pp. 142–143).
- **The whole GUI from the keyboard:** Amiga + Left-Alt clicks the left button, Amiga + Right-Alt the right (menu) button, Amiga + cursor keys move the pointer, with Shift for larger steps (p. 143). So menus, screens and gadgets are all keyboard-reachable even where an application gives no equivalent.
- **The modifier is split by owner.** "The Left-Amiga key is reserved at all times for system operations and should never be used as a qualifier for an application keyboard shortcut" (p. 144). Left-Amiga N and M flip screens; the requester keys use Left-Amiga; the user can rebind them in IControl preferences (p. 144). Applications use Right-Amiga (p. 147).
- **User-bindable keys:** "Your application should provide a way for the user to bind any application function or ARexx macro to a key or combination of keys" (p. 145). "Function keys should generally be reserved for the user to define. If your application does make use of them, then it should at least allow the user to redefine or modify them" (p. 149). The Help key must do something (p. 149).
- Cursor-key ladder: plain moves one unit; Shift moves to the edge of the window, then a windowful; Alt moves by semantic unit (word, field); Ctrl moves to the edge of the project (pp. 148–149).

### Data sharing (ch. 11)

- IFF as the common file and clipboard format: support saving and importing the IFF form for your genre; register new forms with Commodore (pp. 152–156). All clipboard data is IFF, possibly in several representations at once inside `CAT CLIP`; never trust a clip blindly (pp. 156–157). File notification gives "hot links" between applications (pp. 157–158).

### Preferences (ch. 12)

- **System preference editors** cover fonts, IControl (command keys), input, overscan, palette, **pointer**, printer, screen mode, serial, time and **Workbench backdrop patterns**, each stored as IFF (pp. 164–165).
- **Use, Save, Cancel.** "Use" applies for the session only (`ENV:`); "Save" also writes the archive (`ENVARC:`) (p. 166). Every preference editor has Save at the left, Use in the middle, Cancel at the right (p. 170), and an Edit menu with **Reset to Defaults**, **Last Saved**, **Restore** (to the state when the editor opened) and **Undo** (p. 172). Shared settings files are watched by notification, so a change applies to running programs (p. 171).
- **Presets as documents:** alternative settings files with icons; double-clicking one applies it (its Default Tool is the editor), for example "an alternate pointer he favors when working with a paint program" (p. 166). Editors run headless from the Shell: `FROM,EDIT/S,USE/S,SAVE/S,PUBSCREEN/K` (p. 173).
- **Prefs in moderation:** "Don't add a preferences item just because you couldn't reach a decision … Don't add a preferences item just because it's technically feasible … (Note: we speak from experience here. Trust us on this one.)" The **90% rule**: if 90% prefer A and all but the most obstinate of the rest can live with A, make no preference; "it is far easier to add a control next version than it is to take one away" (p. 162).
- Application settings belong in the application's Settings menu, not a separate editor, unless the program has no GUI or the setting is hardware-wide (pp. 163–164). The load order is the `SETTINGS` argument, then `<basename>.prefs` beside the program, then `ENV:<basename>/`, then built-in defaults; save back to where they were loaded from (pp. 168–169).
- **"The user should also have ultimate control over what icons look like."** Release 2 applications must stop hard-coding project icons and ship them as `def_<type>.info` in `ENV:<basename>`, looked up before the system default, so the user can redraw them in IconEdit (pp. 174–175).

---

## Cited findings: reception, then and now

Grades follow the survey: **Primary** (Commodore or developer documentation), **Opinion** (a named expert, a magazine or a retrospective), **Crowd** (forum or comment sentiment), **Unverified** (a search snippet or an uncited claim). Wikipedia, GUIdebook and classiccmp could not be fetched directly in this pass. Wikipedia was read as raw wikitext; the other two are known only from search snippets.

### Right-button menus

- **Primary.** The RKM *Libraries Manual* describes the behaviour without giving a reason: the menu button "displays the menu bar in the screen's title area … The menu bar and menu items only remain visible while the menu button is held down". It also says there is "no 'standard menu' that appears in every menu bar" ([RKM node017B](https://discmaster.textfiles.com/file/18/Amiga%20Developer%20CD%20v2.1.iso/Reference/HTML/Libraries_Manual_guide/node017B.html?html=true)). Drag-selection across several items is in [Intuition Menus](https://wiki.amigaos.net/wiki/Intuition_Menus). **No Commodore engineer or Style Guide author was found explaining why the bar is hidden.**
- **Primary (third-party).** MagicMenu, "replacing Intuition's menus since 1993", added pop-up menus at the pointer, sticky (click-to-open) menus and transparency. Its most technical feature is a "non-blocking mode": stock Intuition holds all other screen output while a menu is open. Its own guide calls it "a hack or kludge" and offers Alt to fall back to Intuition ([readme](https://ftp.fau.de/aminet/util/wb/MagicMenu_3.1.readme); [guide](https://discmaster.textfiles.com/file/4768/Amiga%20Plus%20CD%20-%201999%20-%20No.%202.iso/System-Boost/Menus/MagicMenu/MagicMenu.guide/MagicMenu.pdf); [2.35 changes](https://aminet.net/package/util/wb/MagicMenu_2.35)). Its popularity is inferred from its features and its long life; no fetchable forum consensus was found.
- **Primary.** AmigaOS 4 made pointer-position menus an OS setting: menus "can appear at the top of the Workbench screen, or at the mouse pointer position (depending on your GUI settings)" ([AmigaOS wiki](https://wiki.amigaos.net/wiki/Using_the_Workbench_menus)). This is a **reversal** in the survey's sense: a third party, and later the vendor, softened the original design.
- **Crowd.** The bar doubled as a status bar when not in use, and in DeluxePaint "the user had to move the mouse to top of the screen" ([squeak-dev, 2005](https://lists.squeakfoundation.org/pipermail/squeak-dev/2005-March/089179.html)).
- **Opinion (general).** A mouse-invoked menu "provides no visual clue to its existence" ([InformIT](https://informit.com/articles/article.aspx?p=789401)). This criticism is not Amiga-specific, but it fits.

### Screens

- **Primary.** Dragging a screen down "will reveal any screen(s) behind it", and Left-Amiga drags from anywhere on the screen ([RKM node00FB](https://discmaster.textfiles.com/file/18/Amiga%20Developer%20CD%20v2.1.iso/Reference/HTML/Libraries_Manual_guide/node00FB.html?html=true)).
- **Opinion.** Carl Svensson explains screens as a memory and hardware economy: a 2-colour screen for text, a 32-colour one for painting. He admits "the actual usefulness of screen dragging is limited, at least in my personal workflows", and that dragging "usually feels a bit cumbersome" ([datagubbe.se](https://datagubbe.se/amscr/)). Thom Holwerda calls the feature "stunning" on 7 MHz machines ([OSNews, 2026](https://www.osnews.com/story/146031/amiga-screens-a-orimer/)). Reviewing AmigaOS 4.1, though, he found draggable screens "very difficult to configure", working "with a small number of applications" ([OSNews, 2009](https://www.osnews.com/story/21826/sam440ep-amigaos-41/4/)).
- **Opinion/Crowd.** Screens "feel much more like having multiple physical monitors connected" than virtual desktops do ([robotplanet.dk](https://www.robotplanet.dk/amiga/lost_technologies)).
- **Not copied.** Virtual desktops (vtwm 1990, later Spaces and Task View) took the multiple-environment idea, but not per-screen resolution and palette, and not the drag-to-reveal ([Wikipedia: Virtual desktop](https://en.wikipedia.org/wiki/Virtual_desktop)). BeOS workspaces, with per-workspace resolution and depth, are the nearest later relative; see Inferences.

### ARexx

- **Primary.** It was a strong recommendation, not a hard rule. Its minimum fifteen commands are also on the [AmigaOS wiki copy of the guide](https://wiki.amigaos.net/wiki/UI_Style_Guide_ARexx).
- **Opinion (period, academic).** Eric Giguère, REXX Symposium 1991: "These days all Amiga text editors (and most other applications) are ARexx-aware. Unfortunately, their ARexx command sets are completely incompatible … macros have to be rewritten from scratch for each text editor." He presents the Style Guide's command list as the fix ([RexxLA PDF](https://www.rexxla.org/presentations/1991/rexx91-005.pdf)).
- **Crowd (period).** A 1990 Usenet objection: "Simply taking every command that a program has and creating an AREXX equivalent for it isn't a good way to develop a standard" ([comp.sys.amiga.tech](https://utzoo.superglobalmegacorp.com/usenet/b189/comp/sys/amiga/tech/16266.txt)).
- **Moderate (a count).** An Aminet list from 1993 names about 242 ARexx-capable products ([ARexxAppList](https://discmaster.textfiles.com/view/3278/Aminet%20-%20June%201993%20%5BWalnut%20Creek%5D.iso/aminet/util/rexx/arexx_01_93applist.lzh/ARexxAppList)).
- **Crowd.** "By itself, AREXX was pretty lame. As a global scripting language that could tie arbitrary applications together, it was wonderful" ([Slashdot, 2004](https://developers.slashdot.org/story/04/02/17/193213/rexx-for-everyone)). The language is disliked and the port is loved.
- **Opinion.** AppleScript (1993) won fame through English-like syntax and recordability, while ARexx stayed a cult favourite ([Generation Amiga, 2026](https://www.generationamiga.com/2026/05/26/amiga-arexx-vs-applescript-a-forgotten-battle-in-computer-automation/)). No good source comparing it with OLE Automation or D-Bus was found.

### MUI, ClassAct and ReAction

- **Primary (via Wikipedia, citing MUI docs).** Stefan Stuntz's stated goals for MUI were font sensitivity, resizable windows, a user-changeable look, keyboard control, an ARexx port and Commodities iconify for every application, and opening on any screen. Layout is computed at run time from the user's settings, which can be global or **per application**. MUI is shareware. MorphOS ships it unrestricted; on AmigaOS a key is still needed to unlock all user settings ([Wikipedia: MUI](https://en.wikipedia.org/wiki/Magic_User_Interface)). This is the closest historical precedent for HIG-D5: the user, not the developer, sets the look of each application.
- **Primary.** Stuntz's own documentation concedes that a base 68000 "could be a tad slow" because of the layout calculations, and the 3.7 changes file opens "Still not registered for MUI yet?" ([mui.doc](https://discmaster.textfiles.com/view/14316/Meeting%20Pearls%20Vol%201%20(1994).iso/installed_progs/dev/mui/docs/english/mui.doc); [3.7 changes](https://discmaster.textfiles.com/view/20460/EnigmA%20AMIGA%20RUN%2015%20(1997)(G.R.%20Edizioni)(IT)%5B!%5D%5Bissue%201997-02%5D%5BPLANET%20CD%20V%5D.iso/mui37/mui/docs/changes)).
- **Crowd/Unverified.** On a 1998 list: "The anti MUI movement was some sort of hysteria". MUI "did slow down the system a little … noticable on my A3000" (classiccmp, search snippet only). The bloat, nag-screen and "every MUI app looks different" complaints are crowd sentiment. No measured comparison was found.
- **Primary/Opinion.** ClassAct, built on BOOPSI and "modeled after the future direction Commodore had envisioned", became ReAction in OS 3.5 (1999). It remains the system toolkit of OS 3.2 to 4.1 ([Wikipedia: ReAction](https://en.wikipedia.org/wiki/ReAction_GUI)). ReAction follows the system look; MUI lets each user restyle each application. That is the Amiga's own version of the stopthemingmy.app dispute, settled the other way.
- **Opinion.** Hans de Ruiter, an AmigaOS 4 developer, 2024: MUI is "the most capable GUI system on AmigaOS, and by a fair margin", and "MUI gadgets support full drag and drop, which ReAction is still missing" ([Kea Sigma Delta](https://keasigmadelta.com/?p=8989)). Another view: "if you want to support all Amiga and alike OSes, MUI is the only choice" ([Hugi 37, 2012](https://hugi.scene.org/online/hugi37/hugi%2037%20-%20demoscene%20forum%20kas1e%20gui%20on%20amiga%20today.htm)). **Crowd/Unverified:** an Aminet review of OS 3.9 says "ReAction sucks visually" (snippet only).
- **Primary.** MorphOS uses MUI as its native toolkit, and its Ambient desktop is built on it. AROS has Zune, an open MUI-compatible clone, under its Wanderer desktop ([Wikipedia: MUI](https://en.wikipedia.org/wiki/Magic_User_Interface)). In effect, the third-party toolkit that delivered user-owned presentation won two of the three successor systems.

### Workbench 1.x to AmigaOS 4

- **Opinion/Unverified.** Workbench 1.x used blue and orange, reportedly "to give high contrast on even the worst of television screens" (Wikipedia, marked citation needed). Workbench 2.0 (1990) brought GadTools, BOOPSI, the bevelled 3D look (recessed for read-only, flat for labels, raised for interactive), a standard Settings menu, Save/Use/Cancel preferences, Commodities, and later Datatypes and Locale. Workbench 3.5 and 3.9 brought ReAction, GlowIcons and NewIcons, replacing "the default all-metal gray 4/8 color scheme" ([Wikipedia: Workbench](https://en.wikipedia.org/wiki/Workbench_(AmigaOS))).
- **Opinion (period).** *COMPUTE!*, January 1991: some owners were "concerned" about 2.0. The column praised the "much-improved new icon system" and the new colours ([COMPUTE! 125](https://www.atarimagazines.com/compute/issue125/A6_Opening_new_windows.php)). No contemporary review of the Style Guide itself was found.
- **Opinion.** Holwerda on AmigaOS 4.1's compositing: transparent window dragging is "not a particularly useful feature", and the system "seems to cater too much to the past" ([OSNews, 2009](https://www.osnews.com/story/21826/sam440ep-amigaos-41/)).

### Why it is remembered fondly, and what critics said

- **Opinion.** Svensson praises how the Amiga "combined the CLI and GUI", along with Tool Types, assigns, Datatypes, and ARexx as "glue". He also calls Workbench 1.3 "garish" and ARexx "somewhat dated" ([datagubbe.se](https://datagubbe.se/ltmag/)).
- **Opinion/Crowd.** Clicking a window does not raise it, because "being in direct control over what is in front yourself, is actually faster". Dialogs never freeze their parent window. Datatypes "should simply be a part of the operating system" ([robotplanet.dk](https://www.robotplanet.dk/amiga/lost_technologies)).
- **Crowd.** OSNews commenters praise icons that can set environment variables and launch helpers ("a very powerful system"), and the consistency of keyboard and Shell templates ([OSNews, 2021](https://www.osnews.com/story/133791/personal-computing-on-an-amiga-in-2021/)). The article's author, Holwerda, found the modern Amiga-likes "convoluted, incomprehensible, and frustratingly difficult to use".
- **Opinion.** On consistency: before 2.0, menu layouts varied by application and customisation was "seen as chaotic" (Wikipedia, Criticisms). That is the problem the 1991 guide was written to fix.
- **Opinion.** Holwerda calls Workbench a "severely broken spatial file manager". Drawers remember their window but "never the locations of the files inside it", and the Snapshot workaround is something the user should not need: "nor should it have to" ([OSNews, 2009](https://www.osnews.com/story/21826/sam440ep-amigaos-41/4/)).

---

## Inferences for KaOS

1. **HIG-D5 has a classic precedent, and a classic warning.** The 1991 guide already treats palette, fonts, pointer, screen mode, backdrop, default icons, key bindings and even an application's scripting port name as the user's. That is the strongest pre-2012 support in the survey for "themes reach every application". The warning is the Topaz 8 fallback (pp. 54, 73). A rule that applications must adapt to the user's fonts, with no layout engine to make adapting cheap, produced applications that ignored the user's fonts or fell back to a tiny one. The user-ownership rule held only once MUI made font-sensitive layout automatic, and MUI's own author conceded the cost on a 68000. KaOS should not state HIG-D5 without the toolkit guarantee behind it. The Interface Kit's layout API must make font- and scale-correct layout the default path, and fixed-pixel layout the hard one. This is Winograd's enforcement lesson (survey §1) seen from the other side.
2. **Depth as a signifier is old canon, not nostalgia.** Raised means available or modifiable, recessed means read-only, and a pressed button becomes recessed (pp. 20–21, 68). That is CP-22's semantic richness and CP-3's signifier at rest, stated in 1991 with a reason. It answers "flat is boring" with something that is also a usability rule.
3. **Colour freedom needs semantic roles and a luminance test.** Amiga users could load any palette, so applications had to "examine the new palette to assign the appropriate colors" (p. 16). Every functionally significant colour also had to contrast by luminance with its neighbours, checked in grey-scale (pp. 16–17). That is CP-20's contrast floor, stated for user palettes. KaOS themes should be expressed as semantic roles: Intuition's pens, or Be's `ui_color` constants. The theme engine, not each application, should refuse a theme that breaks the floor.
4. **A scripting port should be required, and its vocabulary standard.** KaOS already keeps BeOS scripting whole (HLD-04 §4.13). What the Amiga adds is policy:
   - Every application is scriptable because the toolkit makes it so. BeOS's `BMenu` suite already lets a script invoke any menu item (`B_EXECUTE_PROPERTY` on `MenuItem`; [BeBook: BMenu](https://www.haiku-os.org/legacy-docs/bebook/BMenu.html)). CP-1 (every command in a menu) plus that suite makes every command scriptable for free. MUI did the same on the Amiga by giving every MUI application an ARexx port.
   - Scripting by menu label breaks under localisation, as the Amiga foresaw (p. 18). KaOS needs a small set of reserved, unlocalised command names, an analogue of ARexx's fifteen: New, Open, Save, Save As, Close, Print, Quit, Cut, Copy, Paste, Clear, Undo, Redo and Help. They bind to the standard `B_*` message constants already behind the standard menu items.
   - A client must be able to list every command an application accepts, like ARexx `HELP`. `B_GET_SUPPORTED_SUITES` is the mechanism; the HIG would make it a requirement.
   - The two models differ. ARexx is verb-first (`SAVEAS NAME foo`); BeOS scripting is property-first (`set Value of Slider 2 of Window 0`). They are complementary: a standard verb set can be expressed as `B_EXECUTE_PROPERTY` on named commands. Giguère's 1991 complaint, that every editor's ARexx command set was "completely incompatible", is exactly what a standard set prevents.
   - Capability policy still decides who may script whom (architecture §4.3).
5. **Macro recording and user-built UI follow from 4.** ARexx's `LEARN`, `KEYBOARD`, `MENU` and `BUTTON` commands (pp. 135–138), the User menu (p. 87), user-owned function keys (p. 149) and "bind any application function … to a key" (p. 145) apply HIG-D5 to *behaviour*, not only appearance. On KaOS the idea is cheap: a looper can record the scripting messages it receives, and the Interface Kit can offer a per-application User menu and key-binding table. This is a candidate, not a must, and the 90% rule (inference 12) applies to it.
6. **Screens map onto workspaces.** An Amiga screen is a presentation context with its own resolution, palette and fonts, and the user decides which one an application opens on (p. 37). Haiku workspaces already carry their own resolution, colour depth and refresh rate ([Haiku User Guide: Screen](https://www.haiku-os.org/docs/userguide/en/preferences/screen.html)) and their own backdrop. Letting a KaOS workspace also carry its own theme, scale and density (HIG-D4) would deliver the useful half of Amiga screens. A HiDPI workspace could sit beside a dense one, or a dark-room theme beside a daylight one. The other half is the partly dragged-down screen that reveals the one behind. It depended on Amiga display hardware, and even admirers find it "cumbersome" and of "limited" use (Svensson). It is not worth chasing on a compositor. Private screens map to exclusive full-screen mode, which the guide limits to real need (p. 36).
7. **The user decides where an application opens.** `PUBSCREEN` (pp. 37, 96, 108) generalises to a launch preference naming a workspace or a display, and applications should not override it. This fits BeOS's workspace bitmask.
8. **Split the modifier by owner.** Left-Amiga belongs to the system and Right-Amiga to the application (pp. 144, 147). KaOS already separates Command from Control (CP-15). The Amiga rule suggests a further step: reserve one modifier, or one side of the keyboard, for the window manager and the system, never for applications. That bears on the open question about Ctrl+Alt and AltGr.
9. **No keyboard default on an alert the user did not cause.** The Amiga's ban on Return-to-OK (pp. 56, 145) conflicts with the canon (Enter on the safe default, CP-12), and KaOS should not follow it in general. Its reason is sound but narrow: an asynchronous requester can appear while the user is typing elsewhere and swallow a keystroke. The transferable rule: a window the user did not cause must not take keyboard focus or accept Enter until the user has acted on it. BeOS's `B_AVOID_FOCUS` makes this implementable.
10. **Button order: one more vote, still no evidence.** The Amiga puts the positive choice at the lower left and Cancel at the lower right (p. 59), the Windows family's order, and HIG-D3 chose the opposite. The guide gives no reason beyond convention. The dispute table should list the Amiga; it does not change HIG-D3.
11. **Use / Save / Cancel refines CP-11.** The Amiga separates "apply for this session" from "make permanent". It also gives Reset to Defaults, Last Saved and Restore as distinct operations (pp. 166, 172). KaOS's live apply with Revert and Defaults covers most of this. "Last Saved" and a session-only trial are worth adding for display and theme settings, where a bad choice can make the screen unreadable. Presets as double-clickable documents (p. 166) suit BeOS's file-centred Tracker: a theme or keymap becomes a file the user can keep, copy and open.
12. **Prefs in moderation, and the 90% rule, bound HIG-D5.** The guide's warning (p. 162) is the counterweight to "everything is a preference". It also explains HIG-D1 well: menu placement became a preference because habit splits users roughly evenly, which is exactly the case the 90% rule exempts. The HIG can adopt the rule as its test for new preferences.
13. **The Amiga's menu bar is a third placement, and its users improved it in the field.** It is a global bar at the screen edge, which keeps Fitts's edge advantage. It is hidden until called and shows the active window's menus. *(Corrected by the owner, 2026-12-21: it saved no space. On Workbench the screen's title bar was always present; it showed the screen title and status, and the right button switched the same strip to the active program's menus. Its purpose was to share and disambiguate one strip, not to save space.)* The field record is clear about its costs. MagicMenu (1993 onward) replaced Intuition's menus to add sticky (click, not hold) menus, pop-up menus at the pointer, and non-blocking rendering. AmigaOS 4 later made "at the pointer" an OS setting. So the hold-to-show bar was a good idea with three fixable faults: the hold, the travel, and the system freeze while it was open. For KaOS, a global bar shown on demand is a possible variant of HIG-D1's global bar. It cannot use the secondary button, which BeOS gives to context menus, and it should be sticky.
14. **Every command reachable three ways.** The guide's three equal interfaces (GUI, Shell, ARexx) restate CP-1 and CP-2 for automation. A command that exists only in the GUI is a wall for a script, and one that exists only in a script is invisible to a novice. In KaOS terms: every command is in a menu (CP-1), every menu command is scriptable (inference 4), and every command can be bound to a key (inference 5).
15. **What Amiga users remember fondly is mostly about control and glue, not looks.** The convergent praise (B and C grades) is for the CLI and GUI working together, Tool Types, ARexx as "glue", Datatypes, dialogs that never freeze their parent, and click-to-focus without raise. The criticism is of inconsistency before 2.0, a "garish" 1.x palette, MUI-versus-ReAction fragmentation, and a spatial file manager that forgot icon positions. That fits the survey's pattern: people miss lost capability more than a lost look.

---

## Gaps

- **No stated rationale for the hidden menu bar** was found in the guide, the RKM, or any engineer's recollection. Whether it was a design choice or a hardware economy (no permanent bar on a 200-line screen) is unknown.
- **The requester shortcuts contradict each other** in the printed guide (p. 56 against p. 144, both checked against the scan). Which assignment shipped in Release 2's IControl defaults was not verified.
- **Intuition's pen roles** (`DrawInfo` pens such as SHINEPEN, SHADOWPEN, FILLPEN and TEXTPEN), which implement the 3D look and palette remapping, are in the RKM, not the Style Guide, and were not read this session. The pen list above is from general knowledge and is **unverified**.
- **No measured evidence** of any kind: no study of hold-to-show menus, screens, ARexx adoption beyond a 1993 product count, or MUI's performance. Everything beyond the primary documents is opinion or crowd.
- **No contemporary review** of the 1991 guide, of Workbench 2.0 beyond one *COMPUTE!* column, or of MUI in the 1990s magazines (*Amiga Format*, *CU Amiga*, *Amiga World*) was retrieved.
- **The MUI debate** is known mostly from crowd snippets. The per-application prefs mechanism was read via Wikipedia, not from the MUI documentation itself, and MUI's current licence terms on AmigaOS were not checked.
- **Commodities Exchange, Datatypes and Locale** (Release 2.1–3.0) are mentioned in the guide only through Tool Types and the glossary, and were not researched. Commodities, the user-installable hotkey and input filters with a common control panel, may deserve their own look as a precedent for user-bindable global keys.
- **The RISC OS Style Guide** remains unread (see `classic_hig_canon.md`).

---

## Proposed survey changes

Draft text for `00-survey.md`, in the survey's style. Nothing here has been applied. Section and row positions refer to Draft 1 (2026-12-21).

### P1. §1, new subsection after "Where they disagreed" (after the paragraph on pointer-first minority systems)

> ### The wild card: AmigaOS
>
> Commodore's *Amiga User Interface Style Guide* (1991, for AmigaOS 2.0) is the one classic guide whose stated philosophy is "Power to the User" (pp. 6, 141), and it means the user owns the presentation. The user chooses the screen an application opens on, its fonts, its palette, its pointer, its default icons and its key bindings. Applications must lay themselves out for the user's font (p. 17) and re-map their colours to the user's palette (p. 16), and "the user should also have ultimate control over what icons look like" (p. 174). The guide gives the GUI, the Shell and ARexx equal standing and asks every application to support all three (p. 10). An application that supports scripting must do so through ARexx, the system-wide scripting and inter-application port, with fifteen reserved standard commands (pp. 115, 122–125).
>
> Several of its rules agree with the canon. Unavailable items are ghosted, never selectable; check marks mark toggles; an ellipsis marks more input. It prefers non-modal requesters, and "Cancel" must mean a true revert, otherwise the label is "Stop" (pp. 45, 59, 76–77). It caps menus at about a dozen items and submenus at about six, and puts rarely used menus in the middle of the bar because "the user can most easily access the outside menus" (p. 75). Its 3D look gives depth a meaning: raised is actionable, recessed is read-only, and a pressed button becomes recessed (pp. 20–21). Every functionally significant colour must contrast by luminance with its neighbours in grey-scale, under any palette (pp. 16–17). Left-Amiga is reserved for the system and Right-Amiga for applications (pp. 144, 147), and the keyboard can drive the pointer and both buttons (p. 143).
>
> It disagrees with the canon in two places. The positive button sits at the lower left and Cancel at the lower right (p. 59). Return must never activate OK, because a requester the application raised on its own could swallow a keystroke meant for another program (pp. 56, 145).
>
> It also has a weak point. Its toolkit had no layout engine, so the sanctioned answer to a user font that did not fit was to "revert to the Topaz 8 font" (pp. 54, 73). User ownership of the presentation became real only when the third-party MUI toolkit made font-sensitive, per-application user-styled layout automatic ([Wikipedia: MUI](https://en.wikipedia.org/wiki/Magic_User_Interface)). See [`amiga_style_guide.md`](survey-notes/amiga_style_guide.md).

### P2. §1, the canon table: cell additions

Append to the third column ("GNOME 2 / Haiku / Be / OpenStep"), and rename that column "GNOME 2 / Haiku / Be / OpenStep / Amiga":

| Row | Text to append |
|---|---|
| Every command in a menu | Amiga: menus give "an outline-like overview of what functions are offered by a program" (Style Guide 1991, p. 71) |
| Keyboard reaches everything | Amiga: every gadget and menu item keyboard-selectable; Amiga + Alt and cursor keys drive the pointer and both buttons (pp. 141, 143) |
| Dim, don't hide | Replace "—" with: Amiga: ghost unavailable menus, items and gadgets; "Never allow the user to select something that does nothing" (p. 76) |
| Ellipsis means "more input needed" | Amiga: yes, for menu items and buttons (pp. 59, 77) |
| Toggles | Amiga: check mark, indented; never an on/off submenu (p. 74) |
| Default and Cancel | Amiga is the exception: never bind Return to OK (p. 56) |
| Verb labels | Amiga: "Print", not "Printer"; "Stop", not "Abort"; "Cancel" only if it truly reverts (pp. 58–59, 76) |
| Modeless by default | Amiga: "Modal requesters confine the user's movements — that is always something to avoid if possible" (p. 45) |

### P3. §1, the disputes table

Amend the **Button order** row's Positions cell to read: "Mac, GNOME 2, BeOS: affirmative rightmost, Cancel to its left. Aqua puts a destructive third button 'at least 24 pixels away'. Windows, KDE, CUA and Amiga (1991, p. 59): OK or the positive choice first, Cancel at the lower right".

Amend the **Menu bar placement** row's Positions cell by appending: "Amiga: global at the screen edge, but shown only while the right button is held. MagicMenu (1993) made it sticky, at the pointer and non-blocking, and AmigaOS 4 made 'at the pointer' a setting".

Add two rows:

| Dispute | Positions | State of the evidence |
|---|---|---|
| **Return on the default button** | Canon: Enter activates the safe default. Amiga 1991: never bind Return to OK, synchronous or not, and give no keyboard equivalents at all on requesters the application raised by itself (pp. 56, 145) | No study. The Amiga's reason (a stray keystroke into an unexpected alert) is sound but covers only alerts the user did not cause. **Opinion** |
| **Who styles an application** | System look for every application (ReAction on AmigaOS 3.5+, GNOME's "don't theme our apps"). The user styles each application (MUI: settings global or per application). The vendor styles its own (custom-drawn apps) | No study. MUI became the native toolkit of MorphOS and, as Zune, of AROS; an AmigaOS 4 developer calls it "the most capable GUI system on AmigaOS, and by a fair margin" ([Kea Sigma Delta](https://keasigmadelta.com/?p=8989)). Bloat and slowness complaints are **crowd**; MUI's author conceded slowness on a 68000. **Opinion + crowd** |

### P4. §3, new subsection after "Haiku and the retro projects"

> ### AmigaOS and its successors
>
> The Amiga's users fixed its interface in the field, and the fixes point the same way as the survey's reversals. MagicMenu (1993) replaced Intuition's hold-to-show menus with sticky menus, menus at the pointer, and a mode in which other programs keep drawing while a menu is open ([Aminet](https://ftp.fau.de/aminet/util/wb/MagicMenu_3.1.readme)). AmigaOS 4 later offered pointer-position menus as a setting ([AmigaOS wiki](https://wiki.amigaos.net/wiki/Using_the_Workbench_menus)). MUI delivered the font-sensitive, user-styled layout that the 1991 guide asked for but its own toolkit could not provide, and it became the native toolkit of MorphOS and AROS. ARexx was the most praised piece: "By itself, AREXX was pretty lame. As a global scripting language that could tie arbitrary applications together, it was wonderful" ([Slashdot](https://developers.slashdot.org/story/04/02/17/193213/rexx-for-everyone); **crowd**). Even so, by 1991 every editor had an incompatible ARexx command set, which is why the Style Guide reserved a standard one ([Giguère 1991](https://www.rexxla.org/presentations/1991/rexx91-005.pdf)). Screens, each with its own resolution and palette and draggable to reveal the one behind, are remembered as remarkable, but even admirers find the dragging "cumbersome" and of "limited" use ([datagubbe.se](https://datagubbe.se/amscr/); **opinion**). What users miss is control and glue: the Shell and GUI working together, Tool Types, ARexx, and dialogs that never freeze their parent ([datagubbe.se](https://datagubbe.se/ltmag/); [robotplanet.dk](https://www.robotplanet.dk/amiga/lost_technologies)). The criticism is of inconsistency between applications before 2.0, and later of the split between MUI and ReAction applications.

### P5. §7, amended candidate principles

| # | Amendment |
|---|---|
| CP-1 | Evidence: add "Amiga 1991 (p. 71)" |
| CP-15 | Replace with: "**A Command modifier separate from Control**, so shortcuts never clash with terminal control characters; **one modifier, or one side of the keyboard, is reserved for the system and window manager** and never used by applications". Evidence: add "Amiga Left-Amiga/Right-Amiga split (1991, pp. 144, 147)". Strength unchanged |
| CP-20 | Evidence: add "Amiga 1991: every functionally significant colour contrasts by luminance, checked in grey-scale, under any user palette (pp. 16–17)" |
| CP-22 | Append to the principle: "**Depth encodes affordance**: raised is actionable, recessed is read-only, pressed is recessed". Evidence: add "Amiga 1991 (pp. 20–21, 68)" |
| CP-23 | Append to the principle: "**The toolkit's layout engine makes this free**: font- and scale-correct layout is the default path, and themes are semantic roles that applications cannot bypass". Evidence: add "Amiga 1991 (user palettes, fonts, pointer, icons) and its Topaz 8 fallback; MUI's per-application user styling" |

### P6. §7, new candidate principles

| # | Candidate principle | Evidence | Strength |
|---|---|---|---|
| CP-26 | **Every application is scriptable, through one protocol, with a standard vocabulary.** The Interface Kit exposes every menu command through BeOS scripting (`B_EXECUTE_PROPERTY` on menu items, which `BMenu` already supports), so CP-1 makes every command scriptable at no cost to the developer. A small set of reserved, unlocalised command names (New, Open, Save, Save As, Close, Print, Quit, Cut, Copy, Paste, Clear, Undo, Redo, Help) means the same thing in every application, and a client can list everything an application accepts. Capability policy decides who may script whom | Amiga Style Guide 1991, ch. 9 (ARexx requirement, 15 reserved commands, "do not localise ARexx keywords", p. 18); Giguère 1991 on incompatible command sets; MUI's automatic ARexx port; BeBook `BMenu` scripting; HLD-04 §4.13 | Precedent + opinion; no study |
| CP-27 | **The user decides where an application is presented.** A workspace may carry its own resolution, scale, density and theme; the user can name the workspace or display an application opens on, and applications do not override it; exclusive full-screen only for real need | Amiga screens and "Respect user choice" (1991, pp. 34–37); Haiku per-workspace resolution and depth; HIG-D4, HIG-D5 | Precedent; no study |
| CP-28 | **A window the user did not cause does not take the keyboard.** An alert or panel raised by an application on its own does not take focus or accept Enter until the user has acted on it | Amiga 1991 (p. 56, asynchronous requesters); BeOS `B_AVOID_FOCUS` | Opinion (precedent) |
| CP-29 | **The user can rebind behaviour, not only appearance.** Any menu command can be bound to a key; function keys belong to the user; scripting can add menu items and record macros | Amiga 1991 (pp. 87, 137–138, 145, 149) | Precedent; candidate for the 90% test (CP-30) |
| CP-30 | **A preference must earn its place: the 90% rule.** No preference "because you couldn't reach a decision" or because it is feasible; if 90% prefer A and nearly everyone else can live with it, there is no preference. Even splits (HIG-D1, HIG-D2) qualify | Amiga 1991, p. 162 ("we speak from experience here") | Opinion |

### P7. §8, dimensions and constraints

Amend the **Menu placement** row's "What the evidence says" cell by appending: "The Amiga's on-demand global bar is a third form; users and later the vendor made it sticky and pointer-positioned (§3)".

Add a dimension:

| Dimension | Range to explore | What the evidence says |
|---|---|---|
| Depth vocabulary | How raised, flat, recessed and pressed are drawn (bevel, shadow, tone, outline) | Amiga 1991: depth states carry meaning; any material model must keep the four distinguishable |

Add constraints:

| Constraint | From |
|---|---|
| Raised, recessed and pressed states are distinguishable and mean actionable, read-only and pressed | CP-22 |
| The theme is expressed as semantic colour roles; every functionally significant pair passes a luminance check in grey-scale | CP-20, CP-23 |
| Holds together when two workspaces use different scales or themes side by side | CP-27, HIG-D4 |

### P8. §9, questions still open

Amend the first question: "Does Ctrl+Alt window management clash with AltGr on international keymaps, and which modifier or keyboard side should be reserved for the system (the Amiga reserved Left-Amiga)?"

Add:

| Question | Why it is open |
|---|---|
| Should the global menu bar (HIG-D1) have an on-demand form, shown on a held or tapped key, sticky, and optionally at the pointer? | The Amiga's bar shared one edge strip between status and menus (it saved no space; owner's correction) and kept the edge target, but hold-to-show, travel and blocking drew fixes; the secondary button is already BeOS's context menu |
| Should a workspace carry its own theme, scale and density, as an Amiga screen carried its own palette, resolution and fonts? | Haiku workspaces already carry resolution and depth; it would make HIG-D4 and HIG-D5 spatial; no evidence on use |
| Should the HIG *require* scriptability and a reserved command vocabulary (CP-26), and should the Interface Kit offer macro recording and a User menu (CP-29)? | ARexx is the most praised Amiga feature, but adoption was voluntary and its commands incompatible until the 1991 guide; cost on KaOS is mostly toolkit work |
| Should display and theme settings offer a session-only "Use" and a "Last Saved" revert beside live apply? | Amiga Use/Save/Cancel (1991, pp. 166, 172); a bad display or theme choice can make the screen unreadable |

### P9. Sources, new group

> **Amiga.** [Amiga User Interface Style Guide (Commodore-Amiga 1991, ISBN 0-201-57757-7), wiki copy](https://wiki.amigaos.net/wiki/UI_Style_Guide_Menus) · [RKM Libraries: Menus](https://discmaster.textfiles.com/file/18/Amiga%20Developer%20CD%20v2.1.iso/Reference/HTML/Libraries_Manual_guide/node017B.html?html=true), [Screens](https://discmaster.textfiles.com/file/18/Amiga%20Developer%20CD%20v2.1.iso/Reference/HTML/Libraries_Manual_guide/node00FB.html?html=true) · [AmigaOS wiki: Workbench menus](https://wiki.amigaos.net/wiki/Using_the_Workbench_menus) · [MagicMenu](https://ftp.fau.de/aminet/util/wb/MagicMenu_3.1.readme) · [Wikipedia: MUI](https://en.wikipedia.org/wiki/Magic_User_Interface), [ReAction](https://en.wikipedia.org/wiki/ReAction_GUI), [Workbench](https://en.wikipedia.org/wiki/Workbench_(AmigaOS)) · [de Ruiter on MUI and ReAction](https://keasigmadelta.com/?p=8989) · [Giguère 1991](https://www.rexxla.org/presentations/1991/rexx91-005.pdf) · [datagubbe.se on screens](https://datagubbe.se/amscr/) and [on the Amiga](https://datagubbe.se/ltmag/) · [OSNews on AmigaOS 4.1](https://www.osnews.com/story/21826/sam440ep-amigaos-41/) · [robotplanet.dk](https://www.robotplanet.dk/amiga/lost_technologies) · [Haiku User Guide: Screen](https://www.haiku-os.org/docs/userguide/en/preferences/screen.html) · [BeBook: BMenu](https://www.haiku-os.org/legacy-docs/bebook/BMenu.html).

Also add `amiga_style_guide.md` to the survey header's list of notes, if that list is ever made explicit. The header currently links only the `survey-notes/` directory.
