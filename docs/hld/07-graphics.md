<!-- SPDX-License-Identifier: BSD-2-Clause -->
# HLD-07 — Graphics, Windows and Input

> **Status:** Accepted, version 3 (2026-12-21). Version 3 adds full event rings and windows
> that do not respond (R-07.13, HLD-07-D22, D23). Version 2 carries HIG-D9 to D13
> (window memory, the usable area, tile presets, the theme schema and packages, effects,
> the shortcut layer; HLD-07-D16 to D21). **Implements:** G-1, G-4, KD-7, KD-8, KD-10, KD-14,
> KD-16, KD-17, KD-22. **Depends on:** [01-architecture](../01-architecture.md),
> [HLD-02](02-kernel.md) (sealed memory, timelines, doorbells, slices),
> [HLD-04](04-messaging.md) (loopers, connections), [HLD-05](05-drivers.md) (display,
> GPU and input drivers), [HLD-03](03-system-services.md) (manifests, policy).

## 1. Scope

**In:** the `app_server` (compositor, window manager, cursor, screens), the window and
surface protocols, the client-side drawing engine behind `BView`, text and fonts, colour,
scaling, the `input_server`, the display-driver protocol, the GPU strategy, and the
Interface Kit's graphics classes (`BWindow`, `BView`, `BBitmap`, `BPicture`, `BRegion`,
`BFont`, `BScreen`, `BDirectWindow`'s successor, `BGLView`'s successor).

**Out:** widgets and layout (`BButton`, `BListView`, the layout API: [HLD-11](11-api-and-kits.md));
the looper and message transport ([HLD-04](04-messaging.md)); driver framework, leases and
supplies ([HLD-05](05-drivers.md)); video decoding ([HLD-08](08-media.md)); the Translation
Kit's image codecs ([HLD-11](11-api-and-kits.md)).

## 2. Requirements

| # | Requirement | Traces to |
|---|---|---|
| R-07.1 | A program draws with the BeBook's `BView` model: `Draw()`, `Invalidate()`, drawing modes, pen, patterns, `BRegion` clipping, `BPicture`, `BBitmap` | G-1 |
| R-07.2 | Drawing runs in the client. The app_server never rasterises a client's content | KD-10 |
| R-07.3 | Every `BWindow` has its own thread and its own connection to the app_server | G-1, KD-7 |
| R-07.4 | A slow or hung client never delays another client's frames or the cursor | G-4 |
| R-07.5 | Key press to `BView::KeyDown()` in the focused window < 2 ms; key press to changed pixels ≤ 2 frames at 60 Hz | G-4, 01 §9 |
| R-07.6 | No client can read another client's surfaces or the composed screen without a capability | KD-8 |
| R-07.7 | The whole path works with no GPU: software drawing and software composition | Risk 2, Q-5 |
| R-07.8 | Text is UTF-8, shaped (OpenType), bidirectional (UAX #9) and line-broken (UAX #14), with font fallback | KD-14 |
| R-07.9 | Output scales 1×, 2× and fractional factors without a program's cooperation, and sharply with it | Charter §5.3 rule 2 |
| R-07.10 | sRGB by default; every surface carries its colour space | §5.3 rule 4 |
| R-07.11 | `app_server`, `input_server` and display drivers run and are tested on the host | G-7, KD-16 |
| R-07.12 | Accessibility: every view can expose a role, name, value and state to an assistive tool holding a capability | §5.3 rule 4 |
| R-07.13 | No input event is lost without the window being told, and the user can always see that a window has stopped responding, move it aside and end it | G-4, Charter §5.3 rule 3 |

## 3. BeOS, and what changes

### 3.1 What BeOS did

The BeOS app_server owned the screen and drew everything. A `BView` call such as
`StrokeLine()` was packed into a command stream on the window's port link and executed by
the server's thread for that window, into the framebuffer, clipped by the server's copy of
the view tree. `Draw()` was called when the server sent `_UPDATE_`. `BBitmap`s that accept
views were drawn by a server-side off-screen window. `BDirectWindow` handed a game the
framebuffer's address and a clipping list. Fonts were rasterised in the server
(Bitstream's engine, then FreeType in Haiku). Haiku's app_server keeps this design and
renders through AGG.

### 3.2 Kept

| Kept | Why |
|---|---|
| The `BView`/`BWindow` programming model, coordinates in floats, `Draw(BRect updateRect)`, `Invalidate()`, the drawing modes (`B_OP_COPY`, `B_OP_OVER`, `B_OP_ERASE`, `B_OP_INVERT`, `B_OP_ADD`, `B_OP_SUBTRACT`, `B_OP_BLEND`, `B_OP_MIN`, `B_OP_MAX`, `B_OP_SELECT`, `B_OP_ALPHA`) | G-1. The model is simple and well understood |
| A thread per window | It is what makes BeOS feel responsive: a slow window never blocks the others |
| The window manager inside the app_server, with window looks and feels and 32 workspaces | The BeOS way of working (G-1). The yellow tab and BeOS's visual style are **not** kept (KD-20, Charter §5.5) |
| `BScreen`, `BBitmap`, `BPicture`, `BRegion`, `BFont` | API familiarity |
| `input_server` with device, filter and method add-ons | Proven extension points |

### 3.3 Replaced

| BeOS | KaOS | Rule (Charter §5.3) and source |
|---|---|---|
| Server-side drawing over a command stream | **Client-side drawing into the window's own buffers; the server composes** (KD-10) | Rule 2 and 4. Apple's Quartz Compositor (Mac OS X 10.2) and Windows DWM (Vista) moved drawing out of the screen owner; Wayland (Høgsberg, 2008) made it the only model; Packard's X Composite and Damage extensions are the intermediate step. Drawing in the client uses the client's cores and isolates a slow client |
| One frame buffer that everybody writes, `BDirectWindow` exposes it | A fullscreen client gets its **own** buffers, which may be scanned out directly; nobody gets the frame buffer | Rule 1 |
| Pixel coordinates; a pixel is a unit | **Logical units with a per-output scale factor**; one unit is one pixel at scale 1 | Rule 2. macOS "points", Windows' DPI awareness, Wayland's `wl_output.scale` and fractional-scale protocol |
| Bitmap fonts, then FreeType with no shaping | FreeType + HarfBuzz + ICU (bidi, line break, segmentation), font fallback | Rule 2, KD-14 |
| No colour management | Surfaces tagged with a colour space, sRGB default, per-screen profile with Little CMS | Rule 4 |
| Add-ons in the input_server see every key | Built-in devices in the input_server; **third-party filters and methods run in their own domains** | Rule 1 |
| No accessibility | Roles and states on every view through the scripting suite (§4.12) | Rule 4 |
| `BGLView` over a software GL | Vulkan as the 3D API, OpenGL through Mesa; software Vulkan where no GPU | Rule 2 |

## 4. Design

### 4.1 Components

```
 client domain                                       app_server domain
 ┌───────────────────────────────┐                   ┌─────────────────────────────┐
 │ BApplication thread           │── app session ───►│ client session (badge)      │
 │ BWindow thread (one each)     │◄═ window ring ═══►│ window record, Z-order,     │
 │  view tree, dirty region,     │                   │ workspaces, decorator       │
 │  Draw() → KRender → buffer    │── commit ────────►│ compositor thread           │
 │ surfaces: 2–3 sealed Memory   │◄─ release/frame ──│  damage → composed frame    │
 └───────────────────────────────┘                   │ cursor thread               │
                                                     │ screen threads (one/output) │
 input_server ══ event ring ══════════════════════════► input router              │
                                                     └──────────┬──────────────────┘
                                                                │ display protocol
                                                     display driver domain(s): virtio-gpu,
                                                     K1 DPU + HDMI, K3 DPU + DP
```

| Component | Domain | Job |
|---|---|---|
| `app_server` | own | Window manager, compositor, cursor, screens, font catalogue, focus, workspaces, window memory, the theme engine |
| `input_server` | own | Input devices, keymaps, pointer acceleration, routing to the app_server |
| Input add-on hosts | one per third-party add-on | Filters and input methods outside the input_server |
| Display drivers | one per controller ([HLD-05](05-drivers.md)) | Mode setting, planes, page flips, vblank events |
| `libinterface` (client) | in each application | `BWindow`, `BView`, KRender, text, fonts, the window protocol, the theme engine |
| Theme importer | own, started per import | Checks a theme package or palette and writes the canonical theme record the app_server reads (HLD-07-D19) |
| GPU driver | own, later | Contexts, memory, submission, slices (§4.11) |

### 4.2 Connections

1. `BApplication` opens an **app session** with the app_server: an endpoint call through a
   badge the registrar gave the program at launch ([HLD-03](03-system-services.md)). The
   session carries application-wide requests (screens, fonts, cursors, workspaces).
2. Each `BWindow` asks the session for a **window**. The reply carries the server's region
   of a **window ring pair** and a doorbell; the client sends its own region back (Athanor
   02 §6). From then on the window thread and the app_server's compositor talk over that
   ring with no system call while both are busy (Athanor `R.6`).
3. The window ring carries **requests** (create surface, commit, set title, move, resize,
   show, hide, set look and feel, set size limits, set cursor) and **events** (input,
   frame, release, resized, moved, activated, workspace changed, screen changed,
   quit requested). The kit turns events into the BeBook's messages (`B_KEY_DOWN`,
   `B_MOUSE_MOVED`, `B_WINDOW_RESIZED`, `B_WINDOW_ACTIVATED`, `B_QUIT_REQUESTED`) on the
   window's looper queue ([HLD-04](04-messaging.md)).
4. Each window has **one surface** (its content plus, at the client's choice, nothing of
   the decorator) and may have **sub-surfaces** for video and 3D, positioned relative to
   it (§4.10).

**When a window falls behind** (R-07.13, HLD-07-D22). The app_server never waits for a
window, so it must decide what to do with events that do not fit its ring. BeOS could lose
an update message, after which the window never drew again. KaOS sorts events by kind:

| Kind | Events | When the ring is full |
|---|---|---|
| **State** | Frame, resized, moved, screen changed, workspace changed, activated | Never queued twice. The server keeps the newest value of each per window and writes it when a slot frees, so the window always reaches the true state |
| **Motion** | Pointer moves, wheel, touch moves | A move is merged into the event before it if that is a move of the same pointer; wheel deltas are added up. Nothing is merged across a key or button event, so a click lands where it was made |
| **Discrete** | Key and button presses and releases, touch began and ended | Kept in order in a bounded queue in the server. If that fills, further **presses** are refused until the window drains it. A release always follows a press that was delivered: its place is reserved with the press |
| **Quit requested** | | Has a slot of its own and always fits |

After refusing any press, the server sends **`B_INPUT_LOST`** (new) with the current
modifiers and buttons, so the program and the Kit do not act on a stale state. Motion is
merged only when the ring is full or the window's thread is behind; a view that asked for
`B_FULL_POINTER_HISTORY` gets every move until the ring is full.

Ring messages are fixed-size slots with a tag and a 64-bit `user_data`; a large request (a
title, a region of many rectangles) goes in a data area after the slots (Athanor 02 §4).
The layout is an LLD (§9).

### 4.3 Surfaces and buffers

A surface is backed by **two or three buffers**, each a sealed `Memory` (Athanor `K.51`)
that the **client** creates, so it is charged to the client's budget. The client maps each
read-write and gives the app_server a read-only handle at surface creation. The app_server
never hands that handle to anyone else (R-07.6).

| Field | Meaning |
|---|---|
| Size | Width and height in **device pixels** (§4.7) |
| Format | `B_RGBA32` premultiplied by default; `B_RGB32`; later `B_RGBA64` half-float for wide gamut |
| Stride | Bytes per row, 64-byte aligned (cache line, vector width) |
| Colour space | sRGB by default (§4.8) |
| Scale | The device pixels per logical unit the client rendered at |

**The commit cycle**, per frame:

```
client window thread                         app_server compositor
  wait for FRAME(target_vblank) event  ◄──── sent one composition deadline before a vblank
  run Draw() for dirty views into a free buffer
  COMMIT(buffer, damage region, acquire point) ───►  latch at the next composition
                                                     compose damage into the screen buffer
                                                     flip at vblank (display protocol)
  ◄── RELEASE(previous buffer)  once it is no longer read by composition or scan-out
  ◄── PRESENTED(buffer, vblank timestamp, sequence)
```

- **Damage.** A commit names the rectangles that changed, in surface coordinates. The
  compositor composes only damage (its own, and clients'), Packard's Damage extension's
  idea. A client keeps each buffer's **age** (frames since it was last drawn into) and
  copies the accumulated damage forward from the newest buffer before drawing, so
  `Draw()` is called only for the invalid region, as in BeOS.
- **Fences.** The acquire point is a value on the client's **timeline** `Signal` (Athanor
  03 §3) at which the buffer is complete. For CPU drawing the client advances the timeline
  before it commits, so the wait is free; for GPU drawing it is the GPU's completion
  value. The compositor never waits on a client's fence: it **latches the newest committed
  buffer whose fence has passed** and keeps showing the last one otherwise (Athanor 03 §3:
  "never block a shared path on a client's fence"). A poisoned timeline (dead client or GPU
  hang) drops the window's pending commits.
- **Frame events** are paced by the display's **vblank `Line` timestamps** (Athanor 05 §3).
  The app_server predicts the next vblank from them and sends `FRAME` to windows with
  pending invalidations one **composition deadline** before it (default 4 ms at 60 Hz,
  tuned per board). A window that is invisible, minimised or on another workspace gets no
  frame events, so it draws nothing.
- **Double or triple buffering** is the client's choice. Two is the default; a window that
  misses frames often moves to three. Release events make this safe without polling.
- **Resizing.** A resize allocates new buffers. During an interactive resize the app_server
  shows the old buffer stretched or padded with the view colour until a commit at the new
  size arrives, so the decorator never waits for a slow client (R-07.4).

**Sealed buffers** are what make a client's death harmless to the compositor: the pages
stay readable until the app_server unmaps them (Athanor 02 §6). Until `mem_seal` is built,
the Athanor stand-in (`Eager`, not resizable, not paged, checked with `cap_info`) applies.

### 4.4 The drawing model in the client

The view tree, the dirty region and every drawing call live in the client.

| BeBook call | KaOS behaviour |
|---|---|
| `Invalidate(rect)` | Adds to the window's dirty region (in logical units) and asks for a frame event. Coalesces like BeOS |
| `Draw(updateRect)` | Called by the window thread on a frame event, parent before children, clipped to the view's visible region intersected with the dirty region |
| `StrokeLine`, `FillRect`, `StrokeEllipse`, `FillPolygon`, `StrokeShape`, `FillArc`, `StrokeRoundRect`, `DrawBitmap`, `DrawString`, `FillRegion`, patterns, pen size, line caps and joins | Executed at once by **KRender** (§4.5) into the current back buffer |
| `SetDrawingMode`, `SetBlendingMode` | Implemented by KRender's compositing stage, including the non-Porter-Duff BeOS modes (`B_OP_INVERT`, `B_OP_SELECT`, `B_OP_ERASE`, `B_OP_ADD`, `B_OP_SUBTRACT`, `B_OP_MIN`, `B_OP_MAX`) |
| `ConstrainClippingRegion`, `ClipToPicture`, `ClipToRect` | Clip stack in the view state |
| `BBitmap` with `B_BITMAP_ACCEPTS_VIEWS` | An ordinary KRender target in client memory. No server round trip |
| `CopyBits()` | A copy within the back buffer, followed by invalidation of what was exposed |
| `BPicture` | A recorded list of the drawing calls, flattenable (same format on disk, in messages and in the clipboard). Played back by KRender |
| `Sync()`, `Flush()` | `Flush()` commits now instead of at the next frame event; `Sync()` also waits for `PRESENTED` |
| `GetMouse()`, `SetMouseEventMask()` | Answered from the window's last input event; mouse capture is a request on the ring |
| Drawing from another thread | Needs `LockLooper()`, as in BeOS. The kit asserts it in debug builds |

**Pixel convention.** As in BeOS, integer logical coordinates fall on **pixel centres** at
scale 1, so `StrokeLine(BPoint(0,0), BPoint(9,0))` with a pen of 1 covers exactly ten
pixels. KRender offsets by half a device pixel internally. Antialiasing is on for curves,
text and non-axis-aligned lines, and off for axis-aligned rectangles and lines of integer
width at integer scale, which keeps BeOS's crisp look (HLD-07-D4).

### 4.5 KRender and the rasteriser (answers Q-4)

KRender is KaOS's drawing engine interface. It has two halves:

1. **Geometry and coverage**: paths, strokes, curves, images, gradients, antialiased
   coverage. This is the part worth borrowing.
2. **The BeOS compositing stage**: drawing modes, patterns (8 × 8 stipple), the high and
   low colours, `B_OP_ALPHA` with its constant and pixel alpha variants, clipping by
   `BRegion`. This is KaOS's own code, because no library implements BeOS's modes.

| Candidate | Licence | For | Against |
|---|---|---|---|
| **Blend2D** | zlib | Fast analytic rasteriser, high quality, small, designed as a library; a portable (non-JIT) pipeline exists alongside its JIT | Its fastest path is a JIT (AsmJit), which needs `MINT_EXEC` and RISC-V back-end support; maturity of the non-JIT path on RV64 must be measured |
| **ThorVG** | MIT | Small, portable, plain C++, no JIT; SVG and Lottie support useful for icons | Fewer raster features; quality and speed below Blend2D and Skia by most published comparisons |
| **Skia** | BSD-3-Clause | Complete (text, images, GPU back-ends including Vulkan), used by Chrome and Android | Very large; its own build system (GN); much more than KRender needs; heavy to port and update |
| AGG 2.4 (Haiku's choice) | Permissive (2.4 only; 2.5 is GPL) | Proven for exactly this API in Haiku | Unmaintained; slow; no SIMD |
| Our own | BSD-2-Clause | Exact fit | Years of work to match the quality of the above |

**Recommendation (HLD-07-D3):** put **Blend2D** behind KRender's coverage half, built
without its JIT at first, and keep **ThorVG** as the fallback. KaOS owns the compositing
stage in either case. Spike **SG-1** (§7) decides: both libraries render the BView
conformance suite and the benchmark scenes on the Orange Pi RV2; Blend2D is taken if it
passes the suite and is at least 1.5× faster than ThorVG on the benchmark without a JIT.
Skia is not chosen for 2D; it may return as part of the GPU path.

The compositing stage and the compositor's blending are written for the **RISC-V vector
extension** with a scalar fallback, chosen at run time (KD-2).

### 4.6 The app_server: compositor and window manager

**Threads.**

| Thread | Context | Job |
|---|---|---|
| Input router | `Fixed`, real-time display band | Takes events from the input_server, hit-tests, moves the cursor, routes to the focused or hovered window's ring |
| Cursor | `Fixed`, real-time display band | Moves the hardware cursor plane, or composes the cursor in software, independent of composition |
| Compositor, one per screen | `Deadline`, period = refresh interval | Latches commits, composes damage, submits a flip before the vblank |
| Session threads | `Timeshare`, display priority | App sessions: window creation, fonts, screens, workspaces |

**Composition.** The compositor keeps a Z-ordered list of visible surfaces per screen. Each
frame it unions damage, computes the visible region per surface (opaque surfaces occlude),
and composes into the screen's back buffer: copy for opaque `B_RGB32` regions, source-over
for the rest, decorators drawn by the server itself. Composition is **software first** with
vector code. **Hardware planes** are used where the display offers them: the cursor always
(if a cursor plane exists), and a fullscreen or video surface whose format the plane
accepts is **scanned out directly** with no composition. GPU composition comes with a GPU
driver (§4.11).

**Window management** stays in the app_server, as in BeOS and Haiku:

- **Looks** (`B_TITLED_WINDOW_LOOK`, `B_DOCUMENT_WINDOW_LOOK`, `B_MODAL_WINDOW_LOOK`,
  `B_FLOATING_WINDOW_LOOK`, `B_BORDERED_WINDOW_LOOK`, `B_NO_BORDER_WINDOW_LOOK`) and
  **feels** (normal, modal app/subset/all, floating app/subset/all) keep their BeBook
  meaning.
- **The decorator's appearance is theme data** (KD-20): an interim plain theme until
  P6's visual design replaces it. The BeOS yellow tab's styling is not reimplemented. It is drawn by the app_server
  with KRender and themed by data (colours, metrics, fonts), **not** by add-on code: an
  add-on in the server would run with the server's authority over every window
  (HLD-07-D7). **Chrome form is a user option** (KD-22): a full-width title bar or a
  BeOS-style tab. Both are forms of the same theme data, every look has both, and
  tab sliding (shift-drag) and window stacking (Stack & Tile) work with both
  (HLD-07-D14). Controls in the Interface Kit (`BButton`, `BMenuBar`, `BScrollBar` and the rest) draw
  through the same theme data, so P6 changes data and drawing code, not the API.
- **Theme data is a versioned role schema** (KD-22, HLD-07-D18). Every theme declares
  the schema version it targets. The schema names every semantic role of the
  [HIG](../hig/01-hig.md) §15.3, the focused and unfocused window borders, a 16-slot
  terminal (ANSI) palette and the symbol ink; one role map may carry light, dark and
  high-contrast flavours. A newer schema loads an older theme and fills the new roles
  from documented defaults, so a theme never stops working after an update. One theme
  engine, a library shared by the app_server's decorator and the Interface Kit, resolves
  roles to colours and metrics: where a theme gives no bevel highlight and shadow, the
  engine derives them from each surface role, so a flat palette still draws every depth
  state distinguishably (HIG H-15.18). The theme also supplies a **symbol set**: vector
  glyphs (window gadgets, Deskbar status, toolbar and alert glyphs) that KRender draws,
  sized from the system font and coloured from roles. Programs ask for a symbol by name,
  never by code point (HIG H-15.21).
- **Theme packages are untrusted documents** (HLD-07-D19). A package may cover chrome,
  controls, icons, pointers, sounds, the symbol set, the terminal palette, the boot and
  login screens and the backdrop, and travels as one file. The app_server never parses a
  package: a **theme importer** running in its own domain, like a translator
  (HLD-11-D8), checks the package against its schema version, runs the contrast checks
  (HIG H-15.8, H-15.9) and writes a **canonical theme record**, a bounded binary form
  that the app_server and the theme engine read with a small, fuzzed reader. Palette
  import and export (base16, Catppuccin, iTerm2) are features of the same importer and
  of the Appearance preferences, not of the server. Applying a theme follows Use, Save
  and Cancel (KD-22): the app_server keeps the previous record until the user saves, and
  Cancel or Esc swaps it back in one composition.
- **Effects are separate switches** (HLD-07-D20). Blur, translucency and motion are each
  a flag in theme data and in Appearance, off unless the user or the theme turns them
  on, and the compositor drops each one while the user's Reduce transparency or Reduce
  motion setting is on. Blur and translucency are composition-time effects on the
  backdrop behind a surface; the importer measures the contrast floor over the worst
  region of backdrop an effect can show. No effect may delay input or the first frame
  of feedback: an animation is driven by the compositor's frame events, starts on the
  frame the change is committed, and is cut short by the next input. On the
  software-composition path an effect that would miss the composition deadline is
  dropped for that frame rather than delaying it (R-07.4; Q-07.12).
- **Menu placement is a user preference** (KD-22, HLD-07-D13). In **per-window** mode a
  `BMenuBar` draws inside its window, as in BeOS. In **global** mode the app_server
  owns one menu-bar surface along the top edge of each screen and shows the menus of
  the window that has focus. The Interface Kit sends the key menu bar's **model** (items,
  labels, shortcuts, marks, enabled state, submenus) to the app_server over the app
  session and keeps it current; the app_server draws it with the theme and sends an
  invocation back as the item's `BMessage`. The window keeps its `BMenuBar` view
  hidden, so programs need no change. A program cannot draw into the global bar,
  only describe menus, so the bar cannot impersonate another program. An **on-demand**
  form (the Amiga's), unsettled until prototyped against the always-visible bar
  (Q-07.10), would be one edge strip that shows status and switches to the focused
  program's menus while a key is held (not a mouse button): the secondary button
  keeps BeOS's context menus and the middle button (a wheel press) belongs to
  scrolling. Sticky menus and menus at the pointer are
  options, and an open menu never stops other programs drawing. Shortcuts, menu search
  and keyboard access to menus (CP-2, CP-14 in the [HIG survey](../hig/00-survey.md))
  work the same in every mode. The always-visible global bar carries the focused
  program's menus and the system's own items only; third-party status items live on
  the Deskbar's shelf ([HLD-11](11-api-and-kits.md) §4.1, `BDeskbar`), so status never
  crowds out a program's menus (HIG H-3.11a).
- **The usable area** (HLD-07-D17). The app_server keeps, for each screen, a usable
  area: the screen less the edge strips that system furniture reserves. Only two things
  may reserve a strip: the global menu bar, drawn by the app_server itself, and the
  Deskbar, by a capability its manifest grants ([HLD-03](03-system-services.md)); no
  other program can. The Deskbar reserves the strip of whatever form it is in: a corner
  form reserves none, a taskbar or dock layout along an edge reserves that edge, and the
  folded strip reserves its own thickness. Zoom, the tile presets and the placement of
  new windows use the usable area. A full-screen window covers the screen but not the
  folded Deskbar strip, so the user can always reach the Deskbar (HIG H-3.8). There is
  no other dock or panel surface (KD-22).
- **Window memory** (KD-22, HLD-07-D16). The app_server remembers each window's frame,
  workspace and stacking group, and restores them when the program opens the same
  window again, in the same session or a later one; the program does nothing (HIG
  H-4.14). The record is keyed by the program's signature and a **window key**, which
  the Interface Kit takes from the window's name unless the program sets one
  (Q-07.11), and is kept in the user's app_server settings. When a remembered window
  is created, the remembered frame replaces the frame the program passed. If the
  remembered frame falls outside every current display, the window is moved onto the
  nearest display and then scaled to fit its usable area. Modal, floating and
  borderless looks, menus and alerts are not remembered; a program may opt a window
  out with a window flag (Tracker does, because it keeps each folder's place in the
  folder's own attributes, as in BeOS).
- **Tiling**: Stack & Tile keeps Haiku's drag gestures. The window menu (secondary click
  on a title bar or tab, drawn by the app_server) adds Tile ▸ with halves, thirds and
  quarters of the usable area. Dragging a window to a screen edge or corner offers the
  same presets with a preview drawn by the compositor before release; the edge the
  Deskbar occupies is excluded, and the user can turn edge-drag tiling off. Overlapping
  windows stay the default, and a tiled window is an ordinary window with a frame
  (HIG H-4.20).
- **Windows that do not respond** (R-07.13, HLD-07-D23). The app_server needs no "ping": a
  window's ring shows whether its thread takes events. A window that has had input waiting
  and has taken nothing for a set time (2 s to begin with, Q-07.13) is **not responding**.
  A program stopped by a debugger is not counted.
  - *What the user sees.* The title says so, in words and with a symbol, not by colour
    alone. The wait pointer shows over that window only (HIG H-7.8). Its last frame stays
    on the screen, because the app_server holds the buffer.
  - *What still works.* Moving, stacking, hiding, changing workspace and the window menu,
    because the app_server does them. A resize shows the old frame at its old size until
    the program draws again. New key and button presses in the window's content are
    refused, so that blind clicks do not all act at once when it recovers.
  - *Closing it.* The close gadget sends `B_QUIT_REQUESTED` as always. If the window is not
    responding, the user is then offered **Force quit** or **Cancel**, in the shutdown
    alert's form ([HLD-03](03-system-services.md) §4.5.4). The alert names the program and
    says that **all** its windows will close. The registrar ends the team: the app_server
    asks, and holds no right to kill.
  - *Recovery.* The state clears as soon as the window takes an event. The system **never
    ends a program for being slow**; only the user does. HIG H-12.1's draft limits what
    is lost.
- **Workspaces**: up to 32, each with its own screen mode and desktop colour, as in BeOS.
- **Focus**: click to focus by default; focus follows mouse and "warp" as options, as in
  BeOS's Mouse preferences. Focus moves only by user action or by the focused program,
  never by a background program raising a window (focus stealing is refused).
- **Z-order** follows feels: modal above its subset, floating above its app's windows,
  all-workspace windows on every workspace.

### 4.7 Scale and coordinates

- Each output has a **scale factor**: 1, 2, or a fractional value in steps of 1/120
  (the granularity Wayland's fractional-scale protocol uses).
- `BView` coordinates are **logical units**. A window's frame, `Bounds()`, mouse
  positions and font sizes (in points, one point being one unit) are logical.
- A window renders at its screen's **device scale**: KRender transforms logical to device
  coordinates, so vector drawing and text are sharp at any scale.
- `BBitmap` gains a resolution (default: 1 device pixel per unit). `DrawBitmap` scales by
  the ratio. An icon may be provided at several resolutions (§ HLD-11 resources).
- A program that declares itself **scale-unaware** in its manifest renders at scale 1 and
  the compositor scales its surface, blurred but correct.
- Moving a window to a screen of another scale sends `B_SCREEN_CHANGED` with the new scale;
  the next frame renders at it.
- Pixel-exact code (`B_OP_INVERT` rubber bands, 1-pixel grids) asks for device pixels with
  a new `BView::DeviceScale()` and aligns itself.
- **Density follows scale** (KD-22, HLD-07-D15). Theme metrics (spacing, control sizes,
  hit padding) derive from the system font size, as Haiku's layout does. Each screen
  has a **density step**, standard or comfort, alongside its scale factor; the screen
  preference proposes one from the panel's size and pixel density, and the user can
  change it. The comfort step loosens spacing for pointer use at that scale. It is never
  sized for fingers.

### 4.8 Colour

- Every surface and `BBitmap` carries a **colour space**; the default is **sRGB**, and
  blending happens in sRGB-encoded values, as BeOS did and as users' artwork expects
  (HLD-07-D9).
- Each screen has a profile (from EDID or a user ICC file). The compositor converts
  surfaces of other spaces with **Little CMS** (MIT) lookup tables.
- Wide gamut and HDR (half-float surfaces, linear blending, extended range) are a later
  phase; the format field leaves room.
- `rgb_color`, `ui_color()` and the system palette keep their API; `B_CMAP8` surfaces are
  converted on commit.

### 4.9 Text and fonts

| Layer | Library (licence) | Job |
|---|---|---|
| Font files | OpenType / TrueType / CFF, variable fonts | System fonts in `/system/data/fonts`, user fonts in the home namespace |
| Rasterising | **FreeType** (FTL, used under its BSD-style FreeType Licence) | Outlines, hinting (light), LCD-free greyscale antialiasing |
| Shaping | **HarfBuzz** (MIT) | Glyph selection, ligatures, marks, complex scripts |
| Unicode algorithms | **ICU4C** (Unicode licence) | Bidi (UAX #9), line breaking (UAX #14), grapheme and word segmentation (UAX #29), normalisation |
| Catalogue and fallback | `app_server` font service | Families and styles, per-script fallback chains, change notices |

- **The catalogue** lives in the app_server and is served on the app session: the list of
  families, the file for each face as a read-only `Paged` `Memory` (so every client maps the
  same pages), and the fallback chain for a script and language.
- **Rasterising and shaping happen in the client**, with a per-process glyph cache keyed by
  face, size, scale and transform.
- **`BFont`** keeps family, style, size, shear, rotation, spacing, face flags and
  `GetHeight()`, `StringWidth()`, `GetEscapements()`, `GetBoundingBoxes()`,
  `GetGlyphShapes()`. The encoding setting is fixed at UTF-8 (KD-14). `DrawString()` shapes
  its run with HarfBuzz and applies fallback automatically, so existing code gets correct
  text for any script on one line.
- **`BTextLayout`** `[New]` handles paragraphs: bidi runs, line breaking, mixed fonts,
  hit-testing and caret movement. `BTextView` ([HLD-11](11-api-and-kits.md)) is built on it.
- **Default fonts** must be permissively licensed: Noto (SIL OFL 1.1) for coverage and DejaVu
  (Bitstream Vera licence) for the interim theme; P6 chooses the final faces. Font licences are not code licences;
  §10 Q-07.8 asks for KD-17 to name them.

### 4.10 Sub-surfaces, video and 3D

- A window may create **sub-surfaces** placed relative to its own: video from the Media Kit
  ([HLD-08](08-media.md)), a Vulkan swapchain, a camera preview. Each has its own buffers,
  format (YUV formats allowed) and commits.
- `BView::SetViewOverlay()` and `BBitmap` overlays (`B_BITMAP_WILL_OVERLAY`) map to a
  sub-surface that the app_server puts on a **hardware plane** when one fits, and composes
  (with YUV conversion) when none does.
- A video commit carries a **target presentation time**. The app_server presents it at the
  vblank nearest that time and reports the actual time in `PRESENTED`, which the Media Kit
  uses for synchronisation.

**`BDirectWindow`'s successor.** `BDirectWindow` keeps its name and its `DirectConnected()`
hook, but the buffer it describes is **the window's own surface buffer**, not the frame
buffer. A fullscreen direct window is a candidate for direct scan-out, which gives games the
same zero-copy path BeOS gave them without exposing the screen. `B_DIRECT_*` clipping
information describes the visible region of the window's own surface.

**`BGLView`'s successor.** `BVulkanView` `[New]` gives a Vulkan surface (a sub-surface with a
swapchain). `BGLView` remains for OpenGL programs, implemented by Mesa over Vulkan (Zink)
where a Vulkan driver exists, and by Mesa's software rasteriser otherwise.

### 4.11 GPU strategy (answers Q-5)

| Target | GPU | Open kernel-side driver | Firmware | Open user space | Assessment |
|---|---|---|---|---|---|
| QEMU | virtio-gpu (2D; virgl and Venus need host support) | FreeBSD `sys/dev/virtio/gpu` (BSD) for the 2D path | None | — | 2D scan-out only; 3D is not a target |
| K1 | PowerVR BXE-2-32 (36.x.52.182) | Vendor Rogue kernel module (dual MIT/GPLv2) | Vendor images, no stated licence | Vendor's closed user space | **No open user space and no redistributable firmware known to this design. Plan for software composition on the RV2 for good** |
| K3 | PowerVR BXM-4-64 (36.56.104.183) | Mainline PowerVR DRM driver (dual GPL-2.0/MIT), vendor DDK (dual MIT/GPLv2) | `rogue_36.56.104.183_v1.fw`, redistributable, in Imagination's staging repository | Mesa's PowerVR Vulkan driver (MIT) has a device-info entry; not conformant | **Feasible later**: a KaOS user-space GPU driver taking the MIT option of the mainline driver's design, plus Mesa's PowerVR Vulkan driver with a KaOS window-system layer |

So the GPU path is **later and K3-first** (HLD-07-D10). Its shape follows Athanor 05 §7 and 08 §3:

- The GPU driver runs in its own domain. The PowerVR has its own MMU, so the driver is a
  **Direct, trusted** driver and is listed as such (Athanor `K.49`). It is kept small:
  memory, contexts and submission; Mesa's compiler runs in the client.
- Each client context is a **slice**: a command ring in `Memory`, a doorbell page if the
  hardware has one per context, and a **timeline** for completions, poisoned on a hang.
- Buffers are shared between the client, the app_server and the display by `Memory` handles
  attached to each device's `Stream`.
- Until then, Vulkan on KaOS is **software** (Mesa's lavapipe, which JIT-compiles with LLVM
  and therefore needs a JIT `Memory`, Athanor D9) for programs that require it.

The K1's **V2D** 2D engine (spec K1 §24) could offload blits and scaling from the
compositor. It is a later optimisation; its power domain is still an open question in the spec.

### 4.12 Accessibility

- Each `BView` answers the scripting properties `Role`, `Name`, `Value`, `State`,
  `Description` and `Children` ([HLD-04](04-messaging.md)'s scripting suite). Standard
  controls fill them in; custom views override `BView::GetAccessibleInfo()`.
- An assistive tool (screen reader, magnifier) gets messengers to windows only through an
  **accessibility capability** the registrar grants by user policy, because it can read
  everything on screen.
- The app_server provides zoom (the compositor scales a region) and a high-contrast theme
  (decorator data and `ui_color` set). Keyboard navigation (`B_NAVIGABLE`, focus rings) is
  kept from BeOS.
- The model follows established accessibility APIs (AT-SPI, UI Automation) in shape; the
  property set is the designer's judgement and goes to an LLD.

### 4.13 Screens and capture

- `BScreen` reports frame, colour space, scale and modes. `SetMode()` and per-workspace
  modes need the **display-settings capability**, held by the Screen preferences.
- **Screenshots and screen recording** need the **screen-capture capability**. The holder
  asks the app_server for a composed frame (or a stream of them) as a new sealed `Memory`.
  No client can map another's surface; the app_server never grants surface handles onward
  (R-07.6). The capture indicator is drawn by the app_server while a capture stream is open.

### 4.14 The input_server

| Part | Design |
|---|---|
| Devices | Built-in drivers for USB HID keyboards, mice and touch (from the USB stack, [HLD-05](05-drivers.md)), virtio-input (QEMU), GPIO keys and the P1 PMIC power key on the boards. Each device is a ring of raw events with timestamps from the driver's interrupt `Line` |
| Keymaps | BeOS key codes and modifier model kept. A table maps USB HID usages to key codes; the keymap (key codes to UTF-8 by modifier state, dead keys) is the BeOS format extended with Unicode. Per-user setting. Every keymap also has a **shortcut layer** (HLD-07-D21): while Command is held, a key resolves to the Latin letter it carries on that layout, or, on a layout without Latin letters, to the letter of a Latin base layout the keymap names. A shortcut therefore keeps its letter (Command+C is Copy) in every locale and layout (HIG-D9) |
| Pointer | Acceleration by a speed-dependent curve, per device; scroll wheels and high-resolution scrolling as `B_MOUSE_WHEEL_CHANGED` with fractional deltas |
| Touch | Multi-touch contacts as new messages (`B_TOUCH_BEGAN`, `B_TOUCH_MOVED`, `B_TOUCH_ENDED`, named in HLD-11); single-finger touch also synthesises mouse events for programs that know nothing of touch |
| Input methods | `BInputServerMethod` kept; runs in its own domain; sends `B_INPUT_METHOD_EVENT` to the focused window through the input_server |
| Filters | `BInputServerFilter` kept; third-party filters run in their own domains, connected by rings; the user enables each one, because a filter sees every key |
| Routing | The input_server sends cooked events to the app_server's input router on one ring. The app_server owns focus, so it routes |
| Secure input | While a password field is focused, filters and methods are bypassed and capture streams black out the window (a `BView` flag) |

**Latency budget** for a key press (R-07.5):

| Stage | Budget |
|---|---|
| Interrupt to driver thread (Athanor 07 §9) | < 5 µs on QEMU; USB poll interval dominates on hardware (1 ms at full speed) |
| Driver to input_server ring | < 50 µs |
| input_server (keymap, filters in process) | < 100 µs |
| input_server to app_server router | < 50 µs |
| Router to window ring to `KeyDown()` | < 200 µs |
| Total, excluding USB polling | **< 0.5 ms**; with a 1 ms poll interval **< 2 ms** |

Input-path threads run `Fixed` in the real-time display band (01 §4.2). Each stage stamps
the event, so the whole path can be traced ([HLD-12](12-build-and-test.md)).

## 5. Interfaces

| Interface | Between | Form | LLD |
|---|---|---|---|
| App session | client ↔ app_server | Endpoint calls through a badge | LLD-G1 |
| Window protocol | `BWindow` ↔ app_server | Ring pair + doorbells, sealed buffers, timeline | LLD-G1 |
| Display protocol | app_server ↔ display driver | Endpoint for discovery and mode set; ring for flips and vblank events | LLD-G3 |
| Input protocol | driver ↔ input_server ↔ app_server | Rings of timestamped events | LLD-G5 |
| Font catalogue | client ↔ app_server | Calls on the app session; font files as `Paged` `Memory` | LLD-G4 |
| Capture | capture holder ↔ app_server | Call; frames as sealed `Memory` | LLD-G1 |
| GPU | client ↔ GPU driver | Slice: command ring, doorbell, timeline | LLD-G7 (later) |

**The display protocol** is an **atomic commit** in the style of Linux KMS's atomic API (as
an interface shape, not code): one request names, per output, the mode, the planes and each
plane's buffer, source and destination rectangles, and is applied entirely at one vblank or
refused. Buffers are `Memory` handles the driver attaches to its device's `Stream`; the
driver returns `DONE` with the vblank's timestamp and sequence when the flip has happened.
Discovery reports connectors, EDID, modes, planes with their formats, cursor plane sizes and
whether a vblank interrupt exists.

**What this HLD needs from the kernel** ([HLD-02](02-kernel.md)): sealed `Memory`;
timeline `Signal`s with poison; `Doorbell`s with last-ringer notice; `Line` timestamps;
`Deadline` contexts; `WriteCombine` mappings where `Svpbmt` exists; user-mode cache
clean (`Zicbom`) or a call per batch (Athanor `R.11`). Each has a stated fallback here:
eager memory for seals, counters for doorbells, `Fixed` priority for deadlines.

## 6. Targets

| | QEMU `virt` | Orange Pi RV2 (K1) | BPI-SM10 (K3) |
|---|---|---|---|
| Display | virtio-gpu 2D: resources backed by guest pages, `TRANSFER_TO_HOST_2D` and `RESOURCE_FLUSH` per damage rectangle | DPU "Saturn" HDMI instance at `0xC0440000`, HDMI TX at `0xC0400500`, interrupt 139 (display), 136 (hot-plug, DDC) | DPU1 → DP1 (Innosilicon DP), DisplayPort 1.2 |
| Vblank | **None**: the app_server paces frames by timer from the refresh the driver reports | DPU interrupt 139 | DPU1 online interrupt |
| Buffer addressing | Guest physical pages | Display MMU translates scattered pages (a device MMU: Direct, trusted, `K.49`); bus address = CPU − `0x8000_0000` above 4 GiB | MMU bypass with bus physical addresses, or its TBU; no IOMMU attached |
| Coherence | Coherent | **Not coherent**: clean composed damage to memory before the flip | Not coherent, as K1 |
| Cursor | Hardware cursor via virtio-gpu cursor queue | Software cursor first; DPU layer later | Software cursor first |
| GPU | None | Software only (§4.11) | PowerVR, later |
| Input | virtio-input keyboard and tablet | USB HID through the DWC3 and EHCI hosts; P1 power key | USB HID through DWC3; power key over firmware (RPMI) |

The DPUs' picture-quality blocks, AFBC and writeback are not used (the K3 spec omits them
too). Hot-plug and EDID come from the HDMI TX's DDC on the K1 and from DP AUX on the K3.

## 7. Testing

| Level | What |
|---|---|
| **Host** | KRender conformance suite: each BeBook drawing call and mode rendered and compared with reference images (tolerance per antialiased pixel); fuzzing of the window ring and BPicture decoder; app_server, input_server and a display driver stand-in running on libsys-host (KD-16), with a host window (SDL2, zlib licence, host-only test dependency) as the "screen"; scripted clients that open, resize, kill themselves mid-frame and stall, checking R-07.4 (other windows still present on time); a client that stalls under a flood of input and then recovers, checking R-07.13 (final size, workspace and a redraw always arrive; presses and releases pair; order kept across merges; `B_INPUT_LOST` after any refusal; quit always delivered) |
| **QEMU** | Boot to a desktop on virtio-gpu; QEMU's `screendump` compared with reference images; input injected through QEMU's monitor with timestamps; a client killed during commit; capture refused without the capability |
| **Board** | Mode set and hot-plug on HDMI (K1) and DP (K3); frame pacing (no missed vblanks while idle; jitter histogram under load); the input latency trace from driver stamp to `KeyDown()` and to the flip's `DONE` (R-07.5) |
| **Spikes** | **SG-1**: Blend2D (no JIT) against ThorVG on the RV2 — conformance and a benchmark of UI scenes (text, rounded rectangles, gradients, bitmaps); pass rule in §4.5. **SG-2**: software composition of a 1920 × 1080 desktop with 10 windows at 60 Hz on the RV2 with vector code: under 30 % of one X60 core for typical damage, full-screen damage within 8 ms. If it fails, use DPU layers for the top windows and reduce full-screen effects |

## 8. Decisions

| # | Decision | Alternatives | Why |
|---|---|---|---|
| **HLD-07-D1** | Clients render into their own sealed buffers; the app_server only composes | Server-side drawing (BeOS, Haiku) | KD-10; isolation and parallelism |
| **HLD-07-D2** | One window ring pair per `BWindow`, plus an app session per application | One connection per application | Matches the window-thread model; one stuck window cannot block another's events |
| **HLD-07-D3** | KRender: Blend2D's coverage (no JIT first), ThorVG fallback, KaOS's own BeOS compositing stage; SG-1 decides | Skia; AGG; own rasteriser | §4.5 |
| **HLD-07-D4** | BeOS pixel-centre convention; no antialiasing for axis-aligned integer geometry at integer scale | Antialias everything | Keeps BeOS's crisp look and existing code's expectations |
| **HLD-07-D5** | Frame events paced by vblank timestamps; the compositor latches only signalled buffers and never waits on a client | Block composition on fences | Athanor 03 §3; R-07.4 |
| **HLD-07-D6** | Logical units with per-output scale (integer and 1/120 fractional); scale-unaware programs are scaled by the compositor | Keep pixels | R-07.9 |
| **HLD-07-D7** | Decorators are data-themed and drawn by the app_server; no decorator add-ons | Haiku's decorator add-ons | Code in the app_server has every window's authority |
| **HLD-07-D8** | Third-party input filters and methods run in their own domains, enabled by the user | In-process add-ons | A filter sees every key (rule 1) |
| **HLD-07-D9** | Blend in sRGB-encoded values; colour-convert by profile at composition | Linear-light blending everywhere | BeOS and most existing artwork assume it; linear later with wide gamut |
| **HLD-07-D10** | Software composition and drawing is the product on every target; the GPU path is later and starts on the K3 | GPU first | Q-5's assessment (§4.11) |
| **HLD-07-D11** | `BDirectWindow` describes the window's own buffers; direct scan-out gives the zero-copy path | Frame-buffer access | Rule 1 |
| **HLD-07-D12** | Display drivers take atomic commits of output, mode and planes | Separate mode-set and flip calls | Avoids half-applied states and tearing; one protocol for all three targets |
| **HLD-07-D13** | Per-window or global menu bar, by user preference (an on-demand global form is Q-07.10); in global mode the client sends a menu model and the app_server draws the bar | One placement for everyone; the client draws into a shared bar surface | KD-22. A model keeps the bar in the theme and stops a program drawing over another's menus |
| **HLD-07-D14** | Title bar or tab, by user option, for every look; stacking works with both | Tab only (BeOS); title bar only | KD-22; BeOS shipped alternative decors |
| **HLD-07-D15** | A per-screen density step (standard or comfort) beside the scale factor; metrics derive from the font size | One fixed density; a touch mode | KD-22; displays now range from HiDPI laptops to large external screens |
| **HLD-07-D16** | The app_server remembers every ordinary window's frame, workspace and stack across sessions and applies it with no program code; off-display frames are moved onto the nearest display and fitted | Each program saves its own frames (BeOS, the Amiga's save-only rule) | KD-22, HIG-D11. Only a remembered default is consistent; the server already knows the screens to clamp against |
| **HLD-07-D17** | A per-screen usable area; only the global menu bar and the Deskbar may reserve an edge strip, the Deskbar by a manifest capability; a full-screen window does not cover the folded Deskbar | Any program may reserve struts (X11 `_NET_WM_STRUT`); a separate dock surface | KD-22, HIG-D12. One piece of furniture, which programs cannot push aside or imitate |
| **HLD-07-D18** | Theme data targets a versioned role schema; one theme engine derives missing depth from surface roles; symbols are vector glyphs requested by name | Unversioned colour lists; icon fonts addressed by code point | HIG-D13 (RS-1, RS-3, RS-6). Old themes keep working; imported flat palettes stay legible; symbols survive a theme change |
| **HLD-07-D19** | Theme packages are parsed by an importer in its own domain, which writes a canonical record; the app_server reads only that record | The app_server parses packages | Rule 1: a shared package is untrusted, and the app_server has every window's authority |
| **HLD-07-D20** | Blur, translucency and motion are separate opt-in switches, dropped under Reduce transparency or Reduce motion, and dropped for a frame rather than missing the composition deadline | One "effects" switch; effects on by default | HIG-D13 (RS-5), R-07.4. Effects must never cost legibility or latency |
| **HLD-07-D21** | Each keymap has a shortcut layer that resolves Command+key to a Latin letter on every layout | Shortcuts follow the layout's letters (localised, as on the Amiga); shortcuts by physical position | HIG-D9. The letters printed in menus and documentation stay true on every layout |
| **HLD-07-D22** | Events are sorted into state, motion, discrete and quit, each with its own rule for a full ring; a refusal is always announced | Drop the newest or oldest; close the connection of a slow client (some Wayland compositors); an unbounded queue | A lost frame or quit event breaks a window for good, a lost move does not. Bounded, as 01 §1.6 requires |
| **HLD-07-D23** | A window is not responding when it leaves waiting input untaken; the user may end it, the system never does | A ping message (X11 `_NET_WM_PING`, Wayland `xdg_wm_base.ping`); ending slow programs automatically | The ring already shows it, at no cost and with no cooperation from the program |

## 9. LLDs needed

| LLD | Must settle |
|---|---|
| LLD-G1 Window protocol | Ring slot layouts, request and event tags, event kinds and merging, the size of the discrete queue, `B_INPUT_LOST`, buffer lifecycle, damage encoding, frame/presented timing, resize protocol, capture streams |
| LLD-G2 KRender | Interface to the coverage library; drawing-mode equations bit-exact with BeOS; patterns; clipping; the BPicture format; RVV kernels |
| LLD-G3 Display protocol | Discovery records, atomic commit, plane and format lists, vblank events, hot-plug, EDID handling, power (DPMS) |
| LLD-G4 Text | Font catalogue, fallback chains, glyph cache, `BFont` metrics at fractional scale, `BTextLayout` API |
| LLD-G5 Input | Event records, keymap format and its shortcut layer, HID usage table, acceleration curve, touch messages, filter and method hosting |
| LLD-G6 Window management | Looks, feels, Z-order rules, workspaces, focus model, decorator theme data in both chrome forms, the global menu-bar model protocol, density steps, the usable area and strip reservation, window memory (key, record, clamping), the window menu and tile presets, the not-responding state and its force-quit request to the registrar |
| LLD-G8 Theme data | The role schema and its versioning, the canonical theme record and its reader, derived depth, the symbol set and its names, effect switches, the package format, the importer and palette mappings, the contrast checks |
| LLD-G7 GPU (later) | Slice layout, PowerVR firmware interface over the KaOS driver model, Mesa window-system layer |
| Driver LLDs | virtio-gpu, K1 DPU + HDMI TX, K3 DPU + DP (owned with [HLD-05](05-drivers.md)) |

## 10. Open questions

| # | Question | Settle by |
|---|---|---|
| Q-07.1 | Blend2D or ThorVG (Q-4)? Is Blend2D's portable pipeline complete on RV64? | SG-1 |
| Q-07.2 | Fractional scale: render directly at the fractional scale (sharp, but lines fall between pixels) or at the next integer and downscale (blurrier, simpler)? Leaning: direct, with pixel snapping of axis-aligned geometry | LLD-G2 |
| Q-07.3 | Is the K1's GPU usable at all (Q-5)? Assessed no; revisit if Imagination publishes firmware for 36.x.52.182 | Watch upstream |
| Q-07.4 | Can software composition hold 60 Hz at 1080p on the RV2 with every window moving? | SG-2 |
| Q-07.5 | Cost of out-of-process input filters on the latency budget (one extra ring hop each) | LLD-G5, measured in QEMU |
| Q-07.6 | virtio-gpu has no vblank: timer pacing is assumed adequate for QEMU only | First QEMU desktop |
| Q-07.7 | Can a K1 or K3 DPU layer be used as a cursor plane, and how many layers can carry RGBA and YUV at once? | Driver LLDs |
| Q-07.8 | Font data licences (SIL OFL, Bitstream Vera) are not in KD-17's list; KD-17 should name permitted font and data licences | Owner |
| Q-07.9 | Defaults on a fresh install for menu placement and chrome form: fixed defaults, or a first-run choice? | P6 |
| Q-07.10 | Does the on-demand global menu bar (the Amiga's, summoned by a held key) earn a place beside the always-visible Mac-style bar, which may work better? | P6 prototypes |
| Q-07.11 | The window key for window memory: is the window's name enough, or do programs with several windows of one kind (documents, inspectors) need the Kit to add a per-document key? Leaning: the name, plus the document's entry_ref when the window has one | LLD-G6 |
| Q-07.12 | Can the software compositor afford blur on the RV2 at 1080p, or is blur GPU-only, with translucency alone on the software path? | SG-2 |
| Q-07.13 | How long before a window counts as not responding, and should the title change at once or only when the user next acts on the window? | P6 user tests; 2 s until then |

## 11. References

- Be Inc., *The Be Book*: Interface Kit (`BView`, `BWindow`, `BBitmap`, `BPicture`, `BRegion`,
  `BFont`, `BScreen`, `BDirectWindow`, `BGLView`), and the input_server add-on chapter.
- Haiku project: app_server and input_server sources and documentation (MIT).
- E. Loli, "Interview with the AtheOS creator, Kurt Skauen", OSNews, August 2001, reader
  comments: a BeOS window that lost its update message never drew again (a developer's
  account).
- K. Packard, the X Composite and Damage extensions (X.Org).
- K. Høgsberg, the Wayland protocol, and its `wp_fractional_scale_v1` and presentation-time
  protocols (freedesktop.org).
- Apple, Quartz Compositor (Mac OS X 10.2, "Quartz Extreme"); Microsoft, Desktop Window
  Manager (Windows Vista).
- The Khronos Group, *Vulkan Specification*; Mesa (PowerVR Vulkan driver, Zink, lavapipe).
- Blend2D (zlib), ThorVG (MIT), Skia (BSD-3-Clause), Anti-Grain Geometry 2.4.
- FreeType (FTL), HarfBuzz (MIT), ICU (Unicode licence), Little CMS (MIT).
- Unicode Standard Annexes #9 (Bidirectional Algorithm), #14 (Line Breaking), #29 (Text
  Segmentation).
- Athanor draft 4: 02 (rings), 03 §3 (timelines), 05 §3, §7 (lines, slices), 06 §5
  (deadlines), 08 §3 (spatial GPU interface).
- SpacemiT specs: K1 §20 (display, HDMI), §21 (GPU), §24 (V2D); K3 §16 (display), §22 (GPU)
  and README (GPU routes).
