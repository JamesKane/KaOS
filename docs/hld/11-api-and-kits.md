<!-- SPDX-License-Identifier: BSD-2-Clause -->
# HLD-11 — API, ABI and the Kits

> **Status:** Accepted, version 2 (2026-12-21). Version 2 carries HIG-D9 to D13 (standard
> commands, window memory, the Deskbar API, theme roles and symbols; HLD-11-D10 to D12).
> **Implements:** G-1, C-2, C-4, KD-3, KD-7, KD-11, KD-13, KD-14, KD-15, KD-22. **Depends on:** [00-charter](../00-charter.md),
> [01-architecture](../01-architecture.md); every kit's own HLD (03–10).

## 1. Scope

**In.** The map from the BeBook's kits to KaOS's (§4.1); the C++ language policy for kit
code and kit APIs (§4.2–4.5); the binary-interface policy (§4.6); headers, naming, error
codes, type codes and time (§4.7–4.9); add-on interfaces (§4.10); documentation and
deprecation (§4.11–4.12).

**Out.** Each kit's design: messaging and the Application Kit (HLD-04), the Interface Kit
(HLD-07), the Storage Kit (HLD-06), the Media Kit (HLD-08), the Network Kit (HLD-09), the
Kernel Kit's mapping onto Athanor (HLD-02, HLD-03), POSIX (HLD-10). This HLD fixes the
rules they share and records, per class, the verdict each kit HLD must honour or change
with a decision.

## 2. Requirements

| # | Requirement | Traces to |
|---|---|---|
| R-11.1 | Every BeBook kit and major class has a verdict: kept, changed or dropped, with a reason under Charter §5.3 | G-1, C-4 |
| R-11.2 | A BeOS programmer recognises the API: class names, `B` prefix, hook functions, `status_t`, `BMessage` constants | G-1, NG-2 |
| R-11.3 | Kit APIs never throw an exception across the API boundary | KD-3 |
| R-11.4 | The ABI is the Itanium C++ ABI on the RV64 psABI LP64D, versioned explicitly; no reserved virtual slots | KD-11 |
| R-11.5 | Before 1.0, no binary compatibility is promised; from 1.0, a program built against version N runs on N+k unless a symbol is retired by §4.12 | KD-11 |
| R-11.6 | Every public header is self-contained, compiles under C++23 with `-Wall -Wextra -Werror`, and carries the SPDX line | C-2, C-6 |
| R-11.7 | Ownership of every pointer that crosses the API is stated in the type or in the documentation, never only by convention | Charter §5.3 rule 4 |

## 3. BeOS, and what changes

The BeBook's API is the system's most recognisable part, and mostly sound: hook functions,
loopers, `BMessage` as the universal data carrier, archiving, scripting. Its binary
interface was not. Be compiled with gcc 2.9 (and Metrowerks on PowerPC), padded classes
with `_reserved` data members and `_ReservedFoo1()` virtual slots to grow without breaking
binaries, and still broke them between R4 and R5. Haiku has carried the gcc2 ABI ever since
to run R5 binaries.

| BeOS | KaOS | Charter §5.3 rule |
|---|---|---|
| Reserved virtual slots and padding | Versioned symbols, pimpl, the rules of §4.6 | 3 |
| Raw owning pointers, documented in prose ("the caller must delete") | `std::unique_ptr` where ownership moves; raw pointers only for borrowed objects | 4 |
| `status_t` everywhere, plus `InitCheck()` after constructors | `status_t` kept; `std::expected<T, status_t>` for new functions returning a value; factories instead of constructors that can fail, with `InitCheck()` kept on old classes | 4 |
| Global ids (`port_id`, `sem_id`, `area_id`, `team_id`) | Local names for capabilities (KD-7, KD-8) | 1 |
| 32-bit `int32` sizes and `off_t` | `size_t`, `ssize_t`, `off_t` 64-bit; `int32`/`uint32` kept where a wire or file format fixes the width | 2 |
| `bigtime_t` microseconds | Kept (KD-15), with nanosecond variants for media | — |
| BeOS 8-bit and UTF-8 mixing | UTF-8 only (KD-14) | 2 |

## 4. Design

### 4.1 The BeBook map

Verdicts: **K** kept (same class and meaning, modernised signatures), **C** changed
(same purpose, different model, see the HLD), **D** dropped, **N** new.

**Support Kit** (HLD-11 owns)

| Class or item | Verdict | Note |
|---|---|---|
| `BArchivable`, `instantiate_object`, `validate_instantiation` | K | Archives are `BMessage`s; instantiation finds add-ons through the runtime_loader |
| `BFlattenable` | K | |
| `BString` | K | UTF-8; implicit conversion to and from `std::string_view`; copy-on-write dropped (C++11 forbids it for `std::string`, and it costs atomics) |
| `BList` | K | Untyped; `BObjectList<T>` (from Haiku) added as **N**, typed and owning |
| `BLocker`, `BAutolock` | K | `BLocker` is a recursive benaphore on `addr_wait`; meets the C++ *Lockable* requirements so `std::scoped_lock` works |
| `BDataIO`, `BPositionIO`, `BMallocIO`, `BMemoryIO`, `BBufferIO` | K | 64-bit offsets; `Read`/`Write` return `ssize_t`; `ReadExactly`/`WriteExactly` (Haiku) added |
| `BBlockCache` | D | A general allocator does this |
| `BStopWatch` | K | |
| Byte order (`B_HOST_TO_LENDIAN_INT32`, `swap_data`) | K | `std::byteswap` underneath |
| Type codes, error codes | K | §4.8 |
| `BUrl`, `BDateTime`, `BJson` | N | From Haiku's Support Kit additions |

**Kernel Kit** (HLD-02, HLD-03; in libroot)

| Item | Verdict | Note |
|---|---|---|
| Threads: `spawn_thread`, `resume_thread`, `wait_for_thread`, `kill_thread`, `suspend_thread`, `rename_thread`, `get_thread_info`, priorities | C | Over Athanor threads and contexts; priorities per architecture §4.2; `suspend_thread` through the `debug` stop on the caller's own team |
| `send_data`, `receive_data`, `has_data` | K | A one-slot mailbox per thread in libroot |
| Teams: `load_image`, `kill_team`, `get_team_info` | C | `team_id` is a local handle name; `kill_team` needs a `KILL` capability |
| Areas: `create_area`, `clone_area`, `delete_area`, `resize_area`, `set_area_protection`, `area_for` | C | Memory objects; `clone_area` needs a capability, not an id (architecture §6) |
| Ports: `create_port`, `write_port`, `read_port`, `port_count` | C | Library objects on rings, local to capabilities held (KD-7) |
| Semaphores: `create_sem`, `acquire_sem`, `release_sem` | C | Library counting semaphores on `addr_wait` |
| Images: `load_add_on`, `get_image_symbol`, `get_next_image_info` | K | runtime_loader |
| Time: `system_time`, `snooze`, `snooze_until`, `real_time_clock` | K | Support-page counter, no call |
| `get_system_info`, `get_cpu_info` | C | From the support page; adds core classes (Athanor 06 §1) |
| `debugger()`, `disable_debugger` | C | Hands the thread to the `debug_server` (HLD-03) |
| Device drivers' kernel API (`device_hooks`, `publish_devices`) | D | Drivers are user-space servers (KD-6, HLD-05) |

**Application Kit** (HLD-04)

| Class | Verdict | Note |
|---|---|---|
| `BApplication`, `be_app`, `be_app_messenger` | K | |
| `BLooper`, `BHandler`, `BMessage`, `BMessenger`, `BMessageFilter`, `BMessageQueue` | C | Same API; transport over calls and rings; `BMessenger` holds a capability (KD-7) |
| `BMessageRunner` | K | |
| `BInvoker` | K | |
| `BRoster`, `be_roster` | C | Launch through the registrar's policy; `GetAppList` shows only teams the caller may see |
| `BClipboard`, `be_clipboard` | K | Paste across applications passes through the registrar; reads may require a user gesture (HLD-03) |
| `BPropertyInfo`, scripting suites | K | Messenger needs a capability (architecture §4.3) |
| `BCursor` | K | |
| `BNotification` (Haiku) | N | |

**Interface Kit** (HLD-07)

| Class | Verdict | Note |
|---|---|---|
| `BWindow`, `BView` | C | Same hooks; drawing runs client-side into a surface (KD-10); coordinates are `float` device-independent points with a scale factor for HiDPI. A window's frame, workspace and stack are remembered by the app_server and restored with no program code (HIG-D11, HLD-07-D16): the window key defaults to the window's name and may be set by the program; a new window flag (**N**) opts a window out. `MoveTo`, `ResizeTo` and the constructor's frame still work; a remembered frame takes precedence only when the window is created |
| `BRect`, `BPoint`, `BSize`, `BRegion`, `BPolygon`, `BShape`, `BGradient` | K | `BGradient` from Haiku |
| `BBitmap` | C | Shared `Memory` surface; colour spaces gain sRGB-tagged and wide-gamut formats |
| `BPicture` | K | Recorded on the client |
| `BFont`, `be_plain_font` etc. | C | OpenType through FreeType and HarfBuzz (KD-14); `font_family` fixed-size arrays replaced by `BString` |
| `BScreen` | C | Multiple screens, scale factor, refresh rate |
| Controls: `BControl`, `BButton`, `BCheckBox`, `BRadioButton`, `BTextControl`, `BSlider`, `BColorControl`, `BStatusBar`, `BStringView`, `BBox`, `BTabView`, `BScrollBar`, `BScrollView`, `BListView`, `BOutlineListView`, `BTextView`, `BSeparatorView` | K | Restyled; accessibility roles added to each (**N**) |
| Menus: `BMenu`, `BMenuBar`, `BMenuItem`, `BPopUpMenu`, `BMenuField`, `BSeparatorItem` | K | `BMenuBar` draws in its window or hands its model to the app_server's global bar, by user preference; no program change (KD-22, HLD-07 §4.6). **Standard commands** (**N**, HLD-11-D10): the Kit supplies the standard menus and items (File, Edit and the rest of the HIG's §5.2 set, in its order, with Undo and Redo first in Edit) from a command table. A program asks for a standard item by its command; the Kit sets its label from the Kit's own catalogue and its shortcut from the table, the same letter in every locale and layout (HIG-D9, D10). A program cannot change a standard item's shortcut, and a program shortcut that collides with a standard letter is refused, reported in debug builds |
| `BAlert` | K | Lays out buttons in the Amiga order whatever order the program passes them in: the positive choice leftmost, Cancel rightmost. Return activates no button; the system modifier gives the outer buttons their keys; an alert the program raised on its own takes no keystrokes until the user acts (KD-22) |
| Layout: `BLayout`, `BGroupLayout`, `BGridLayout`, `BLayoutBuilder` | N | From Haiku; BeOS had only frame-based layout, which fails with fonts and scale factors |
| Replicants: `BDragger`, `BShelf` | K | A replicant runs in its **own** team and draws into a sub-surface; loading foreign code into another team's address space is rule 1 |
| `BPrintJob` | K | Later phase |
| `BDeskbar` | C | The Deskbar is the only system furniture; there is no dock API (KD-22, HIG-D12). Programs may read the Deskbar's location and form, which gain the edge taskbar and the dock layout on the bottom, left and right edges; only the Deskbar's own preferences change them, so `SetLocation()` and `Expand()` from another team return `B_NOT_ALLOWED`. `AddItem()` puts a status item on the shelf as a replicant in its own team (HLD-11-D8); the user sets the shelf's capacity, order and hidden items, items beyond it go to a visible overflow control, and a program cannot query or force where its item sits (HLD-11-D12). A status item that shows a value (volume, brightness) receives `B_MOUSE_WHEEL_CHANGED` with the modifiers held, so the wheel adjusts it (HIG H-7.6). Pinning, launching and dropping files on entries belong to the Deskbar, not to this API |
| Theme roles and symbols: `ui_color()`, `color_which`, symbols (**N**) | C | `color_which` grows to the theme's versioned role schema (HLD-07-D18); a role that a program's SDK did not know still resolves through the schema's defaults. Symbols are requested by name and drawn from the theme's vector set, sized from the system font and coloured from roles (HLD-11-D12, HIG H-15.21); the drawing call and the name list are set by LLD-G8 |
| `BDirectWindow`, `BWindowScreen` | C | One "direct surface" API for games and video: a surface the app_server scans out without composing where it can |
| `BInputDevice`, `BInputServerDevice`, `BInputServerFilter`, `BInputServerMethod` | K | input_server add-ons (HLD-07) |

**Storage Kit** (HLD-06)

| Class | Verdict | Note |
|---|---|---|
| `entry_ref`, `node_ref` | C | Keep their `dev_t`/`ino_t` fields as identifiers only; `entry_ref` gains a capability slot (an exported badge) without which it cannot be opened ([HLD-06](06-storage.md) §4) |
| `BEntry`, `BNode`, `BFile`, `BDirectory`, `BSymLink`, `BPath`, `BStatable` | K | 64-bit sizes; operations confined to the namespace. `BFile::Preallocate()` (**N**) asks for contiguous space ahead of writing (HLD-06 §4.8.10) |
| `BVolume`, `BVolumeRoster` | K | Only volumes in the namespace |
| `BQuery` (and live queries) | K | Results limited to what the caller may name; case-blind operators `~=` and `!~=` (**N**, HLD-06-D15) |
| `BNodeInfo`, `BAppFileInfo`, `BMimeType` | K | |
| `BResources` | C | Reads the `.kaos.rsrc` ELF section (KD-13) |
| `BFilePanel`, `BRefFilter` | C | Runs in the powerbox server (architecture §4.3) |
| Node monitor (`watch_node`, `stop_watching`) | K | |
| `find_directory` | K | Constants per HLD-10 §4.9 |

**Media Kit** (HLD-08), **Midi**, **Game**, **Device**, **Translation**, **Network**,
**Mail**, **OpenGL**, **Locale**, **Tracker**

| Kit and classes | Verdict | Note |
|---|---|---|
| `BMediaRoster`, `BMediaNode`, `BBufferProducer`, `BBufferConsumer`, `BTimeSource`, `BControllable`, `BFileInterface`, `BMediaAddOn`, `BBuffer`, `BBufferGroup`, `BParameterWeb` | C | Graph kept; buffers in sealed `Memory`, time on timelines, nodes in deadline contexts (Q-6, HLD-08) |
| `BMediaFile`, `BMediaTrack`, `BMediaFormats` | K | Codecs as add-ons (permissive codecs only, KD-17) |
| `BSoundPlayer`, `BSound`, `BTimeCode` | K | |
| Midi 1: `BMidi`, `BMidiPort`, `BMidiStore`, `BMidiSynth`, `BSynth`, `BSamples` | D | Replaced by Midi 2 |
| Midi 2: `BMidiRoster`, `BMidiProducer`, `BMidiConsumer`, `BMidiLocalProducer/Consumer` | K | BeOS R5's own replacement for Midi 1; endpoint model fits capabilities |
| Game Kit: `BWindowScreen`, `BDirectWindow` | C | See Interface Kit |
| Game Kit: `BGameSound`, `BStreamingGameSound`, `BFileGameSound`, `BSimpleGameSound` | K | Over the Media Kit |
| Device Kit: `BSerialPort`, `BJoystick` | K | Over HLD-05's device namespace |
| Device Kit: `BDigitalPort`, `BA2D`, `BD2A` | D | BeBox hardware; replaced by **N** `BGPIO`, `BI2CBus` only if a board use appears |
| `BUSBRoster`, `BUSBDevice` (R5 USB Kit) | K | |
| Translation Kit: `BTranslatorRoster`, `BTranslator`, `BTranslationUtils`, `BBitmapStream` | K | Translators run as add-ons in a sandboxed helper team, because decoders of untrusted files are the classic exploit path |
| Network Kit (R5): `BNetEndpoint`, `BNetAddress`, `BNetBuffer`, `BNetDebug` | C | `BNetEndpoint` and `BNetAddress` kept over HLD-09; `BNetBuffer` kept; `BNetDebug` dropped |
| Network Kit (Haiku): `BUrl`, `BHttpSession`, `BNetworkAddress`, `BNetworkInterface` | N | |
| Mail Kit: `BMailMessage`, `BEmailMessage`, mail daemon API | C | Later phase |
| OpenGL Kit: `BGLView` | C | Replaced by a Vulkan surface on a `BView` (`BVulkanView`, **N**) when a GPU driver exists; OpenGL through a Mesa-based library on top |
| Locale Kit (Haiku): `BLocale`, `BLocaleRoster`, `BCatalog`, `BDateFormat`, `BNumberFormat`, `BCollator`, `BFormattingConventions` | N | On ICU4C (KD-14). A catalogue translates menu labels, never shortcut letters (HIG-D9) |
| Tracker add-on API (`process_refs`), Deskbar replicants | K | Tracker add-ons run in their own team, given the selected refs as capabilities |

### 4.2 Language: C++23, kit code

- **Standard.** C++23. C++26 features (contracts, reflection, `std::inplace_vector`) are
  adopted when the pinned Clang supports them and libc++ ships them, by a decision per
  feature recorded here.
- **Exceptions.** Kits are compiled with exceptions enabled and **are exception-neutral**:
  an exception from an application's hook propagates through kit frames correctly, and
  anything that escapes a handler ends the team with a crash report that shows the line that threw
  (a looper's state is unknown after it; [LLD-04.3](../lld/04.3-loopers.md) §4.5). **Kit APIs never throw** (R-11.3);
  allocation failure inside a kit returns `B_NO_MEMORY`.
- **RTTI** is on: `BArchivable` instantiation and `dynamic_cast` in handlers need it.
- **No static initialisation order dependencies** across libraries: globals such as
  `be_app` and `be_plain_font` are initialised by `BApplication`'s constructor, as in BeOS.
- **Concurrency.** `BLocker`/`BAutolock` are the kit idiom and satisfy *Lockable*; `std::mutex`
  and `std::thread` work in applications and are implemented on the same primitives.
  A kit class documents its locking rule in one line ("the window must be locked").

### 4.3 Ownership

- Where a BeOS function transferred ownership through a raw pointer, the KaOS signature
  takes or returns `std::unique_ptr<T>`; the old raw-pointer form remains as an overload
  marked `[[deprecated]]` for porting, until 1.0.
- Borrowed pointers stay raw (`BView* Parent()`). Views and handlers keep the BeBook tree
  ownership (a window deletes its views) because that is how the API is used, and it is
  documented on each `AddChild`.
- `BMessage` is a value type with move semantics; `BMessenger` is copyable (copying a
  messenger duplicates its capability).

### 4.4 Errors

- `status_t` is `int32`; `B_OK` is 0; errors are negative, in the BeOS ranges
  (`B_GENERAL_ERROR_BASE`, `B_APP_ERROR_BASE`, `B_STORAGE_ERROR_BASE` …). POSIX `errno`
  values are the same numbers (as in BeOS), so `strerror` and `status_t` agree.
- New functions that return a value use `std::expected<T, status_t>`. Old functions keep
  their out-parameters.
- `[[nodiscard]]` on every function returning `status_t` or `expected` in new APIs.

### 4.5 Strings and containers

- `BString` interoperates with `std::string_view` (implicit both ways, no copy for a view)
  and `std::string` (explicit). New APIs take `std::string_view` for input.
- Kit APIs may use `std::span`, `std::string_view`, `std::optional`, `std::expected`,
  `std::unique_ptr`, `std::function` **only in inline code or as parameters**; no libc++
  type is laid out inside an exported class's data, so that a libc++ ABI change cannot
  break a kit (§4.6).

### 4.6 ABI policy (KD-11)

**Base.** Itanium C++ ABI as Clang implements it for RV64 LP64D (RISC-V psABI). One C++
runtime for the whole system: libc++ with libc++abi, shared.

**Versioning.** Each kit library has a soname with a major version (`libbe.so.1`). Exported
symbols carry an ELF **symbol version** per release (`KAOS_1.0`, `KAOS_1.1`) through a
version script checked in the build. A function whose behaviour changes incompatibly gets a
new symbol version; the old stays for the deprecation period. **Inline namespaces**
(`namespace BPrivate::v1`) version internal types that appear in inline code.

**Rules for changing an exported class** (checked by an ABI-diff tool in HLD-12 against the
previous release's ABI dump):

| Change | Allowed? |
|---|---|
| Add a non-virtual member function | Yes |
| Add a data member | Only to a **pimpl** class (`fData` pointer to a private struct); a class expected to grow MUST be pimpl from its first release |
| Add a virtual function | Only at the end of the vtable of a class **marked `B_ABI_OPEN`**, which promises no subclass outside the system adds virtuals; otherwise add a new hook through an interface class (`BLooper::Perform(perform_code, void*)` as BeOS did, kept as the extension point) |
| Reorder or remove virtuals, change a signature | No (new class or new symbol version) |
| Change an enum's values | No; add values only |
| Inline function bodies | Only if old and new bodies are both correct against either library |

**No reserved slots or padding.** The `_ReservedFoo` pattern is not used: it reserves space
nobody can name correctly in advance, and BeOS broke binaries anyway.

**Promise.** Before 1.0 nothing is promised; every release says "rebuild". From 1.0, R-11.5.

### 4.7 Headers and naming

- Public headers under `/system/develop/headers/{app,interface,storage,support,kernel,media,...}`
  as in BeOS, plus `<kaos/...>` for new kits. Each header is self-contained and includes only
  what it uses.
- The **`B` prefix** is kept for public classes, constants (`B_OK`, `B_QUIT_REQUESTED`) and
  free functions are lower-case as in BeOS. Public names live in the **global namespace**,
  as the BeBook has them; implementation details live in `BPrivate`. A program may
  `#define KAOS_NAMESPACED` to get the same names in `namespace kaos` as well (aliases), for
  code that mixes libraries.
- Member data `fName`, hooks `MessageReceived`, constants `B_UPPER_CASE`: the BeOS style
  guide, as Haiku keeps it.
- Vector-accelerated kit routines are chosen at load time from the support page's ISA word
  through runtime_loader resolvers; headers never expose ISA-specific types.

### 4.8 Type codes, error codes, `BMessage` constants

- Type codes (`B_INT32_TYPE`, `B_STRING_TYPE`, `B_REF_TYPE`, `B_MESSAGE_TYPE` …) keep their
  four-character values, because flattened messages and attributes on disk use them.
  `B_REF_TYPE` and `B_NODE_REF_TYPE` flatten to a **capability slot** in a message, never a
  forgeable id (HLD-04).
- `B_HANDLE_TYPE` (`'HNDL'`) is **N**: any other capability carried in a `BMessage` (HLD-04 §4.2).
- System message constants (`B_QUIT_REQUESTED`, `B_REFS_RECEIVED`, `B_MOUSE_DOWN` …) keep
  BeOS values.
- New in KaOS: the error **`B_WOULD_DEADLOCK`**, the value of `EDEADLK` (HLD-04-D10), and the
  message **`B_INPUT_LOST`** (HLD-07-D22). The LLD that first needs a new code fixes its
  value (the looper internals LLD, LLD-G1); LLD-11.2 collects them.

### 4.9 Time and sizes (KD-15)

`bigtime_t` is `int64` microseconds, as in BeOS. `nanotime_t` (`int64` nanoseconds) is **N**
and is used by the Media Kit and timelines. `system_time()` and `system_time_nsecs()` read
the support page. Sizes are `size_t`/`off_t` (64-bit) in all new and changed signatures.

### 4.10 Add-on interfaces

An add-on (translator, media node, input device, Tracker add-on, file system UI, decoder)
exports one C entry symbol per kind (`instantiate_translator`, `make_nth_addon` …), plus a
**`kaos_addon_abi` record**: kind, interface major and minor version, and the symbol version
it was built against. The host checks it before calling anything and refuses an add-on of a
different major. Every add-on kind runs **in a team of its own or in the host's team by
the host's choice**, never pushed into another program's team by a third party.

### 4.11 Documentation: the KaOS Book

- A **KaOS Book** in the BeBook's shape: one chapter per kit, an overview, then each class
  with its hooks, locking and ownership rules. It is generated from **Doxygen-style comments
  in the headers** (Doxygen is GPL-2.0 as a tool, not linked; allowed under C-6, Q-11.2) plus hand-written
  overview pages in `docs/book/`.
- Every class says, in its first paragraph, what changed from the BeBook and why, linking
  the HLD.
- Examples compile: each code example is a test built by HLD-12.

### 4.12 Deprecation

- `[[deprecated("reason; use X")]]` on the declaration.
- A deprecated symbol keeps working for **two minor releases after 1.0**, then is removed in
  the next major, with its symbol version.
- Before 1.0, deprecated BeOS-compatibility overloads (§4.3) may be removed at any release
  that says so.

## 5. Interfaces

This HLD provides rules to every kit HLD and the BeBook map that HLD-04, -06, -07, -08, -09
must follow or change by decision. It uses the toolchain and layout of HLD-10, the
symbol-version and ABI-diff checks of HLD-12, and the capability types of HLD-02.

## 6. Targets

None differ. The ABI is fixed by the RV64 psABI LP64D on all three targets. A100 vector
state (KD-19) never appears in an API type.

## 7. Testing

| Tier | What |
|---|---|
| Host | Every public header compiles alone (a generated one-include translation unit per header) under `-std=c++23 -Wall -Wextra -Werror` |
| Host | Kit unit tests against libsys-host (KD-16); BeBook behaviour tests ported from Haiku's MIT-licensed unit tests where they exist |
| Host | ABI dump per release and diff against the last (HLD-12); symbol-version script coverage: no exported symbol without a version |
| Host | Exception neutrality: a hook that throws through `BLooper` ends the team with a report, and no kit API throws (a test build with `-fno-exceptions` callers links) |
| QEMU | The KaOS Book's examples run |

## 8. Decisions

| # | Decision | Alternatives | Why |
|---|---|---|---|
| HLD-11-D1 | **Global-namespace `B` names**, with optional `kaos::` aliases | Everything in `namespace kaos` | R-11.2; the BeBook's names are the API's identity |
| HLD-11-D2 | **Exception-neutral kits that never throw** | No exceptions anywhere; exceptions as the error model | Applications may use modern C++; the API stays `status_t`-shaped |
| HLD-11-D3 | **`std::expected` for new value-returning functions**, out-parameters kept on old ones | Convert all | Familiar API, modern where new |
| HLD-11-D4 | **Symbol versions + pimpl + the change rules of §4.6; no reserved slots** | BeOS padding; no stability ever | KD-11; Charter §5.3 rule 3 |
| HLD-11-D5 | **No libc++ type inside an exported class's layout** | Allow `std::string` members | Decouples the kit ABI from libc++'s ABI |
| HLD-11-D6 | **Midi 1 dropped, Midi 2 kept** | Keep both | Be itself replaced Midi 1 in R5 |
| HLD-11-D7 | **Layout API from Haiku** is part of the Interface Kit | Frames only | Scale factors and font fallback break fixed frames |
| HLD-11-D8 | **Replicants, translators and Tracker add-ons run in their own teams** | Load into the host, as BeOS | Charter §5.3 rule 1; decoders and third-party UI are untrusted |
| HLD-11-D9 | **No theme opt-out.** Kit controls, menus, alerts and window chrome always draw with the user's theme. Programs choose colours for their own content through semantic roles (`ui_color` and new roles), never by restyling standard controls; there is no per-application theme override | A per-application theme or "don't theme me" flag | KD-22: the user owns the presentation. The theme cannot break metrics, signifiers or contrast, so applications have nothing to protect |
| HLD-11-D10 | **Standard commands come from the Kit.** The Kit owns the standard menus' names, order and shortcut letters; programs ask for a standard item by command and cannot rebind its letter | Each program builds its own File and Edit menus, as in BeOS; localised letters (the Amiga) | KD-22, HIG-D9, D10. One table keeps every program's menus and shortcuts the same in every locale |
| HLD-11-D11 | **Window memory needs no program code.** The app_server restores a window's frame; the program may only name the window key or opt out | A `BWindow` save/restore API each program must call | KD-22, HIG-D11. An opt-in rule is followed by some programs, so the desktop would not be consistent |
| HLD-11-D12 | **Status items are replicants on a shelf the user bounds; there is no dock API; symbols are named** | A tray where programs choose order and visibility; a separate dock API; icon fonts addressed by code point | KD-22, HIG-D12, D13 (RS-4, RS-6). Programs cannot crowd the shelf or hide from the overflow; named symbols survive a theme change |

## 9. LLDs needed

| LLD | Must settle |
|---|---|
| LLD-11.1 Kit ABI rules and tooling | Version-script format, the ABI dump tool (Clang-based), `B_ABI_OPEN` marking, the release check |
| LLD-11.2 Error and type code tables | The full `status_t` and type-code lists, their `errno` correspondence; collects the codes earlier LLDs fixed (§4.8) |
| LLD-11.3 Add-on ABI record | `kaos_addon_abi` layout, per-kind entry points and versions |
| LLD-11.4 KaOS Book tooling | Comment syntax, extractor, output format, example tests |
| LLD-11.5 Standard commands | The command table (commands, menus, order, shortcut letters), the standard-item API, collision rules, how the table reaches the global menu bar's model |

## 10. Open questions

| # | Question | Leaning |
|---|---|---|
| Q-11.1 | Can `BLooper` ending the team on an escaped exception be softened to "report and continue" for a looper whose handler declares itself exception-safe? | No, until a real need |
| Q-11.2 | Doxygen or a Clang-based extractor for the KaOS Book? | Licence no longer decides it (C-6 allows GPL tools, the owner, 2026-12-21); choose on output quality, leaning Doxygen |
| Q-11.3 | Should Haiku's API additions beyond those named here (e.g. `BAboutWindow`, `BColumnListView`) be adopted wholesale? | Case by case, by kit HLD |
| Q-11.4 | C++20 modules for kit headers? | Not before Clang's module support for installed system headers is reliable; headers first |

## 11. References

- Be Inc., *The Be Book* (1997–2000), all kit chapters.
- Haiku project, *The Haiku Book* and Haiku's API (MIT licence).
- Itanium C++ ABI (itanium-cxx-abi.github.io).
- RISC-V ELF psABI specification.
- U. Drepper, "How To Write Shared Libraries" (2011), on symbol versioning.
- ISO/IEC 14882:2024 (C++23).
