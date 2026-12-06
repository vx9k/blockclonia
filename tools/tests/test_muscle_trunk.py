"""Check tools/muscle_trunk.py on a small model shaped like MyoTorso's
files, so the conversion is tested without downloading the real one."""
import contextlib
import io
from pathlib import Path
import re
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import muscle_trunk as mt  # noqa: E402

CHAIN = """<mujoco><worldbody>
<body name="pelvis" pos="0 1 0">
  <body name="sacrum" pos="0 0 0">
    <site name="s_low_r" pos="-0.10 0.10 0.02"/>
    <site name="s_low2_r" pos="-0.10 0.12 0.04"/>
    <body name="lumbar5" pos="0 0.10 0">
      <site name="l5_r" pos="-0.05 0.02 0.01"/>
      <site name="l5_side_sidesite_r" pos="-0.05 0.03 0.01"/>
      <body name="lumbar1" pos="0 0.10 0">
        <site name="l1_r" pos="-0.04 0.01 0.02"/>
        <site name="l1b_r" pos="-0.04 0.03 0.02"/>
        <body name="torso" pos="0 0.05 0">
          <site name="t_r" pos="-0.06 0.08 0.05"/>
        </body>
      </body>
    </body>
  </body>
</body>
</worldbody></mujoco>"""

TENDON = """<mujoco><tendon>
<spatial name="MF_m1a_r_tendon"><site site="s_low_r"/><site site="l1_r"/></spatial>
<spatial name="MF_m1b_r_tendon"><site site="l1b_r"/><site site="s_low2_r"/></spatial>
<spatial name="MF_m1a_l_tendon"><site site="s_low_r"/><site site="l1_r"/></spatial>
<spatial name="MF_m2s_r_tendon"><site site="l5_r"/><site site="l1_r"/></spatial>
<spatial name="IL_L1_r_tendon"><site site="s_low_r"/><geom geom="cyl" sidesite="x"/>
  <site site="l5_side_sidesite_r"/><site site="l5_r"/><site site="t_r"/></spatial>
<spatial name="EO_r_tendon"><site site="s_low_r"/><site site="t_r"/></spatial>
</tendon></mujoco>"""

MUSCLE = """<mujoco><actuator>
<general name="MF_m1a_r" tendon="MF_m1a_r_tendon" gainprm="0.75 1.05 100 200"/>
<general name="MF_m1b_r" tendon="MF_m1b_r_tendon" gainprm="0.75 1.05 300 200"/>
<muscle name="MF_m2s_r" tendon="MF_m2s_r_tendon" force="-50"/>
<general name="IL_L1_r" tendon="IL_L1_r_tendon" gainprm="0.75 1.05 80 200"/>
</actuator></mujoco>"""

DATA = """static const mu_point MUSCLE_POINTS[MU_POINTS] = {
    {0, 0.100f, 0.200f, 0.300f}, {1, 0.000f, 0.100f, 0.000f},
    /* BEGIN tools/muscle_trunk.py */
    {9, 9.000f, 9.000f, 9.000f},
    /* END tools/muscle_trunk.py */
};
const mu_def MUSCLE_DEFS[MU_SIDE] = {
    {"glmax", 500.0f, 0.50f, MU_LEG, 0, 2},
    /* BEGIN tools/muscle_trunk.py */
    {"old", 1.0f, 0.50f, MU_TRUNK, 2, 1},
    /* END tools/muscle_trunk.py */
};
"""

HEADER = """/* The body's skeletal muscles: 2 a side, each a path */
#define MU_SIDE 2              /* muscles on one side */
#define MU_POINTS 3
"""


def model():
    sites = mt.sites_in_sacrum(CHAIN)
    fasc = mt.fascicles(TENDON, MUSCLE, ('MF_', 'IL_'))
    return sites, fasc


class Sites(unittest.TestCase):
    def test_positions_add_up_from_the_sacrum(self):
        sites, _ = model()
        # The sacrum is the origin, whatever its parents' offsets.
        self.assertEqual(sites['s_low_r'], ('sacrum', (-0.10, 0.10, 0.02)))
        body, p = sites['t_r']
        self.assertEqual(body, 'torso')
        for got, want in zip(p, (-0.06, 0.33, 0.05)):
            self.assertAlmostEqual(got, want)

    def test_a_turned_body_is_refused(self):
        turned = CHAIN.replace('<body name="lumbar5" pos="0 0.10 0">',
                               '<body name="lumbar5" pos="0 0.10 0" euler="0 0 0.1">')
        with self.assertRaises(ValueError):
            mt.sites_in_sacrum(turned)

    def test_no_sacrum_is_refused(self):
        with self.assertRaises(ValueError):
            mt.sites_in_sacrum('<mujoco><worldbody/></mujoco>')


class Fascicles(unittest.TestCase):
    def test_right_side_with_forces(self):
        _, fasc = model()
        names = {n: (f, s) for n, f, s in fasc}
        # Left fascicles and other groups are skipped.
        self.assertEqual(set(names), {'MF_m1a_r', 'MF_m1b_r', 'MF_m2s_r', 'IL_L1_r'})
        self.assertEqual(names['MF_m1a_r'][0], 100.0)
        # force= wins over gainprm, taken as a magnitude.
        self.assertEqual(names['MF_m2s_r'][0], 50.0)

    def test_wrap_side_sites_are_not_path_points(self):
        _, fasc = model()
        path = dict((n, s) for n, _, s in fasc)['IL_L1_r']
        self.assertEqual(path, ['s_low_r', 'l5_r', 't_r'])

    def test_no_actuator_means_no_force(self):
        fasc = mt.fascicles(TENDON, '<mujoco/>', ('MF_',))
        self.assertTrue(all(f == 0.0 for _, f, _ in fasc))


class Frames(unittest.TestCase):
    def test_pelvis_point(self):
        x, y, z = mt.to_ours((0.0, 0.0, 0.1), mt.PELVIS)
        # Right in theirs (+z) is right in ours (+x); forward (+x) is -z.
        self.assertAlmostEqual(x, mt.SCALE * 0.1 + mt.OFFSET[0])
        self.assertAlmostEqual(y, mt.OFFSET[1])
        self.assertAlmostEqual(z, mt.OFFSET[2])
        _, _, z = mt.to_ours((0.1, 0.0, 0.0), mt.PELVIS)
        self.assertAlmostEqual(z, -mt.SCALE * 0.1 + mt.OFFSET[2])

    def test_trunk_bones_measure_from_their_joint(self):
        p = (0.02, 0.2, 0.03)
        pel = mt.to_ours(p, mt.PELVIS)
        for bone in (mt.ABDOMEN, mt.CHEST):
            up, back = mt.ORIGIN[bone]
            got = mt.to_ours(p, bone)
            self.assertAlmostEqual(got[0], pel[0])
            self.assertAlmostEqual(got[1], pel[1] - up)
            self.assertAlmostEqual(got[2], pel[2] - back)
        # The spine is behind the middle, above the navel and the xiphoid.
        self.assertEqual(mt.ORIGIN[mt.ABDOMEN][1], mt.SPINE_Z)
        self.assertLess(mt.ORIGIN[mt.ABDOMEN][0], mt.ORIGIN[mt.CHEST][0])


class Groups(unittest.TestCase):
    def test_names(self):
        self.assertEqual(mt.group_of('MF_m3s_r'), 'MF_L3')
        self.assertEqual(mt.group_of('QL_post_I_2-L3_r'), 'QL_post')
        self.assertEqual(mt.group_of('IL_R7_r'), 'IL_R')
        self.assertEqual(mt.group_of('IL_L2_r'), 'IL_L')
        self.assertEqual(mt.group_of('LTpT_T4_r'), 'LTpT_T')
        self.assertEqual(mt.group_of('LTpL_L5_r'), 'LTpL')
        with self.assertRaises(ValueError):
            mt.group_of('rect_abd_r')

    def test_path_keeps_only_crossings(self):
        a, b, c, d, e = (0, 'a'), (0, 'b'), (1, 'c'), (1, 'd'), (2, 'e')
        self.assertEqual(mt.reduce_path([a, b, c, d, e]), [b, c, d, e])
        self.assertEqual(mt.reduce_path([a, c]), [a, c])
        # A point both ends a crossing and starts the next only once.
        self.assertEqual(mt.reduce_path([a, c, e]), [a, c, e])
        self.assertEqual(mt.reduce_path([a, b]), [])


class Lumps(unittest.TestCase):
    def test_lumped_by_group_and_bones(self):
        sites, fasc = model()
        table, dropped = mt.lumps(fasc, sites)
        self.assertEqual(dropped, ['MF_m2s_r'])
        rows = {n: (f, p) for n, f, p in table}
        self.assertEqual(set(rows), {'MF_L1_pel_abd', 'IL_L_pel_abd_che'})
        f, path = rows['MF_L1_pel_abd']
        self.assertEqual(f, 400.0)
        # Lower bone first, whichever way the source ran; ends weighted 1:3.
        self.assertEqual([b for b, _ in path], [mt.PELVIS, mt.ABDOMEN])
        lo = mt.to_ours((-0.10, 0.115, 0.035), mt.PELVIS)
        for got, want in zip(path[0][1], lo):
            self.assertAlmostEqual(got, want)
        f, path = rows['IL_L_pel_abd_che']
        self.assertEqual([b for b, _ in path], [mt.PELVIS, mt.ABDOMEN, mt.CHEST])

    def test_force_free_lumps_are_left_out(self):
        sites, fasc = model()
        fasc = [(n, 0.0, s) for n, _, s in fasc]
        self.assertEqual(mt.lumps(fasc, sites)[0], [])

    def test_same_bones_by_other_points_get_their_own_name(self):
        sites, _ = model()
        fasc = [('IL_L1_r', 10.0, ['s_low_r', 'l5_r', 't_r']), ('IL_L2_r', 10.0, ['s_low_r', 'l5_r', 'l1_r', 't_r'])]
        # Both join pelvis, abdomen and chest, the second through two of
        # the abdomen's points: two lumps, the second told apart by its count.
        names = sorted(n for n, _, _ in mt.lumps(fasc, sites)[0])
        self.assertEqual(names, ['IL_L_pel_abd_che', 'IL_L_pel_abd_che3'])
        fasc.append(('IL_L3_r', 10.0, ['s_low_r', 't_r']))
        names = sorted(n for n, _, _ in mt.lumps(fasc, sites)[0])
        self.assertEqual(names, ['IL_L_pel_abd_che', 'IL_L_pel_abd_che3', 'IL_L_pel_che'])

    def test_a_site_off_the_spine_is_refused(self):
        sites, _ = model()
        sites['arm_r'] = ('humerus', (0.0, 0.0, 0.0))
        with self.assertRaises(ValueError):
            mt.lumps([('MF_m1x_r', 1.0, ['s_low_r', 'arm_r'])], sites)


class Emit(unittest.TestCase):
    def test_c_float(self):
        self.assertEqual(mt.c_float(-0.0001), '0.000f')
        self.assertEqual(mt.c_float(0.1234), '0.123f')
        self.assertEqual(mt.c_float(-0.5), '-0.500f')

    def test_lines(self):
        table = [('A', 12.34, [(0, (0.1, 0.2, 0.3)), (1, (0.0, -0.1, 0.0))]), ('B', 5.0, [(1, (0, 0, 0)), (2, (0, 0, 0))])]
        points, defs = mt.emit(table, 7)
        self.assertEqual(defs[0], '    {"A", 12.3f, 0.58f, MU_TRUNK, 7, 2},')
        self.assertEqual(defs[1], '    {"B", 5.0f, 0.58f, MU_TRUNK, 9, 2},')
        self.assertEqual(points[0], '    {0, 0.100f, 0.200f, 0.300f},')
        self.assertEqual(len(points), 4)

    def test_splice(self):
        text = mt.splice(DATA, 1, ['    X,'])
        self.assertIn(mt.BEGIN + '\n    X,\n    ' + mt.END, text)
        self.assertIn('{"old"', mt.splice(DATA, 0, []))
        self.assertNotIn('{"old"', text)
        with self.assertRaises(ValueError):
            mt.splice(DATA.replace(mt.BEGIN, '', 1), 0, [])


class Run(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        d = Path(self.dir.name)
        self.assets = d / 'assets'
        self.assets.mkdir()
        (self.assets / 'myotorso_chain.xml').write_text(CHAIN)
        (self.assets / 'myotorso_tendon.xml').write_text(TENDON)
        (self.assets / 'myotorso_muscle.xml').write_text(MUSCLE)
        self.data = d / 'muscle_data.c'
        self.data.write_text(DATA)
        self.header = d / 'muscle.h'
        self.header.write_text(HEADER)

    def tearDown(self):
        self.dir.cleanup()

    def run_tool(self, *extra):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = mt.main([str(self.assets), '--data', str(self.data), *extra])
        return code, out.getvalue()

    def test_check_writes_nothing(self):
        code, out = self.run_tool('--check')
        self.assertEqual(code, 0)
        self.assertIn('MF_L1_pel_abd', out)
        self.assertIn('dropped: MF_m2s_r', out)
        self.assertEqual(self.data.read_text(), DATA)

    def test_writes_table_and_counts(self):
        code, _ = self.run_tool()
        self.assertEqual(code, 0)
        text = self.data.read_text()
        self.assertNotIn('{"old"', text)
        # The new points follow the two hand-kept ones.
        self.assertIn('{"IL_L_pel_abd_che", 80.0f, 0.58f, MU_TRUNK, 2, 3}', text)
        self.assertIn('{"MF_L1_pel_abd", 400.0f, 0.58f, MU_TRUNK, 5, 2}', text)
        h = self.header.read_text()
        self.assertIn('#define MU_SIDE 3 ', h)
        self.assertIn('#define MU_POINTS 7\n', h)
        self.assertIn('muscles: 3 a side', h)
        # Running again changes nothing.
        self.run_tool()
        self.assertEqual(self.data.read_text(), text)

    def test_unmarked_data_is_refused(self):
        self.data.write_text(DATA.replace(mt.BEGIN, ''))
        with self.assertRaises(SystemExit):
            self.run_tool()



class CheckedIn(unittest.TestCase):
    """The table in the tree is one the tool can rewrite: two marked
    regions, and counts in muscle.h that match what the file holds."""

    def test_counts_match(self):
        data = (ROOT / 'src/sim/muscle_data.c').read_text()
        header = (ROOT / 'src/sim/muscle.h').read_text()
        self.assertEqual(data.count(mt.BEGIN), 2)
        self.assertEqual(data.count(mt.END), 2)
        points = len(re.findall(r'\{\d+, -?[\d.]+f, -?[\d.]+f, -?[\d.]+f\}', data))
        side = len(re.findall(r'\{"[^"]+", [\d.]+f, [\d.]+f, MU_\w+, \d+, \d+\}', data))
        self.assertRegex(header, rf'#define MU_POINTS {points}\b')
        self.assertRegex(header, rf'#define MU_SIDE {side}\b')

    def test_every_back_muscle_is_generated(self):
        data = (ROOT / 'src/sim/muscle_data.c').read_text()
        marked = data.split(mt.BEGIN)[2].split(mt.END)[0]
        names = re.findall(r'\{"((?:IL|LTp|MF|QL)_[^"]*)"', data)
        self.assertTrue(names)
        self.assertTrue(all(f'"{n}"' in marked for n in names))


if __name__ == '__main__':
    unittest.main()
