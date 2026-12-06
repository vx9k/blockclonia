# Credits

The people whose work hemalith builds on. The libraries it uses are
listed under [Dependencies](BUILDING.md#dependencies) in BUILDING.md, with
their pinned versions in `cmake/Dependencies.cmake`.

## Research

Papers and standards whose methods the game implements. Each entry gives
the authors, title, venue, year and a link, what was taken from it, and
which file uses it. The code that implements a method carries a short
comment pointing here. An entry is added in the pull request that
implements the method, not for work that was only read.

### Health: the circulation and its control

- Thomas Heldt, Eun B. Shim, Roger D. Kamm and Roger G. Mark,
  "Computational modeling of cardiovascular response to orthostatic
  stress", *Journal of Applied Physiology* 92(3):1239–1254, 2002.
  <https://doi.org/10.1152/japplphysiol.00241.2001>. The lumped
  compartments, their resistances and compliances, the veins that stiffen
  as they fill (arctangent law) and the hydrostatic columns of a standing
  body. `src/health/circulation.c`.
- Nikos Stergiopulos, Jean-Jacques Meister and Nico Westerhof,
  "Determinants of stroke volume and systolic and diastolic aortic
  pressure", *American Journal of Physiology* 270(6):H2050–H2059, 1996.
  <https://doi.org/10.1152/ajpheart.1996.270.6.H2050>. The double Hill
  curve for the chambers' time-varying elastance.
  `src/health/circulation.c`.
- Mauro Ursino, "Interaction between carotid baroregulation and the
  pulsating heart: a mathematical model", *American Journal of
  Physiology* 275(5):H1733–H1747, 1998.
  <https://doi.org/10.1152/ajpheart.1998.275.5.H1733>. The carotid
  afferent, the sympathetic and vagal curves, and each effector's gain,
  delay and time constant (Tables 1 and 2), including the splanchnic
  veins' larger share. `src/health/autonomic.c`, `src/health/circulation.c`.
- Elisa Magosso and Mauro Ursino, "Cardiovascular response to dynamic
  aerobic exercise: a mathematical model", *Medical & Biological
  Engineering & Computing* 40(6):660–674, 2002.
  <https://doi.org/10.1007/BF02345305>. Central command and the muscles'
  metabolic dilation during exercise. `src/health/autonomic.c`.
- Rune Aaslid, Karl-Fredrik Lindegaard, Wenche Sorteberg and Helge
  Nornes, "Cerebral autoregulation dynamics in humans", *Stroke*
  20(1):45–52, 1989. <https://doi.org/10.1161/01.STR.20.1.45>. The
  brain's arterioles restoring its flow within about 5 s of a pressure
  step. `src/health/autonomic.c`.
- William E. Clutter, Dennis M. Bier, Suresh D. Shah and Philip E. Cryer,
  "Epinephrine plasma metabolic clearance rates and physiologic
  thresholds for metabolic and hemodynamic actions in man", *Journal of
  Clinical Investigation* 66(1):94–101, 1980.
  <https://doi.org/10.1172/JCI109840>. Adrenaline's plasma levels and
  their thresholds: heart rate from ~0.5 ng/mL, vasoconstriction only at
  pressor levels. `src/health/health.c`, `tests/test_body_risks.c`.
- Julie C. Schadt and John Ludbrook, "Hemodynamic and neurohumoral
  responses to acute hypovolemia in conscious mammals", *American Journal
  of Physiology* 260(2):H305–H318, 1991.
  <https://doi.org/10.1152/ajpheart.1991.260.2.H305>. Vasopressin and
  angiotensin II released as the blood volume falls, holding the vessels'
  tone through the later stage of a bleed. `src/health/health.c`.
- Jock N. McCullough, Ning Zhang, David L. Reich, Tatu S. Juvonen,
  James J. Klein, David Spielvogel, M. Arisan Ergin and Randall B. Griepp,
  "Cerebral metabolic suppression during hypothermic circulatory arrest
  in humans", *The Annals of Thoracic Surgery* 67(6):1895–1899, 1999.
  <https://doi.org/10.1016/S0003-4975(99)00441-5>. The brain's metabolic
  Q10 of about 2.3, which sets how much longer a cold brain survives
  without oxygen. `src/health/health.c`, `tests/test_death.c`.
- Ralph Rossen, Herman Kabat and John P. Anderson, "Acute arrest of
  cerebral circulation in man", *Archives of Neurology and Psychiatry*
  50(5):510–528, 1943.
  <https://jamanetwork.com/journals/archneurpsyc/fullarticle/651569>.
  Consciousness lost 5–10 s after the brain's blood flow is stopped
  outright, the floor of the collapse window after a cardiac arrest.
  `src/health/health.c`, `tests/test_circulation.c`.
- Jouko Karjalainen and Matti Viitasalo, "Fever and cardiac rhythm",
  *Archives of Internal Medicine* 146(6):1169–1171, 1986.
  <https://doi.org/10.1001/archinte.1986.00360180179026>. About 8.5 bpm
  of heart rate per degree of fever. `src/health/health.c`.
- Mark S. Link, Paul J. Wang, Natesa G. Pandian, Saroja Bharati, James E.
  Udelson, Man-Young Lee, Mark A. Vecchiotti, Brian A. VanderBrink,
  Gianluca Mirra, Barry J. Maron and N. A. Mark Estes III, "An
  experimental model of sudden death due to low-energy chest-wall impact
  (commotio cordis)", *New England Journal of Medicine*
  338(25):1805–1811, 1998. <https://doi.org/10.1056/NEJM199806183382504>.
  VF only from blows 15–30 ms before the T wave's peak, and less from
  softer balls: commotio cordis's window and hardness.
  `src/health/health.c`, `tests/test_cardio.c`.
- Mark S. Link, Barry J. Maron, Paul J. Wang, Brian A. VanderBrink, Wei
  Zhu and N. A. Mark Estes III, "Upper and lower limits of vulnerability
  to sudden arrhythmic death with chest-wall impact (commotio cordis)",
  *Journal of the American College of Cardiology* 41(1):99–104, 2003.
  <https://doi.org/10.1016/s0735-1097(02)02669-4>. VF in 68% of blows at
  40 mph, 7% at 25, none at 20 and fewer at 50 and above: commotio
  cordis's speed curve. `src/health/health.c`, `tests/test_cardio.c`.
- Andrew Appelboam, Adam Reuben, Clifford Mann, James Gagg, Paul Ewings,
  Andrew Barton, Trudie Lobban, Mark Dayer, Jane Vickery and Jonathan
  Benger, "Postural modification to the standard Valsalva manoeuvre for
  emergency treatment of supraventricular tachycardias (REVERT): a
  randomised controlled trial", *The Lancet* 386(10005):1747–1753, 2015.
  <https://doi.org/10.1016/S0140-6736(15)61485-4>. The standard
  manoeuvre (a 40 mmHg strain for 15 s) restored sinus rhythm in 17%:
  what bearing down is tuned to break SVT. `src/health/health.c`,
  `tests/test_cardio.c`.
- A. D. Jose and D. Collison, "The normal range and determinants
  of the intrinsic heart rate in man", *Cardiovascular Research*
  4(2):160–167, 1970. <https://doi.org/10.1093/cvr/4.2.160>. The rate the
  sinus node keeps with both nerves blocked, 118.1 − 0.57 × age: 104 bpm
  at 25, where taking the vagus away leaves a heart before the
  sympathetic nerves take it higher. `src/health/autonomic.c`,
  `tests/test_autonomic.c`.
- M. R. Franz, C. D. Swerdlow, L. B. Liem and J. Schaefer, "Cycle
  length dependence of human action potential duration
  in vivo: effects of single extrastimuli, sudden sustained rate
  acceleration and deceleration, and different steady-state
  frequencies", *Journal of Clinical Investigation* 82(3):972–979, 1988.
  <https://doi.org/10.1172/JCI113706>. Ventricular action potentials
  recorded in patients: an early beat's is cut short at once, most of a
  sudden change in rate shows within beats and the rest over minutes,
  and at steady rates the duration falls in line with the cycle. The
  shape of the ventricles' action potential, which sets their refractory
  period, how long they contract and where the T wave falls.
  `src/health/conduction.c`, `src/health/circulation.c`,
  `src/health/health.c`, `tests/test_conduction.c`,
  `tests/test_circulation.c`, `tests/test_cardio.c`.
- Timothy J. Walilko, David C. Viano and Cynthia A. Bir, "Biomechanics of
  the head for Olympic boxer punches to the face", *British Journal of
  Sports Medicine* 39(10):710–719, 2005.
  <https://doi.org/10.1136/bjsm.2004.014126>. Punches arriving at 9.14
  (SD 2.06) m/s: the speed of a blow with the fist. `src/game/combat.c`.
- Ian G. Stiell, Robert G. Walker, Lisa P. Nesbitt, Fred W. Chapman,
  Donna Cousineau, James Christenson, Paul Bradford, Sunil Sookram, Ross
  Berringer, Paula Lank and George A. Wells, "BIPHASIC Trial: a randomized
  comparison of fixed lower versus escalating higher energy levels for
  defibrillation in out-of-hospital cardiac arrest", *Circulation*
  115(12):1511–1517, 2007. <https://doi.org/10.1161/circulationaha.106.648204>.
  First-shock VF termination of 86.8% at 150 J against 88.8% escalating,
  and 71.2% against 82.5% once VF needs more shocks: the energy curve of a
  shock, and the AED's 150 J then 200 J ladder. `src/health/health.c`,
  `tests/test_defib.c`.
- Dana P. Edelson, Benjamin S. Abella, Jo Kramer-Johansen, Lars Wik, Helge
  Myklebust, Anne M. Barry, Raina M. Merchant, Terry L. Vanden Hoek,
  Petter A. Steen and Lance B. Becker, "Effects of compression depth and
  pre-shock pauses predict defibrillation failure during cardiac arrest",
  *Resuscitation* 71(2):137–145, 2006.
  <https://doi.org/10.1016/j.resuscitation.2006.04.008>. The odds of a
  shock working multiplied by 1.86 for every 5 s less pause between the
  last compression and the shock. `src/health/health.c`,
  `tests/test_defib.c`.
- C. Young, J. Bisera, S. Gehman, D. Snyder, W. Tang and M. H. Weil,
  "Amplitude spectrum area: measuring the probability of successful
  defibrillation as applied to human data", *Critical Care Medicine*
  32(9 Suppl):S356–S358, 2004.
  <https://doi.org/10.1097/01.ccm.0000134353.55378.88>. Coarse VF shocks
  far better than fine: why VF's fading amplitude (`vf_coarse`) sets a
  shock's odds. `src/health/health.c`, `tests/test_defib.c`.
- Heidi Hellevuo, Marko Sainio, Riikka Nevalainen, Heini Huhtala,
  Klaus T. Olkkola, Jyrki Tenhunen and Sanna Hoppu, "Deeper chest
  compression – more complications for cardiac arrest patients?",
  *Resuscitation* 84(6):760–765, 2013.
  <https://doi.org/10.1016/j.resuscitation.2013.02.015>. Compression
  injuries, rib fractures most of all, grow more common past 6 cm: the
  compression device's rib-fracture rate rising with depth. `src/health/health.c`,
  `tests/test_cpr.c`.
- Jianlin Xie, Max Harry Weil, Shijie Sun, Wanchun Tang, Yoji Sato,
  Xiaohua Jin and Joe Bisera, "High-energy defibrillation increases the
  severity of postresuscitation myocardial dysfunction", *Circulation*
  96(2):683–688, 1997. <https://doi.org/10.1161/01.cir.96.2.683>. More
  energy per shock, more stunning afterwards: the stun each shock adds,
  scaled by its joules. `src/health/health.c`, `tests/test_cpr.c`.
- Karl B. Kern, Ronald W. Hilwig, Kyoo H. Rhee and Robert A. Berg,
  "Myocardial dysfunction after resuscitation from cardiac arrest: an
  example of global myocardial stunning", *Journal of the American
  College of Cardiology* 28(1):232–240, 1996.
  <https://doi.org/10.1016/0735-1097(96)00130-1>. Weak pumping after a
  code that grows with the minutes of arrest and recovers within a day
  or two: the stun from arrest time and its recovery.
  `src/health/health.c`, `tests/test_cpr.c`.
- Myron L. Weisfeldt and Lance B. Becker, "Resuscitation after cardiac
  arrest: a 3-phase time-sensitive model", *JAMA* 288(23):3035–3038,
  2002. <https://doi.org/10.1001/jama.288.23.3035>. After the first
  minutes a shock tends to leave asystole rather than a beat.
  `src/health/health.c`.
- Jasmeet Soar, Bernd W. Böttiger, Pierre Carli, Keith Couper, Charles D.
  Deakin, Therese Djärv, Carsten Lott, Theresa Olasveengen, Peter Paal,
  Tommaso Pellis, Gavin D. Perkins, Claudio Sandroni and Jerry P. Nolan,
  "European Resuscitation Council Guidelines 2021: Adult advanced life
  support", *Resuscitation* 161:115–151, 2021.
  <https://doi.org/10.1016/j.resuscitation.2021.02.010>. A heart below
  about 30 °C seldom answering a shock, and potassium out of range
  keeping VF going. `src/health/health.c`.
- Howard R. Guly, Omar Bouamra, Mark Spiers, Paul Dark, Tim Coats and
  Fiona E. Lecky, "Vital signs and estimated blood loss in patients with
  major trauma: testing the validity of the ATLS classification of
  hypovolaemic shock", *Resuscitation* 82(5):556–559, 2011.
  <https://doi.org/10.1016/j.resuscitation.2011.01.013>. The pulse rising
  more slowly with blood loss than the teaching classes say, which the
  haemorrhage calibration follows. `tests/test_circulation.c`.

The sound overhaul adds the next entries
([docs/design/sound.md](docs/design/sound.md)).
- P. R. Nandi, C. H. Charlesworth, S. J. Taylor, J. F. Nunn and
  C. J. Doré, "Effect of general anaesthesia on the pharynx", *British
  Journal of Anaesthesia* 66(2):157–162, 1991.
  <https://doi.org/10.1093/bja/66.2.157>. The soft palate and tongue
  falling back onto the pharynx of an unconscious body lying on its back,
  which a side or the front clears: the posture-dependent airway.
  `src/health/health.c`.
- Robert D. Hagan, Frank J. Diaz and Steven M. Horvath, "Plasma volume
  changes with movement to supine and standing positions", *Journal of
  Applied Physiology* 45(3):414–417, 1978.
  <https://doi.org/10.1152/jappl.1978.45.3.414>. About 12% of the plasma
  filtering into the legs over the first half hour of quiet standing, and
  coming back over a longer time lying down: the muscle pump's pool.
  `src/health/health.c`.

### Body: the skeleton

- Paolo de Leva, "Adjustments to Zatsiorsky-Seluyanov's segment inertia
  parameters", *Journal of Biomechanics* 29(9):1223–1230, 1996.
  <https://doi.org/10.1016/0021-9290(95)00178-6>. The adult male segment
  masses, centres of mass and radii of gyration (Zatsiorsky and
  Seluyanov's gamma-scanner data, moved to joint centres), and the
  trunk's division at the xiphoid and the navel. `src/sim/skeleton.c`.
- Rudolfs Drillis and Renato Contini, "Body segment parameters",
  Technical Report 1166.03, New York University School of Engineering
  and Science, 1966, as tabulated in David A. Winter, *Biomechanics and
  Motor Control of Human Movement*, 4th ed., Wiley, 2009.
  <https://doi.org/10.1002/9780470549148>. Joint heights and segment
  lengths as fractions of the body's height. `src/sim/skeleton.h`.
- American Academy of Orthopaedic Surgeons, *Joint Motion: Method of
  Measuring and Recording*, AAOS, Chicago, 1965 (book). The normal ranges
  of motion of the spine, shoulder, elbow, forearm, wrist, thumb,
  fingers, hip, knee, ankle and toes. `src/sim/skeleton.c`.
- Donald A. Neumann, *Kinesiology of the Musculoskeletal System:
  Foundations for Rehabilitation*, 3rd ed., Elsevier, 2017 (book, ISBN
  978-0-323-28753-1). The sternoclavicular joint's ranges of elevation,
  depression, protraction and retraction. `src/sim/skeleton.c`.

### Body: the ragdoll

- Roy Featherstone, *Rigid Body Dynamics Algorithms*, Springer, 2008
  (book, ISBN 978-0-387-74314-1). <https://doi.org/10.1007/978-1-4899-7560-7>.
  Spatial vector algebra and the articulated-body algorithm (Table 7.1)
  with a floating base, run over one link per joint axis.
  `src/sim/ragdoll.c`.
- Robert Riener and Thomas Edrich, "Identification of passive elastic
  joint moments in the lower extremities", *Journal of Biomechanics*
  32(5):539–544, 1999. <https://doi.org/10.1016/S0021-9290(99)00009-3>.
  The double-exponential form of the passive moment at the ends of a
  joint's range, which the ragdoll's soft joint limits take.
  `src/sim/ragdoll.c`.
- Emanuel Todorov, Tom Erez and Yuval Tassa, "MuJoCo: A physics engine
  for model-based control", *2012 IEEE/RSJ International Conference on
  Intelligent Robots and Systems (IROS)*, 5026–5033, 2012.
  <https://doi.org/10.1109/IROS.2012.6386109>. Joint armature, and
  joint damping and stiffness integrated implicitly on the joint's
  diagonal, which keep the ragdoll's ball joints solvable and its end
  of range stiff at a 960 Hz step. `src/sim/ragdoll.c`.

### Body: the muscles

The muscle paths in `src/sim/muscle_data.c` were retargeted onto the
skeleton once from these published models; only their attachment
points, wrapping surfaces and maximum forces are kept, and the file is
now the data itself.

- Apoorva Rajagopal, Christopher L. Dembia, Matthew S. DeMers, Denny D.
  Delp, Jennifer L. Hicks and Scott L. Delp, "Full-body musculoskeletal
  model for muscle-driven simulation of human gait", *IEEE Transactions
  on Biomedical Engineering* 63(10):2068–2079, 2016.
  <https://doi.org/10.1109/TBME.2016.2586891>. The legs' 40 muscles: paths,
  wrapping surfaces and forces (OpenSim model `Rajagopal2016.osim`), and
  the lumbar joint's place behind the trunk's middle, where the abdomen
  and chest turn. `src/sim/muscle_data.c`, `src/sim/skeleton.h`.
- Edith M. Arnold, Samuel R. Ward, Richard L. Lieber and Scott L. Delp,
  "A model of the lower limb for analysis of human movement", *Annals of
  Biomedical Engineering* 38(2):269–279, 2010.
  <https://doi.org/10.1007/s10439-009-9852-5>. The 61 N/cm² specific
  tension behind the legs' forces, which the table halves.
  `src/sim/muscle_data.c`.
- Katherine R. S. Holzbaur, Wendy M. Murray and Scott L. Delp, "A model
  of the upper extremity for simulating musculoskeletal surgery and
  analyzing neuromuscular control", *Annals of Biomedical Engineering*
  33(6):829–840, 2005. <https://doi.org/10.1007/s10439-005-3320-7>. The
  shoulder's, arm's and forearm's muscles and the extrinsic hand muscles,
  with their wrapping surfaces. `src/sim/muscle_data.c`.
- Ajay Seth, Meilin Dong, Ricardo Matias and Scott Delp, "Muscle
  contributions to upper-extremity movement and work from a
  musculoskeletal model of the human shoulder", *Frontiers in
  Neurorobotics* 13:90, 2019. <https://doi.org/10.3389/fnbot.2019.00090>.
  The muscles between the trunk and the shoulder girdle: trapezius,
  serratus anterior, rhomboids, levator scapulae, pectoralis minor.
  `src/sim/muscle_data.c`.
- Anita N. Vasavada, Siping Li and Scott L. Delp, "Influence of muscle
  morphometry and moment arms on the moment-generating capacity of human
  neck muscles", *Spine* 23(4):412–422, 1998.
  <https://doi.org/10.1097/00007632-199802150-00002>; and Jonathan D.
  Mortensen, Anita N. Vasavada and Andrew S. Merryweather, "The inclusion
  of hyoid muscles improve moment generating capacity and dynamic
  simulations in musculoskeletal models of the head and neck", *PLOS ONE*
  13(6):e0199912, 2018. <https://doi.org/10.1371/journal.pone.0199912>.
  The neck's muscles. `src/sim/muscle_data.c`.
- Miguel Christophy, Nur Adila Faruk Senan, Jeffrey C. Lotz and Oliver M.
  O'Reilly, "A musculoskeletal model for the lumbar spine", *Biomechanics
  and Modeling in Mechanobiology* 11(1–2):19–34, 2012.
  <https://doi.org/10.1007/s10237-011-0290-6>, as carried by Vittorio
  Caggiano, Huawei Wang, Guillaume Durandau, Massimo Sartori and Vikash
  Kumar, "MyoSuite: A contact-rich simulation suite for musculoskeletal
  motor control", *Proceedings of The 4th Annual Learning for Dynamics and
  Control Conference*, PMLR 168:492–507, 2022.
  <https://proceedings.mlr.press/v168/caggiano22a.html> (MyoTorso, Apache
  License 2.0). The trunk's muscles: rectus abdominis, the obliques,
  erector spinae, multifidus and quadratus lumborum; the last three
  retargeted by `tools/muscle_trunk.py`. `src/sim/muscle_data.c`.
- Michael de Zee, Lone Hansen, Christian Wong, John Rasmussen and Erik B.
  Simonsen, "A generic detailed rigid-body lumbar spine model", *Journal
  of Biomechanics* 40(6):1219–1227, 2007.
  <https://doi.org/10.1016/j.jbiomech.2006.05.030>. The trunk's strongest
  extension moment, about 240 N m at the lumbar spine, which the muscles'
  test holds ours near. `tests/test_muscle.c`.
- Christopher C. Peck, Gordon E. J. Langenbach and Alan G. Hannam,
  "Dynamic simulation of muscle and articular properties during human
  wide jaw opening", *Archives of Oral Biology* 45(11):963–982, 2000.
  <https://doi.org/10.1016/S0003-9969(00)00071-6>, through the jaw model
  of John E. Lloyd, Ian Stavness and Sidney Fels, "ArtiSynth: A fast
  interactive biomechanical modeling toolkit combining multibody and
  finite element simulation", in *Soft Tissue Biomechanical Modeling for
  Computer Assisted Surgery*, Springer, 355–394, 2012.
  <https://doi.org/10.1007/8415_2012_126> (ArtiSynth Models, BSD
  licence). The jaw's muscles and their forces. `src/sim/muscle_data.c`.
- Friedl De Groote, Allison L. Kinney, Anil V. Rao and Benjamin J.
  Fregly, "Evaluation of direct collocation optimal control problem
  formulations for solving the muscle redundancy problem", *Annals of
  Biomedical Engineering* 44(10):2922–2936, 2016.
  <https://doi.org/10.1007/s10439-016-1591-9>. The smooth active
  force-length, force-velocity and passive force-length curves, and a
  top shortening speed of ten optimal lengths a second.
  `src/sim/muscle.c`.
- Darryl G. Thelen, "Adjustment of muscle mechanics model parameters to
  simulate dynamic contractions in older adults", *Journal of
  Biomechanical Engineering* 125(1):70–77, 2003.
  <https://doi.org/10.1115/1.1531112>. Activation dynamics with 10 ms
  activation and 40 ms deactivation time constants that depend on the
  activation. `src/sim/muscle.c`.
- MuJoCo documentation, "Modeling: Muscles".
  <https://mujoco.readthedocs.io/en/stable/modeling.html#muscles>.
  Fitting each muscle's optimal fibre and tendon slack lengths so that its
  fibres span 0.75 to 1.05 of optimal over the joints' ranges, from
  geometry alone. `src/sim/muscle.c`.
- Ian Janssen, Steven B. Heymsfield, ZiMian Wang and Robert Ross,
  "Skeletal muscle mass and distribution in 468 men and women aged
  18–88 yr", *Journal of Applied Physiology* 89(1):81–88, 2000.
  <https://doi.org/10.1152/jappl.2000.89.1.81>. Skeletal muscle as 38% of
  an adult man's mass, which the muscles' masses share.
  `src/sim/muscle.c`.
- Ting Xia and Laura A. Frey Law, "A theoretical approach for modeling
  peripheral muscle fatigue and recovery", *Journal of Biomechanics*
  41(14):3046–3052, 2008. <https://doi.org/10.1016/j.jbiomech.2008.07.013>.
  The three-compartment fatigue model (active, fatigued and resting motor
  units) and its recruitment controller. `src/sim/muscle.c`.
- Laura A. Frey-Law, John M. Looft and Jesse Heitsman, "A
  three-compartment muscle fatigue model accurately predicts
  joint-specific maximum endurance times for sustained isometric tasks",
  *Journal of Biomechanics* 45(10):1803–1808, 2012.
  <https://doi.org/10.1016/j.jbiomech.2012.04.018>. The fatigue and
  recovery rates of the ankle, knee, trunk, shoulder, elbow and hand.
  `src/sim/muscle.c`.
- Brian R. Umberger, Karin G. M. Gerritsen and Philip E. Martin, "A model
  of human muscle energy expenditure", *Computer Methods in Biomechanics
  and Biomedical Engineering* 6(2):99–111, 2003.
  <https://doi.org/10.1080/1025584031000091678>. Activation and
  maintenance heat, shortening and lengthening heat and mechanical work
  by fibre type, and the specific tension and density for a muscle's
  mass. `src/sim/muscle.c`.
- M. A. Johnson, J. Polgar, D. Weightman and D. Appleton, "Data on the
  distribution of fibre types in thirty-six human muscles: an autopsy
  study", *Journal of the Neurological Sciences* 18(1):111–129, 1973.
  <https://doi.org/10.1016/0022-510X(73)90023-3>. Each muscle's share of
  slow-twitch fibres. `src/sim/muscle_data.c`.
- Verne T. Inman, J. B. deC. M. Saunders and LeRoy C. Abbott,
  "Observations on the function of the shoulder joint", *Journal of Bone
  and Joint Surgery* 26(1):1–30, 1944, reprinted in *Clinical
  Orthopaedics and Related Research* 330:3–12, 1996.
  <https://doi.org/10.1097/00003086-199609000-00002>. The scapulohumeral
  rhythm: the girdle takes about one part in three of the arm's
  elevation past the first 30 degrees. `src/game/limp.c`.
- Timothy J. Walilko, David C. Viano and Cynthia A. Bir, "Biomechanics of
  the head for Olympic boxer punches to the face", *British Journal of
  Sports Medicine* 39(10):710–719, 2005.
  <https://doi.org/10.1136/bjsm.2004.014126>. A punch's effective mass
  and speed, for the impulse a blow gives the body it lands on.
  `src/game/combat.c`.
- Dennis E. Anderson, Michael L. Madigan and Maury A. Nussbaum, "Maximum
  voluntary joint torque as a function of joint angle and angular
  velocity: model development and application to the lower limb",
  *Journal of Biomechanics* 40(14):3105–3113, 2007.
  <https://doi.org/10.1016/j.jbiomech.2007.03.022>. The hip's, knee's and
  ankle's measured strength the muscles are checked against.
  `tests/test_muscle.c`.

### Rendering: occlusion culling

- Tommaso Checchi, "The Advanced Cave Culling Algorithm", parts 1 and 2,
  blog posts, 2014. <https://tomcc.github.io/2014/08/31/visibility-1.html>,
  <https://tomcc.github.io/2014/08/31/visibility-2.html>. The 15 bits per
  section saying which pairs of its faces connect through cells that are
  not opaque, found by flood fill, and the breadth-first search from the
  camera's section that crosses only connected faces, in the view, and
  never back toward the camera. `src/render/occlusion.c`.

### Sound: the ambisonic bus

- Michael A. Gerzon, "Periphony: with-height sound reproduction",
  *Journal of the Audio Engineering Society* 21(1):2–10, 1973.
  <https://www.aes.org/e-lib/browse.cfm?elib=2012>. Encoding every
  source into spherical harmonics once and decoding the sum to whatever
  the listener has. `src/audio/ambi.c`.
- Franz Zotter and Matthias Frank, *Ambisonics: A Practical 3D Audio
  Theory for Recording, Studio Production, Sound Reinforcement, and
  Virtual Reality*, Springer Topics in Signal Processing 19, 2019.
  <https://doi.org/10.1007/978-3-030-17207-7>. The SN3D real harmonics
  in closed form and the max-rE weights. `src/audio/ambi.c`.
- Christian Nachbar, Franz Zotter, Etienne Deleflie and Alois Sontacchi,
  "AmbiX – a suggested Ambisonics format", *Ambisonics Symposium*,
  Lexington, 2011. <https://iem.kug.ac.at/fileadmin/media/iem/projects/2011/ambisonics11_nachbar_zotter_sontacchi_deleflie.pdf>.
  The channel order (ACN) and normalisation (SN3D) of the bus and the
  AmbiX files `--sound-render` writes. `src/audio/ambi.c`.
- V. I. Lebedev, "Quadratures on a sphere", *USSR Computational
  Mathematics and Mathematical Physics* 16(2):10–24, 1976.
  <https://doi.org/10.1016/0041-5553(76)90100-2>. The 26-point rule,
  exact to degree 7, that the decoders sample the sphere with.
  `src/audio/ambi.c`.
- C. Phillip Brown and Richard O. Duda, "A structural model for binaural
  sound synthesis", *IEEE Transactions on Speech and Audio Processing*
  6(5):476–488, 1998. <https://doi.org/10.1109/89.709673>. The whole head
  model: the head-shadow filter, the interaural delay round a sphere, the
  shoulder echo and the five pinna echoes with their constants.
  `src/audio/hrtf.c`.
- Markus Zaunschirm, Christian Schörkhuber and Robert Höldrich,
  "Binaural rendering of Ambisonic signals by head-related impulse
  response time alignment and a diffuseness constraint", *Journal of the
  Acoustical Society of America* 143(6):3616–3627, 2018.
  <https://doi.org/10.1121/1.5040489>. Time alignment: above about
  1 kHz every virtual loudspeaker's ears share one delay, so the
  binaural decoder's sum keeps the head model's tone instead of
  comb-filtering it. `src/audio/hrtf.c`, `src/audio/ambi_decode.c`.
- Siegfried H. Linkwitz, "Active crossover networks for noncoincident
  drivers", *Journal of the Audio Engineering Society* 24(1):2–8, 1976.
  The 4th-order crossover whose halves sum to an allpass: it splits each
  ear of the binaural decoder between its own delay and the common one,
  without blurring the time difference between the ears below it.
  `src/audio/hrtf.c`.
- George F. Kuhn, "Model for the interaural time differences in the
  azimuthal plane", *Journal of the Acoustical Society of America*
  62(1):157–167, 1977. <https://doi.org/10.1121/1.381498>. The
  low-frequency ITD running longer than the high-frequency one, which the
  head-model test allows for. `tests/test_ambi.c`.
- Franz Zotter and Matthias Frank, "All-round ambisonic panning and
  decoding", *Journal of the Audio Engineering Society* 60(10):807–820,
  2012. <https://www.aes.org/e-lib/browse.cfm?elib=16554>. AllRAD:
  decoding to a virtual sphere of speakers, then panning each onto the
  real layout, with imaginary speakers filling its gaps.
  `src/audio/ambi_decode.c`.
- Ville Pulkki, "Virtual sound source positioning using vector base
  amplitude panning", *Journal of the Audio Engineering Society*
  45(6):456–466, 1997. <https://www.aes.org/e-lib/browse.cfm?elib=7853>.
  VBAP, which pans the virtual speakers onto the 5.1 and 7.1 layouts.
  `src/audio/ambi_decode.c`.
- ITU-R, Recommendation BS.775-4, "Multichannel stereophonic sound
  system with and without accompanying picture", 2022.
  <https://www.itu.int/rec/R-REC-BS.775>. The speaker angles of the
  stereo, 5.1 and 7.1 layouts. `src/audio/ambi_decode.c`.
- ITU-R, Recommendation BS.1770-5, "Algorithms to measure audio
  programme loudness and true-peak audio level", 2023.
  <https://www.itu.int/rec/R-REC-BS.1770>. K-weighting, the 400 ms
  blocks and the absolute and relative gates that level every sound
  family and that `--sound-render` reports. `src/audio/loudness.c`.
- EBU, Tech 3341, "Loudness metering: 'EBU mode' metering to supplement
  EBU R 128 loudness normalisation", version 4.0, 2023.
  <https://tech.ebu.ch/publications/tech3341>. The test signal the
  loudness test reads -23 LUFS from. `tests/test_ambi.c`.
