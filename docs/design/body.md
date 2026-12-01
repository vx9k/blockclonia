# The body: postures and a simulated musculoskeletal system

How the player's body takes up and moves between real postures (#123),
and how it later becomes a physical body of bones, joints and muscles
driven by simulated nerves (#132). The two issues share one model: the
postures of #123 are what the player *tries* to do, and the simulation
of #132 decides what the body *can* do with the muscles and nerves it
has left. Part of the medical overhaul ([health.md](health.md), #122).
Decided with the maintainer on 2026-11-23 (both issues) and planned as
one series on 2026-11-30.

## Why

The circulation (#122) pools blood under gravity, so posture changes
what the body feels: a head rush on standing up, lying down helping in
shock, fainting after standing still too long. Today the only input is
one `crouched` flag in `health_env`, and the only postures are standing,
an instant crouch, and lying on the front when out cold or dead. A body
coming round sits up after a fixed `SIT_S` timer, and its first-person
camera sags into the ground (`camera_sag`) inside the lying avatar.

Neither issue can be built alone without rework. #123's postures done as
canned animation would be replaced by #132's tracking controller, and
#132's controller needs #123's postures as targets. So the series fixes
the shared parts first: one posture state, one set of joint-angle
targets keyed by anatomical degree of freedom, and one posture input to
the health model.

## Goals

- **Real postures**: standing, a crouch with real kinetics, kneeling,
  sitting (on the ground and on an edge), crawling on hands and knees,
  crawling prone, and lying on the back, the front and either side.
- **Transitions that take real time and effort**, at durations from
  published measurements, and that cost energy in the metabolic model.
- **Posture drives the circulation** through continuous heights (the
  head and the legs relative to the heart), not flags.
- **An unconscious body falls into a posture** and can be rolled into
  the recovery position by another player.
- **Later, a physical body**: Featherstone's articulated-body algorithm,
  Hill-type muscles and simulated motor pathways, from which posturing,
  seizures and death emerge (#132 §§1–6), with every posture above as
  the voluntary target its muscles track.
- **The player's own body is always drawn** in the third-person views,
  bleeding or not (the vanishing-body bug, below).

## Non-goals

- No canned "injured" animations. Before #132 a damaged body moves at
  reduced speed; after it, what the muscles can do decides.
- No HUD posture labels; the view and the inner voice say it.
- Animals and remote players first get the same postures, animated.
  The physical body is the player's first (#132 Scope).

---

## 1. One posture model

### 1.1 State

A new headless module, `src/sim/posture.c`, owns the posture of every
body that has one (the player now, remote players and animals later).
It runs on the main thread in the fixed 60 Hz physics step, is
deterministic, and is saved with the player.

```
posture_kind   STAND, CROUCH, KNEEL, SIT, SIT_EDGE, CRAWL, PRONE,
               LIE_BACK, LIE_FRONT, LIE_SIDE_L, LIE_SIDE_R
posture        { kind, from, t (s into the transition), dur (s),
                 depth (0..1, the crouch only), facing (yaw of the body,
                 separate from the look once the body is down) }
```

- **Kinds are what the body is doing, not how it is drawn.** Each has a
  joint-angle target (§1.3), a collision shape and eye position (§1.4),
  a movement rule (§1.5) and a circulation input (§2).
- **A transition** moves from one kind to the next over `dur` seconds.
  Only neighbouring kinds connect, in a graph that follows how a body
  actually gets up and down (§1.2). A request to go further is a path
  through the graph, done step by step.
- The crouch is continuous: `depth` eases at a rate bounded by the
  legs' real descent and rise speeds, rather than switching. Sneaking is
  walking while crouched.

### 1.2 The transition graph

```
STAND ── CROUCH ── KNEEL ── CRAWL ── PRONE ── LIE_FRONT
  │        │         │                            │
SIT_EDGE  SIT ───────┘                       LIE_SIDE_L/R
                                                  │
                                              LIE_BACK
```

- As built in P3 (`posture.c`): STAND goes down to SIT or KNEEL, KNEEL
  to SIT or CRAWL, CRAWL to PRONE and down onto either side, PRONE to
  LIE_FRONT; SIT still lies straight back onto LIE_BACK, and the four
  lying kinds form a ring that Alt + A / D rolls around. CROUCH stays a
  continuous depth on STAND rather than a node. A move goes the quickest
  way through the graph (Dijkstra over the edge durations), so lying on
  the back gets up through sitting and the front and sides through the
  hands and knees. X steps STAND → KNEEL → CRAWL → PRONE → LIE_FRONT
  (and SIT → LIE_BACK); Space takes one step up the quickest way.
- Lying down goes through kneeling and the hands; getting up reverses
  it: roll to the side, push up onto the hands, kneel, stand. This is
  the staged getting-up #132 §3.6 asks for, and each step can fail once
  muscles exist.
- Every edge has a duration for a healthy rested adult, drawn per body
  within a population range (as #122 does for the heart), and scaled by
  the body's state: slower with fatigue, pain in a loaded part, low
  blood pressure, cold, drugs. Starting points, to be pinned to sources
  before code (§8):
  - stand to sit and back: about 1.5–2.5 s each way;
  - crouch to full depth: about 0.6–1.0 s; back up a little faster;
  - floor to standing through kneeling: about 3–5 s;
  - rolling over while lying: about 1–2 s.
- **Falling** skips the graph: losing consciousness, a hard hit or a
  failed step drops the body straight to a lying kind (§3).

### 1.3 Joint-angle targets keyed by anatomy

Each posture's shape is a table of joint angles by **anatomical degree
of freedom** (hip flexion, knee flexion, trunk flexion, shoulder
abduction ...), not by avatar bone. Today's 21-bone avatar reads the
DOFs it has and ignores the rest; #132's refined skeleton reads all of
them; its tracking controller uses the same table as the target. The
angles come from published measurements of each posture (sitting and
kneeling joint angles, crawling kinematics), cited in `CREDITS.md`.

During a transition the target is interpolated between the two
postures' tables along a published phase profile (sit-to-stand has a
flexion-momentum phase before the rise; it is not a straight blend).
The animation and, later, the muscles both follow that profile.

### 1.4 Collision and eyes

- The physics body stays an upright AABB for STAND, CROUCH (its height
  shrinks with depth) and SIT. Crawling and lying bodies are long, so
  they get a low box (0.92 m for CRAWL, 0.65 m for PRONE on the
  forearms, 0.35 m for the lying kinds, all under one block) plus head
  and feet probes 0.6 m along `facing`: the body can't
  crawl or lie into a gap shorter than itself, and it can't stand up
  where the headroom is lower than its standing height.
- The eye position comes from the posed head (`avatar_pose.eyes`), not
  a fixed offset. This replaces `camera_sag` and puts the first-person
  camera where the head is when lying, which fixes waking up inside the
  lying avatar (2026-11-29 playtest).

### 1.5 Movement

- Speeds per kind, about: crouch-walk 1.3 m/s (today's sneak); crawl on
  hands and knees 0.5–0.8 m/s; prone crawl 0.2–0.4 m/s; none while
  sitting or lying except rolling. Pinned to sources before code.
- No jumping, sprinting or climbing below CROUCH. A crawling body steps
  up a slab-height ledge, not a full block.
- Swimming forces a lying, face-down kind, as today's health code
  already assumes.

## 2. Posture and the circulation

`health_env.crouched` is replaced by a posture input:

```
health_posture { h_head, h_legs, h_splanch (m above the heart),
                 legs_folded (0..1), still_s (s standing without moving) }
```

- `posture.c` fills it from the posed body: the head's, the legs' and
  the gut's heights above the heart. Lying flat gives zeros; legs up on
  a block gives a positive `h_legs` (the passive leg raise, which moves
  about 300 mL toward the heart). `health.c` uses the numbers directly
  where it now picks one of three fixed sets by flag.
- **Head rush**: standing up is a fast change in `h_legs` and
  `h_head`, so the initial orthostatic drop comes from the circulation
  already in place. Worse when dehydrated, after blood loss, or on
  vasodilators, without a rule saying so.
- **Standing still**: `still_s` turns off the calf muscle pump, as
  walking now turns it on, so long motionless standing (worse in heat)
  pools blood in the legs until the body faints.
- The coming-round logic (`h->down`, `SIT_S`) moves out of `health.c`:
  health says when the body can try to get up, and the posture graph
  does the getting up.

## 3. Falling down and being moved

- When the body loses consciousness standing, it **falls** to
  LIE_FRONT or LIE_BACK, depending on its lean (forward momentum and
  pitch) and a seeded draw, with LIE_SIDE when it falls against
  something. Before #132 this is an animated fall with a fixed profile.
  From #132 slice R2 on, the ragdoll falls and the posture is read off
  where it lands.
- **The airway follows posture** (#132 §7.2): an unconscious body on
  its back obstructs at real odds; on its side it stays clear; face
  down in water it drowns. `health_env.airway` takes this input.
- **The recovery position**: another player rolls an unconscious body
  onto its side (multiplayer, a held action). Alone, a waking body can
  roll itself onto its side before it can sit.
- A body lying still on a limb for a long time is the input for crush
  injury later (#132 §7.4); the posture records it from the start.

## 4. Controls

Decided 2026-11-30:

| Key | Action |
|---|---|
| Left Shift (hold) | Crouch, with real kinetics; walking while crouched is sneaking |
| C | Sit down where you stand (on an edge: legs over it), or stand up |
| X | One step down the graph: kneel, hands and knees, prone |
| Space (not standing) | One step up the graph, ending standing |
| Alt + A / D (lying) | Roll onto a side, then over |

The controls screen (`controls_screen` in `menu.c`), the README table
and the HUD hints change with them. Keys are rebindable once the
game-modes series lands rebinding.

## 5. Drawing the body

- `avatar_build` takes the posture state and the joint-angle target
  instead of its `dead` flag, for the player and for remote players
  (posture goes into the player state message, a `NET_PROTOCOL` bump).
- **The entity budget bug**, fixed in the first slice. Bleeding fills
  the frame's 2048 entity slots (`RENDER_MAX_ENTS`) with stains before
  the figures are added: `add_blood` takes up to `4 * max_stains` boxes,
  and `add_self_whole`, `add_figures`, `add_mobs` and `add_tracers` then
  find no room and silently draw nothing. A body that bleeds out and
  collapses into the behind camera vanishes. Figures, mobs and tracers
  go in first, and blood gets what is left, nearest stains first. A
  second, smaller cause: the body is hidden while the camera's arm is
  shorter than 0.6 m, which a lying body against a wall hits often.
  From the lying postures on, the hide distance is measured from the
  camera to the posed head, not along the arm. Both get a test.

## 6. The physical body (#132)

The physical body follows #132 as written; this page only fixes how it
joins the postures:

- **The skeleton is data**: bones, parents, rest offsets, joint types
  and limits, and which anatomical DOFs each joint carries. Slice R1
  refines it (three-part spine, jaw, scapulae, pronation, wrist and
  hand rays, toes) and the avatar draws from it. The four fingers are
  one ray, as the box hand has one finger box; posturing curls them
  together. Height stays 1.75 m for every body, so the figure, the eyes
  and collision stay as they are; the mass (60–90 kg, drawn per body
  with the rest of its constitution) scales every segment's mass and
  inertia.
- **The posture tables of §1.3 are the tracking controller's target**.
  #132's motor pathways drive the muscles toward them while the player
  is in control, and the involuntary drive takes over when control is
  lost (#132 §1.5).
- **The posture graph stays the player's intent.** With muscles, a
  transition can fail (legs that don't answer fold at the knees and
  hips) and the posture stays where the body ended up.
- **Cost**: one body's ABA, contacts and muscles are measured against
  the Intel ADL-N baseline in slice R2. The budget is 1.0 ms per 60 Hz
  tick at 1 kHz internal sub-steps, leaving room for the muscles and
  contacts. If R2 can't meet it, sub-steps drop toward 480 Hz with
  implicit passive stiffness before anything else is cut.

## 7. Order

Each slice is one pull request, playable, and playtested before the
next (as #122's slices are).

| Slice | Issue | Contents |
|---|---|---|
| P1 | #123 | `posture.c` state and graph; the crouch with real kinetics; sitting on the ground; the `health_posture` input replacing `crouched`; avatar poses from the angle tables; **the entity-budget fix** |
| P2 | #123 | Lying on the back, front and sides; falling down when out cold; coming round through the graph (replaces `SIT_S`); eyes from the posed head (replaces `camera_sag`); airway by posture; standing still and the muscle pump |
| P3 | #123 | Kneeling, crawling on hands and knees and prone; the low collision boxes and probes; staged getting up |
| P4 | #123 | Sitting on an edge; posture in multiplayer (the save already keeps it, since P1) |
| N1 | #132 | NPCs as test dummies: a player's body and the whole health model with no one at the keys; `--npcs`, `/npc` at the crosshair; saved with the world; stepped by the host. Their multiplayer sync, the K menu on them and their blood are N1b |
| N1b | #132 | NPCs sent to clients in snapshots and drawn there; the K debug menu works on the nearest NPC within 5 m; bleeding NPCs leave blood like the player |
| R1 | #132 | The skeleton as data (`skeleton.c`): 28 bones with a three-part spine, jaw, shoulder girdles, pronation, a two-way wrist, the fingers as one ray with knuckle and middle joints, a thumb and toes; joint types, axes and AAOS ranges; de Leva masses and inertias scaled to each body's own mass. The avatar draws from it, and every posture and gait is held within the ranges |
| R2 | #132 | Featherstone ABA passive ragdoll: falls, primary flaccidity at death, voxel contacts, impact impulses; collapse camera follows its head; cost measured (0.39 ms a tick at 960 Hz on an i3-N305, `src/sim/ragdoll.c`, `src/game/limp.c`) |
| H1 | #123 | Handling another body, on the R2 ragdoll: dragging by one or both wrists or ankles, the rescue drag under the armpits, carrying over the shoulders, and rolling it into the recovery position (replaces P4b). It costs the rescuer effort (watts, heart rate, fatigue), can hurt the body moved (scrapes, head bumps, wrenched joints, a spine injury made worse), and depends on the ground and the load; synced in multiplayer |
| R3 | #132 | Hill-type muscles, activation, fatigue and energy; voluntary tracking of the postures and gait at today's responsiveness |
| R4 | #132 | Moving with an impaired body (#132 §3.6) |
| R5+ | #132 | Motor pathways and emergent posturing, seizures, toxic and metabolic states, feedback, dying and death, sounds: #132 §13 slices 4–9 |

The F5 camera (#132 slice 1) is already in.

## 8. How it is checked

- **P slices**: transition durations per edge within their source
  ranges; the graph refuses illegal jumps and finds the staged path
  up; collision refuses standing under a low ceiling and lying in a
  short gap; the circulation's head-rush dip on standing within
  published initial orthostatic hypotension data (about a 40/20 mmHg
  nadir 5–15 s after standing in healthy adults); a passive leg raise
  raising stroke volume; long still standing in heat ending in a faint
  at realistic times; replay is exact; the entity-budget test (a full
  stain buffer still leaves the figure all its boxes).
- **Visual**: every posture through a new `--pose <kind>` option with
  `--camera back|front` and `--frames`/`--screenshot`; GIFs for the
  transitions.
- **R slices**: as #132 §12.

## 9. Research to credit

Each source gets its `CREDITS.md` entry in the pull request that uses
it. Candidates for the posture slices, besides those #132 §14 lists:

- W. Wieling, C. T. P. Krediet, N. van Dijk, M. Linzer, M. E. Tschakovsky,
  "Initial orthostatic hypotension: review of a forgotten condition",
  *Clinical Science* 112(3), 2007 (the head-rush dip on standing).
- X. Monnet, J.-L. Teboul, "Passive leg raising", *Intensive Care
  Medicine* 34(4), 2008 (how much blood the legs give back).
- W. T. Dempster, *Space requirements of the seated operator*, WADC
  Technical Report 55-159, 1955, and R. Drillis, R. Contini, *Body
  segment parameters*, 1966 (segment proportions, already used by the
  avatar).

Sources for transition durations, posture joint angles and crawling
kinematics are pinned in the P1 to P3 pull requests before their
numbers go into code.
