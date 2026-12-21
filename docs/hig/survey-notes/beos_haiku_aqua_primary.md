<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Primary-source interface guidelines: BeOS, Haiku, Aqua, Windows 7 dialogs and keyboard, OpenStep, and classic settings layout

These notes fill the Gaps in `classic_hig_canon.md`. They quote primary documents wherever this pass could fetch them. Provenance notes:

- **Haiku HIG:** read from the Haiku git repository (`docs/interface_guidelines/index.xml`). It is a DocBook draft by DarkWyrm dated 9-1-2006, with commits up to Aug 2024.
- **BeBook:** read from haiku-os.org/legacy-docs. Be Inc. / ACCESS, CC BY-NC-ND.
- **Aqua HIG:** read from a third-party mirror of Apple's *Apple Human Interface Guidelines*, "© 1992, 2001-2003, 2008 … Last updated: 2008-06-09" (Mac OS X 10.5 Leopard edition), at leopard-adc.pepas.com. developer.apple.com now redirects every legacy URL to the current HIG.
- **Win7 UX Guide:** read from learn.microsoft.com and the MicrosoftDocs GitHub source.
- **OpenStep:** *OpenStep User Interface Guidelines*, Sun part no. 802-2109-10, Rev A, Sept 1996, "Portions Copyright 1995 NeXT", from gnustep.org.

---

## 1. BeOS (BeBook, Be Newsletter): window tab, looks and feels, alerts, menus, keyboard, workspaces

### Takeaway
Be never shipped a standalone HIG. Its rules live in the BeBook API semantics: a look and feel system for windows, a BAlert whose rightmost button is bound to Enter, and B_COMMAND_KEY as the shortcut modifier, which is mappable to Alt. Roy West's 1996 newsletter article "Be User Interface Basics" adds the principles: be obvious, be graphical, be consistent, be responsive, be cooperative, apply settings immediately. Be explicitly "doesn't try to reinvent the GUI".

### Cited Findings
- **Principles (Be Newsletter 1-51, 27 Nov 1996, Roy West):**
  - "The BeOS doesn't try to reinvent the graphical user interface. Instead, it builds on the successful interfaces developed on a variety of platforms over the past dozen years… not beholden to bad UI design entrenched in legacy UI schemes."
  - **Be Obvious:** "All of an application's features should be visible as menu items or as buttons or other controls in windows or panels. Avoid implementing features that require users to hold down keys…, use the secondary or tertiary mouse buttons, or type commands… These techniques are great for shortcuts… but you should allow users to perform each action in a more obvious way first."
  - **Be Graphical:** direct manipulation ("rotate an object by dragging a handle") is preferred over select-then-command.
  - **Be Consistent:** "never create UI that behaves opposite to other well-known UI."
  - **Be Responsive:** show a status panel with Cancel (and maybe Pause) for long tasks, give drag-and-drop feedback at each step, and "When a user changes a setting, apply the new value immediately if possible. A second-best approach is to apply a setting when the user clicks a Set or Apply button. Avoid forcing users to restart an application."
  - **Be Cooperative:** don't change state "behind their backs".
  - Source: [Be Newsletter Issue 1-51](https://www.haiku-os.org/legacy-docs/benewsletter/Issue1-51.html)
- **Window looks (BeBook, BWindow, window_look):**
  - B_DOCUMENT_WINDOW_LOOK: "Large title bar, thick border, draggable 'resizebox'".
  - B_TITLED_WINDOW_LOOK: same as the document look "but with a less substantial 'resize corner'".
  - B_FLOATING_WINDOW_LOOK: "Small title bar, thin border, resize corner".
  - B_MODAL_WINDOW_LOOK: "No title bar, thick border, no resize control (by convention)".
  - B_BORDERED_WINDOW_LOOK: "No title bar, line border".
  - B_NO_BORDER_WINDOW_LOOK: "A borderless white rectangle."
  - Source: [BeBook: BWindow](https://www.haiku-os.org/legacy-docs/bebook/BWindow.html)
- **Window feels (BeBook):**
  - Normal; Modal Subset/App/All ("blocks all windows in its subset, app, or across the entire system"); Floating Subset/App/All. A floating subset or app window "is visible only if a window in its subset/app is frontmost". Modal-all and floating-all windows "are always visible in all workspaces". "Modal windows are drawn in front of floating windows."
  - Predefined types: B_TITLED_WINDOW = titled look + normal feel; B_MODAL_WINDOW = modal look + modal-app feel; B_FLOATING_WINDOW = floating look + floating-app feel.
  - Source: [BeBook: BWindow](https://www.haiku-os.org/legacy-docs/bebook/BWindow.html)
- **Window flags (BeBook):** "a window is normally movable, closable, resizable, and so on". The flags are opt-outs: B_NOT_MOVABLE, B_NOT_CLOSABLE, B_NOT_ZOOMABLE, B_NOT_MINIMIZABLE ("Prevents the user from hiding the window by double-clicking the title tab"), B_NOT_H/V_RESIZABLE, B_OUTLINE_RESIZE, B_AVOID_FRONT, B_AVOID_FOCUS and B_NO_WORKSPACE_ACTIVATION.
  - B_WILL_ACCEPT_FIRST_CLICK: "By default, the first mouse click in a non-active window activates the window, and then the mouse click event is thrown away." In other words, there is no click-through by default.
  - Minimize() "is invoked when the user double-clicks the window's title tab or selects the window from DeskBar's window list".
  - Zoom() picks the smallest of the screen, SetZoomLimits() and SetSizeLimits(). If the window is already at that size it toggles back to the previous frame.
  - Source: [BeBook: BWindow](https://www.haiku-os.org/legacy-docs/bebook/BWindow.html)
- **Workspaces (BeBook):** there are "32 potential workspace(s)". A window can be in several workspaces at once by bitmask, or in B_ALL_WORKSPACES. "Usually a window appears in just one workspace." Selecting a window in the Deskbar list normally switches to that window's workspace. B_NOT_ANCHORED_ON_ACTIVATE instead brings the window to the current workspace. — [BeBook: BWindow](https://www.haiku-os.org/legacy-docs/bebook/BWindow.html)
- **Tab sliding (R4, 1998):** Tracker windows gained sliding tabs: "Hold down the Shift key and drag the tab across the top of the window". Dragging a tab while pressing a function key moves the window to another workspace. — [BeOS R4 User's Guide release notes (typewritten.org)](https://typewritten.org/Manual/Be/BeOS/R4/User's%20Guide/Release%20Notes/index.html) (via search summary; page not opened)
- **BAlert button conventions (BeBook):**
  - An alert has 1 to 3 buttons, indexed 0–2 "left to right". The title "isn't actually displayed in the panel" because an alert has no title tab.
  - The text "should describe the reason the panel is being shown".
  - "A given button can have only one shortcut except for the rightmost button, which… is always mapped to B_ENTER. If you create a 'Cancel' button, you should give it a shortcut of B_ESCAPE."
  - B_OFFSET_SPACING: "the leftmost button is shifted left to separate it from its neighbor(s). You should use this configuration for an alert that has a (leftmost) 'Cancel' button."
  - Five icon types: empty, info, idea, warning, stop.
  - Button widths: B_WIDTH_AS_USUAL, B_WIDTH_FROM_WIDEST or B_WIDTH_FROM_LABEL.
  - So the BeOS order is Cancel at the far left and offset, the default (Enter) button at the far right: Mac-like.
  - Source: [BeBook: BAlert](https://www.haiku-os.org/legacy-docs/bebook/BAlert.html)
- **Modifier keys (BeBook):** "B_COMMAND_KEY: In combination with a character key, performs a keyboard shortcut." B_CONTROL_KEY "Turns alphabetic keys into control characters". B_OPTION_KEY maps keys to alternative (extended) characters. B_MENU_KEY "Pops open a menu". "The Menu key maps to Shortcut + Escape (where Shortcut is either Alt, Command, or Control, depending on the user's preferences and keyboard)." — [BeBook: Modifier Keys](https://www.haiku-os.org/legacy-docs/bebook/TheKeyboard_ModifierKeys.html)
- **Menus (BeBook):**
  - A BMenuBar defaults to B_ITEMS_IN_ROW, resizes to fit, and is placed per window. It "Initiates mouse tracking and keyboard navigation of the menu hierarchy."
  - In BMenu, shortcuts "are displayed in the right margin and check marks in the left".
  - Triggers (underlined navigation letters) are "displayed to the user only if they're enabled, and only when keyboard actions can operate the menu… If triggers are ever enabled for a menu, they should always be enabled."
  - MenusBeginning() is a hook so the app can update item state before display.
  - Sources: [BeBook: BMenuBar](https://www.haiku-os.org/legacy-docs/bebook/BMenuBar.html); [BeBook: BMenu](https://www.haiku-os.org/legacy-docs/bebook/BMenu.html)

### Inferences
- The BeOS model is a Mac-style button order (affirmative rightmost, Enter-bound; Cancel offset leftmost) combined with per-window menu bars (Windows-style placement) and a remappable command modifier on Alt. It cleanly separates Command (shortcuts) from Control (terminal control characters). That separation is a strong precedent for KaOS: it avoids the Ctrl-C conflict that Windows and Linux terminals have.
- The look × feel matrix is a compact, orthogonal vocabulary for window types. Subset feels (palettes and modals scoped to a group of windows) are something neither Mac nor Windows formalised.

### Gaps
- No Be-authored UI guidelines document beyond the 1996 newsletter article was found. West promised details "in a forthcoming edition of The Be Book", but the archived BeBook has no UI-guidelines chapter. The BeOS R3/R4 User's Guide PDFs (ftp.icm.edu.pl, sunsite) were not read.
- BeOS control metrics (button heights, spacing) are not specified in the BeBook. Controls size from font via GetPreferredSize. No Be pixel table exists that I could find.
- The BeBook Tracker and Deskbar special-topic pages are API-only (add-on protocol, BDeskbar). Tracker's spatial behaviour is documented through Haiku sources (section 2).

---

## 2. Haiku: HIG, layout conventions, Tracker, Deskbar, workspaces, replicants, font-relative sizing

### Takeaway
Haiku's HIG (DarkWyrm, 2006 draft, still in-tree) is the closest thing to a BeOS-lineage HIG. It covers:
- Command (Alt) shortcuts and a fixed standard list.
- A **Program / File / Edit / Search / Help** menu set in a per-window menu bar.
- Alerts with action-verb labels and no "Are you sure you want to quit?".
- **Live-apply settings with Revert and Defaults** buttons.
- Strict don'ts for tabs.
- Mandatory **font-relative sizing**.

Haiku's code makes all spacing a function of `be_plain_font` size: item spacing = ceil(0.85 × font size), label spacing = ceil(font/2), icon scale = font/12.

### Cited Findings: Haiku HIG (index.xml, 2006 draft)
- **Mouse vocabulary:**
  - Expected skills: single-click, primary double-click, secondary single-click and primary drag.
  - "Don't Use These": click-and-a-half, non-primary multi-click, 4+ clicks, drag with modifier keys, and secondary/tertiary click with modifiers.
  - Right-click is for context menus. Tertiary drag is for panning.
  - Wheel modifiers: Command zooms, Option scrolls one full page, Control changes font size.
  - Source: [Haiku HIG source](https://github.com/haiku/haiku/blob/master/docs/interface_guidelines/index.xml)
- **Standard accelerators (B_COMMAND_KEY):**
  - N New, O Open, S Save, Shift-S Save as…, P Print, W Close window, Q Quit.
  - C/X/V clipboard, A Select all, Z Undo, Shift-Z Redo.
  - F Find, G Find again, Option-F Replace window, L Replace and Find.
  - "," Settings window. B/U/I bold, underline, italic.
  - Tab/Shift-Tab keyboard navigation. Control-Tab switches programs.
  - "Do not use one of the system combinations for a task different from the list above." "The Command key should be the main shortcut key. The Option key is generally used to modify an existing shortcut with a closely related function."
  - Source: [Haiku HIG](https://github.com/haiku/haiku/blob/master/docs/interface_guidelines/index.xml)
- **Fitts's law:** "The easiest places for a user to click are the four corners of the screen and the pixel directly under the cursor… The Deskbar is in one corner of the screen for this reason." Labelled toolbar buttons are "inherently easier to click". Right-button pop-up menus are good because "the mouse doesn't have to move". "teeny controls slow users down." — [Haiku HIG](https://github.com/haiku/haiku/blob/master/docs/interface_guidelines/index.xml)
- **Menus:**
  - A menu item that opens a window carries the same name as that window. Ellipsis for further input, using the B_UTF8_ELLIPSIS character (Option + period).
  - Avoid submenus. A submenu with 6+ items should be promoted to a top-level menu.
  - Toggles use checkmarks, not label changes. With more than two states, list all states.
  - **Program** menu (always present): About… (no shortcut), Settings…, then a separator and Quit (Cmd-Q) at the bottom.
  - **File:** New (ellipsis only if it asks for something), Open…, Open recent ("no more than 5 items"), Close (Cmd-W; quits if it was the last window), Save (no ellipsis), Save as… (Cmd-Shift-S), Save all (with a defined walk-through of unnamed documents), Revert, Import from…, Export to… ("reserved for lossy conversions"), Page setup…, Print… (always shows the print window).
  - **Edit:** Undo/Redo, which are dynamic ("Undo Typing"), and "User operations which do not change document data, such as changing zoom levels… should not be included in Undo". Cut/Copy/Paste, where Paste is dynamic ("Paste Text"/"Paste Image"). Select all.
  - **Search:** Find… (the window "should then… disappear when the actual find is executed"), Find again.
  - **Help:** Open manual…, Go to website. "The manual should never be shown in a BAlert."
  - Source: [Haiku HIG](https://github.com/haiku/haiku/blob/master/docs/interface_guidelines/index.xml)
  - Conflict: the same document recommends "the last 10 opened or saved files in a submenu" in its Conventions chapter, versus "no more than 5" in its Menus chapter.
- **Windows:**
  - Look/feel use table: Document look for user documents, Titled for general use, Floating for tools, Modal for modal windows, Bordered for alert-type windows, Borderless for splash screens. Modal:All only for system-critical decisions such as shutdown. Floating:All for system monitors; "use this only when absolutely necessary".
  - Naming: the main window includes the app name. A window opened from a menu takes the item's name without the ellipsis. "Untitled" plus a number for new documents. "A titled window should never have an empty title bar."
  - Size: the initial size is the minimum needed to show all controls, and that is also the SetSizeLimits minimum. Remember size and position. "Do not arbitrarily restrict resizing."
  - Zoom: utility windows don't zoom. Document windows zoom to "the most sensible space"; an image viewer fits the image.
  - Placement: centre or slightly above. Subsequent documents are offset "by the window tab height in both directions".
  - Minimizing: documents may minimize; utility windows normally only close.
  - Click-through: B_ACCEPTS_FIRST_CLICK "As a rule… should not be used", except for monitors, Deskbar and helpers. Users can force it globally in Mouse preferences.
  - Modality: "By default, windows in BeOS operating systems are modeless… Most of the time the only reason to use a modal window would be if not doing so would make potential for the user to lose data."
  - Source: [Haiku HIG](https://github.com/haiku/haiku/blob/master/docs/interface_guidelines/index.xml)
- **Alerts:**
  - "It is *never* acceptable to ask the user 'Are you sure you want to quit?'" "Are you sure…" only for "undoable [sic] destruction of data, such as deleting a file instead of moving it to the Trash".
  - Use "OK" for notifications. "make the least destructive of the most common choices the default". "Avoid Yes / No button labels… use the name of the action… such as Save Changes / Discard Changes."
  - Over-asking trains reflexive confirmation.
  - Source: [Haiku HIG](https://github.com/haiku/haiku/blob/master/docs/interface_guidelines/index.xml)
- **Settings windows:** "When possible, have changes take place immediately instead of requiring the user to click OK. If you do this, provide buttons to revert changes and also to set the default values." Avoid unnecessary settings ("Use Ins key for paste", "Confirm Program Quit"). Use audience-appropriate language. — [Haiku HIG](https://github.com/haiku/haiku/blob/master/docs/interface_guidelines/index.xml)
- **Find windows:** they disappear once the search runs; a persistent one "places the program in a separate mode". Searches are case-insensitive by default. Regex search is only for programmer audiences. — [Haiku HIG](https://github.com/haiku/haiku/blob/master/docs/interface_guidelines/index.xml)
- **Open and Save panels:** remember the last location (fall back to Home), filter out unhandled types (but don't exclude untyped files), suggest a filename, and match the panel title to the task. — [Haiku HIG](https://github.com/haiku/haiku/blob/master/docs/interface_guidelines/index.xml)
- **Control do/don'ts** (Do and Don't columns parsed from the XML):
  - **Buttons:** Do use GetPreferredSize/ResizeToPreferred and leave padding. Don't make them "ridiculously large -- like 100 pixels square for the word 'OK'". Don't leave them blank, use them as labels or change the label font.
  - **Radio buttons:** Don't use more than 5–6 in a group (use a list instead).
  - **Control groups (BBox):** Don't nest them, put one around all controls in a window, or mix border styles.
  - **Sliders:** put the largest value at the right or top. Don't use one as a progress indicator.
  - **Text controls:** Don't "Arbitrarily limit the number of characters".
  - **Tabs:** Don't use them to select a mode, nest them, scroll them, "Place confirm / cancel buttons inside tabs", use tabs on more than one side, "Use one tab all by itself", "Use unlabelled icons for tab titles" or "Use a scrollbar to scroll a form inside a tab".
  - **Scrollbars:** Don't "Scroll forms".
  - **Menu fields:** Don't use them instead of a menu bar for the main program menu.
  - **Pop-up menus:** Do "Make pop-up menus sticky" and use them for context menus. Don't "Use the primary mouse button to show a context menu".
  - **Toolbars:** Don't scroll them or "Add a toolbar just for looks".
  - Source: [Haiku HIG](https://github.com/haiku/haiku/blob/master/docs/interface_guidelines/index.xml)
- **Look consistency and font-relative layout:**
  - "get colors for your program with ui_color()". "Determine the size of your controls dynamically - use the ResizeToPreferred and GetPreferredSize… based on font sizes obtained from the system instead of hardcoded values… use the new layout API." The stated aim is to serve both "tiny fonts" users and "older users who need larger font sizes".
  - "don't reimplement the look of the buttons and other standard controls just to make your application stand out."
  - Fonts: "Stick to the plain, bold, and fixed system fonts". "Control labels should always be in the system plain font and size". Use sentence capitalisation everywhere.
  - Source: [Haiku HIG](https://github.com/haiku/haiku/blob/master/docs/interface_guidelines/index.xml)
- **Responsiveness:** spawn worker threads so the window thread keeps redrawing, avoiding the "'blanking out' of a window" seen on Linux and Windows. — [Haiku HIG](https://github.com/haiku/haiku/blob/master/docs/interface_guidelines/index.xml)
- **Deskbar tray and replicants:**
  - Use the Deskbar shelf only for frequently updated information or frequently used functions. If the user would access it "less than once per session, don't use the Deskbar".
  - Replicants are "best left as an extra feature and not the primary mode of operation". Suggested minimum 32 px square. Don't rely on the dragger-handle menu because the handle may be hidden. Put a frame around the replicant and avoid bright colours and animation.
  - Source: [Haiku HIG](https://github.com/haiku/haiku/blob/master/docs/interface_guidelines/index.xml)
- **Spacing constants (Haiku source, 2024):** `B_USE_DEFAULT_SPACING` and `B_USE_ITEM_SPACING` resolve to `DefaultItemSpacing()`, which is `ceilf(be_plain_font->Size() * 0.85)`. The other constants are multiples of it:

  | Constant | Value |
  | --- | --- |
  | HALF | ×0.5 |
  | SMALL | ×0.7 |
  | WINDOW | ×1.0 |
  | CORNER | ×1.272 |
  | BIG | ×1.8 |
  | BORDER | max(1, item ÷ 11) |

  `DefaultLabelSpacing()` = `ceilf(font/2)`. `ComposeIconSize(size)` scales icons by `be_plain_font->Size()/12`, never below 1. — [ControlLook.cpp](https://github.com/haiku/haiku/blob/master/src/kits/interface/ControlLook.cpp); [HaikuControlLook.cpp](https://github.com/haiku/haiku/blob/master/src/kits/interface/HaikuControlLook.cpp); [InterfaceDefs.h](https://github.com/haiku/haiku/blob/master/headers/os/interface/InterfaceDefs.h)
- **Window tab and window management (Haiku User Guide):**
  - Shift-drag the yellow tab to slide it. Double-click the tab to minimize (Ctrl-Alt-M). Right-click the tab or border to send the window to the back.
  - Zoom (Ctrl-Alt-Z) fills the screen "without obscuring the Deskbar". Hold Shift to cover it as well. Tracker windows zoom "to best fit the contents".
  - Border: left-drag moves the window, right-drag resizes it.
  - Ctrl-Alt highlights the nearest borders for right-drag resizing; Ctrl-Alt plus left-drag moves the window from anywhere.
  - Stack & Tile: hold Opt while dragging a tab onto another tab to stack, or near a border to tile. Groups move and resize together.
  - Source: [Haiku User Guide: GUI](https://www.haiku-os.org/docs/userguide/en/gui.html)
- **Replicants (User Guide):** they show a dragger handle at the bottom right when Deskbar's "Show replicants" is on. Drag the handle to the Desktop; "the Replicant's originating app doesn't have to be started for it to work". Right-click the handle for About and Remove. — [Haiku User Guide: GUI](https://www.haiku-os.org/docs/userguide/en/gui.html)
- **Tracker:**
  - The Desktop "is really just a fullscreen window in the background".
  - By default, double-clicking a folder "opens a new window while leaving the parent window open". Opt closes the parent.
  - The optional "Single window navigation" mode loses "the per window saved position and size". This shows that spatial, per-folder window memory is the default model.
  - Right-click a folder for cascading submenus that drill down (this also works while dragging). The item-count area at the bottom left gives parent-level submenus.
  - Type-ahead matches prefix, then substring, then attributes. Optional type-ahead filtering.
  - Views: Icon (Alt-1), List (Alt-3) and Resize to fit (Alt-Y).
  - Source: [Haiku User Guide: Tracker](https://www.haiku-os.org/docs/userguide/en/tracker.html)
- **Attributes as columns:** "Attributes are displayed quite similar to a database or spreadsheet." Choose columns from the Attributes menu or the column-header context menu. Drag headers to reorder; drag a column out of the window to remove it. Shift-click sets a secondary sort. Edit inline with Alt-E and Tab between attributes; Esc cancels. People files are 0-byte files whose data lives in attributes. — [Haiku User Guide: Attributes](https://www.haiku-os.org/docs/userguide/en/attributes.html)
- **Queries:**
  - Find… is Alt-F from the Deskbar, Tracker or Desktop. Search by Name, by attribute (AND/OR rows) or by formula. The attribute builder can be switched to formula view to produce a pasteable query string.
  - Results windows are ordinary Tracker windows and "A query is live". Saved queries are "the query formulas which trigger a new search whenever you open them", and they can be drilled into with right-click submenus.
  - Natural-language time terms are supported ("last 2 months").
  - Source: [Haiku User Guide: Queries](https://www.haiku-os.org/docs/userguide/en/queries.html)
- **Workspaces:** up to 32. Alt-Fx switches directly ("arrange your workspaces in rows of four to mimick the layout of the Fx keys"). Ctrl-Alt-arrows navigate spatially; adding Shift carries the active window along. Alt-` toggles between the last two workspaces. — [Haiku User Guide: Workspaces](https://www.haiku-os.org/docs/userguide/en/workspaces.html)
- **Deskbar:** "Haiku's version of Windows' taskbar with its Start button", in the upper right by default. It can move to any corner or along the top or bottom edge, and fold into a tab-height strip so "even windows that take up the whole screen won't obscure" the tray. The menu is user-editable as a folder (`~/config/settings/deskbar/menu/`); drag files or queries into it. — [Haiku User Guide: Deskbar](https://www.haiku-os.org/docs/userguide/en/deskbar.html)
- **Open/Save panel shortcuts:** Alt-N new folder, Alt-E rename, Alt-↑ parent, Alt-↓ or Enter into a folder, Alt-D Desktop, Alt-H Home. Drag a Tracker window's folder proxy into the panel to retarget it. A user-editable Favorites menu. — [Haiku User Guide: GUI](https://www.haiku-os.org/docs/userguide/en/gui.html)

### Inferences
- With Haiku's default plain font (the 12 pt baseline that `ComposeIconSize` implies), `DefaultItemSpacing` = ceil(10.2) = **11 px**. That matches Windows 7's 11 px (7 DLU) unrelated-control gap; label spacing is 6 px. KaOS can adopt the Haiku rule outright: all metrics are expressions in the system font size, so HiDPI comes from the font size rather than a separate scale factor.
- In the Haiku user guide, Alt is the shortcut modifier, consistent with B_COMMAND_KEY mapped to Alt on PC keyboards.
- The Haiku HIG's tab don'ts and live-apply-plus-Revert/Defaults rule are a direct, citable basis for KaOS settings windows.

### Gaps
- The HIG is a 2006 draft. It has no HiDPI section and no numeric control metrics. The Haiku forum and blog posts on HiDPI and font scaling were not read in this pass.
- The Haiku user guide's preferences index was fetched. Individual preference pages (for example, the Mouse page) did not show Revert/Defaults text in this extraction, so "each preflet has Defaults/Revert" is unverified here, although the HIG mandates it.

---

## 3. Apple Aqua HIG (Leopard edition, last updated 2008-06-09)

### Takeaway
The 2008 Aqua HIG fixes:
- the menu-bar order: Apple, application, File, Edit, Format, View, app-specific menus, Window, Help;
- the application-menu contents and their Command-key shortcuts;
- right-to-left button logic: action rightmost, Cancel to its left, Don't Save at least 24 px further left;
- Esc and Cmd-period bound to Cancel;
- sheets for document-modal dialogs;
- **toolbar-switched, non-customisable, non-resizable preferences windows** titled after the current pane;
- the 13/11/9 pt regular/small/mini font scale with example layout numbers (20 px margins, 12 px between push buttons).

### Cited Findings: menus (Chapter "Menus")
- The menu bar "Always contains: The Apple menu… The Spotlight icon… The application menu… A Window menu". It may contain "A File menu, An Edit menu, A Format menu, A View menu, A Help menu". "The sections are listed in the order that the menus should appear in the menu bar". App-specific menus go "between the View menu and the Window menu". The Help menu "should be the rightmost menu of your application's menus." — [Apple HIG 2008: Menus (Leopard ADC mirror)](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGMenus/XHIGMenus.html)
- **Application menu:**
  - The title is bold, ideally one word and at most 16 characters, with no version number.
  - Items: About *App*, separator, Preferences… (Cmd-,), app-specific items, Services, Hide *App* (Cmd-H), Hide Others (Cmd-Opt-H), Show All, separator, Quit *App* (Cmd-Q, last).
  - "Don't include a Help menu item however".
  - Source: [Apple HIG 2008: Menus](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGMenus/XHIGMenus.html)
- **File menu:**
  - New (Cmd-N, "untitled"), Open… (Cmd-O), Open Recent ("display document names only; don't display file paths"), Close (Cmd-W; with Option it becomes Close All, Cmd-Opt-W), Close File (Cmd-Shift-W).
  - Save (Cmd-S; dimmed if never saved or unchanged), Save As… (Cmd-Shift-S), Export As…, Page Setup… (Cmd-Shift-P), Print….
  - "Several items in the File menu—Save As, Print, and Page Setup… should open sheets." "Avoid using Save a Copy or Save To commands."
  - Source: [Apple HIG 2008: Menus](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGMenus/XHIGMenus.html)
- **Edit menu:**
  - Undo (Cmd-Z) named after the operation ("Undo Typing"); "Can't Undo" when the operation can't be reversed. Selecting, scrolling, splitting and window size or location changes "may not be undoable". Redo is Cmd-Shift-Z.
  - Cut, Copy, Paste, Paste and Match Style (Cmd-Opt-Shift-V), Delete ("rather than Clear"), Select All.
  - Find… (Cmd-F), Find Next (Cmd-G), Find Previous (Cmd-Shift-G), Use Selection for Find (Cmd-E), Jump to Selection (Cmd-J), Spelling (Cmd-:).
  - Source: [Apple HIG 2008: Menus](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGMenus/XHIGMenus.html)
- **Format menu:** Show Fonts (Cmd-T) first, Show Colors (Cmd-Shift-C), Bold/Italic/Underline (Cmd-B/I/U), Bigger and Smaller, Copy Style and Paste Style (Cmd-Opt-C/V), Align Left/Center/Right (Cmd-{ | }). — [Apple HIG 2008: Menus](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGMenus/XHIGMenus.html)
- **View menu:** commands affecting how content is seen, plus Show/Hide Toolbar (Cmd-Opt-T) directly above Customize Toolbar. "Avoid using the View menu to display panels". — [Apple HIG 2008: Menus](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGMenus/XHIGMenus.html)
- **Window menu:** order is Minimize (Cmd-M), Zoom, separator, app window commands, separator, Bring All to Front, separator, open documents. "Even if your application consists of only one window, include a Window menu" so that keyboard users can minimize and zoom. Don't list panels. — [Apple HIG 2008: Menus](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGMenus/XHIGMenus.html)
- **Help menu:** "If you have registered your help book… the system provides the Spotlight For Help search field as the first item in the menu." Next is "*AppName* Help" (Cmd-?). "Avoid using the Help menu as a table of contents". — [Apple HIG 2008: Menus](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGMenus/XHIGMenus.html)
- **Menu behaviour:**
  - A menu title is never dimmed even if all its items are: "Users should always be able to view a menu's contents". The same applies to submenu titles.
  - Unavailable items are dimmed.
  - Dynamic (Option) items "should never be the only way to accomplish a task".
  - Use text, not icons, for menu titles.
  - Only the standard symbols are allowed: checkmark, dash for mixed state, bullet for unsaved changes, diamond for minimized.
  - "Do not design your application to intentionally include scrolling menus".
  - Source: [Apple HIG 2008: Menus](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGMenus/XHIGMenus.html)
- **Reserved shortcuts:** Appendix A, Table A-1, lists "system-reserved and commonly used keyboard shortcuts… Do not override these shortcuts." For the recommended ones, "If your application does not perform the task associated with a recommended shortcut, you should not use that shortcut to mean something else". "Apple may reserve other keyboard shortcuts in the future." The table's modifier glyphs are images and were lost in text extraction, so I have not reproduced it. — [Apple HIG 2008: Keyboard Shortcuts Quick Reference](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGKeyboardShortcuts/XHIGKeyboardShortcuts.html)

### Cited Findings: windows, dialogs, sheets (Chapter "Windows")
- **Sheets:** "A sheet is a modal dialog attached to a particular document or window, ensuring that the user never loses track of which window the dialog applies to… a sheet does not have its own title." Use sheets for document-specific dialogs. Don't use them for dialogs left open to observe effects (find and replace belongs in modeless dialogs or panels), on windows without a title bar, or when the user needs to see the window content to answer. An alert for one document is a sheet. An alert for app state or for several documents is application-modal. — [Apple HIG 2008: Windows](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGWindows/XHIGWindows.html)
- **Button placement ("Dismissing Dialogs"):** "A button that initiates an action is furthest to the right… The Cancel button is to the left of this button. If there's a third button for dismissing the dialog, it should go to the left of the Cancel button. If the third button could result in data loss—Don't Save, for example—position it at least 24 pixels away from the 'safe' buttons (Cancel and Save, for example)." A Reset-type button aligns with the left edge of the dialog text, or 12 px right of the Help button. — [Apple HIG 2008: Windows](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGWindows/XHIGWindows.html)
- **Default and Cancel:**
  - "Don't use a default button if the most likely action is dangerous… When there is no default button, pressing Return or Enter has no effect". Cancel can be a "safe default".
  - "Don't use a default button if you use the Return key in text entry boxes."
  - "Always map the keyboard shortcut Command-period and the Esc (Escape) key to the Cancel button." Cancel "means 'forget I mentioned it.'"
  - Source: [Apple HIG 2008: Windows](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGWindows/XHIGWindows.html)
- **Save Changes on close:** a document-modal sheet. While it is open, the document's close button and the Close command are unavailable. Quitting with several unsaved documents offers "Review Changes…", which brings each unsaved document forward with its own Save Before Quitting sheet. — [Apple HIG 2008: Windows](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGWindows/XHIGWindows.html)
- **Title bar and toolbar:**
  - "The only controls that belong in a title bar are the close, minimize, and zoom buttons."
  - "Any item in a toolbar should also be available as a menu command." Toolbars show text labels by default and are user-customisable.
  - "standard Aqua controls do not belong in toolbars".
  - Bottom bars are not customisable.
  - Subsequent new windows open "to the right 20 pixels and down 20 pixels". On resize, "The upper-left corner of the window remains in the same place. The actual window contents are displayed at all times."
  - Source: [Apple HIG 2008: Windows](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGWindows/XHIGWindows.html)
- **Click-through:** possible per control, but disable it "when its use could be destructive or difficult to reverse". — [Apple HIG 2008: Windows](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGWindows/XHIGWindows.html)

### Cited Findings: layout and control sizes
- **Control sizes:** "strive to use only the standard control sizes, which are regular, small, and mini. Most applications look best with regular-size controls". Use small or mini sizes only "when space is at a premium, such as in tool panels". "Avoid mixing different sizes of controls in the same window." — [Apple HIG 2008: Controls](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGControls/XHIGControls.html); [Layout](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGLayout/XHIGLayout.html)
- **Fonts:**
  - System font: Lucida Grande 13 pt, for menus, dialogs and full-size controls. Emphasised (bold) 13 pt for alert message text.
  - Small system font: 11 pt, for alert informative text, column headings, help tags and small controls.
  - Mini: 9 pt. Label font: 10 pt, for toolbar labels. View font: 12 pt, for lists and tables.
  - Source: [Apple HIG 2008: Text](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGText/XHIGText.html)
- **Push-button spacing:** regular "at least 12 pixels", small 10 px, mini 8 px between buttons. Destructive buttons go farther away. Toolbar controls are 8 px apart. — [Apple HIG 2008: Controls](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGControls/XHIGControls.html)
- **Example layout numbers** (the guidelines say they "do not dictate exact pixel measurements"):
  - Preferences window: 20 px side and bottom margins, 12 px above and below separators, 8 px between controls, 14 px below the title bar, and at least 16 px (18 used) above the Help button.
  - Tabbed window: 20 px from the tab pane to the window edges, 16 px from group boxes to the tab pane, 12 px from the tab bar to the title bar.
  - Alert: 24 px side margins.
  - Small-control panel: 20 px margins (10 with group boxes), 12 px between groups, 8 px from section label to control.
  - Bottom bar: 32 px tall for regular controls, 22 px for small.
  - Principles: "center equalization", alignment and consistent white space. Bold section labels are preferred over separators or boxes in compact panels.
  - Source: [Apple HIG 2008: Layout](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGLayout/XHIGLayout.html)

### Inferences
- The Aqua and BeOS button order is the same: action rightmost, Cancel to its left. Apple adds the 24 px moat for the destructive third button. KaOS should adopt both the order and the moat, and make Esc map to Cancel as Apple, BeOS and Windows all do.
- Aqua's "never dim a menu title" and "every toolbar item has a menu command" rules, with Windows' "assign access keys to all menu items", make menus the complete, explorable command inventory. That is the core WIMP discoverability guarantee.

### Gaps
- Exact Aqua push-button heights (regular, small, mini), the 2002 Jaguar-era HIG, and the complete reserved-shortcut table (its glyphs are images) were not extracted. Brushed metal and Aqua-era visual-style guidance was not examined beyond the Leopard note that "there are no brushed metal windows" in 10.5.

---

## 4. Windows 7 UX Guide: dialog boxes and keyboard

### Takeaway
Win7 dialog order is **OK/[Do it]/Yes, [Don't do it]/No, Cancel, Apply**, right-aligned in one row. Enter goes to the default button, which follows focus. Esc "always closes an active dialog box". OK, Cancel and Close have no access keys. Use specific verbs over OK, but keep Cancel as "Cancel" so it is easy to find. The keyboard article gives the full access-key table and shortcut-choice rules.

### Cited Findings
- **Commit buttons (dialog boxes):**
  - "Right-align commit buttons in a single row across the bottom of the dialog box… even if there is a single commit button".
  - Order: "OK/[Do it]/Yes; [Don't do it]/No; Cancel; Apply (if present)".
  - "All commit buttons except Apply result in closing the dialog box window." "Don't confirm commit buttons." "Don't disable commit buttons" (exceptions include elevation).
  - Source: [Win7 UX Guide: Dialog Boxes](https://learn.microsoft.com/en-us/windows/win32/uxguide/win-dialog-box); [Win7 UX Guide: Keyboard](https://learn.microsoft.com/en-us/windows/win32/uxguide/inter-keyboard)
- **Labels:**
  - "Use positive commit buttons that are specific responses to the main instruction, instead of generic labels such as OK or Yes/No." You can add "anyway" to the label to signal a reason not to proceed.
  - "Use Cancel or Close for negative commit buttons… Labeling Cancel and Close consistently makes them easy to find."
  - "Don't use Yes/Cancel." "Never use OK and Cancel for yes or no questions."
  - Source: [Win7: Dialog Boxes](https://learn.microsoft.com/en-us/windows/win32/uxguide/win-dialog-box)
- **Cancel and Close semantics:**
  - Cancel means "abandon all changes… return the environment to its previous state, leaving no side effect". "Don't disable the Cancel button."
  - Modeless dialogs use Close, never OK or Cancel.
  - The title-bar Close button "should have the same effect as the Cancel or Close button… Never give it the same effect as OK." "Don't disable the Close button."
  - "Pressing the Esc key always closes an active dialog box."
  - Progress: Cancel if the operation can be rolled back, Stop if it leaves partial results.
  - Source: [Win7: Dialog Boxes](https://learn.microsoft.com/en-us/windows/win32/uxguide/win-dialog-box)
- **Default button and focus:**
  - "Select the safest (to prevent loss of data or system access) and most secure command button… to be the default."
  - "any command button or command link with input focus is also always the default button."
  - For windows shown out of context: "Don't assign a default button. Don't assign access keys. Give initial input focus to a control other than a commit button."
  - Source: [Win7: Keyboard](https://learn.microsoft.com/en-us/windows/win32/uxguide/inter-keyboard)
- **Tab order:**
  - "Tab order should follow reading order… left to right, top to bottom… Tab should cycle through all the tab stops in both directions without stopping."
  - All interactive controls, including read-only edit boxes, get tab stops. Radio groups get a single stop with arrow keys inside the group.
  - "Keyboard navigation shouldn't change control values or result in an error message."
  - "Always show the input focus indicator" (limited exceptions).
  - "Don't disable a control with input focus." "Don't use the Shift key to modify commands in menus or dialog boxes."
  - Source: [Win7: Keyboard](https://learn.microsoft.com/en-us/windows/win32/uxguide/inter-keyboard)
- **Access keys:**
  - "Assign access keys to all menu items. No exceptions." Unique per menu level; use numbers for MRU lists.
  - In dialogs, at most about 20 access keys. None for OK, Cancel or Close (Enter and Esc cover them), generic Help (F1), tab names (Ctrl-Tab) or links.
  - "Don't use menu bars in dialog boxes."
  - Standard assignments include About A, Apply A, Back B, Close C, Copy C, Cut t, Delete D, Exit x, Find F, Find next n, Help H, New N, Next N, No N, Open O, Options O, Page setup u, Paste P, Print P, Properties r, Redo R, Save S, Save as a, Select all a, Undo U, View V, Window W, Yes Y. Negative "Don't…" buttons use the "n".
  - Source: [Win7: Keyboard](https://learn.microsoft.com/en-us/windows/win32/uxguide/inter-keyboard)
- **Shortcut keys:**
  - Shortcuts are "intended to be memorized, and are documented only in menus, tooltips, and Help", and "aren't localized". "Don't make a shortcut key the only way to perform a task."
  - Use function keys for small-scope commands (F2 rename), Ctrl for large-scope commands (Ctrl-S), and Shift to extend or reverse (Alt-Shift-Tab, Shift-F1).
  - Recommended free keys: Ctrl+G/J/K/L/M/Q/R/T, Ctrl+number, F7/F8/F9/F12, many Shift+F*, and Alt+F* except F4. For less frequent commands: Ctrl+F* (not F4 or F6) and Ctrl+Shift+letter.
  - Don't use: the Windows-logo modifier, the Application key, Alt+alphanumeric (it collides with access keys), Ctrl+Alt (the AltGr clash), the characters @ $ {} [] \ ~ | ^ ' < >, or left/right key distinctions.
  - "Don't display shortcut key assignments within context menus."
  - "If your program assigns many shortcut keys, provide the ability to customize the assignments."
  - Link clicks: Shift+click opens a new window and Ctrl+click a new tab.
  - Source: [Win7: Keyboard](https://learn.microsoft.com/en-us/windows/win32/uxguide/inter-keyboard)
- **Notation:** modifier order is Windows logo, Application, Ctrl, Alt, Shift; combine with "+" and no spaces. — [Win7: Keyboard](https://learn.microsoft.com/en-us/windows/win32/uxguide/inter-keyboard)

### Inferences
- The platforms disagree on order (Win: OK–Cancel; Mac, BeOS and GNOME 2: Cancel–OK) but agree on Esc = Cancel, Enter = default, specific verb labels, and never making the dangerous choice the default. Those points of agreement should be KaOS's hard rules. Order is a platform choice; KaOS inherits BeOS, so Cancel–Action.
- The Win7 note that BeOS lacked, "Ctrl+Alt is AltGr in some locales", matters for KaOS because Haiku uses Ctrl-Alt for window management. KaOS should check this against international keymaps.

### Gaps
- The Windows 95 and XP originals remain unread.

---

## 5. OpenStep / NeXTSTEP guidelines (1993–1996): main menu, panels, Services

### Takeaway
The OpenStep UIG (1996, derived from NeXTSTEP 3) defines:
- a vertical main menu at the top left that users can move, and that can be summoned at the pointer with the MENU mouse button;
- tear-off submenus;
- required Info, Services, Hide and Quit commands, with a main menu limit of about 11–12;
- attention panels (modal, empty title bar, default button at the lower right);
- floating panels that hide when their app is deactivated.

### Cited Findings
- **Main menu:** "The default location for main menu is the upper-left corner of the screen. Users can change the default location by dragging it… The main menu does not have a close button; it is displayed whenever the application is active." "When the user presses the mouse button that is mapped to the MENU function, OpenStep opens a copy of the main menu at the pointer location." — [OpenStep UIG, Sun 802-2109-10, Sept 1996](https://www.gnustep.org/resources/documentation/OpenStepUserInterfaceGuidelines.pdf)
- **Main-menu order and content:** Info (first), Document (named per app), Edit, Format, Windows, Services, Hide, Quit. "The Info, Services, Hide, and Quit commands should be in the main menu of every application." "Try to limit your main menu to no more than 11 or 12 commands." The main menu is "a menu of menus". A command promoted from a submenu goes immediately after its parent. Quit asks for confirmation only "If quitting the application might cause the user to lose work"; otherwise the application "should not require confirmation of a Quit command". — [OpenStep UIG](https://www.gnustep.org/resources/documentation/OpenStepUserInterfaceGuidelines.pdf)
- **Tear-offs:** "After opening a submenu, the user can tear it off and drag it to another location… When a menu is torn off, it gets its own close button… Once a submenu has been torn away… it stays where the user puts it." — [OpenStep UIG](https://www.gnustep.org/resources/documentation/OpenStepUserInterfaceGuidelines.pdf)
- **Services:** "This menu is required; it contains commands that invoke services provided by the system or by other applications… placed in the menu dynamically." Command names begin with a verb and name the providing application. — [OpenStep UIG](https://www.gnustep.org/resources/documentation/OpenStepUserInterfaceGuidelines.pdf). The NeXTSTEP 3 (Nov 1993) edition lists "The Services Menu" and "Providing Services" at pp. 130–131. — [NeXTSTEP UIG Release 3 PDF (bitsavers mirror)](https://www.mirrorservice.org/sites/www.bitsavers.org/pdf/next/Release_3_Nov93/NeXTSTEP_User_Interface_Guidelines_Release_3_Nov93.pdf) (front matter only via search)
- **Attention panels:** they have "an empty title bar", are closed only by content buttons, stay on screen until answered, open "just above the center of the screen", and show bold, larger text, the application icon and the "Default choice in the lower-right corner". The user can still switch to another app. — [OpenStep UIG](https://www.gnustep.org/resources/documentation/OpenStepUserInterfaceGuidelines.pdf)
- **Floating panels:** "oriented to the mouse rather than the keyboard". They float only if the user moves frequently between window and panel, are "small enough that [they] will not obscure much", and do "not remain on screen when the application is deactivated". "panels float for some of the same reasons that menus do." Every ordinary panel has a close button. — [OpenStep UIG](https://www.gnustep.org/resources/documentation/OpenStepUserInterfaceGuidelines.pdf)

### Inferences
- NeXT's pointer-summoned menu and tear-offs are the strongest "menus come to the pointer" precedent: zero travel, which Fitts's law favours. Haiku's HIG endorses the same idea for secondary-button menus. This is a pointer-native idiom with no touch equivalent, which makes it a candidate differentiator for KaOS designs.

### Gaps
- The 1992 Apple HIG principles beyond Perceived Stability and Modelessness were not fetched in this pass. The NeXTSTEP 3 PDF body text was not read; I used the 1996 OpenStep edition instead.

---

## 6. Classic desktop settings layout vs post-2012 drill-down lists

### Takeaway
Classic settings were **spatial, task-scoped windows**:
- Aqua System Preferences: an icon grid of panes with Show All. Each pane is a fixed-size, hand-laid-out window with tabs inside, and search highlights matching pane icons with a spotlight effect.
- Aqua app preferences: toolbar-switched panes, non-customisable, non-resizable, titled after the pane, remembering the last pane.
- Windows property sheets: tabbed, ≤7 horizontal tabs, "Don't scroll property pages".
- BeOS/Haiku preflets: separate small windows, applied live, with Revert and Defaults.

Ventura's System Settings (2022) replaced the macOS model with a fixed-width sidebar and long scrolling forms. Critics say it was converted from "meticulously-laid-out controls to long scrolling lists", lost tabs, and could not show everything at a glance. Note that Windows 7's own Control Panel had already moved to web-like hub-and-spoke task pages and deprecated property sheets for new items, so the "drill-down" turn on Windows predates 2012.

### Cited Findings: classic models
- **Aqua app preferences windows (HIG 2008):**
  - "A preferences window is a modeless dialog that contains settings the user changes infrequently". The user "closes the window, and expects the new settings to have taken effect", which is instant apply.
  - Unrelated categories get "a toolbar that contains a toolbar item for each category… make sure the toolbar is not customizable… remove the show/hide toolbar control".
  - Toolbar items act as "mode switchers" that "maintain [their] pressed state".
  - "A preferences window should not include a resize control. In general, preferences windows do not need to display active minimize or zoom buttons".
  - Title = the current pane name ("General"), or "*AppName* Preferences" if there is a single pane. The window remembers the last pane.
  - Preferences-toolbar items "should not be available as menu commands".
  - Source: [Apple HIG 2008: Windows](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGWindows/XHIGWindows.html)
- **System Preferences model (HIG 2008):**
  - "when System Preferences opens, all of the possible selections are visible, but when Mail preferences opens, it displays the last pane selected." The rule: if the toolbar shows only a subset (favourites), default to showing all options; if it shows everything, reopen the last pane.
  - "Some windows, such as Displays in System Preferences, switch panes using a tab control."
  - Panes reopen in their previous state while the app is open.
  - Source: [Apple HIG 2008: Windows](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGWindows/XHIGWindows.html)
- **Pane layout example (HIG 2008):** the preferences-window figure uses 20 px margins, 12 px around separators and 8 px between controls. Tabbed windows use 20/16/12 px insets. Hand-placed, centre-equalised layout is the stated principle. — [Apple HIG 2008: Layout](http://leopard-adc.pepas.com/documentation/UserExperience/Conceptual/AppleHIGuidelines/XHIGLayout/XHIGLayout.html)
- **Search highlighting (Tiger, 2005):**
  - Typing in the System Preferences search field highlighted matching pane icons and dimmed the rest, with results updating per keystroke. An eWeek preview described "Wi-Fi" highlighting the Network icon.
  - Apple patented it as "Highlighting icons for search results" (US 2006/0101347; US 8,677,274).
  - A 2009 cocoa-dev post found spotlight.tif and spotlightdim.tif halo masks in Leopard System Preferences.
  - Sources: [eWeek "Apple Throws Spotlight on Search"](https://www.eweek.com/apple/apple-throws-spotlight-on-search/); [O'Reilly, Mac OS X Tiger: Using Spotlight to Search System Preferences](https://www.oreilly.com/library/view/mac-os-x/0672327465/0672327465_ch08lev1sec6.html); [US8677274B2](https://patents.google.com/patent/US8677274); [cocoa-dev 2009](https://lists.apple.com/archives/cocoa-dev/2009/Feb/msg00947.html) (via search summaries; pages not opened)
- **Windows property sheets (Win7 UX Guide):**
  - "Make pages coherent by relating all properties on each page to a single, specific, task-based purpose."
  - "Don't scroll property pages. Both tabs and scrollbars are used to increase the effective area of a window, but one mechanism should be sufficient."
  - Horizontal tabs for ≤7 tabs that fit on one row; vertical tabs for 8+. "Don't nest tabs." "Don't put icons on tabs." "Don't scroll horizontal tabs."
  - The General page comes first and Advanced last; "Avoid General pages" and "Avoid Advanced pages" unless needed.
  - "Make similar content consistent across pages by using consistent control names and locations."
  - "Changing the current tab should never have side effects." Settings on one page must not depend on another page.
  - Buttons: OK/Cancel/Apply, right-aligned. Apply only if effects can be evaluated; enabled only with pending changes. Cancel reverts everything since open or the last Apply.
  - Property inspectors (panes) apply immediately with no commit buttons.
  - Provide Restore Defaults for complex pages, and show previews.
  - Source: [Win7 UX Guide: Property Windows](https://learn.microsoft.com/en-us/windows/win32/uxguide/win-property-win)
- **Windows 7 Control Panel (already drill-down):**
  - "Task flow items use a hub page to present the high-level choices, and spoke pages to perform the actual configuration." Hub pages have no commit buttons. Navigation uses task links, the Back button and the address bar, "like all Explorer windows".
  - "Don't use property sheets for new control panel items. Instead, use task flows… make full use of the categorization and search functionality."
  - "Keep the most important content and controls visible without scrolling"; vertical scrolling of long pages is allowed. "Windows control panel designs are optimized for first-time users."
  - Source: [Win7 UX Guide: Control Panels (MicrosoftDocs source)](https://github.com/MicrosoftDocs/win32/blob/docs/desktop-src/uxguide/winenv-ctrl-panels.md); [learn.microsoft.com](https://learn.microsoft.com/en-ie/Windows/Win32/uxguide/winenv-ctrl-panels)
- **BeOS/Haiku preflets:**
  - Each preference panel is its own small app and window, listed in the Deskbar's Preferences menu. "a key philosophy of Haiku is to cut down on options and have sensible defaults." — [Haiku User Guide: Preferences](https://www.haiku-os.org/docs/userguide/en/preferences.html)
  - Live apply with Revert and Defaults is mandated by the HIG. — [Haiku HIG](https://github.com/haiku/haiku/blob/master/docs/interface_guidelines/index.xml)
  - Be's 1996 rule: apply immediately; a Set/Apply button is second best. — [Be Newsletter 1-51](https://www.haiku-os.org/legacy-docs/benewsletter/Issue1-51.html)
- **OpenStep:** general preferences live in the Info menu ("let the user set general preferences about how the application works"). — [OpenStep UIG](https://www.gnustep.org/resources/documentation/OpenStepUserInterfaceGuidelines.pdf)

### Cited Findings: critiques of Ventura System Settings (2022 onward)
The critics below are Mac developers and commentators. The complaints are consistent across many independent voices; Apple's defence is noted at the end.

- **Riccardo Mori:** "Before you could see all panels at a glance. Now — welcome to scrolling." He later (2025) posted a side-by-side of "System Preferences → Network in Mac OS X 10.5 Leopard, versus System Settings → Network in Mac OS 13 Ventura". — [Michael Tsai roundup, 2022-06-08 and updates](https://mjtsai.com/blog/2022/06/08/system-settings/)
- **Jonathan Deutsch:** "it appears to be mostly re-arrangement, converting meticulously-laid-out controls to long scrolling lists." — [Tsai roundup](https://mjtsai.com/blog/2022/06/08/system-settings/)
- **Jeff Johnson:** "System Settings window has a fixed width"; "the sidebar will never show all of the items, unlike in System Preferences"; "Ventura System Settings seems to be allergic to tabs"; "It combines preferences from multiple panes on Monterey." On switches: "I honestly don't get the appeal of switches at all, not even on touch screens." — [Tsai roundup](https://mjtsai.com/blog/2022/06/08/system-settings/)
- **Others in the roundup:**
  - Arroz (2022-10): "One of the foundational ideas of Mac interfaces is that content scrolls but UI doesn't."
  - Guy English: "Tabs! They existed and were a great idea."
  - Michael Tsai objects to "iOS-style switches instead of checkboxes".
  - Tony Arnold: "There are no affordances — you have to scrub for info — it's mystery meat nav."
  - Mario Guzmán: Help buttons sit "at the very bottom of the scroll", and the new panes are "trying to retrofit Desktop UX into mobile UX."
  - Daniel Jalkut: "a major regression in overall usability and aesthetics".
  - Marco Arment: "looks and works like a quick-and-dirty prototype".
  - John Gruber: "a complete redesign with an iOS-style layout".
  - Source: [Tsai roundup](https://mjtsai.com/blog/2022/06/08/system-settings/)
- **Jason Snell (Six Colors, Aug 2022):**
  - "no reason for the System Settings app to be almost exactly square"; it can grow taller but not wider.
  - "very hierarchical in spots, so it's easy to get lost". The top level has "more than two dozen individual items, arranged in eight unlabeled subgroups".
  - Misplaced settings: the default browser is on page 2 of Desktop & Dock; Quick Actions are two levels deep in Privacy.
  - Settings hidden behind "info", "Advanced" and "Options" buttons.
  - Inconsistent capitalisation and control idioms.
  - It "has broken with the interface macOS has had for system preferences for two decades."
  - He suggests a Finder-style column view and multi-select across apps.
  - Source: [Six Colors](https://sixcolors.com/post/2022/08/ways-to-make-macos-ventura-system-settings-better/)
- **Howard Oakley (Eclectic Light, Sept 2022), a mixed verdict:**
  - He criticises Monterey's System Preferences as "chaotic", with non-resizable panes such as Privacy.
  - He praises Ventura's search and its navigation as "significantly" better.
  - But he finds Ventura's panes "not as well-designed as those in System Preferences", suspects SwiftUI "has proved its major design constraint", and says Apple "still has a long and painful journey".
  - Source: [Eclectic Light](https://eclecticlight.co/2022/09/20/system-settings-in-ventura-a-turn-for-the-worse/)
- **Ars Technica (Andrew Cunningham, 25 Oct 2022):** System Settings has "almost all the same functionality as System Preferences, rejiggered to more closely resemble the iPhone Settings app". — [Ars review as quoted by Pixel Envy and tagteam](https://pxlnv.com/linklog/macos-ventura-reviews/) (secondary quote; the Ars page itself was not opened)
- **Apple's defence:** Federighi (WWDC 2022) called it a "great interface", said consistency was the goal, and said it was not largely inspired by iOS. — [Tsai roundup citing MacRumors](https://mjtsai.com/blog/2022/06/08/system-settings/)

### Inferences
- The classic canon gives KaOS concrete, citable rules for the user's objection:
  - **Fixed-size, hand-laid-out panes** (Aqua: no resize control; Win7: "Don't scroll property pages").
  - **Tabs inside a pane**, not drill-down.
  - **Show All** overview, plus **search that highlights where things live** instead of replacing the map.
  - **Live apply with Revert/Defaults** (Be, Haiku, Aqua).
  - Arroz's "content scrolls but UI doesn't" is a good one-line rule to quote in the KaOS HIG.
- The Win7 Control Panel guidance shows that "optimised for first-time users" task flows were the start of the list/drill-down turn before tablets. KaOS should cite it as a counter-example: a hub-and-spoke web metaphor traded spatial memory for guided tasks.
- Oakley's mixed review is the honest caveat. Old System Preferences had real organisation problems (a chaotic order, panes too small for growing content). Spatial panes need a curated taxonomy and resizable or scrolling *content* areas (lists, not forms) to stay viable.

### Gaps
- Riccardo Mori's own morrick.me essays on System Settings were not located; his quotes come via Tsai. The Ars Technica review body and Windows 10/11 Settings critiques were not read in this pass. No usability study comparing grid-of-panes with sidebar-list settings was found.
