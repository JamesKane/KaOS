# SPDX-License-Identifier: BSD-2-Clause
# Generates the HIG-D12 board: the Deskbar in its corner form, taskbar, and dock layout on the bottom and left edges.
# Usage: python3 gen-deskbar.py OUTPUT_FILE
import sys
out=sys.argv[1]
G={
'tracker':'<path d="M2 4.5h4l1.5 1.5H14v6.5H2z"/>',
'writer':'<path d="M4 2h6l3 3v9H4z M10 2v3h3 M6 8h5 M6 10.5h5"/>',
'terminal':'<rect x="1.5" y="2.5" width="13" height="11"/><path d="M4 6l2.5 2L4 10 M8 10.5h4"/>',
'mail':'<rect x="1.5" y="3.5" width="13" height="9"/><path d="M1.5 4l6.5 5 6.5-5"/>',
'web':'<circle cx="8" cy="8" r="6"/><path d="M2 8h12 M8 2c2.5 2.5 2.5 9.5 0 12 M8 2c-2.5 2.5-2.5 9.5 0 12"/>',
'media':'<rect x="1.5" y="2.5" width="13" height="11"/><path d="M6.5 5.5v5l4-2.5z"/>',
'speaker':'<path d="M2 6h3l3.5-3v10L5 10H2z M11 5.5c1.2 1.2 1.2 3.8 0 5"/>',
'wifi':'<path d="M2 6c3.5-3 8.5-3 12 0 M4 8.5c2.4-2 5.6-2 8 0 M6.3 11c1-.8 2.4-.8 3.4 0"/>',
'chev':'<path d="M4 6l4 4 4-4"/>',
'pin':'<path d="M6 2h4l-.5 4 2 2H4.5l2-2z M8 8v6"/>',
}
TILE={'tracker':'#d99a2b','writer':'#2f6fb3','terminal':'#2b3138','mail':'#3c8a5a','web':'#7a4fb3','media':'#b3443c'}
def ic(k,size=16,color='currentColor',sw=1.4):
    return f'<svg width="{size}" height="{size}" viewBox="0 0 16 16" aria-hidden="true" style="flex: none"><g fill="none" stroke="{color}" stroke-width="{sw}" stroke-linejoin="round" stroke-linecap="round">{G[k]}</g></svg>'
# name, key, pinned, windows(0=not running), attention
APPS=[('Tracker','tracker',True,2,False),('Writer','writer',True,1,False),('Terminal','terminal',True,0,False),('Mail','mail',True,1,True),('Web','web',True,0,False),('Media','media',False,1,False)]
INK='#1f2328'; MUTED='#4d535b'; ACC='#2f6fb3'; ATT='#f0a531'
RAISE='box-shadow: inset 1px 1px 0 rgba(255,255,255,.9), inset -1px -1px 0 rgba(0,0,0,.18);'
def count(n):
    return f'<span style="box-sizing: border-box; min-width: 18px; padding: 0 5px; height: 16px; border-radius: 8px; background: {ACC}; color: #ffffff; font-size: 11px; font-weight: 700; line-height: 16px; text-align: center">{n}</span>'
def att():
    return f'<span style="box-sizing: border-box; padding: 0 5px; height: 16px; border-radius: 3px; background: {ATT}; color: #1f2328; font-size: 10px; font-weight: 700; line-height: 16px">NEW</span>'
def row(name,k,pinned,w,a,bar='left'):
    run=w>0
    edge=f'border-left: 4px solid {ACC if run else "transparent"};' if bar=='left' else ''
    bg = '#fdf1dc' if a else ('#ffffff' if run else 'transparent')
    pinmark = '' if pinned else ''
    tail = (att() if a else '') + (count(w) if run else f'<span style="font-size: 11px; color: {MUTED}">not running</span>')
    return f'<button aria-label="{name}" style="box-sizing: border-box; width: 100%; display: flex; align-items: center; gap: 7px; padding: 4px 8px 4px 6px; border: 0; {edge} background: {bg}; font-family: inherit; font-size: 13px; font-weight: {600 if run else 400}; color: {INK if run else MUTED}; text-align: left">{ic(k,16,TILE[k])}<span style="flex: 1">{name}</span>{tail}</button>'
def win(x,y,w,h,title):
    gad='box-sizing: border-box; width: 15px; height: 15px; padding: 0; display: flex; align-items: center; justify-content: center; background: linear-gradient(#ffffff, #d5d8dd); border: 1px solid #8f9196; border-radius: 2px; color: #1f2328;'
    X='<svg width="9" height="9" viewBox="0 0 10 10" aria-hidden="true"><path d="M2 2 L8 8 M8 2 L2 8" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round"/></svg>'
    Z='<svg width="9" height="9" viewBox="0 0 10 10" aria-hidden="true"><path d="M1.8 1.8 H8.2 V8.2 H1.8 Z M1.8 3.6 H8.2" fill="none" stroke="currentColor" stroke-width="1.3"/></svg>'
    return f'''<div style="box-sizing: border-box; position: absolute; left: {x}px; top: {y}px; width: {w}px; height: {h}px; background: #f3f3f1; border: 1px solid #5d6168; box-shadow: 0 8px 22px rgba(0,0,0,.3); display: flex; flex-direction: column">
<div style="box-sizing: border-box; height: 22px; display: flex; align-items: center; gap: 6px; padding: 0 5px; background: linear-gradient(#dfe3e8, #c9ced6); border-bottom: 1px solid #8f9196; font-size: 12px; font-weight: 600">
<button aria-label="Close" title="Close" style="{gad}">{X}</button><span style="flex: 1; text-align: center">{title}</span><button aria-label="Zoom" title="Zoom" style="{gad}">{Z}</button></div>
<div style="flex: 1; background: repeating-linear-gradient(#ffffff 0 18px, #ebebe8 18px 36px)"></div>
</div>'''
def shelf(gap=4):
    b='box-sizing: border-box; width: 24px; height: 22px; padding: 0; display: flex; align-items: center; justify-content: center; border: 0; background: transparent; color: #1f2328;'
    return f'<span style="display: flex; align-items: center; gap: {gap}px"><button aria-label="Volume" title="Volume" style="{b}">{ic("speaker")}</button><button aria-label="Network" title="Network" style="{b}">{ic("wifi")}</button><span style="font-family: \'IBM Plex Mono\', monospace; font-size: 12px; padding: 0 4px">10:42</span></span>'
def pager():
    cells=''.join(f'<button aria-label="Workspace {i}" style="box-sizing: border-box; width: 20px; height: 18px; padding: 0; border: 1px solid #8f9196; background: {ACC if i==1 else "#ffffff"}; color: {"#ffffff" if i==1 else INK}; font-family: inherit; font-size: 11px; font-weight: 600">{i}</button>' for i in range(1,5))
    return f'<span style="display: flex; gap: 2px">{cells}</span>'
def kmenu():
    return f'<button aria-label="KaOS menu" style="box-sizing: border-box; display: flex; align-items: center; gap: 4px; height: 26px; padding: 0 8px; border: 1px solid #8f9196; border-radius: 3px; background: linear-gradient(#ffffff, #e3e3e0); {RAISE} font-family: inherit; font-size: 13px; font-weight: 700; color: {ACC}">KaOS{ic("chev",12,INK)}</button>'
def screen(inner,w=590,h=360):
    return f'<div style="box-sizing: border-box; position: relative; width: {w}px; height: {h}px; overflow: hidden; border: 1px solid #2c3138; background: linear-gradient(160deg, #6f7782, #4f5661)">{inner}</div>'
def cell(screen_html,cap,span=False):
    return f'<div style="{"grid-column: 1 / -1; " if span else ""}display: flex; flex-direction: column; gap: 8px">{screen_html}<div style="font-size: 13px; line-height: 1.4; color: #333a44">{cap}</div></div>'
SEP='<div style="height: 1px; margin: 3px 6px; background: #b9bcc2"></div>'
# A corner
pinned=[a for a in APPS if a[2]]; extra=[a for a in APPS if not a[2]]
lst=''.join(row(*a) for a in pinned)
# Tracker windows expanded
trk_wins=f'<div style="display: flex; flex-direction: column; padding: 0 0 2px 30px; font-size: 12px; color: {INK}"><span style="padding: 2px 0">Query: design</span><span style="padding: 2px 0">Home</span></div>'
lst=row(*pinned[0])+trk_wins+''.join(row(*a) for a in pinned[1:])+SEP+''.join(row(*a) for a in extra)
A=screen(win(24,40,330,200,'Query: design')+f'''<div style="box-sizing: border-box; position: absolute; right: 10px; top: 10px; width: 196px; background: #f3f3f1; border: 1px solid #5d6168; box-shadow: 0 6px 16px rgba(0,0,0,.3); font-family: inherit">
<div style="display: flex; align-items: center; justify-content: space-between; padding: 5px 6px; border-bottom: 1px solid #b9bcc2">{kmenu()}{shelf(0)}</div>
<div style="display: flex; align-items: center; justify-content: space-between; padding: 4px 8px; border-bottom: 1px solid #b9bcc2; font-size: 11px; color: {MUTED}">Workspace{pager()}</div>
<div style="padding: 3px 0">{lst}</div></div>''')
# B taskbar
def tb(name,k,pinned,w,a):
    run=w>0
    bg='#fdf1dc' if a else ('#ffffff' if run else 'transparent')
    tail=(att() if a else '')+(count(w) if w>1 else '')
    return f'<button aria-label="{name}" style="box-sizing: border-box; height: 28px; display: flex; align-items: center; gap: 6px; padding: 0 8px; border: 1px solid {"#8f9196" if run else "transparent"}; border-bottom: 3px solid {ACC if run else "transparent"}; border-radius: 3px; background: {bg}; font-family: inherit; font-size: 12px; font-weight: {600 if run else 400}; color: {INK if run else MUTED}">{ic(k,16,TILE[k])}{name}{tail}</button>'
items=''.join(tb(*a) for a in pinned)+'<span style="width: 1px; height: 22px; background: #b9bcc2"></span>'+''.join(tb(*a) for a in extra)
B=screen(win(60,24,420,200,'Query: design')+win(520,50,360,170,'Writer: HIG draft')+f'''<div style="box-sizing: border-box; position: absolute; left: 0; right: 0; bottom: 0; height: 40px; display: flex; align-items: center; gap: 4px; padding: 0 6px; background: #f3f3f1; border-top: 1px solid #5d6168">
{kmenu()}<span style="width: 4px"></span>{items}<span style="flex: 1"></span>{pager()}{shelf(0)}</div>''',1200,290)
# C dock
def dk(name,k,pinned,w,a,side=False):
    run=w>0
    tile=f'<span style="box-sizing: border-box; position: relative; width: 38px; height: 38px; display: flex; align-items: center; justify-content: center; border-radius: 8px; background: {TILE[k]}; box-shadow: inset 0 1px 0 rgba(255,255,255,.35), 0 2px 3px rgba(0,0,0,.3); opacity: {1 if run else .8}">{ic(k,22,"#ffffff",1.5)}'
    if w>1: tile+=f'<span style="position: absolute; right: -6px; top: -6px">{count(w)}</span>'
    if a: tile+=f'<span style="position: absolute; left: -6px; top: -6px">{att()}</span>'
    tile+='</span>'
    return f'<button aria-label="{name}" style="box-sizing: border-box; width: 62px; display: flex; flex-direction: column; align-items: center; gap: 3px; padding: 6px 0 3px; border: 0; {'border-left' if side else 'border-bottom'}: 4px solid {ACC if run else "transparent"}; background: transparent; font-family: inherit; font-size: 11px; font-weight: {600 if run else 400}; color: {INK if run else MUTED}">{tile}<span>{name}</span></button>'
ditems=''.join(dk(*a) for a in pinned)+'<span style="width: 1px; height: 52px; background: #b9bcc2"></span>'+''.join(dk(*a) for a in extra)
C=screen(win(60,20,420,180,'Query: design')+win(700,36,360,160,'Writer: HIG draft')+f'''<div style="box-sizing: border-box; position: absolute; left: 50%; bottom: 8px; transform: translateX(-50%); display: flex; align-items: flex-end; gap: 2px; padding: 4px 8px; background: rgba(243,243,241,.96); border: 1px solid #5d6168; border-radius: 10px; box-shadow: 0 8px 20px rgba(0,0,0,.35)">
<span style="display: flex; flex-direction: column; gap: 4px; align-items: center; padding: 0 6px 4px 0">{kmenu()}{pager()}</span>{ditems}<span style="display: flex; flex-direction: column; align-items: center; gap: 2px; padding: 0 0 6px 6px">{shelf(0)}</span></div>''',1200,290)
def pager2():
    cells=''.join(f'<button aria-label="Workspace {i}" style="box-sizing: border-box; width: 22px; height: 18px; padding: 0; border: 1px solid #8f9196; background: {ACC if i==1 else "#ffffff"}; color: {"#ffffff" if i==1 else INK}; font-family: inherit; font-size: 11px; font-weight: 600">{i}</button>' for i in range(1,5))
    return f'<span style="display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 2px">{cells}</span>'
sb='box-sizing: border-box; width: 24px; height: 22px; padding: 0; display: flex; align-items: center; justify-content: center; border: 0; background: transparent; color: #1f2328;'
vshelf=f'<span style="display: flex; flex-direction: column; align-items: center; gap: 2px"><span style="display: flex"><button aria-label="Volume" title="Volume" style="{sb}">{ic("speaker")}</button><button aria-label="Network" title="Network" style="{sb}">{ic("wifi")}</button></span><span style="font-family: \'IBM Plex Mono\', monospace; font-size: 12px">10:42</span></span>'
HSEP='<span style="width: 52px; height: 1px; background: #b9bcc2"></span>'
eitems=''.join(dk(*a,side=True) for a in pinned)+HSEP+''.join(dk(*a,side=True) for a in extra)
E=screen(win(130,40,400,230,'Query: design')+win(170,300,360,200,'Writer: HIG draft')+f'''<div style="box-sizing: border-box; position: absolute; left: 8px; top: 50%; transform: translateY(-50%); display: flex; flex-direction: column; align-items: center; gap: 2px; padding: 8px 4px; background: rgba(243,243,241,.96); border: 1px solid #5d6168; border-radius: 10px; box-shadow: 0 8px 20px rgba(0,0,0,.35)">
{kmenu()}<span style="height: 4px"></span>{pager2()}<span style="height: 4px"></span>{HSEP}{eitems}{HSEP}<span style="height: 2px"></span>{vshelf}</div>''',590,620)
side_notes='''<div style="box-sizing: border-box; width: 590px; height: 620px; padding: 18px 20px; background: #ffffff; border: 1px solid #c9ccd2; display: flex; flex-direction: column; gap: 10px">
<div style="font-family: 'Space Grotesk', sans-serif; font-size: 18px; font-weight: 700">On a side edge (H-3.8)</div>
<ul style="margin: 0; padding-left: 18px; font-size: 13px; line-height: 1.5; color: #333a44">
<li>The dock layout is offered on the bottom, left and right edges. This board shows the left; the right is its mirror.</li>
<li>Entries stack vertically and keep their labels under the icon at rest. A side dock costs width, not height, which suits wide screens where height is the scarce dimension.</li>
<li>The running bar moves to the screen-edge side of each entry, so it still reads as the same state as on the bottom dock.</li>
<li>The KaOS menu, the workspaces (as a 2 × 2 grid) and the shelf stay in the column, so it is still the Deskbar, not a second piece of furniture.</li>
<li>Tile presets dragged to an edge exclude the edge the Deskbar is on (H-4.20), so the side dock and edge snapping do not fight.</li>
<li>Zoom fits a window beside the dock, never under it (H-4.12).</li>
</ul>
</div>'''
legend_rows=[('Running','accent bar on the entry\'s edge, bold label, window count when more than one',row('Writer','writer',True,1,False)),
 ('Pinned, not running','no bar, regular weight, "not running" in words (corner form)',row('Terminal','terminal',True,0,False)),
 ('Needs attention','amber tint and a NEW tag (H-4.19)',row('Mail','mail',True,1,True))]
leg=''.join(f'<div style="display: grid; grid-template-columns: 200px minmax(0, 1fr); gap: 10px; align-items: center"><div style="background: #f3f3f1; border: 1px solid #b9bcc2">{r}</div><div style="font-size: 12px; line-height: 1.35; color: #333a44"><b>{t}:</b> {d}</div></div>' for t,d,r in legend_rows)
D=f'''<div style="box-sizing: border-box; width: 590px; height: 360px; padding: 18px 20px; background: #ffffff; border: 1px solid #c9ccd2; display: flex; flex-direction: column; gap: 10px">
<div style="font-family: 'Space Grotesk', sans-serif; font-size: 18px; font-weight: 700">HIG-D12, as drawn</div>
<ul style="margin: 0; padding-left: 18px; font-size: 13px; line-height: 1.45; color: #333a44">
<li>One piece of furniture, three forms of the same Deskbar. No separate dock.</li>
<li>Pinned programs launch in one click and keep their place; running programs not pinned follow a separator.</li>
<li>Every entry has a text label at rest, in every form. No icon-only form.</li>
<li>Running state is shown by more than a dot: bar, weight and count together.</li>
</ul>
{leg}</div>'''
body=f'''<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>Deskbar forms</title>
<script src="./support.js"></script>
</head>
<body>
<x-dc>
<helmet>
<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Inter:wght@400;600;700&amp;family=Space+Grotesk:wght@500;700&amp;family=IBM+Plex+Mono:wght@400;600&amp;display=swap">
<style>
body{{margin:0}}
</style>
</helmet>
<div style="box-sizing: border-box; width: 1280px; height: 2020px; padding: 40px; background: #eef0f3; font-family: 'Inter', sans-serif; color: #14171c; display: flex; flex-direction: column; gap: 20px">
<div style="display: flex; flex-direction: column; gap: 8px">
<div style="font-family: 'Space Grotesk', sans-serif; font-size: 13px; font-weight: 700; letter-spacing: .12em; text-transform: uppercase; color: #4a5260">KaOS · HIG-D12 · Deskbar</div>
<h1 style="margin: 0; font-family: 'Space Grotesk', sans-serif; font-size: 34px; line-height: 1.1">One Deskbar, three forms</h1>
<p style="margin: 0; max-width: 1160px; font-size: 15px; line-height: 1.5; color: #333a44">The same Deskbar, with the same entries and state, in BeOS's corner form, as a labelled taskbar along an edge, and in a dock layout with larger icons on the bottom or a side edge. It gains pinned programs, the one thing docks do that the Deskbar did not. Same programs on every screen: Tracker with two windows, Writer, Mail needing attention, Media running unpinned; Terminal and Web pinned but not running.</p>
</div>
<div style="display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 20px">
{cell(A,"<b>Corner form</b> (BeOS's default). Tracker expanded to its windows (H-3.9). The shelf and clock share the top strip.")}
<div style="display: flex; flex-direction: column; gap: 8px">{D}</div>
{cell(B,"<b>Taskbar form</b>, along the bottom edge: a labelled entry per program, never grouped behind one icon; window counts where there is more than one.",True)}
{cell(C,"<b>Dock layout</b>: larger icons, labels still at rest, centred on an edge. The KaOS menu, workspaces and shelf stay in it, so it is still the Deskbar.",True)}
{cell(E,"<b>Dock layout on the left edge.</b> The same entries and states, stacked vertically.")}
<div style="display: flex; flex-direction: column; gap: 8px">{side_notes}</div>
</div>
</div>
</x-dc>
<script type="text/x-dc" data-dc-script data-props='{{"$preview":{{"width":1280,"height":2020}}}}'>
class Component extends DCLogic {{
  renderVals() {{
    return {{}};
  }}
}}
</script>
</body>
</html>
'''
open(out,'w').write(body)
print(len(body))
