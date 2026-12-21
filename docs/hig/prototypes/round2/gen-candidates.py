# SPDX-License-Identifier: BSD-2-Clause
# Generates the round-2 candidate boards and canvas index. Reuses board() from
# ../round1/gen-candidates.py. Usage: python3 gen-candidates.py OUTPUT_DIR
import json, html, datetime, sys
import os
src=open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'round1', 'gen-candidates.py')).read()
ns={}
exec(src[src.index('def board'):src.index('for f,t,b,c,pr in T')], {'json':json,'html':html}, ns)
board=ns['board']
root=sys.argv[1]
CDE_RAISE="inset 2px 2px 0 {l}, inset -2px -2px 0 {d}"
CDE_SINK="inset 2px 2px 0 {d}, inset -2px -2px 0 {l}"
T=[
("C13-CDE-Workstation","13 CDE Workstation","The Common Desktop Environment's default palette: lavender-grey surfaces, a plum active frame, two-pixel Motif bevels on every control, a thick frame you can grab, and a patterned backdrop.","titlebar",dict(
 font="'Arimo', sans-serif", titleweight="700", mono="'IBM Plex Mono', monospace",
 desk="repeating-linear-gradient(45deg, rgba(255,255,255,.08) 0 2px, transparent 2px 7px), repeating-linear-gradient(-45deg, rgba(0,0,0,.08) 0 2px, transparent 2px 7px), linear-gradient(#5f7398, #4a5b80)",
 ink="#000000", muted="#1f2230", surface="#aeb2c3", panel="#a4a8b9", rowalt="#b7bbcb", field="#c8cbd8", line="#4f5262", chromeline="#2a2c36",
 accent="#b24d7a", accentink="#ffffff", select="#3b4f7a", selectink="#ffffff", chromea="#b24d7a", chromeaink="#ffffff", chromei="#aeb2c3", chromeiink="#000000", menubg="#aeb2c3", menuink="#000000",
 btn="#aeb2c3", btnline="#2a2c36", raise_=CDE_RAISE.format(l="#e2e4ee",d="#4f5262"), sink=CDE_SINK.format(l="#e2e4ee",d="#4f5262"), radius="0", btnradius="0",
 gadget="#b24d7a", gadgetline="#3a1328", gadgetink="#ffffff", gadgetradius="0",
 shadow="0 0 0 2px #d98aad, 0 0 0 5px #b24d7a, 0 0 0 6px #3a1328, 8px 10px 0 6px rgba(0,0,0,.3)", shadowi="0 0 0 2px #d4d7e2, 0 0 0 5px #aeb2c3, 0 0 0 6px #2a2c36, 8px 10px 0 6px rgba(0,0,0,.2)",
 dropshadow="0 0 0 1px #2a2c36, 5px 5px 0 rgba(0,0,0,.3)", menuhi="#c8cbd8", menuhiink="#000000", deskbar="#aeb2c3",
 icona="#d9b35a", iconb="#e6e8ef", iconline="#1d1f29", iconlabel="background: #aeb2c3; color: #000000; border: 1px solid #2a2c36;", fontname="Arimo 12")),
("C14-CDE-Desert","14 CDE Desert","The same Motif grammar in CDE's warm Desert palette: sand surfaces, a teal active frame, sienna accent, a woven backdrop. Shows how far one widget grammar travels on colour alone.","titlebar",dict(
 font="'Arimo', sans-serif", titleweight="700",
 desk="repeating-linear-gradient(0deg, rgba(0,0,0,.10) 0 1px, transparent 1px 4px), repeating-linear-gradient(90deg, rgba(255,255,255,.06) 0 1px, transparent 1px 4px), linear-gradient(#8f6d49, #75563a)",
 ink="#000000", muted="#2b2416", surface="#c9bc9a", panel="#bfb18e", rowalt="#d1c5a6", field="#ddd3ba", line="#6a5f45", chromeline="#2e2818",
 accent="#a8411f", accentink="#ffffff", select="#2f6c7a", selectink="#ffffff", chromea="#2f6c7a", chromeaink="#ffffff", chromei="#c9bc9a", chromeiink="#000000", menubg="#c9bc9a", menuink="#000000",
 btn="#c9bc9a", btnline="#2e2818", raise_=CDE_RAISE.format(l="#efe7d2",d="#6a5f45"), sink=CDE_SINK.format(l="#efe7d2",d="#6a5f45"), radius="0", btnradius="0",
 gadget="#2f6c7a", gadgetline="#0f2c33", gadgetink="#ffffff", gadgetradius="0",
 shadow="0 0 0 2px #74aab6, 0 0 0 5px #2f6c7a, 0 0 0 6px #0f2c33, 8px 10px 0 6px rgba(0,0,0,.3)", shadowi="0 0 0 2px #e6dcc2, 0 0 0 5px #c9bc9a, 0 0 0 6px #2e2818, 8px 10px 0 6px rgba(0,0,0,.2)",
 dropshadow="0 0 0 1px #2e2818, 5px 5px 0 rgba(0,0,0,.3)", menuhi="#ddd3ba", menuhiink="#000000", deskbar="#c9bc9a",
 icona="#d98a3a", iconb="#f1ead8", iconline="#2e2818", iconlabel="background: #c9bc9a; color: #000000; border: 1px solid #2e2818;", fontname="Arimo 12")),
("C15-Cassette-Amber","15 Cassette Amber","Cassette futurism on the screen: an amber-phosphor CRT. Inverse-video title bars, double-ruled keys that glow, scan lines and a curved-glass vignette. Every control is outlined, never a bare word.","titlebar",dict(
 gadgetink="#ffb641",
 font="'Barlow Semi Condensed', sans-serif", titlefont="'IBM Plex Mono', monospace", titlecase="uppercase", titlespacing=".12em", titleweight="600", mono="'VT323', monospace",
 desk="radial-gradient(ellipse at 50% 40%, #2e1b07 0%, #140b02 60%, #070300 100%)",
 ink="#ffb641", muted="#d4953a", surface="#140c03", panel="#1b1105", rowalt="#1a1004", field="#0b0601", line="#7a4e16", chromeline="#ffb641",
 accent="#ffb641", accentink="#140c03", select="#ffb641", selectink="#140c03", chromea="#ffb641", chromeaink="#140c03", chromei="#1b1105", chromeiink="#d4953a", menubg="#140c03", menuink="#ffb641",
 btn="#1b1105", btnink="#ffb641", btnline="#ffb641", raise_="inset 0 0 0 2px #140c03, inset 0 0 0 3px #ffb641, 0 0 8px rgba(255,182,65,.35)", sink="inset 0 0 0 1px #7a4e16, inset 0 2px 6px rgba(0,0,0,.6)", radius="0", btnradius="0",
 gadget="#140c03", gadgetline="#140c03", gadgetradius="0",
 shadow="0 0 0 1px #ffb641, 0 0 24px rgba(255,182,65,.22), 0 18px 40px rgba(0,0,0,.7)", shadowi="0 0 0 1px #7a4e16, 0 12px 30px rgba(0,0,0,.6)",
 dropshadow="0 0 0 1px #ffb641, 0 0 16px rgba(255,182,65,.3)", menuhi="#ffb641", menuhiink="#140c03", deskbar="#140c03",
 overlay="background: repeating-linear-gradient(0deg, rgba(0,0,0,.22) 0 1px, transparent 1px 3px), radial-gradient(ellipse at center, transparent 62%, rgba(0,0,0,.5) 100%);",
 icona="#ffb641", iconb="#140c03", iconline="#ffb641", iconlabel="background: #ffb641; color: #140c03; font-family: 'IBM Plex Mono', monospace; text-transform: uppercase; font-size: 10px; letter-spacing: .08em;", fontname="Barlow Semi Condensed 13")),
("C16-Cassette-Console","16 Cassette Console","Cassette futurism as hardware: putty plastic panels, chunky keys with travel, smoked-glass title bars with a green vacuum-fluorescent readout, and safety-orange gadgets. The 1979 flight deck.","titlebar",dict(
 font="'Barlow', sans-serif", titlefont="'Michroma', sans-serif", titlecase="uppercase", titlespacing=".1em", titleweight="400", mono="'VT323', monospace",
 desk="repeating-linear-gradient(90deg, rgba(255,255,255,.035) 0 2px, transparent 2px 6px), linear-gradient(#30332f, #1c1e1b)",
 ink="#1b1a16", muted="#454237", surface="#d8d0bc", panel="#cbc2ab", rowalt="#d2c9b3", field="#ece6d6", line="#7a725f", chromeline="#3a362c",
 accent="#e8742a", accentink="#1b1a16", select="#1f3b36", selectink="#7dffd9", chromea="linear-gradient(#3e423d, #262a26)", chromeaink="#7dffd9", chromei="#cbc2ab", chromeiink="#454237", menubg="#e6dfcc", menuink="#1b1a16",
 btn="linear-gradient(#f2ecdc, #d2c9b1)", btnline="#5e5747", raise_="inset 0 1px 0 #fffaf0, inset 0 -3px 0 rgba(0,0,0,.18), 0 2px 0 #7a725f", sink="inset 0 2px 3px rgba(0,0,0,.3)", radius="4", btnradius="3",
 gadget="#e8742a", gadgetline="#1b1a16", gadgetink="#1b1a16", gadgetradius="2",
 shadow="0 0 0 1px #3a362c, 0 16px 32px rgba(0,0,0,.5)", shadowi="0 0 0 1px #5e5747, 0 10px 24px rgba(0,0,0,.4)",
 dropshadow="0 0 0 1px #3a362c, 0 10px 20px rgba(0,0,0,.35)", menuhi="#1f3b36", menuhiink="#7dffd9", deskbar="#d8d0bc",
 icona="#e8742a", iconb="#ece6d6", iconline="#1b1a16", iconlabel="background: #1f3b36; color: #7dffd9; font-family: 'Michroma', sans-serif; font-size: 10px; letter-spacing: .06em; text-transform: uppercase;", fontname="Barlow 13")),
]
for f,t,b,c,pr in T:
    open(f'{root}/{f}.dc.html','w').write(board(f,t,b,c,pr))
cards=''.join(f'''<div style="box-sizing: border-box; padding: 16px 18px; background: #ffffff; border: 1px solid #c9ccd2; border-radius: 6px; display: flex; flex-direction: column; gap: 8px">
<div style="font-family: 'Space Grotesk', sans-serif; font-weight: 700; font-size: 18px; color: #14171c">{html.escape(t)}</div>
<div style="font-size: 14px; line-height: 1.45; color: #3f4650">{html.escape(b)}</div>
</div>
''' for f,t,b,c,pr in T)
main=f'''<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>KaOS candidate visual designs, round 2</title>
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
<div style="box-sizing: border-box; width: 1280px; height: 800px; padding: 56px 64px; background: #eef0f3; font-family: 'Inter', sans-serif; color: #14171c; display: flex; flex-direction: column; gap: 26px">
<div style="display: flex; flex-direction: column; gap: 10px">
<div style="font-family: 'Space Grotesk', sans-serif; font-size: 13px; font-weight: 700; letter-spacing: .12em; text-transform: uppercase; color: #4a5260">KaOS · Phase P6 · Round 2</div>
<h1 style="margin: 0; font-family: 'Space Grotesk', sans-serif; font-size: 44px; line-height: 1.1">CDE/Motif and cassette futurism</h1>
<p style="margin: 0; max-width: 1100px; font-size: 15px; line-height: 1.5; color: #333a44">Two styles the customisation survey found with real followings that round 1 had not tried. Two variants of each, drawn over the same desktop component as round 1: Tracker with a query, the Appearance preferences, a Deskbar, desktop icons and an alert. Only theme data differs.</p>
<p style="margin: 0; max-width: 1100px; font-size: 15px; line-height: 1.5; color: #333a44">CDE/Motif tests whether a strict two-pixel bevel grammar can be the whole identity. Cassette futurism tests character without gloss: one from the CRT, one from the hardware around it. Each board's Tweaks switch the chrome, the menu bar, the density and the scene.</p>
</div>
<div style="display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 14px">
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
    boards[f+'.dc.html']={"x":(i%2)*1360,"y":920+(i//2)*920,"w":1280,"h":800,"title":t}
    order.append(f+'.dc.html')
canvas={"v":3,"createdOnFiles":{"v":1,"at":now},"title":"KaOS candidate visual designs, round 2","launch":{"view":"canvas"},"pages":[],"boards":boards,"order":order,"notes":{},"designSystems":[]}
json.dump(canvas,open(f'{root}/canvas.json','w'),indent=1)
print('ok',len(order))
