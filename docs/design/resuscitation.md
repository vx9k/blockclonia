# Resuscitation

Saving a heart that has stopped, your own or another player's, as a
game of its own: a defibrillator with real modes and an energy dial, a
chest-compression device, drugs with a dosage guide, and a body that
remembers every code. Part of the medical overhaul ([health.md](health.md),
issue #122), and its first-aid batch 3. Decided with the maintainer on
2026-11-29.

## Why

Since #148 the brain decides death, so a heart that stops is no longer
a fixed 60 s countdown: there are minutes in which a rescue can work.
Today that rescue is one fully automatic AED that shocks 150 J by itself;
there is nothing for the player to do, and nothing to get right or
wrong. The maintainer wants resuscitation to be fun and genuinely
challenging to do well, playable alone as well as with others, and
never miserable.

## Goals

- **A real window.** When the heart stops you stay conscious for as long
  as your brain's oxygen lasts, not a fixed number of seconds. Running
  or straining when it happens shortens it. The screen makes it
  unmistakable.
- **Self-rescue in solo play.** The one deliberate break from realism:
  a player in arrest can still work their own defibrillator, but only
  if they wear the gear or get it on within the window. Without it the
  arrest ends in death or in holding Space to give up.
- **A defibrillator worth learning:** an AED mode, a manual mode with an
  energy dial, and synchronised cardioversion. Each choice has
  consequences in the physiology.
- **A compression device** that keeps some blood moving while you work.
- **Drugs with doses and timing** that act on the body model, and a
  dosage guide whose help scales with a setting.
- **Rescuing other players** in multiplayer with the same tools, plus
  hands-on CPR.
- **Codes leave marks:** heart muscle damage, burns and broken ribs,
  brain after-effects, and an unstable spell after the pulse returns.
  Damage stacks, so each arrest is harder to survive than the last.

## Non-goals (for now)

- **Crafting and using up supplies.** The medical bag is unlimited until
  machines, crafting and ingredients exist. Its contents and per-item
  use counts are recorded so a later batch can make them cost.
- **An implanted defibrillator** (needs surgery, a later medical tier).
  The design leaves room: an always-on device with fixed settings.
- **Pacing.** It treats slow rhythms and heart blocks, which arrive in
  stage 4. The mode list leaves a slot for it.
- **Rescuers who aren't players** (villagers, companions).

## Anti-goals

These would make it a failure even if it worked:

- **Miserable:**
  - long codes that are unwinnable whatever the player does;
  - death by dice after a clean, fast code;
  - a wall of numbers with no way to learn.
- **Trivial:** mashing one button brings you back every time.
- **Breaking the world:** pausing or slowing time, or making death
  meaningless. Solo self-rescue must still cost something real.
- **Teaching wrong medicine as right.** Doses and energies follow
  current guidelines (ERC 2021 / AHA 2020). Where the game bends
  reality, as in self-rescue, it says so in this page, not in the game.

## What exists today

- `health.c`:
  - `defib_state` (pads on, analyse, charge, clear phases) and
    `step_defib`, a fully automatic AED;
  - `health_shock()` (a fixed 150 J), with `shock_success()` falling
    with arrest minutes and cold;
  - a shock on the T wave of a beating heart starts VF;
  - pad burns accumulate.
- `TREAT_DEFIB` toggles the pads and `TREAT_SHOCK` (J) forces a shock,
  both from the health panel's buttons (`hud.c`, `BUTTONS`).
- **Adrenaline:** `catechol` (ng/mL) has β and α occupancy and a
  half-life, plus `TREAT_ADRENALINE` (an auto-injector).
- **Potassium, lactate, temperature, `organ[ORG_HEART]`, `strain`,
  `ischemia`** all exist and already shape rhythm and contractility.
- **Brain oxygen:** `brain_o2` lags brain flow with a time constant of
  8 s, and consciousness falls through `cons_low` thresholds (0.7, 0.55,
  0.4). Brain death is decided by the brain (#148).
- **Multiplayer:** every treatment acts on its sender
  (`MP_OP_TREAT` → `host_treat`), and there is no way to target
  another player.
- **No difficulty setting exists yet** (planned in the game-modes
  series).

## Approaches considered

1. **A resuscitation module beside the body model (chosen).**
   - `resus.c` owns the gear and the device logic: the vest, the
     compression device, modes, energy, charging, the drug rack, the
     guide and the help level.
   - `medbag.c` owns the bag.
   - Both act on the body only through a few calls in `health.c`
     (shock at an energy, synchronised or not; compressions; give a
     drug).
   - The health panel and a new arrest view draw it.
   - Multiplayer sends the same actions with a target player.
   - Chosen because it stays testable without a window, keeps the body
     model the single source of physiology, and runs self-rescue and
     rescuing others through the same code.
2. **Grow the AED inside `health.c`.** Rejected: the file is already
   about 3,600 lines, and modes, drugs, the guide and UI state would
   tangle with the physiology.
3. **A data-driven protocol engine** that walks tables of drugs and
   energies. Rejected as early abstraction. Its useful part, a drug
   table with doses and limits, lives inside `resus.c`.

## Decisions (2026-11-29)

- **Gear:** everything comes from spawn for now, while the system is
  new and being playtested. Scarcity arrives with crafting. Until then
  the costs below, not the gear, keep self-rescue from being free.
- **Automatic shocks:** only on Guided help. There, the vest's AED mode
  analyses and shocks by itself as a safety net. On Reference and None
  it advises and waits for a press, so a player who passes out wearing
  it must still work the panel.
- **Chance:**
  - Shock success follows the published rates. A first shock in early
    VF works roughly 70–90 % of the time.
  - A well-run code improves its odds with every shock: fast, short
    pauses, the right energies and drugs. So a clean code can't fail on
    rolls alone, and a sloppy one can.
  - The builder keeps the sequence's quality as state and documents the
    floor.
- **Marks reset on death and respawn.** A respawn is a fresh body (as
  today), so codes stack within one life and never across lives.
- **Hands-on CPR in multiplayer:**
  - the rescuer's client measures the rhythm and depth and sends a
    quality figure;
  - the host checks it is plausible (rate range, cadence, the rescuer's
    distance and fatigue) and applies it;
  - when the patient and a rescuer act on the same device at once, the
    host applies whichever arrives first.
- **Drugs** follow [drugs.md](drugs.md): one shared drug engine (routes,
  kinetics, interactions, tolerance, the chart), built with the arrest
  drugs inside this series. The five arrest drugs below are its first
  users.

## The design

### The collapse window

- **Length.** It isn't a timer. Consciousness is lost when `brain_o2`
  falls through the existing thresholds. At rest that takes about
  10–15 s after flow stops, matching witnessed VF (consciousness goes
  in 5–15 s).
  - Exertion when the heart stops shortens it: a working body arrives
    with less oxygen in the brain's blood and tissue, so running gives
    about 6–9 s.
  - Lying down doesn't help once flow is zero.
  - The builder calibrates the reserve so these ranges hold.
- **What you see and hear the moment the heart stops:**
  - the pulse indicator goes flat;
  - a red, beating vignette closes in;
  - the vest (if worn) sounds a loud alarm;
  - a line: "Your heart has stopped";
  - the remaining window shown only as the view greying, never as a
    number.
- **What you can do** is anything a conscious player can, but every
  action costs oxygen. The useful actions:
  - throw the vest on (about 3 s, slower while out of breath);
  - start the compression device;
  - set the defibrillator's mode and energy;
  - shock.

### How unconsciousness looks

This replaces today's look: the post pass (`shaders/post.frag`) closes
a perfect circle, then "You are unconscious" appears. This applies to
every loss of consciousness (a faint, a head blow, an arrest), not only
to arrests. Its depth comes from the brain model: `brain_o2`, the
consciousness level and brain damage. The screen itself tells the
player how bad it is, with no number.

- **Going out:**
  - *Senses fail in order,* as the starving brain loses them: colour
    drains (the grey-out), the picture blurs and doubles, sound muffles
    to a low hum with your own heartbeat over it, then light goes.
  - *Uneven, breathing darkness:* the dark creeps in from the edges as
    a ragged, slowly moving, noise-driven shape, not a circle. It
    pulses with each weakening beat, briefly pulls back when the body
    fights (a gasp, a shock), then wins. No two faints look alike.
  - *The body sags:* the camera tips and drops as the legs give way,
    the view tilts and the hands drop out of frame, before the dark
    takes it.
  - *Ringing silence:* sound narrows to a high ringing that fades to
    silence at the moment of blackout.
- **While out:**
  - *Body feedback* plays throughout: your own heartbeat (slow,
    racing, or none), ragged breaths, the jolt of a shock. How close
    you are can be heard.
  - *Glimpses:* near-black, with brief, blurred, dim glimpses of the
    world when the brain surfaces for a moment, and muffled fragments
    of nearby sound (a voice, water, a footstep). They grow rarer and
    fainter as brain oxygen falls.
  - *Dream fragments* come when the brain is starved deep: smeared
    colours, a remembered place, a sky.
  - *Status at the edge:* very faint words at the bottom say how deep
    it is ("drifting", "deep", "barely there") in place of "You are
    unconscious", with the give-up prompt below when dying.
- **Coming round:**
  - *Slow, blurry surfacing:* light first, smeared and doubled, then
    shapes, with colour last. Sound comes back muffled, then clear,
    and the controls answer sluggishly for a few seconds.
  - *Lying where you fell:* the camera starts low, looking at the sky
    or the dirt, and the existing "down" time gets you up with the
    view swaying.
  - *A gasp and a pain spike,* stronger after a shock or CPR.
  - *Confusion* after a long blackout, as part of the brain
    after-effects below.
- **Depth sets the look.** A brief faint is shallow and short. A head
  blow or an arrest is deep, with fewer glimpses and more dreams.
- **The arrest view** uses this same look, with the defibrillator
  panel drawn over it.
- **What makes it:**
  - the shapes, blur, doubling and greying are the post pass (renderer
    rules apply: no `discard`, Vulkan 1.2, `--validate` clean);
  - the muffling is a filter on the mix;
  - the camera sag is the camera module;
  - **new sounds** (the ringing, the gasp, dream textures) are made as
    [sound.md](sound.md) describes and are done only once the
    maintainer has listened to them. Until then those cues stay silent
    rather than reuse the placeholder recipes.

### After you pass out

Why you are out decides what you can do (decided 2026-11-30):

- **Out cold because the heart has stopped** (VF, pulseless VT, PEA,
  asystole): the arrest view, with the heart view below and the
  resuscitation panels beside it. This is the only case where the
  realism break applies.
- **Out cold with a beating heart** (a faint, hypoxia, a head blow,
  drugs, cold): watch only. The heart view shows it beating, and no
  control answers, not even the vest's keys. You wait to come round, or
  hold Space to give up when dying.

In the arrest itself:

- **Only the resuscitation panels answer:** AED, manual and
  synchronised defibrillation (mode, energy dial, charge, shock,
  disarm) and the compression device (start, stop, depth). Nothing
  else: no bandages, splints or other treatments, no medical bag, no
  inventory, no hotbar. It holds awake or out cold, from the moment the
  heart stops until a pulse returns, so a stopped heart is the whole
  game while it lasts. Drugs join these panels in step 5, the arrest
  drugs only.
- **The defibrillator panel stays usable** (the deliberate break from
  realism), shown in a dim arrest view.
- **It degrades** as the brain starves:
  - each action takes longer;
  - the panel's controls blur and drift a few pixels;
  - the ECG shows through a narrowing tunnel.

  All three scale with `brain_o2` and with how much brain has already
  died, so a long code becomes genuinely harder to run.
- **With no vest on,** nothing is operable: watch, or hold Space to
  give up.
- **Death** stays the brain's call (#148).

### The heart view

An anatomically correct heart, drawn live from the simulation, shown
whenever the heart has stopped: beside the alarm while you are still
awake, and as the centre of the arrest view once you are out. With a
beating heart it shows only when you are out cold (watch only, above).
It is hidden the rest of the time.

- **What is drawn:** a frontal cutaway with:
  - the four chambers, the septum, and walls of true relative
    thickness (the left ventricle about three times the right);
  - the four valves (tricuspid, pulmonary, mitral, aortic) with
    leaflets that open and close;
  - the great vessels (venae cavae, pulmonary trunk and arteries,
    pulmonary veins, aorta and its arch);
  - the coronary arteries on the surface;
  - the conduction system (sinus node, AV node, His bundle, bundle
    branches, Purkinje fibres) as a faint line that lights up as
    each activation passes.
- **Everything moves from the simulation, nothing is canned:**
  - *Chamber size* follows the volumes `circulation.c` integrates
    for RA, RV, LA and LV, so filling, ejection, a heart that barely
    fills (PVT) and a heart that fills and never ejects (PEA) look
    like what they are.
  - *Valves* open when blood crosses them (the flow between
    compartments) and shut when it stops.
  - *The conduction lights* follow the activation times
    `conduction.c` already keeps: a sinus beat sweeps from the sinus
    node down, complete heart block shows the atria and ventricles out
    of step, and AF sets the atria flickering.
  - *VF* is a fast, uneven shimmer across the ventricular walls, its
    size following `vf_coarse` (coarse at first, fine as it tires).
    Asystole is still.
  - *Compressions* squeeze both ventricles at the device's rate and
    depth. A shock flashes the whole conduction system white, and the
    walls jolt.
  - *Damage* tints the wall: `ischemia` as dusky blue-red, `stun` as a
    paler, slower-moving region, `scar` as fixed grey that does not
    contract.
  - *Blood colour:* oxygenated red on the left, dark venous red on the
    right, both darkening as saturation falls.
- **Readable, not a lecture:** small labels for the chambers and the
  rhythm name sit at the edge. The labels go with the Guided help level
  (step 5). On Reference and None the heart is drawn without them.
- **Out cold** it is seen through the same darkness as the rest of the
  view (the narrowing tunnel, blur and drift that grow as the brain
  starves), so it fades as the code drags on.
- **The look of the arrest is its own** (decided 2026-11-30): it does
  not use the field-kit plates from [ui.md](ui.md). It is meant to be
  frightening, so almost all of the interface is stripped away:
  - a dark, wet, organic ground of flesh and blood, with veins that
    creep in from the edges as the brain starves;
  - the heart as the only large thing on screen;
  - the controls as a few faint words in the dark (the dial's
    positions, charge, shock, compressions, depth), with no boxes,
    bevels or buttons, and a thin red ECG line at the bottom;
  - a shock flashes the screen white and jolts it.
- **The look of the arrest is its own** (decided 2026-11-30): it does
  not use the field-kit plates from [ui.md](ui.md). It is meant to be
  frightening, so almost all of the interface is stripped away:
  - a dark, wet, organic ground of flesh and blood, with veins that
    creep in from the edges as the brain starves;
  - the heart as the only large thing on screen;
  - the controls as a few faint words in the dark (the dial's
    positions, charge, shock, compressions, depth), with no boxes,
    bevels or buttons, and a thin red ECG line at the bottom;
  - a shock flashes the screen white and jolts it.
- **How it is drawn:** 2D vector shapes in the `ui` batch (quads), no
  new shader, so it costs nothing on the renderer and stays testable
  headless: the geometry is a pure function of the health state, and
  tests check that it follows the state (chamber area with volume,
  valve open and shut, conduction timing).

### The gear

All of it comes from the medical bag (below), unlimited and present
from spawn for now.

- **Defibrillator vest:**
  - worn in a body slot under clothes, or thrown on in the window;
  - monitors constantly and alarms on a shockable rhythm;
  - holds the defibrillator and the drug rack;
  - adds a little warmth and weight (slightly slower to move);
  - comes off for sleep and swimming, and never shocks in water
    (today's pad rule);
  - saved with the body.
- **Compression device:**
  - a strap-on chest unit, worn with the vest or added in the window;
  - when running it gives about 25 % of normal cardiac output, which
    slows the brain's oxygen fall and carries drugs;
  - a depth setting trades flow for injury: deeper means more flow and
    more rib fractures;
  - pauses (to shock, or when switched off) drop the flow at once.
- **Drug rack:** a sternal intraosseous port with auto-injectors. A
  drug only reaches the heart with blood flow, from compressions or a
  restored pulse, so drugs without the compression device do little.
  That is real, and it is the reason to carry both.

### Defibrillator modes

- **AED:**
  - analyses by itself, advises, charges, and shocks on a press;
  - uses an energy ladder of 150, 200, 200 J biphasic;
  - shows prompts;
  - is the safe, slower default: each analysis pauses compressions.
- **Manual:**
  - the player reads the rhythm on the ECG, sets the energy
    (50–360 J), charges (about 5 s, during compressions) and shocks;
  - faster and more flexible than the AED, and nothing stops a wrong
    shock;
  - this is the skill mode.
- **Synchronised:** the shock waits for the R wave, for VT with a
  pulse and AF. An unsynchronised shock on a beating heart can start
  VF (as today).
- **Pacing:** a reserved slot, for stage 4.

### What makes a shock work

`shock_success()` grows into a function of:

- **Energy against the patient:**
  - too low fails more often;
  - more than needed adds heart damage and burns;
  - an escalating ladder is reasonable;
  - the curve is a fit the builder makes to published first-shock and
    escalation success rates (BIPHASIC trial, Stiell et al. 2007), not
    invented numbers.
- **Time in VF and its texture:**
  - coarse VF early shocks well;
  - fine VF after several minutes shocks poorly and looks almost like
    asystole on the trace, a real trap for the eye;
  - compressions before the shock coarsen it again.
- **The pre-shock pause:** each second without compressions before the
  shock lowers the chance, so charging during compressions is a learned
  skill.
- **Chemistry:**
  - high potassium, acidosis (lactate for now), cold and a damaged
    heart all lower the chance;
  - adrenaline and amiodarone in the blood raise it for refractory VF.
- **Shocking asystole or PEA** does nothing except burn and damage the
  heart. The guide says so; on the hardest help level only the player's
  reading stands between them and it.

### Drugs

Adult doses follow the ERC 2021 guidance. Each acts through state the
body model already has, or gets in this batch.

| Drug | Dose and when | What it does in the model | Too much or wrong |
|---|---|---|---|
| Adrenaline | 1 mg every 3–5 min (after the 3rd shock in VF; at once in asystole or PEA) | Raises `catechol`, which helps coronary pressure during compressions and refractory VF | After the pulse returns: tachycardia, hypertension, re-fibrillation |
| Amiodarone | 300 mg after the 3rd shock, 150 mg after the 5th | New state: raises shock success in refractory VF and suppresses VT/VF recurrence | Slow heart and low pressure after the pulse returns |
| Lidocaine | 1–1.5 mg/kg if there is no amiodarone | Like amiodarone, weaker | Confusion, seizures past the limit |
| Calcium chloride | 10 mL of 10 % for high potassium | Shields the heart from `potassium` for a while | Useless otherwise; harmful with digitalis (later) |
| Sodium bicarbonate | 50 mmol for high potassium or a long arrest | Lowers potassium and acidosis (lactate) | Alkalosis, salt load |

Each drug has a dose, a minimum interval and a cumulative limit. The rack
logs what was given and when, and the guide reads that log.

### The dosage guide and help levels

A card in the bag that shows the arrest algorithm and drug table. How
much it helps depends on a new setting, **Resuscitation help**, until a
game-wide difficulty exists:

- **Guided:**
  - prompts the next step ("Shock advised: 150 J", "Adrenaline 1 mg due
    in 0:40");
  - warns before a wrong shock or dose;
  - AED mode by default.
- **Reference:** the card shows the algorithm and doses, with no
  prompts and no warnings.
- **None:** an empty card, and the player must know the algorithm.

### What a code costs

Damage stacks with no hard cap, so the body sets the limit:

- **Heart muscle:**
  - each shock (more at higher energy) and each minute of arrest stuns
    the myocardium, which recovers over hours, and leaves a small
    permanent scar;
  - the effects are weaker pumping, a lower top rate and more ectopic
    beats;
  - repeated codes make the next arrest more likely.
- **Burns and chest:**
  - pad burns grow with energy and shock count (today's mechanism,
    scaled by joules);
  - compressions crack ribs at a rate set by depth and minutes, and
    broken ribs hurt to breathe and carry a pneumothorax chance.
- **Brain** (all scaled by minutes of poor flow), for hours to days:
  - confusion;
  - memory gaps (the HUD briefly forgets things);
  - slower reactions;
  - weakness.
- **After the pulse returns:**
  - a spell of instability: low pressure, a raised chance of
    re-arrest, and a need to rest, keep warm and drink;
  - ignoring it risks another arrest.

### The medical bag

- A separate inventory of medical gear, unlimited for now, that uses no
  inventory slots.
- It shows in the health panel and in the arrest view, since the arrest
  is where you reach for it.
- It records use counts for a later crafting batch.
- Saved with the player.

### Rescuing another player (multiplayer)

- **Getting to the patient:** look at a player within about 2 m and
  open their resuscitation panel. You see their monitor and their gear,
  and you can put a vest or compression device on them from your bag.
- **Hands-on CPR:**
  - hold a key and press in time with a beat;
  - 100–120 per minute and good depth give up to about 25 % of output;
  - off-rhythm or shallow compressions give less;
  - the rescuer tires (the existing exertion model) and shows it.
- **The same defibrillator and drugs,** sent to the host as actions with
  a target player. The host applies them to the target's body (a new
  `MP_OP` with a target id, validated for distance and line of sight),
  and the patient's own panel stays usable as in solo play.

## Order of work

Each step is one playable pull request:

1. **The window and the vest.**
   - The new look of unconsciousness (going out, while out, coming
     round).
   - The calibrated collapse window and its warning.
   - The medical bag shell in the health panel.
   - The vest, worn or thrown on, with today's AED moved into it.
   - The arrest view after passing out, with degrading controls.
2. **The defibrillator.**
   - Manual and synchronised modes and the energy dial.
   - The new shock model: energy, coarse and fine VF, the pre-shock
     pause, chemistry.
   - Pad burns scaled by energy.
3. **The compression device and the costs.**
   - Flow and depth.
   - Ribs.
   - Myocardial stunning and scar, brain after-effects, the
     post-pulse spell.
4. **The heart view and cardiac-only control.**
   - The rule above: in arrest, only the AED, manual and compression
     panels answer, awake or out cold; a beating heart out cold is
     watch-only.
   - The live anatomical heart view, beside the panels.
5. **Drugs and the guide.**
   - The shared drug engine from [drugs.md](drugs.md): routes,
     kinetics, interactions, the chart, and picking a drug, a dose and a
     route.
   - The rack and the five arrest drugs.
   - The help-level setting.
6. **Rescuing others.**
   - Targeting another player and the new multiplayer operation.
   - Hands-on CPR with rescuer fatigue.
   - Putting gear on another player.

## Left to the builder

- The fitted curves:
  - shock success against energy, VF age and texture, pause and
    chemistry;
  - the oxygen reserve that sets the window;
  - stunning recovery;
  - rib fracture rates.

  Each fit is cited in `CREDITS.md` and tested against its source's
  numbers.
- Key bindings, the layout of the arrest view and the panel (within
  the field-kit UI rules in [ui.md](ui.md)), and the alarm sounds
  (made as [sound.md](sound.md) describes).
- The save format for the vest, device, rack log and bag (a tagged
  section, versioned).

## Credit

To be filled as each step lands:
- Perkins et al., European Resuscitation Council Guidelines 2021: Adult
  advanced life support;
- Panchal et al., 2020 American Heart Association Guidelines, Part 3:
  Adult BLS and ALS;
- Stiell et al. 2007, the BIPHASIC trial;
- the sources of the fitted curves.
