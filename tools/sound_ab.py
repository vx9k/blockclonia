#!/usr/bin/env python3
"""Builds a listening page that sets two --sound-render runs side by side.

    python3 tools/sound_ab.py --before build/sound-before --after build/sound-s1 \\
        --out build/sound-ab [--refs build/sound-refs] [--mp3] [--output binaural]

Each take gets a before and an after player, with its peak, loudness and
brightness and how far each moved, and recordings of the real thing when
--refs points at a folder with a manifest.csv (family,file,title,author,
licence,...,url), each with its credit line. The page and its audio land
in --out; it needs no server, and notes typed on it stay in the browser.

The before side may be a render from before the ambisonic bus (#121's
index: setting,take,...), whose "near" scene is today's "front"."""
import argparse
import csv
from dataclasses import dataclass
import html
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys

# #121's scenes by today's names; its "right" has no counterpart.
OLD_SCENES = {'dry': 'dry', 'near': 'front', 'far': 'far', 'underwater': 'underwater'}
SCENE_ORDER = ['dry', 'front', 'left', 'behind', 'above', 'far', 'distant', 'underwater']
GATED = -100.0  # LUFS at or under this is BS.1770's gate, not a level


@dataclass
class Take:
    scene: str
    take: str
    path: Path
    peak: float | None
    lufs: float | None
    centroid: float | None


@dataclass
class Pair:
    scene: str
    take: str
    before: Take | None
    after: Take


@dataclass
class Ref:
    family: str
    file: str
    title: str
    author: str
    licence: str
    url: str


def number(text, gated):
    """A float from the index, or None when empty or under the gate."""
    try:
        v = float(text)
    except (TypeError, ValueError):
        return None
    return None if gated and v <= GATED else v


NAME = re.compile(r'[A-Za-z0-9][A-Za-z0-9._-]*')


def inside(text, sub=False):
    """An index field as a path that stays under its folder: one plain name, or
    with `sub` several joined by '/', never absolute or '..'. A shared render or
    manifest is untrusted, and these fields become paths we read and write."""
    parts = text.split('/') if sub else [text]
    if not all(NAME.fullmatch(p) and p != '..' for p in parts):
        raise ValueError(f'{text!r} would reach outside its folder')
    return text


def read_index(folder, output):
    """The takes one render lists for `output`, in either index layout."""
    folder = Path(folder)
    with open(folder / 'index.csv', newline='') as f:
        rows = list(csv.DictReader(f))
    takes = []
    for r in rows:
        if 'setting' in r:  # #121: no outputs, setting/take.wav
            scene = OLD_SCENES.get(r['setting'])
            if scene is None:
                continue
            path = folder / inside(r['setting']) / f"{inside(r['take'])}.wav"
        else:
            if r.get('output') != output:
                continue
            scene = inside(r['scene'])
            path = folder / inside(output) / scene / f"{inside(r['take'])}.wav"
        takes.append(Take(scene, r['take'], path, number(r.get('peak_db'), False), number(r.get('lufs'), True),
                          number(r.get('centroid_hz'), False)))
    return takes


def pair(before, after):
    """Every after take with its before by scene and name, in scene order."""
    old = {(t.scene, t.take): t for t in before}
    rank = {s: i for i, s in enumerate(SCENE_ORDER)}
    pairs = [Pair(t.scene, t.take, old.get((t.scene, t.take)), t) for t in after]
    pairs.sort(key=lambda p: (rank.get(p.scene, len(rank)), p.take))
    return pairs


def read_refs(folder):
    with open(Path(folder) / 'manifest.csv', newline='') as f:
        return [Ref(r['family'], inside(r['file'], sub=True), r.get('title', ''), r.get('author', ''), r.get('licence', ''),
                    r.get('url', '')) for r in csv.DictReader(f)]


def refs_for(take, refs):
    """The references of the longest family the take's name starts with."""
    best = ''
    for r in refs:
        if (take == r.family or take.startswith(r.family + '-')) and len(r.family) > len(best):
            best = r.family
    return [r for r in refs if best and r.family == best]


def delta(a, b, unit, digits=1):
    if a is None or b is None:
        return ''
    return f'{b - a:+.{digits}f} {unit}'


class Copier:
    """Copies (or encodes) each audio file once under out/a/."""

    def __init__(self, out, mp3, before_root, after_root, refs_root):
        self.out, self.mp3, self.done = Path(out), mp3, {}
        self.before_root, self.after_root, self.refs_root = before_root, after_root, refs_root

    def __call__(self, src, rel):
        if src in self.done:
            return self.done[src]
        rel = Path('a') / rel
        if self.mp3:
            rel = rel.with_suffix('.mp3')
        dst = self.out / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        if not src.is_file():
            self.done[src] = None
        elif self.mp3:
            subprocess.run(['ffmpeg', '-loglevel', 'error', '-y', '-i', str(src), '-b:a', '128k', str(dst)], check=True)
            self.done[src] = rel.as_posix()
        else:
            shutil.copyfile(src, dst)
            self.done[src] = rel.as_posix()
        return self.done[src]


def player(src):
    if src is None:
        return '<span class="none">none</span>'
    return f'<audio controls preload="none" src="{html.escape(src)}"></audio>'


def stat(v, fmt):
    return '' if v is None else fmt.format(v)


STYLE = """
/* The game's field kit: olive enamel plates, bone type, label tape. One dark look on purpose. */
:root { --olive:#4a5228; --olive-hi:#6b7540; --olive-lo:#2f3418; --bone:#e9e2cc; --ink:#1d2010; --tape:#d9cfa8;
        --ground:#262a15; color-scheme:dark; }
* { box-sizing:border-box; }
body { margin:0; padding-block:24px; padding-left:max(16px, env(safe-area-inset-left, 0px));
       padding-right:max(16px, env(safe-area-inset-right, 0px)); background:var(--ground); color:var(--bone);
       font:14px/1.45 "Pixelify Sans", ui-monospace, "DejaVu Sans Mono", monospace; }
h1 { font:28px/1.1 "Jersey 10", ui-monospace, monospace; letter-spacing:.04em; margin:0 0 4px; }
.plate { position:relative; background:var(--olive); padding:16px 18px; margin:0 0 18px;
         box-shadow: inset 3px 3px 0 var(--olive-hi), inset -3px -3px 0 var(--olive-lo); }
.plate::before, .plate::after { content:""; position:absolute; top:6px; width:6px; height:6px; border-radius:50%;
         background:radial-gradient(circle at 35% 35%, #bfb68f, #59502c); }
.plate::before { left:6px; } .plate::after { right:6px; }
.tape { display:inline-block; background:var(--tape); color:var(--ink); padding:1px 10px; margin:0 0 10px;
        font:13px "Tiny5", ui-monospace, monospace; text-transform:uppercase; letter-spacing:.08em; }
summary { cursor:pointer; list-style:none; } summary::-webkit-details-marker { display:none; }
.scroll { overflow-x:auto; }
table { border-collapse:collapse; width:100%; }
th, td { text-align:left; padding:4px 8px; vertical-align:middle; border-top:1px solid var(--olive-lo); }
th { font-weight:normal; opacity:.75; }
td.n { font-variant-numeric:tabular-nums; white-space:nowrap; }
.d { opacity:.8; font-size:12px; } .none { opacity:.5; }
audio { height:28px; width:200px; max-width:40vw; }
:focus-visible { outline:2px solid var(--tape); outline-offset:2px; }
.ref { font-size:12px; margin:2px 0; } .ref a { color:var(--bone); }
textarea { width:100%; min-height:90px; background:var(--olive-lo); color:var(--bone); border:0; padding:8px;
           font:inherit; box-shadow: inset 2px 2px 0 #1c200d; }
"""


def build(pairs, refs, copy, title):
    by_scene = {}
    for p in pairs:
        by_scene.setdefault(p.scene, []).append(p)
    parts = [f'<!doctype html><html lang="en"><head><meta charset="utf-8">'
             f'<meta name="viewport" content="width=device-width,initial-scale=1">'
             f'<title>{html.escape(title)}</title>'
             f'<meta name="claude:viewport-fit-sides" content="cover">'
             f'<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Jersey+10&amp;'
             f'family=Pixelify+Sans&amp;family=Tiny5&amp;display=swap">'
             f'<style>{STYLE}</style></head><body>',
             f'<div class="plate"><h1>{html.escape(title)}</h1>'
             f'<div>{len(pairs)} takes. Peak in dBFS, loudness in LUFS (BS.1770), brightness as the spectral '
             f'centroid; the small figures are after minus before.</div></div>',
             '<div class="plate"><span class="tape">Notes</span>'
             '<textarea id="notes" placeholder="What you hear: kept in this browser"></textarea></div>']
    for scene in sorted(by_scene, key=lambda s: SCENE_ORDER.index(s) if s in SCENE_ORDER else 99):
        rows = by_scene[scene]
        opened = ' open' if scene == 'dry' else ''
        parts.append(f'<details class="plate"{opened}><summary><span class="tape">{html.escape(scene)} '
                     f'&middot; {len(rows)}</span></summary><div class="scroll"><table><tr><th>take</th><th>before</th><th>after</th>'
                     f'<th>peak</th><th>loudness</th><th>brightness</th>'
                     f'{"<th>the real thing</th>" if refs and scene == "dry" else ""}</tr>')
        for p in rows:
            a, b = p.after, p.before
            src_b = copy(b.path, Path('before') / b.path.relative_to(copy.before_root)) if b else None
            src_a = copy(a.path, Path('after') / a.path.relative_to(copy.after_root))
            cells = [f'<td>{html.escape(p.take)}</td>', f'<td>{player(src_b)}</td>', f'<td>{player(src_a)}</td>',
                     f'<td class="n">{stat(a.peak, "{:.1f}")} <span class="d">{delta(b and b.peak, a.peak, "dB")}'
                     '</span></td>',
                     f'<td class="n">{stat(a.lufs, "{:.1f}")} <span class="d">{delta(b and b.lufs, a.lufs, "LU")}'
                     '</span></td>',
                     f'<td class="n">{stat(a.centroid, "{:.0f} Hz")} <span class="d">'
                     f'{delta(b and b.centroid, a.centroid, "Hz", 0)}</span></td>']
            if refs and scene == 'dry':
                lines = []
                for r in refs_for(p.take, refs)[:3]:
                    src = copy(copy.refs_root / r.file, Path('refs') / r.file)
                    credit = (f'{html.escape(r.title)} by {html.escape(r.author)}, {html.escape(r.licence)}, '
                              f'<a href="{html.escape(r.url)}">{html.escape(r.url)}</a>')
                    lines.append(f'<div class="ref">{player(src)}<br>{credit}</div>')
                cells.append(f'<td>{"".join(lines)}</td>')
            parts.append('<tr>' + ''.join(cells) + '</tr>')
        parts.append('</table></div></details>')
    # JSON is a valid script literal; "</" is split so a title cannot close the script.
    key = json.dumps('sound-ab:' + title).replace('</', '<\\/')
    parts.append('<script>const n=document.getElementById("notes"),k=' + key + ';'
                 'try{n.value=localStorage.getItem(k)||"";}catch(e){}'
                 'n.addEventListener("input",()=>{try{localStorage.setItem(k,n.value);}catch(e){}});'
                 '</script></body></html>')
    return '\n'.join(parts)


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--before', required=True, type=Path)
    parser.add_argument('--after', required=True, type=Path)
    parser.add_argument('--out', required=True, type=Path)
    parser.add_argument('--refs', type=Path, help='a folder with manifest.csv and the recordings it lists')
    parser.add_argument('--mp3', action='store_true', help='encode the audio as 128 kb/s MP3 through ffmpeg')
    parser.add_argument('--output', default='binaural', choices=['binaural', 'stereo'],
                        help='which render to compare (browsers cannot play the 16-channel AmbiX files)')
    parser.add_argument('--scenes', help='a comma list of the scenes to show (default: all); a page that '
                        'must stay small, such as an artifact, takes a few at a time')
    parser.add_argument('--title', default='Sound A/B')
    args = parser.parse_args(argv)

    scenes = None
    if args.scenes:
        scenes = [s for s in args.scenes.split(',') if s]
        unknown = [s for s in scenes if s not in SCENE_ORDER]
        if unknown:
            print(f'sound_ab: no scene called {", ".join(unknown)}; the scenes are {", ".join(SCENE_ORDER)}',
                  file=sys.stderr)
            return 2
    if args.mp3 and not shutil.which('ffmpeg'):
        print('sound_ab: --mp3 needs ffmpeg on PATH; install it or leave --mp3 out', file=sys.stderr)
        return 2
    try:
        before = read_index(args.before, args.output)
        after = read_index(args.after, args.output)
        refs = read_refs(args.refs) if args.refs else []
    except (OSError, KeyError, ValueError, csv.Error) as e:
        print(f'sound_ab: cannot read the index.csv or manifest.csv: {e}', file=sys.stderr)
        return 1
    copy = Copier(args.out, args.mp3, args.before, args.after, args.refs)
    if scenes:
        after = [t for t in after if t.scene in scenes]
    pairs = pair(before, after)
    page = build(pairs, refs, copy, args.title)
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / 'index.html').write_text(page)
    print(f'sound_ab: {len(pairs)} takes in {args.out / "index.html"}')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
