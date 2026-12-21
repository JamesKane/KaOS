# SPDX-License-Identifier: BSD-2-Clause
# Generates the round-1 candidate boards and canvas index from the theme table below.
# Usage: python3 gen-candidates.py OUTPUT_DIR
import json, html, datetime, os
import sys
root=sys.argv[1] if len(sys.argv) > 1 else 'project'
T = [
("C01-Graphite-Amber","01 Graphite Amber","Restraint with one signature: graphite chrome, amber gadgets and accent. Crisp bevels, Platinum lineage.","titlebar",dict(
 font="'IBM Plex Sans', sans-serif", mono="'IBM Plex Mono', monospace",
 desk="radial-gradient(circle at 70% 30%, #4b525c, #2c3138 70%)", ink="#1d2126", muted="#4f565f", surface="#e9e7e3", panel="#dcd9d3", rowalt="#e2dfd9", field="#f7f6f3", line="#7d7a74", chromeline="#55524d",
 accent="#f0a531", accentink="#1d2126", select="#3d4650", selectink="#ffffff", chromea="linear-gradient(#5d646e, #454b54)", chromeaink="#ffffff", chromei="#cfccc6", chromeiink="#4f565f", menubg="#e9e7e3",
 btn="linear-gradient(#f6f5f2, #d8d5cf)", raise_="inset 1px 1px 0 #ffffff, inset -1px -1px 0 #8e8a83", sink="inset 1px 1px 0 #8e8a83, inset -1px -1px 0 #ffffff",
 gadget="linear-gradient(#f5b54a, #d88a12)", gadgetline="#2c3138", radius="3", icona="#f0a531", iconb="#f7f6f3", iconline="#2c3138", menuhi="#f0a531", menuhiink="#1d2126", deskbar="#e9e7e3", fontname="IBM Plex Sans 12")),
("C02-Liquid-Light","02 Liquid Light","Material behaviour, not texture: light, gloss and refraction mark what can be pressed. Aqua's optimism without the pinstripes.","titlebar",dict(
 gadgetink="#ffffff",
 font="'Lexend', sans-serif", titleweight="500",
 desk="radial-gradient(120% 90% at 20% 10%, #cfe6ff 0%, #7fb2e8 40%, #3d6fb0 100%)", ink="#13233a", muted="#47566b", surface="#f4f7fb", panel="#e6edf6", rowalt="#eef3f9", field="#ffffff", line="#9fb1c8", chromeline="#7d93b0",
 accent="#1f6fd1", accentink="#ffffff", select="#1f6fd1", selectink="#ffffff", chromea="linear-gradient(rgba(255,255,255,.92), rgba(206,224,246,.92))", chromeaink="#13233a", chromei="#eef2f7", chromeiink="#5f6c80",
 btn="linear-gradient(#ffffff 0%, #eef3fa 48%, #dde6f2 52%, #f3f7fc 100%)", raise_="inset 0 1px 0 rgba(255,255,255,.95), 0 1px 2px rgba(19,35,58,.25)", sink="inset 0 1px 3px rgba(19,35,58,.25)",
 shadow="0 18px 40px rgba(16,40,80,.35), 0 2px 6px rgba(16,40,80,.2)", gadget="radial-gradient(circle at 35% 30%, #ffffff 0 15%, #ff8a73 30%, #d8432c 85%)", gadgetline="#a33220", gadgetradius="50", radius="9", btnradius="12",
 icona="#8cc4ff", iconb="#ffffff", iconline="#2b4b75", menuhi="#1f6fd1", iconlabel="background: rgba(255,255,255,.8); color: #13233a; border-radius: 9px;", fontname="Lexend 12")),
("C03-Neon-Noir","03 Neon Noir","Cyberpunk retro-future: night grid, magenta and cyan light, scan lines. Outer glow means actionable, inner glow means read-only.","titlebar",dict(
 gadgetink="#00f0ff",
 font="'Chakra Petch', sans-serif", mono="'Share Tech Mono', monospace", titlecase="uppercase", titlespacing=".14em", titleweight="700",
 desk="repeating-linear-gradient(0deg, rgba(255,43,214,.28) 0 1px, transparent 1px 32px), repeating-linear-gradient(90deg, rgba(0,240,255,.18) 0 1px, transparent 1px 32px), radial-gradient(ellipse at 50% 110%, #5a1a6e 0%, #1a0b2e 45%, #07040d 80%)",
 ink="#e6f7ff", muted="#a9bcd0", surface="#0e0a1a", panel="#151026", rowalt="#120d22", field="#0a0714", line="#4a3a72", chromeline="#ff2bd6",
 accent="#00f0ff", accentink="#07040d", select="#00f0ff", selectink="#07040d", chromea="linear-gradient(90deg, #c4119f, #5a1fc7)", chromeaink="#ffffff", chromei="#1a1330", chromeiink="#9a8fc0", menubg="#0e0a1a", menuink="#e6f7ff",
 btn="linear-gradient(#211a3d, #120d22)", btnink="#e6f7ff", btnline="#00c8d8", raise_="inset 0 0 0 1px rgba(0,240,255,.25), 0 0 8px rgba(0,240,255,.4)", sink="inset 0 0 0 1px rgba(255,43,214,.35), inset 0 0 10px rgba(255,43,214,.25)",
 shadow="0 0 0 1px #ff2bd6, 0 0 24px rgba(255,43,214,.55), 0 18px 40px rgba(0,0,0,.6)", shadowi="0 0 0 1px rgba(123,43,255,.5), 0 10px 30px rgba(0,0,0,.6)", radius="0", btnradius="0",
 gadget="#07040d", gadgetline="#00f0ff", icona="#ff2bd6", iconb="#1a1330", iconline="#00f0ff", deskbar="#0e0a1a", menuhi="#ff2bd6", menuhiink="#07040d",
 overlay="background: repeating-linear-gradient(0deg, rgba(255,255,255,.04) 0 1px, transparent 1px 3px);", dropshadow="0 0 0 1px #00f0ff, 0 0 18px rgba(0,240,255,.4)",
 iconlabel="background: #07040d; color: #00f0ff; border: 1px solid #00f0ff; font-family: 'Share Tech Mono', monospace;", fontname="Chakra Petch 12")),
("C04-Workbench-Revival","04 Workbench Revival","The Amiga's light-source rule, modernised: hard two-pixel bevels, raised means act, recessed means read. Blue, orange and steel.","titlebar",dict(
 font="'Atkinson Hyperlegible', sans-serif", titleweight="700",
 desk="linear-gradient(#2f5fa6, #234a87)", ink="#111111", muted="#333333", surface="#b8c0c9", panel="#aab3bd", rowalt="#c2c9d1", field="#dfe4ea", line="#1b1b1b", chromeline="#000000",
 accent="#ff8a1f", accentink="#111111", select="#2d5a9e", selectink="#ffffff", chromea="repeating-linear-gradient(90deg, rgba(255,255,255,.12) 0 2px, transparent 2px 4px), linear-gradient(#3f6fb8, #2a5597)", chromeaink="#ffffff", chromei="#aab3bd", chromeiink="#2a2a2a", menubg="#e8ecf0", menuink="#111111",
 btn="#b8c0c9", btnline="transparent", raise_="inset 2px 2px 0 #ffffff, inset -2px -2px 0 #1b1b1b", sink="inset 2px 2px 0 #1b1b1b, inset -2px -2px 0 #ffffff", radius="0", btnradius="0",
 gadget="#b8c0c9", gadgetline="#111111", gadgetradius="0", shadow="6px 6px 0 rgba(0,0,0,.35)", shadowi="4px 4px 0 rgba(0,0,0,.25)", dropshadow="4px 4px 0 rgba(0,0,0,.4)",
 icona="#ff8a1f", iconb="#ffffff", iconline="#111111", menuhi="#2d5a9e", menuhiink="#ffffff", iconlabel="background: #ffffff; color: #111111;", fontname="Atkinson Hyperlegible 12")),
("C05-Letterpress","05 Letterpress","Paper and ink: serif type, hairline rules, offset print shadows, a vermilion rule under the active title. Calm, editorial, crafted.","titlebar",dict(
 font="'Source Serif 4', serif", titlefont="'Fraunces', serif", titleweight="700",
 desk="radial-gradient(circle at 30% 20%, #d8c7a3, #b79f74 75%)", ink="#1e1b16", muted="#544c40", surface="#f6f1e6", panel="#efe8d8", rowalt="#f1ebdd", field="#fbf8f1", line="#1e1b16", chromeline="#1e1b16",
 accent="#b8321f", accentink="#fbf8f1", select="#1e1b16", selectink="#fbf8f1", chromea="linear-gradient(#f6f1e6 0 calc(100% - 3px), #b8321f calc(100% - 3px))", chromeaink="#1e1b16", chromei="#efe8d8", chromeiink="#6a6152",
 btn="#fbf8f1", raise_="2px 2px 0 #1e1b16", sink="inset 1px 1px 0 rgba(30,27,22,.35)", btnline="#1e1b16", radius="0", btnradius="0", shadow="8px 8px 0 rgba(30,27,22,.85)", shadowi="5px 5px 0 rgba(30,27,22,.45)",
 gadget="#fbf8f1", gadgetline="#1e1b16", gadgetradius="50", icona="#e9d8b0", iconb="#fbf8f1", iconline="#1e1b16", menuhi="#1e1b16", menuhiink="#fbf8f1", dropshadow="5px 5px 0 rgba(30,27,22,.8)",
 iconlabel="background: #fbf8f1; color: #1e1b16; border: 1px solid #1e1b16;", fontname="Source Serif 4, 12")),
("C06-Instrument","06 Instrument","Industrial equipment: aluminium surfaces, pill keys, signal-orange gadgets, upper-case labels, a dot-grid bench. Every control looks pressable.","titlebar",dict(
 font="'Space Grotesk', sans-serif", titlecase="uppercase", titlespacing=".08em", titleweight="700",
 desk="radial-gradient(#4a4a47 1px, transparent 1.6px) 0 0 / 14px 14px, #232322", ink="#161616", muted="#45453f", surface="#e6e5e0", panel="#d9d8d2", rowalt="#e0dfda", field="#f4f3ef", line="#9b9a94", chromeline="#6d6c67",
 accent="#ff5a1f", accentink="#161616", select="#161616", selectink="#f4f3ef", chromea="linear-gradient(#f1f0ec, #d4d3cd)", chromeaink="#161616", chromei="#d9d8d2", chromeiink="#56554f",
 btn="linear-gradient(#f7f6f2, #dcdbd5)", raise_="inset 0 1px 0 #ffffff, 0 1px 0 rgba(0,0,0,.25), 0 2px 3px rgba(0,0,0,.15)", sink="inset 0 1px 2px rgba(0,0,0,.25)", radius="6", btnradius="14",
 gadget="#ff5a1f", gadgetline="#161616", gadgetradius="50", shadow="0 14px 28px rgba(0,0,0,.5)", icona="#ff5a1f", iconb="#f4f3ef", iconline="#161616", menuhi="#161616", menuhiink="#f4f3ef",
 iconlabel="background: #161616; color: #f4f3ef; font-family: 'IBM Plex Mono', monospace; text-transform: uppercase; font-size: 10px; letter-spacing: .08em;", fontname="Space Grotesk 12")),
("C07-Solar-Tab","07 Solar Tab","The tab as the signature: a teal tab on warm paper over a sunset desk. Stacks by its tab; the title bar is one switch away.","tab",dict(
 font="'Jost', sans-serif", titleweight="600",
 desk="linear-gradient(170deg, #f6b38a 0%, #e9787a 45%, #7b4d8c 100%)", ink="#1f1a17", muted="#564c46", surface="#fbf6ef", panel="#f1e9de", rowalt="#f6efe6", field="#fffdf9", line="#b9aa98", chromeline="#8a7a68",
 accent="#127a73", accentink="#ffffff", select="#127a73", selectink="#ffffff", chromea="linear-gradient(#25a39a, #127a73)", chromeaink="#ffffff", chromei="#e6dccf", chromeiink="#5f544b",
 btn="linear-gradient(#ffffff, #efe6da)", raise_="inset 0 1px 0 #ffffff, inset 0 -1px 0 rgba(0,0,0,.12)", sink="inset 0 1px 2px rgba(0,0,0,.18)", radius="7", btnradius="7",
 gadget="#fbf6ef", gadgetline="#0c524d", gadgetradius="3", icona="#f2a65a", iconb="#fffdf9", iconline="#3a302a", menuhi="#127a73", shadow="0 16px 34px rgba(60,20,40,.35)",
 iconlabel="background: rgba(31,26,23,.6); color: #ffffff; border-radius: 6px;", fontname="Jost 12")),
("C08-Nocturne","08 Nocturne","Dark first. Light means focus: the active window is lit by a warm lamp, everything else rests in blue shadow.","titlebar",dict(
 gadgetink="#1a1206",
 desk="radial-gradient(circle at 80% 90%, #2b3b63 0%, #121a2e 55%, #0a0f1c 100%)", ink="#dfe6f3", muted="#a3afc5", surface="#172036", panel="#1d2842", rowalt="#1a2440", field="#111a2d", line="#3d4b6c", chromeline="#4a5a80",
 accent="#ffb45e", accentink="#1a1206", select="#ffb45e", selectink="#1a1206", chromea="linear-gradient(#2e3d60, #243150)", chromeaink="#fff2df", chromei="#172036", chromeiink="#8995ad", menubg="#172036", menuink="#dfe6f3",
 btn="linear-gradient(#2c3a5b, #232e4a)", btnink="#dfe6f3", btnline="#4a5a80", raise_="inset 0 1px 0 rgba(255,255,255,.14), 0 1px 2px rgba(0,0,0,.5)", sink="inset 0 1px 3px rgba(0,0,0,.6)",
 shadow="0 0 0 1px rgba(255,180,94,.6), 0 0 30px rgba(255,180,94,.2), 0 20px 40px rgba(0,0,0,.6)", shadowi="0 14px 30px rgba(0,0,0,.55)", radius="8", btnradius="6",
 gadget="#ffb45e", gadgetline="#1a1206", gadgetradius="50", icona="#ffb45e", iconb="#26334f", iconline="#c9d3e6", menuhi="#ffb45e", menuhiink="#1a1206", deskbar="#172036",
 iconlabel="background: rgba(10,15,28,.75); color: #dfe6f3; border-radius: 5px;", fontname="Inter 12")),
("C09-Riso-Pop","09 Riso Pop","Flat, but never vague: thick ink outlines and offset shadows make every control obvious. Riso pink, blue and yellow.","titlebar",dict(
 font="'Archivo', sans-serif", titlecase="uppercase", titlespacing=".04em", titleweight="800",
 desk="radial-gradient(#ff48b0 1.6px, transparent 2.2px) 0 0 / 10px 10px, #ffd23f", ink="#1c2b6b", muted="#36437e", surface="#fff6e9", panel="#ffeccf", rowalt="#fff0da", field="#fffbf3", line="#1c2b6b", chromeline="#1c2b6b",
 accent="#ff48b0", accentink="#1c2b6b", select="#1c2b6b", selectink="#fff6e9", chromea="#ff48b0", chromeaink="#1c2b6b", chromei="#ffeccf", chromeiink="#36437e",
 btn="#fffbf3", btnline="#1c2b6b", raise_="3px 3px 0 #1c2b6b", sink="inset 2px 2px 0 rgba(28,43,107,.25)", radius="10", btnradius="10", shadow="8px 8px 0 #1c2b6b", shadowi="6px 6px 0 rgba(28,43,107,.55)",
 gadget="#ffd23f", gadgetline="#1c2b6b", gadgetradius="50", icona="#ff48b0", iconb="#fffbf3", iconline="#1c2b6b", menuhi="#1c2b6b", menuhiink="#fff6e9", dropshadow="5px 5px 0 #1c2b6b",
 extra="border-width: 2px;", iconlabel="background: #1c2b6b; color: #fff6e9; border-radius: 6px; font-weight: 700;", fontname="Archivo 12")),
("C10-Daylight-Aero","10 Daylight Aero","Optimism: sky, green hills, glossy glass chrome and gel gadgets. The Frutiger Aero mood, held to the contrast floor.","titlebar",dict(
 gadgetink="#0b3d16",
 font="'Nunito', sans-serif", titleweight="800",
 desk="radial-gradient(ellipse 70% 40% at 25% 105%, #6cc24a 0 60%, transparent 61%), radial-gradient(ellipse 60% 35% at 85% 110%, #3fa34d 0 60%, transparent 61%), radial-gradient(circle at 80% 15%, #ffffff 0 30px, rgba(255,255,255,0) 120px), linear-gradient(#3aa0e8, #a9dcff 70%, #e6f6ff)",
 ink="#10304a", muted="#35536c", surface="#f7fbff", panel="#eaf4fc", rowalt="#f0f7fd", field="#ffffff", line="#9cc3e0", chromeline="#5e9cc8",
 accent="#0a74c2", accentink="#ffffff", select="#0a74c2", selectink="#ffffff", chromea="linear-gradient(rgba(255,255,255,.95) 0%, rgba(197,230,252,.95) 50%, rgba(150,206,244,.95) 51%, rgba(196,232,255,.95) 100%)", chromeaink="#10304a", chromei="#e9f2f9", chromeiink="#56708a",
 btn="linear-gradient(#ffffff 0%, #f1f8ff 49%, #d9ecfb 50%, #eef7ff 100%)", raise_="inset 0 1px 0 #ffffff, 0 1px 2px rgba(16,48,74,.25)", sink="inset 0 1px 3px rgba(16,48,74,.2)", radius="8", btnradius="6",
 gadget="radial-gradient(circle at 40% 30%, #ffffff 0 12%, #6ad06a 35%, #2f9a3a 90%)", gadgetline="#1d6a28", gadgetradius="50", shadow="0 14px 36px rgba(10,60,110,.35)",
 icona="#ffd34d", iconb="#ffffff", iconline="#2a5a80", menuhi="#0a74c2", iconlabel="background: rgba(255,255,255,.85); color: #10304a; border-radius: 8px;", fontname="Nunito 12")),
("C11-Blueprint","11 Blueprint","Technical drawing: a gridded blue desk, white sheets with blueprint ink, mono upper-case titles, one amber mark for focus.","titlebar",dict(
 font="'IBM Plex Sans', sans-serif", titlefont="'IBM Plex Mono', monospace", titlecase="uppercase", titlespacing=".1em", titleweight="600",
 desk="repeating-linear-gradient(0deg, rgba(255,255,255,.08) 0 1px, transparent 1px 16px), repeating-linear-gradient(90deg, rgba(255,255,255,.08) 0 1px, transparent 1px 16px), repeating-linear-gradient(0deg, rgba(255,255,255,.16) 0 1px, transparent 1px 80px), repeating-linear-gradient(90deg, rgba(255,255,255,.16) 0 1px, transparent 1px 80px), #0e3d6e",
 ink="#0e2a4a", muted="#3a5676", surface="#f3f7fb", panel="#e4edf6", rowalt="#edf3f9", field="#ffffff", line="#6f8fb3", chromeline="#0e3d6e",
 accent="#ffb000", accentink="#0e2a4a", select="#0e3d6e", selectink="#ffffff", chromea="#0e3d6e", chromeaink="#ffffff", chromei="#dfe8f2", chromeiink="#45607f",
 btn="#f3f7fb", btnline="#0e3d6e", raise_="inset -2px -2px 0 rgba(14,61,110,.55)", sink="inset 2px 2px 0 rgba(14,61,110,.25)", radius="0", btnradius="0",
 gadget="#ffb000", gadgetline="#0e2a4a", gadgetradius="0", shadow="0 0 0 4px rgba(255,255,255,.15), 0 16px 30px rgba(0,0,0,.4)", icona="#ffb000", iconb="#ffffff", iconline="#0e3d6e", menuhi="#0e3d6e", deskbar="#f3f7fb",
 iconlabel="background: #0e3d6e; color: #ffffff; border: 1px solid rgba(255,255,255,.6); font-family: 'IBM Plex Mono', monospace; font-size: 11px;", fontname="IBM Plex Sans 12")),
("C12-Atomic","12 Atomic","1950s retro-future: cream, teal and coral, soft rounded chrome, a starburst desk, wide-tracked capitals. Optimism of the jet age.","titlebar",dict(
 font="'Josefin Sans', sans-serif", titlecase="uppercase", titlespacing=".12em", titleweight="700", fs="14",
 desk="repeating-conic-gradient(from 0deg at 82% 78%, #f3e3c3 0deg 10deg, #ead2a0 10deg 20deg)", ink="#2b2a26", muted="#544e43", surface="#fdf6e7", panel="#f4e8cf", rowalt="#f8eedb", field="#fffbf2", line="#b7a585", chromeline="#2a7f78",
 accent="#c94f35", accentink="#ffffff", select="#2a7f78", selectink="#ffffff", chromea="linear-gradient(#36a097, #2a7f78)", chromeaink="#fffbf2", chromei="#efe2c6", chromeiink="#61584a",
 btn="linear-gradient(#fffbf2, #f1e3c4)", raise_="inset 0 1px 0 #ffffff, 0 2px 0 rgba(43,42,38,.25)", sink="inset 0 2px 3px rgba(43,42,38,.2)", radius="14", btnradius="18",
 gadget="#f2b134", gadgetline="#2b2a26", gadgetradius="50", shadow="0 14px 30px rgba(80,50,20,.3)", icona="#f2b134", iconb="#fffbf2", iconline="#2b2a26", menuhi="#2a7f78",
 iconlabel="background: #2a7f78; color: #fffbf2; border-radius: 10px; font-weight: 600;", fontname="Josefin Sans 13")),
]
def board(fname,title,blurb,chrome,props):
    attrs=' '.join(f'{k.rstrip("_")}="{html.escape(v, quote=True)}"' for k,v in props.items())
    dp={"chrome":{"editor":"enum","options":["titlebar","tab"],"default":chrome},"menus":{"editor":"enum","options":["window","global"],"default":"window"},"density":{"editor":"enum","options":["standard","comfort"],"default":"standard"},"scene":{"editor":"enum","options":["alert","menu"],"default":"alert"},"$preview":{"width":1280,"height":800}}
    dps=json.dumps(dp,ensure_ascii=False).replace("&","&amp;").replace("'","&#39;")
    return f'''<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>{html.escape(title)}</title>
<script src="./support.js"></script>
</head>
<body>
<x-dc>
<helmet>
<style>
body{{margin:0}}
</style>
</helmet>
<div style="width: 1280px; height: 800px">
<dc-import name="KDesktop" hint-size="1280px,800px" chrome="{{{{chrome}}}}" menus="{{{{menus}}}}" density="{{{{density}}}}" scene="{{{{scene}}}}" {attrs}></dc-import>
</div>
</x-dc>
<script type="text/x-dc" data-dc-script data-props='{dps}'>
class Component extends DCLogic {{
  renderVals() {{
    const p = this.props;
    return {{ chrome: p.chrome ?? '{chrome}', menus: p.menus ?? 'window', density: p.density ?? 'standard', scene: p.scene ?? 'alert' }};
  }}
}}
</script>
</body>
</html>
'''
for f,t,b,c,pr in T:
    open(f'{root}/{f}.dc.html','w').write(board(f,t,b,c,pr))
# Main overview
cards=''.join(f'''<div style="box-sizing: border-box; padding: 14px 16px; background: #ffffff; border: 1px solid #c9ccd2; border-radius: 6px; display: flex; flex-direction: column; gap: 6px">
<div style="font-family: 'Space Grotesk', sans-serif; font-weight: 700; font-size: 16px; color: #14171c">{html.escape(t)}</div>
<div style="font-size: 13px; line-height: 1.4; color: #3f4650">{html.escape(b)}</div>
</div>
''' for f,t,b,c,pr in T)
main=f'''<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>KaOS candidate visual designs</title>
<script src="./support.js"></script>
</head>
<body>
<x-dc>
<helmet>
<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Inter:wght@400;600&amp;family=Space+Grotesk:wght@500;700&amp;display=swap">
<style>
body{{margin:0}}
</style>
</helmet>
<div style="box-sizing: border-box; width: 1280px; height: 800px; padding: 48px 56px; background: #eef0f3; font-family: 'Inter', sans-serif; color: #14171c; display: flex; flex-direction: column; gap: 22px">
<div style="display: flex; flex-direction: column; gap: 8px">
<div style="font-family: 'Space Grotesk', sans-serif; font-size: 13px; font-weight: 700; letter-spacing: .12em; text-transform: uppercase; color: #4a5260">KaOS · Phase P6 · Round 1</div>
<h1 style="margin: 0; font-family: 'Space Grotesk', sans-serif; font-size: 44px; line-height: 1.1">Twelve candidate visual designs</h1>
<p style="margin: 0; max-width: 1080px; font-size: 15px; line-height: 1.5; color: #333a44">Every board draws the same desktop from one component: Tracker with a query, the Appearance preferences, a Deskbar, desktop icons and an alert. Only theme data differs, so structure stays fixed and the surface changes (HIG CP-23, HIG-D5). Every candidate keeps signifiers at rest, the Amiga button order, Save · Use · Cancel, persistent scroll bars and pointer-sized controls.</p>
<p style="margin: 0; max-width: 1080px; font-size: 15px; line-height: 1.5; color: #333a44">Each board's Tweaks switch the chrome (title bar or tab), the menu bar (in each window or at the top of the screen), the density (standard or comfort) and the scene (alert, or Tracker's File menu open).</p>
</div>
<div style="display: grid; grid-template-columns: repeat(4, minmax(0, 1fr)); gap: 12px">
{cards}</div>
</div>
</x-dc>
<script type="text/x-dc" data-dc-script data-props='{{"$preview":{{"width":1280,"height":800}}}}'>
class Component extends DCLogic {{
  renderVals() {{
    return {{}};
  }}
}}
</script>
</body>
</html>
'''
open(f'{root}/Main.dc.html','w').write(main)
now=datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')
boards={"Main.dc.html":{"x":0,"y":0,"w":1280,"h":800,"title":"Overview"},
        "KDesktop.dc.html":{"x":1360,"y":0,"w":1280,"h":800,"title":"00 Interim plain theme (the shared desktop)"}}
order=["Main.dc.html","KDesktop.dc.html"]
for i,(f,t,b,c,pr) in enumerate(T):
    col=i%3; row=i//3
    boards[f+'.dc.html']={"x":col*1360,"y":920+row*920,"w":1280,"h":800,"title":t}
    order.append(f+'.dc.html')
canvas={"v":3,"createdOnFiles":{"v":1,"at":now},"title":"KaOS candidate visual designs","launch":{"view":"canvas"},"pages":[],"boards":boards,"order":order,"notes":{},"designSystems":[]}
json.dump(canvas,open(f'{root}/canvas.json','w'),indent=1)
print('ok', len(order))
