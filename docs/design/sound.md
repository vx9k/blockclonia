# Sound

This page covers how the game should sound. Each sound should read as
the real thing and be heard from where it happens, through the air,
rock and water in between. Planned 2026-11-23 and redesigned 2026-11-29
for an engine that won't need replacing (issue #110).

What is done and what is next lives in [TODO.md](../../TODO.md); this
page holds the reasoning and the detail.

## Where it stands

**Every sound in the game today is a placeholder.** The maintainer's
verdict (2026-11-23) is that they all sound artificial:

- `src/audio/sound_synth.c` builds them at start-up from textbook pieces:
  filtered noise, a few decaying sine modes, swept sines, envelopes.
  Each is recognisable as what it stands for, but none sounds like a
  recording of it.
- The engine under them is new (S0 and S1, 2026-11-29). Voices,
  baked and live, mix into a third-order AmbiX bus. The bus is decoded
  for headphones (binaural, 26 virtual speakers through a spherical-head
  ear pair, time-aligned above 1.5 kHz), for stereo, 5.1 and 7.1
  speakers, or written out as AmbiX. Levels follow BS.1770 loudness, the
  voice count and order follow `sys_plan`'s audio budget, and the mix
  sheds load under pressure. `--sound-render DIR` writes every sound in
  every scene to WAV files, and `tools/sound_ab.py` turns two renders
  into a before/after listening page.
- There are still no walls, no echo, and no sense of a cave or a field.
  Distance changes the level but never the tone (S2).
- The three loops (wind, water, fire) are still baked clips that repeat,
  with their level eased on the bus. Live generators that follow the
  world come with the sounds themselves (S3).

So:

- Don't tune, extend or copy the current synthesis recipes or the mixer.
  A new sound is made the way this page describes, or waits for it.
- Don't count "it plays and the test passes" as done for a sound. A
  sound is done when it holds up next to a recording of the real thing,
  and the maintainer has listened to it.

## Decisions (2026-11-29)

The maintainer chose these from a three-page menu, aiming to do the
sound once and never redo it:

- **Hybrid synthesis.** Short impacts (steps, hits, breaks, shots) are
  baked at start-up into banks of many variants. Anything continuous
  (wind, fire, water, rain, breathing, engines, devices, biome beds) is
  a live voice, synthesized every block from game state, so a fire grows
  with its size and wind follows the weather.
- **An ambisonic bus.** Every voice is encoded into a third-order
  ambisonic sound field (16 channels). The field is decoded once, to
  binaural for headphones, stereo or 5.1/7.1. The order drops to second
  or first on a weak machine.
- **Full propagation, with wave effects.** Occlusion, air absorption,
  delay, under water, reverb and doorway paths, as first planned, plus
  diffraction, Doppler, ground reflection and the bending of sound by
  wind and temperature over long distances.
- **Synthesis only.** No audio files ship. CC0 recordings are references
  that the synthesis is compared with and fitted to offline; only the
  fitted numbers go into C.
- **Every family**, plus ambient beds per biome, parametric voices ready
  for machines and vehicles, and the medical devices (defibrillator
  charge and shock, monitor alarms, the compression device).
- **No music, ever.** The world is the soundtrack.
- **Voice chat is a separate series**, with the multiplayer work. The
  engine leaves it an input: a voice placed in the world like any other.
- **Hearing couples back into the game:**
  - Creatures hear through the same model.
  - Loud sounds damage the player's hearing.
  - Optional subtitles show what was heard, and from where.
  - The body's own sounds follow its physiology.
- **Each step is judged on an A/B listening page**: the old sound, the
  new one and a reference recording side by side, with spectra and decay
  plots, built from `--sound-render`.
- **The budget scales with the machine** through `sys_plan`, as the rest
  of the game does.

## Rules that stay

- No audio files: every sound is synthesized, deterministic for a seed.
- The audio callback takes no locks, allocates nothing, does no I/O and
  logs nothing. The game thread talks to it only through the lock-free
  command ring.
- Start-up synthesis stays within ~100 ms on a desktop CPU. Banks are
  built on worker threads (`jobs.c`); a sound whose bank isn't ready yet
  is skipped, never waited for.
- Everything but `audio_device.c` runs headless and is unit-tested by
  mixing into a buffer.

## The engine

```
game thread ── commands ──▶ audio thread
                            ┌────────────────────────────────────────────┐
 banks (baked, workers) ──▶ │ voice: generator → propagation → encoder  │
 live parameters ─────────▶ │        (per source)  (per path)   (SH)     │──▶ ambisonic bus ──▶ decoder ──▶ device
                            │                                  ▲         │        │
                            │              reverb (FDN) ───────┘         │        └──▶ meters: hearing, subtitles
                            └────────────────────────────────────────────┘
```

**Voices.** A voice is a source with a generator and a list of paths.
- *Generators:*
  - **bank players** read a baked clip, with pitch and level varied per
    play;
  - **live generators** run a synthesis model per block. Their
    parameters (wind speed, flame size, engine RPM and load, breathing
    rate and depth) come from the game in commands and are smoothed on
    the audio thread so nothing clicks.
- *Paths:* the game posts each path's length, direction of arrival,
  per-band gains and Doppler rate. A path gets a fractional delay line
  (for delay and Doppler), a band filter (absorption, occlusion,
  diffraction, ground) and an ambisonic encoder at its direction of
  arrival.

**The graph.** One fixed processing graph sits behind every voice:
generator, paths, the reverb send and the encoder. It is laid out at
creation, with no allocation on the audio thread. It runs in blocks of
128 frames at 48 kHz, in `float`. The live models and filters vectorise
over voices, through the same AVX2 dispatch the noise uses.

**The bus and decoders.**
- *Format:* the AmbiX convention (ACN channel order, SN3D
  normalisation).
- *Decoders:*
  - **Binaural** renders the field through virtual loudspeakers. Each
    passes through the Brown–Duda structural head model (head shadow,
    interaural delay, pinna echoes, shoulder reflection), computed from
    the head's size with no measured data files.
  - **Speakers** use an AllRAD decoder for stereo, 5.1 or 7.1.

  A new output format is a new decoder, and nothing upstream changes.
- *Master section:* a limiter and soft clip as now, with loudness
  measured in LUFS so the families are levelled against each other.

**Budget.** `sys_plan` gets an audio budget:
- the voice count;
- the ambisonic order (3 down to 1);
- occlusion and reverb rays per update;
- the flood's reach;
- the reverb's line count.

`--bench` measures the mix's cost per block, and the PGO and BOLT
training sees it. When the measured load passes the budget, the quietest
voices drop first, then reverb detail, then order.

**Hardware acceleration.**
- *What there is:*
  - Sound cards no longer run effects for games; every desktop OS mixes
    in software.
  - The vendor GPU audio kits tie the game to one vendor. AMD TrueAudio
    Next does OpenCL convolution and NVIDIA VRWorks Audio does
    ray-traced acoustics. Neither runs on lavapipe, MoltenVK or the
    Intel iGPU baseline.
- *What we use:*
  - **The mix stays on the CPU, with SIMD** (AVX2 dispatch on x86_64,
    NEON on arm64). It runs every 128 frames (2.7 ms), so it can't wait
    on a GPU, and it is cheap next to the world queries.
  - **Propagation may move to Vulkan compute, if a measurement says
    so.** The occlusion and reverb rays and the air flood change only a
    few times a second, and they are the heavy part. S2 builds them on
    the CPU first. Only if they go over budget on a real machine do they
    move to a compute pass, as an optional `GPUCAP_*` bit with the CPU
    path as the fallback, like every renderer feature. The weak-iGPU
    baseline is already the rendering bottleneck, so the GPU path must
    never be the only one.

## Propagation and space

Done on the game thread, a few times a second per source, from the
voxel world. The results go to the voices as paths:

- **Occlusion.** A few rays from source to listener through the voxel
  grid. Each solid block on a ray takes level and treble away by its
  material: wood passes more than stone, while leaves, glass and water
  pass most.
- **Air absorption** after ISO 9613-1, per octave band, from the air's
  temperature, humidity and pressure (`thermo`, `atmos`). Far sounds
  lose their treble, more so in dry, cold air.
- **Delay and Doppler.** Each path is delayed at the speed of sound
  from `atmos` (about 343 m/s), so distant gunshots and thunder arrive
  late. A changing path length bends the pitch, so a passing vehicle or
  a fast projectile sounds right.
- **Openings and diffraction.** A coarse flood of the air around the
  listener finds the shortest open path to each source. A sound behind
  a wall comes from the doorway. The path's length and its bends around
  edges set its level and tone, through edge diffraction loss per band
  (UTD, after Tsingos et al.).
- **Ground.** Outdoors, a reflected path off the ground interferes with
  the direct one. The ground's surface (grass, snow, sand, rock, water)
  sets its impedance through the Delany–Bazley model.
- **Wind and temperature.** Over long distances sound bends with the
  wind and the temperature gradient. Downwind and on cold, still nights
  it carries farther, and upwind it falls into a shadow zone. This is
  applied as a per-band level change on long paths, after ISO 9613-2
  and Salomons.
- **Under water.** With the listener's head under water, everything
  passes through the water's transfer and the bone-conducted hearing of
  a submerged head. Sounds in the water carry farther, at about
  1480 m/s.
- **Reverb.** A feedback delay network, with its decay per band set by
  the space around the listener. Short rays estimate the space's volume,
  surface and mean absorption: rock reflects, leaves and snow absorb.
  Sabine and Eyring give the decay time. A cave rings, a forest barely
  does, and an open field is dry. The FDN's output is encoded into the
  bus as a diffuse field, so it surrounds the listener.

## Sounds, family by family

Each family is one pull request and goes on the A/B page:

- Every model is fitted offline to CC0 references. The reference
  library and `compare.py` sit under `build/sound-refs/`, never
  committed.
- Fits follow example-guided modal synthesis (Ren et al.) where it
  applies.
- Each sound is judged in place, through the finished propagation.

1. **Medical devices**, first so resuscitation step 2 can resume:
   - the defibrillator's charging whine, rising in pitch as the capacitor
     fills (the inverter's switching frequency), its ready tone and the
     shock's thump;
   - the monitor's beeps and alarm tones (IEC 60601-1-8 priorities);
   - the compression device.
2. **Footsteps and landings**: granular contact (PhISEM) per surface
   (gravel, sand, snow, leaves, wood, stone, metal), with weight, pace
   and shoes.
3. **Breaking, digging, placing, falling blocks**: modal synthesis
   driven by contact forces (FoleyAutomatic), with modes per material
   and size, and the debris that follows. Glass breaks as fracture plus
   falling shards, not one ring.
4. **Water**: bubbles (Minnaert resonances with rising pitch), splashes,
   pouring, streams, rain on each surface, swimming.
5. **Fire**: live. Crackle from wood cells bursting, the roar of the
   flame and embers, all following the fire's size and fuel.
6. **Wind and weather**: live. Turbulence, its whistle through edges and
   leaves (aeolian tones), and gusts coupled to the weather (#108).
   Thunder is a long, delayed path from the bolt.
7. **Body and acoustic vitals**:
   - **heart:** the heartbeat at the real heart rate, its loudness from
     stroke volume;
   - **breathing:** at the real rate and depth, wheezing and stridor
     from the airway;
   - **hurt, eating, drinking:** synthesized voice (LF glottal source
     and formants).
8. **Weapons**: the muzzle blast (a Friedlander wave), the supersonic
   crack (an N-wave), the action's mechanics and the echo from the
   terrain.
9. **Machines and vehicles**: live parametric voices (firing pulses,
   intake and exhaust resonances, gears, load), ready for the
   machines and vehicles series.
10. **Creatures.**
11. **Biome beds**: live layers for forest, desert, cave drips, shore and
    night insects. They are mixed from the weather, the time of day and
    the space, and placed as many quiet sources, not one stereo loop.
12. **Interface**, last.

## Hearing

- **Creatures** hear what the player would, through the same
  propagation, against a hearing threshold per species. A shot in a cave
  carries, and footsteps in snow don't.
- **Hearing damage.**
  - The bus meters what reaches each ear. Loud exposure causes a
    temporary threshold shift (TTS): the world goes dull, with ringing
    as a quiet live tone at the damaged frequency.
  - Repeated exposure causes a lasting loss, after ISO 1999 and NIOSH's
    exposure criteria. It goes to the health model's ears and is kept
    in the save.
  - Ear protection, when it exists, cuts the exposure.
- **Subtitles** (an optional setting): short captions for important
  sounds, with an arrow for the direction they came from and a hint of
  distance. They follow the same paths, so a sound heard through a
  doorway points at the doorway.

## Order

One pull request per step. Each is judged on its A/B page:

- **S0. Listening tool**, rebuilt for the new engine. `--sound-render
  <dir>` writes every sound, in every variant and material, as WAV
  files. It renders them dry and through fixed settings (2 m, 8 m right,
  16 m, a cave, a room, a forest, an open field at 50 m, under water),
  as binaural stereo and as a third-order AmbiX file. Each step's A/B
  page is generated from these renders. PR #121 is closed in its favour.
  Its 2026-11-23 renders remain the "before" set.
- **S1. The engine core**:
  - voices, live generators and the processing graph;
  - the ambisonic bus with the binaural and speaker decoders;
  - the LUFS levelling;
  - the `sys_plan` audio budget and its `--bench` figure;
  - an output setting for headphones, stereo or surround.

  Today's clips play through it unchanged, so this step changes where
  sounds seem to come from, not what they are.
- **S2. Space and propagation**:
  - occlusion, air absorption, delay and Doppler, under water;
  - the FDN reverb;
  - openings and diffraction;
  - ground and atmospheric effects;
  - creature hearing.
- **S3. The sounds**, family by family, in the order above.
- **S4. Ears**: hearing damage and subtitles, once the levels they rest
  on are real.

## Credit

Every paper or standard a step implements gets a full citation in
[CREDITS.md](../../CREDITS.md) (all authors, title, venue, year, link,
what was taken and which file uses it), and a short comment at the code
that implements it. Only what is implemented is credited, in the pull
request that implements it. Planned sources:

- **Engine:**
  - Gerzon 1973, "Periphony: With-Height Sound Reproduction" (JAES).
  - Zotter and Frank 2019, *Ambisonics* (Springer, open access):
    encoding, order truncation, the AllRAD decoder (Zotter and Frank
    2012, JAES).
  - Nachbar, Zotter, Deleflie and Sontacchi 2011, "AmbiX: A Suggested
    Ambisonics Format".
  - Brown and Duda 1998, "A Structural Model for Binaural Sound
    Synthesis" (IEEE TSAP).
  - Laakso, Välimäki, Karjalainen and Laine 1996, "Splitting the Unit
    Delay" (IEEE SPM): fractional delay for Doppler.
  - ITU-R BS.1770: loudness.
- **Space:**
  - ISO 9613-1:1993 (air absorption) and ISO 9613-2 (ground and
    meteorology).
  - Delany and Bazley 1970 (ground impedance).
  - Salomons 2001, *Computational Atmospheric Acoustics* (refraction).
  - Tsingos, Funkhouser, Ngan and Carlbom 2001, "Modeling Acoustics in
    Virtual Environments Using the Uniform Theory of Diffraction"
    (SIGGRAPH).
  - Jot and Chaigne 1991, and Rocchesso and Smith 1997 (feedback delay
    networks).
  - Sabine; Eyring 1930 (reverberation time).
  - Raghuvanshi and Snyder 2018, "Parametric Directional Coding for
    Precomputed Sound Propagation".
  - Schissler and Manocha 2011, GSound (path caching).
  - Francois and Garrison 1982 (absorption in water).
- **Sounds:**
  - van den Doel, Kry and Pai 2001, "FoleyAutomatic".
  - Cook 1997, PhISEM.
  - van den Doel 2005, "Physically Based Models for Liquid Sounds";
    Minnaert 1933.
  - Ren, Yeh and Lin 2013, example-guided modal synthesis.
  - Zheng and James 2010 (fracture sound).
  - Turchet, Serafin and Nordahl (footsteps).
  - Selfridge and Reiss 2018 (aeolian tones and wind).
  - Fant, Liljencrants and Lin 1985 (the LF glottal model); Anikin 2018,
    soundgen.
  - Baldan et al. 2015 (engine sound synthesis).
  - IEC 60601-1-8 (medical alarm signals).
- **Hearing:**
  - ISO 1999:2013 and NIOSH 1998 (noise-induced hearing loss).
  - ISO 226:2023 (equal-loudness contours and threshold).
