"""The A/B listening page generator (tools/sound_ab.py)."""
import contextlib
import io
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import sound_ab  # noqa: E402

OLD_HEAD = 'setting,take,seconds,peak_db,rms_db,centroid_hz\n'
NEW_HEAD = 'output,scene,take,seconds,peak_db,lufs,centroid_hz,ild_db\n'


def wav(path):
    """A tiny valid 16-bit stereo WAV: two silent frames."""
    path.parent.mkdir(parents=True, exist_ok=True)
    data = b'\0' * 8
    head = b'RIFF' + struct.pack('<I', 36 + len(data)) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 2, 48000,
                                                                                  192000, 4, 16)
    path.write_bytes(head + b'data' + struct.pack('<I', len(data)) + data)


class Tree:
    """Before (old #121 layout), after (new layout) and refs folders."""

    def __init__(self, tmp):
        self.root = Path(tmp)
        self.before, self.after, self.refs, self.out = (self.root / n for n in ('before', 'after', 'refs', 'out'))
        self.before.mkdir()
        (self.before / 'index.csv').write_text(OLD_HEAD + 'dry,step-stone-1,0.442,-9.4,-31.4,683\n'
                                               'near,step-stone-1,0.442,-12.0,-33.0,600\n')
        wav(self.before / 'dry' / 'step-stone-1.wav')
        wav(self.before / 'near' / 'step-stone-1.wav')
        self.after.mkdir()
        (self.after / 'index.csv').write_text(NEW_HEAD + 'binaural,dry,step-stone-1,0.442,-12.9,-32.9,1312,0.0\n'
                                              'binaural,front,step-stone-1,0.442,-19.1,-38.8,1289,0.0\n'
                                              'stereo,dry,step-stone-1,0.442,-12.9,-32.9,1312,0.0\n'
                                              'binaural,dry,ui-click-1,0.05,-20.0,-30.0,2000,0.0\n')
        for sc in ('dry', 'front'):
            wav(self.after / 'binaural' / sc / 'step-stone-1.wav')
        wav(self.after / 'stereo' / 'dry' / 'step-stone-1.wav')
        wav(self.after / 'binaural' / 'dry' / 'ui-click-1.wav')
        self.refs.mkdir()
        (self.refs / 'manifest.csv').write_text('family,file,title,author,licence,seconds,query,url\n'
                                                'step-stone,step-stone/1-steps.wav,Steps,somebody,CC0 1.0,2.0,'
                                                'steps,https://example.org/1\n'
                                                'step,step/2-other.wav,Other,nobody,CC0 1.0,1.0,x,https://example.org/2\n')
        wav(self.refs / 'step-stone' / '1-steps.wav')
        wav(self.refs / 'step' / '2-other.wav')

    def run(self, *extra):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            rc = sound_ab.main(['--before', str(self.before), '--after', str(self.after), '--out', str(self.out),
                                *extra])
        return rc, out.getvalue() + err.getvalue()

    def page(self):
        return (self.out / 'index.html').read_text()


class Pairs(unittest.TestCase):
    def test_pairs_old_and_new_index(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Tree(tmp)
            before = sound_ab.read_index(t.before, 'binaural')
            after = sound_ab.read_index(t.after, 'binaural')
            pairs = sound_ab.pair(before, after)
            keys = [(p.scene, p.take) for p in pairs]
            # #121's "near" is the new "front"; ui-click has no before.
            self.assertIn(('dry', 'step-stone-1'), keys)
            self.assertIn(('front', 'step-stone-1'), keys)
            dry = next(p for p in pairs if p.scene == 'dry' and p.take == 'step-stone-1')
            self.assertEqual(dry.before.path, t.before / 'dry' / 'step-stone-1.wav')
            self.assertEqual(dry.after.path, t.after / 'binaural' / 'dry' / 'step-stone-1.wav')
            self.assertIsNone(dry.before.lufs)  # the old index has no loudness
            self.assertEqual(dry.after.lufs, -32.9)
            click = next(p for p in pairs if p.take == 'ui-click-1')
            self.assertIsNone(click.before)

    def test_output_selects_rows(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Tree(tmp)
            rows = sound_ab.read_index(t.after, 'stereo')
            self.assertEqual([(r.scene, r.take) for r in rows], [('dry', 'step-stone-1')])

    def test_gated_loudness_reads_as_none(self):
        self.assertIsNone(sound_ab.number('-120.0', gated=True))
        self.assertEqual(sound_ab.number('-32.5', gated=True), -32.5)
        self.assertIsNone(sound_ab.number('', gated=False))


class Page(unittest.TestCase):
    def test_page_lists_deltas(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Tree(tmp)
            (t.before / 'index.csv').write_text(NEW_HEAD + 'binaural,dry,step-stone-1,0.442,-10.0,-34.4,1000,0.0\n')
            wav(t.before / 'binaural' / 'dry' / 'step-stone-1.wav')
            rc, _ = t.run()
            self.assertEqual(rc, 0)
            page = t.page()
            self.assertIn('+1.5 LU', page)    # -34.4 -> -32.9
            self.assertIn('-2.9 dB', page)    # peak -10.0 -> -12.9
            self.assertIn('+312 Hz', page)    # centroid 1000 -> 1312
            self.assertIn('try{n.value=localStorage', page)  # storage may be blocked; the page still works
            self.assertIn('fonts.googleapis.com', page)
            self.assertIn('class="scroll"', page)  # wide tables scroll inside their plate

    def test_audio_is_copied_and_linked(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Tree(tmp)
            rc, _ = t.run()
            self.assertEqual(rc, 0)
            page = t.page()
            self.assertTrue((t.out / 'a' / 'after' / 'binaural' / 'dry' / 'step-stone-1.wav').is_file())
            self.assertTrue((t.out / 'a' / 'before' / 'dry' / 'step-stone-1.wav').is_file())
            self.assertIn('src="a/after/binaural/dry/step-stone-1.wav"', page)
            self.assertIn('ui-click-1', page)  # a new take still gets a row

    def test_refs_credit(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Tree(tmp)
            rc, _ = t.run('--refs', str(t.refs))
            self.assertEqual(rc, 0)
            page = t.page()
            self.assertIn('somebody', page)
            self.assertIn('CC0 1.0', page)
            self.assertIn('https://example.org/1', page)
            self.assertTrue((t.out / 'a' / 'refs' / 'step-stone' / '1-steps.wav').is_file())

    def test_refs_match_longest_family(self):
        refs = [sound_ab.Ref('step', 'a', 'A', 'x', 'CC0', 'u'), sound_ab.Ref('step-stone', 'b', 'B', 'y', 'CC0', 'v')]
        self.assertEqual([r.file for r in sound_ab.refs_for('step-stone-1', refs)], ['b'])
        self.assertEqual([r.file for r in sound_ab.refs_for('step-wood-2', refs)], ['a'])
        self.assertEqual(sound_ab.refs_for('stepper-1', refs), [])

    def test_text_is_escaped(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Tree(tmp)
            man = t.refs / 'manifest.csv'
            man.write_text(man.read_text().replace('somebody', '<b>evil</b>'))
            rc, _ = t.run('--refs', str(t.refs))
            self.assertEqual(rc, 0)
            self.assertNotIn('<b>evil</b>', t.page())
            self.assertIn('&lt;b&gt;evil&lt;/b&gt;', t.page())

    def test_title_cannot_close_the_script(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Tree(tmp)
            rc, _ = t.run('--title', 'x</script><script>alert(1)')
            self.assertEqual(rc, 0)
            page = t.page()
            self.assertEqual(page.count('</script>'), 1)
            self.assertIn('"sound-ab:x<\\/script><script>alert(1)"', page)


class Audio(unittest.TestCase):
    def test_mp3_encodes_through_ffmpeg(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Tree(tmp)
            # A stand-in ffmpeg that copies its input to the last argument.
            bin_dir = t.root / 'bin'
            bin_dir.mkdir()
            fake = bin_dir / 'ffmpeg'
            fake.write_text('#!/bin/sh\nin=""\nwhile [ $# -gt 1 ]; do [ "$1" = -i ] && in="$2"; shift; done\n'
                            'cp "$in" "$1"\n')
            fake.chmod(0o755)
            path = os.environ.get('PATH', '')
            os.environ['PATH'] = f'{bin_dir}{os.pathsep}{path}'
            try:
                rc, _ = t.run('--mp3')
            finally:
                os.environ['PATH'] = path
            self.assertEqual(rc, 0)
            self.assertTrue((t.out / 'a' / 'after' / 'binaural' / 'dry' / 'step-stone-1.mp3').is_file())
            self.assertIn('src="a/after/binaural/dry/step-stone-1.mp3"', t.page())
            self.assertNotIn('.wav"', t.page())

    def test_missing_audio_shows_none(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Tree(tmp)
            (t.before / 'near' / 'step-stone-1.wav').unlink()
            rc, _ = t.run()
            self.assertEqual(rc, 0)
            self.assertIn('<span class="none">none</span>', t.page())
            self.assertFalse((t.out / 'a' / 'before' / 'near' / 'step-stone-1.wav').exists())

    def test_old_right_scene_is_dropped(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Tree(tmp)
            idx = t.before / 'index.csv'
            idx.write_text(idx.read_text() + 'right,step-stone-1,0.442,-12.0,-33.0,600\n')
            scenes = {r.scene for r in sound_ab.read_index(t.before, 'binaural')}
            self.assertEqual(scenes, {'dry', 'front'})

    def test_scenes_filter(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Tree(tmp)
            rc, _ = t.run('--scenes', 'front')
            self.assertEqual(rc, 0)
            page = t.page()
            self.assertIn('a/after/binaural/front/step-stone-1.wav', page)
            self.assertNotIn('a/after/binaural/dry/', page)
            # The filter names today's scenes; #121's "near" still pairs with "front".
            self.assertIn('a/before/near/step-stone-1.wav', page)
            self.assertNotIn('a/before/dry/', page)
            self.assertFalse((t.out / 'a' / 'after' / 'binaural' / 'dry').exists())
            rc, text = t.run('--scenes', 'front,nowhere')
            self.assertEqual(rc, 2)
            self.assertIn('nowhere', text)

    def test_scenes_in_order(self):
        after = [sound_ab.Take(sc, 'x', Path(sc), None, None, None) for sc in ('far', 'dry', 'left', 'front')]
        self.assertEqual([p.scene for p in sound_ab.pair([], after)], ['dry', 'front', 'left', 'far'])


class Errors(unittest.TestCase):
    def test_missing_ffmpeg(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Tree(tmp)
            path = os.environ.get('PATH', '')
            os.environ['PATH'] = str(t.root / 'empty')
            try:
                rc, text = t.run('--mp3')
            finally:
                os.environ['PATH'] = path
            self.assertEqual(rc, 2)
            self.assertIn('ffmpeg', text)
            self.assertFalse((t.out / 'index.html').exists())

    def test_missing_index(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Tree(tmp)
            (t.after / 'index.csv').unlink()
            rc, text = t.run()
            self.assertEqual(rc, 1)
            self.assertIn('index.csv', text)

    def test_index_names_stay_inside(self):
        # A shared render or manifest must not read or write outside its folders.
        bad_after = NEW_HEAD + 'binaural,../../escape,step-stone-1,0.442,-12.9,-32.9,1312,0.0\n'
        bad_take = NEW_HEAD + 'binaural,dry,../../../escape,0.442,-12.9,-32.9,1312,0.0\n'
        bad_ref = ('family,file,title,author,licence,seconds,query,url\n'
                   'step-stone,../after/binaural/dry/step-stone-1.wav,x,x,CC0 1.0,1,x,https://example.org/\n')
        bad_abs = ('family,file,title,author,licence,seconds,query,url\n'
                   'step-stone,/etc/passwd,x,x,CC0 1.0,1,x,https://example.org/\n')
        for where, text in (('after', bad_after), ('after', bad_take), ('refs', bad_ref), ('refs', bad_abs)):
            with self.subTest(text=text), tempfile.TemporaryDirectory() as tmp:
                t = Tree(tmp)
                name = 'manifest.csv' if where == 'refs' else 'index.csv'
                (getattr(t, where) / name).write_text(text)
                rc, msg = t.run('--refs', str(t.refs))
                self.assertEqual(rc, 1)
                self.assertIn('outside', msg)
                self.assertFalse(t.out.exists())


if __name__ == '__main__':
    unittest.main()
