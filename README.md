<h1 align="center">hemalith</h1>

<p align="center"><b>Real physics. A body that works like one.</b></p>

<p align="center">
  <a href="https://github.com/vx9k/hemalith/actions/workflows/ci.yml"><img src="https://github.com/vx9k/hemalith/actions/workflows/ci.yml/badge.svg?branch=main" alt="CI"></a>
  <a href="https://github.com/vx9k/hemalith/releases/latest"><img src="https://img.shields.io/github/v/release/vx9k/hemalith?label=release" alt="latest release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/vx9k/hemalith" alt="license"></a>
  <img src="https://img.shields.io/badge/C11-no%20extensions-blue" alt="C11">
  <img src="https://img.shields.io/badge/Vulkan-1.0%2B-red" alt="Vulkan 1.0+">
  <img src="https://img.shields.io/badge/platforms-Linux%20%7C%20macOS-lightgrey" alt="Linux and macOS">
</p>

<p align="center">
  <img src="docs/title.jpg" alt="the title screen" width="100%">
</p>

A voxel sandbox written from scratch in C11 and Vulkan, with physics that
tries to behave like the real world, a simulated human body instead of a
health bar, encrypted multiplayer you can join across the internet by
typing an address, and a renderer tuned for low-end hardware. Every
texture and sound is generated at start-up, and all memory comes from
[mimalloc](https://github.com/microsoft/mimalloc).

<p align="center">
  <a href="#building">Building</a> ·
  <a href="#controls">Controls</a> ·
  <a href="#physics">Physics</a> ·
  <a href="#health">Health</a> ·
  <a href="#multiplayer">Multiplayer</a> ·
  <a href="#settings">Settings</a> ·
  <a href="docs/ARCHITECTURE.md">Architecture</a>
</p>

<table align="center">
  <tr>
    <td><img src="docs/day.jpg" alt="a river through grassland at mid-morning" width="100%"></td>
    <td><img src="docs/sunset.jpg" alt="the same land at sunset" width="100%"></td>
  </tr>
  <tr>
    <td align="center"><sub>Mid-morning by a river</sub></td>
    <td align="center"><sub>Sunset, lit by the sky and the sun's shadows</sub></td>
  </tr>
</table>

## What's in it

- **Infinite terrain** streamed around the player in 16×384×16 columns,
  grown from a climate: it gets colder to the north (−z) and warmer to the
  south, wetter by the sea and drier in the rain shadow behind mountains,
  and the biomes follow from temperature and rainfall: tundra, taiga,
  forest, meadow, steppe, scrub, desert, wetland, alpine meadows, bare rock
  and snow. Warped continents and coasts, eroded mountain ranges up to
  about 250 m with foothills and scree, terraced mesas in dry country,
  dunes, beaches of sand or gravel, cave tunnels and chambers that only
  seldom open onto the surface. Under the soil lie granite, basalt and
  folded beds of limestone, sandstone, shale and rock salt, banded in every
  cliff, and every ore sits in the rock it forms in: tin in granite,
  lead and zinc in limestone, gold in quartz veins. Rivers run from the
  highlands to the sea in valleys of their own, still the moment they are
  generated, and lakes fill closed basins. Thirteen kinds of tree grow
  where their climate suits them: oak, birch, maple in autumn reds and
  cherry in blossom in the temperate woods, spruce and Scots pine in the
  cold, redwoods in the wettest forests, weeping willows by the water,
  thorn trees, baobabs and umbrella pines in dry country, palms on warm
  beaches and twisted pines up the mountains. Each grows its own way, with
  limbs out from the trunk, tiers or a crown of leaves the sky shows
  through, and its own bark, cut grain and leaves, every tree tinted a
  little apart from its neighbours. A forest grows in woods of mostly one
  kind (a birch wood, an oak wood, a cherry grove), young and old,
  some with roots, moss or hanging vines, among dead snags and fallen
  trunks; they reach across chunk edges and stand as the structure physics
  would hold them. Under them grows the ground cover of each
  biome: short and tall grass, ferns in the shade, heather, dry shrubs,
  berry bushes, reeds by the water and patches of poppies, dandelions,
  cornflowers and oxeye daisies, all of it moving in the wind. It
  goes on for 2 billion blocks in every direction, as detailed at the edge
  as at spawn.

  ![mountain ranges with snow caps](docs/mountains.jpg)
- **Realistic physics** (1 block = 1 m, SI units, fixed 60 Hz step). See
  [Physics](#physics).
- **Heat and weather**: a day that lasts an hour, air temperature from
  altitude, time of day and shelter, campfires that burn fuel and heat
  their surroundings, and snow and ice that melt while still water freezes.
  See [Heat](#heat).
- **A body that works like one** (press **H**): circulation, breathing,
  metabolism, temperature and a long list of injuries, all treatable. See
  [Health](#health).
- **Tools, weapons and creatures**: axes, pickaxes, shovels, knives and
  swords in four tiers (wood, stone, copper, iron) that wear out, a rifle
  with cartridges, a furnace for smelting eight metals and alloying
  bronze, brass and steel, and boars and
  wolves that roam, flee, hunt and bite. See [Crafting](#crafting).
- **Multiplayer** for up to 8 players: host from the menu, and friends
  join by typing your address; your router's port is opened for you
  (UPnP). Every packet is encrypted (ChaCha20-Poly1305) and chat is
  end-to-end, with safety numbers to check it. Each player can roam
  anywhere. See [Multiplayer](#multiplayer).
- **Inventory and crafting** (press **Tab**): 36 slots, a hotbar, stacks
  you can split and move, and recipes grouped in categories that open and
  close (Basics, Building, Smelting & cooking, Tools, Weapons, Medical),
  each showing how many you can make now; "can make" hides the rest, and
  some need a campfire or a furnace nearby. A card under the slots tells
  what the item or recipe under the mouse is: uses left, how fast it
  breaks what, its blow, food energy, a block's density and span, or a
  recipe's ingredients against what you have. Items you drop are physical
  objects that bob, spin and roll to you when you walk past.
- **Menus** in the same style as the HUD: a title screen, your worlds
  (create, rename, delete), a Multiplayer screen, a pause menu, a
  settings screen with Video, Controls and Audio tabs, and a controls
  reference.
- **F3 debug overlay**: position, facing, the targeted block's material
  properties and temperature, frame-time graph, memory, renderer and GPU,
  physics and sound statistics.
- **Procedural sound**: footsteps, impacts and breaking per material,
  splashes, fire, wind and water ambience, all synthesized at start-up and
  mixed in 3D.
- **Animation throughout**: head bob, a landing dip, a wider view while
  sprinting, a first-person arm that sways, swings, eats and switches
  items, tumbling falling blocks, debris and splashes, and menus and HUD
  alerts that slide and fade.
- **Saves**: each world is one SQLite database holding only the columns
  you changed (RLE-compressed), your position, inventory and the time of
  day, and on a host every joined player's place and inventory. Saves
  are transactions written by a thread of their own, so a crash never
  leaves half a save and the game never waits for the disk. Autosave
  runs every 5 seconds, and anything that happens to your body is saved
  at once.

## Controls

| Key | Action |
|---|---|
| Mouse | Look (click the window to capture the cursor) |
| W A S D | Walk |
| Left Ctrl, or double-tap W | Sprint (hold, or toggle in Settings → Controls) |
| Left Shift | Crouch while held: the body bends down in about half a second (slower when weak); crouched you sneak, slower, and won't walk off edges. In fly mode: down |
| C | Sit down on the ground or stand back up (Space stands up too); at a drop, facing it, you sit on the edge with your legs over it. Both take a couple of seconds, longer when weak, and you can't walk while sitting or getting up |
| X | Go a step further down: from standing kneel, then onto your hands and knees, down onto your forearms (prone) and flat on your front; from sitting lie on your back. On your hands and knees you crawl at 0.6 m/s and prone at 0.3 m/s, under a one-block gap, but never with your head or feet into a wall. Space comes a step back up the quickest way (from the front or a side through the hands and knees, from the back through sitting); C goes all the way up |
| Alt + A / D | Lying, roll over: back → left side → front → right side, a second and a half each. The view follows the head |
| Space | Jump / swim up (in fly mode: up) |
| F | Toggle flying (creative; a spectator always flies) |
| Left click (hold) | Break the block; takes the material's hardness in seconds, less with the right tool. Strikes a creature or player in reach instead. Fires a held rifle |
| Right click | Place the held block, use the held item (fill or empty a bucket, eat food, feed a campfire). Hold with a rifle to bring it up to the cheek and aim down its iron sights: the view zooms 1.25×, and aimed shots spread far less than shots from the hip |
| Middle click | Pick the targeted block into the hand |
| 1–9 or scroll | Select a hotbar slot |
| Q / Ctrl+Q | Drop one item / the whole stack |
| Tab or I | Inventory and crafting |
| H | Health panel |
| G / J | Put the defibrillator vest on or take it off / shock now (with the panel closed only once the heart has stopped) |
| [ ] / K / Y | The vest's knob / charge / sync (in the panel, or with it closed once the heart has stopped) |
| U / Z / - = | Strap the compression device on or take it off / start or stop compressions / depth (Z and - = with the panel closed only once the heart has stopped) |
| E / R | Eat an apple / drink (standing in or facing water, or holding a water bucket) |
| B (hold) | Bear down against a closed throat (the Valsalva manoeuvre): chest pressure rises, the blood pressure dips and, on letting go, overshoots; the vagal surge that follows can stop an SVT. Fifteen seconds is the usual try |
| F2 | Screenshot (`screenshot.png`) |
| F11 | Fullscreen on or off |
| F3 | Debug overlay |
| F4 | Muscle view: every figure drawn as its muscles, green to red by the strength each has left; again for how hard each is working; again to turn it off |
| F5 | Camera: first person, behind, in front (and, with F3 on, a free camera: WASD, Space/Shift, Ctrl for speed) |
| V | Look over the other shoulder (camera behind) |
| K (with F3 on) | Debug health menu: trigger any injury, or heal; on the nearest NPC within 5 m, if there is one |
| T | Chat and commands: type a line, Enter sends it, Esc cancels. `/npc` places an NPC where you look (`/npc vfib,bleed` places one already hurt, with what `--hurt` takes), `/npc clear` removes them all |
| Esc | Close the inventory or panel; otherwise pause |
| Space (hold 5 s) | Give up while dying, instead of waiting for help |
| Enter | Respawn after death |

**Inventory screen**: left click takes, places, merges or swaps a stack;
right click takes half a stack or places one item; Shift+click moves a
stack between the hotbar and the backpack; click outside the panel to
drop what you are holding.

**Health panel**: click a body part (or 1–7, ↑/↓), then a treatment
button or its key: B bandage, S splint, D disinfect, P painkiller, A
antibiotics, C cool a burn, X reduce a dislocation, N adrenaline
injector, J shock (the AED's override, or a manual charge), M morphine,
O naloxone spray, L a drink of spirits, and G to put the defibrillator
vest on or take it off. Worn, the vest's monitor-defibrillator fills the
panel's right-hand column: its screen shows the pads' ECG, pressure,
oximetry and capnography. [ and ] turn its knob through off, monitor,
AED and the manual energies (50, 70, 100, 150, 200, 300, 360 J), or click
a label on the dial. On an energy, K charges, J shocks, Y synchronises
the shock to the R wave and Disarm dumps the charge. U straps the
compression device on (or off) and Z starts or stops it; - and = set its
depth, shown on its strip at the foot of the right-hand column. G and U
also work with the panel closed. While the heart is stopped, awake or
out cold, the devices' controls ([ ] K Y J, Z - =) work with the panel
closed too, and they are all that answer: no other treatment, no
inventory, no hotbar. Out cold they answer only slower the longer the
brain goes without oxygen. Out cold with a beating heart (a faint, a
blow to the head) nothing answers: you wait to come round. Hovering a button says what it does and what it
risks: some treatments harm when they are the wrong thing. More than 4
painkillers a day damage the liver a day later; antibiotics with no
infection upset the gut; adrenaline on a beating heart races it and can
derail the rhythm (in arrest it can turn a flat line shockable); a shock
on a beating heart can stop it. A sudden bad injury, or a wolf hunting
you, sets off an adrenaline rush (pain dulled, a little more strength,
tunnel vision) and a shaky, tired crash after it; the nearer the wolf,
and the more of them, the harder the heart pounds. Damaged organs are felt: a weak heart
caps exertion, a failing liver tires and turns the view yellow, failing
kidneys let potassium climb, a hurt brain makes the view drift.
Morphine (two in the starting kit) takes the edge off pain that a
painkiller can't, but slows breathing: six at once bring it near a
stop, more stop it, and alcohol lowers the dose that does. Naloxone
reverses it for about an hour, which can be less than the morphine
lasts. Spirits (4 apples and a glass over a fire) clean a wound when the
antiseptic runs out, or warm you up as a drink: alcohol opens the skin's
vessels, so heat leaves faster in the cold; it dulls pain, sways and
blurs the view, makes you vomit past ~2 g/L (and breathe it in if you are out
cold), and days of heavy drinking halve the painkiller the liver takes.
A sudden severe pain or a fresh rush of blood can set off a vasovagal
faint: a cold sweat, ringing ears and greying vision for a few seconds,
then the pulse and blood pressure drop together and you go down.
Crouching (Shift) as soon as you feel it keeps the head near the heart
and heads it off; once down, you come round within seconds.

**Menus**: mouse, or arrows and Enter; ←/→ change a setting; Esc goes back.

## Physics

<img align="right" width="42%" src="docs/collapse.jpg" alt="structural collapse">

- **Gravity and drag**: 9.81 m/s², quadratic air drag (terminal velocity
  ≈ 49 m/s for the player), buoyancy from real densities (a human barely
  floats, a log floats, stone sinks) and water drag.
- **Walking is limited by friction**: you can only accelerate or brake at
  μ·g, so ice (μ = 0.03) is genuinely slippery and stopping on grass takes
  about a metre. Sprinting and sneaking change the target speed, not the
  physics.
- **Materials**: every block has a density, friction, restitution,
  hardness, cantilever span, heat capacity and thermal conductivity. F3
  shows them for the block you look at.
- **Structural integrity**: every block needs a load path to the ground.
  Each material can cantilever a set number of blocks (stone 7, timber 6,
  brick 5, dirt 1, rock and ore in place 15); sand, gravel and mud only
  rest on what's directly below.
  Knock out a support and everything it held becomes falling rigid bodies.
  They tumble as they fall, bounce by their restitution, slide to a stop
  by friction, shatter if they are glass or ice, shove or pin the player,
  and re-solidify where they land. Cut a tree's trunk and the tree comes
  down.
- **Water** is a volume-conserving cellular automaton with 8 levels per
  block: it falls, spreads, levels out and never duplicates itself.
  Placing a block into water pushes the water aside instead of deleting
  it.

## Heat

- **The day** runs on the survival clock (24× real time), so a day lasts
  an hour. Daylight and the sky colour follow the sun.
- **Air temperature** follows the terrain's climate (the same field the
  biomes come from) and falls 1.1 °C per 10 m of altitude, so the snow
  line is wherever the air reaches 0 °C. It swings between day and night
  and stays near the ground's mean in enclosed spaces.
- **Blocks conduct heat** by their conductivity and heat capacity, and air
  carries it upward by convection. Only cells that differ from the
  surrounding air are simulated.
- **Campfires** (crafted from sticks and a log) burn their fuel, which you
  top up by using a log or sticks on them, heat the air around them,
  radiate onto your skin with a Stefan–Boltzmann falloff, and turn to ash
  when the fuel runs out. They enable the glass and brick recipes.
- **Lava** is held at 1100 °C: it heats the air and rock around it, its
  open surface radiates tens of kW/m² onto skin above it, wading into it
  burns through within a second or two, and leaves, planks, logs, peat
  and crude oil touching it catch fire. Water quenches it to obsidian or
  basalt and boils away as much of itself. Fire doesn't spread from block
  to block.
- **Phase changes with latent heat**: snow and ice near heat melt into
  water (snow gives less), and still surface water freezes in freezing
  air.
- **The body feels all of it**: air temperature, radiant heat, and the
  ground under your feet, through clothing that stops insulating when it
  gets wet.

## Light

- **Block light is coloured**: every cell carries four 4-bit levels,
  red, green and blue from block sources and one for the sky, flooded
  outward a level per block on worker threads and kept per 16³ section.
  A change to what lets light through or gives it off relights only the
  columns within 15 blocks of it.
- **Sources**: torches (warm, 14), oil lamps (15, steady), campfires,
  lava (deep red-orange), foxfire, a dim green fungus on the floors of
  caves more than 24 m down, and any solid hotter than about 500 °C,
  so rock that has just set from lava glows red until it cools.
- **The sky** lights everything that sees it and fades a level per block
  under cover, scaled by the daylight; block light doesn't follow the
  sun, so a lit room stays lit at night.
- **Sun and moon**: faces turned to the sun are brighter than those
  turned away, the light warms at sunrise and sunset, and at night the
  moon lights the world from opposite the sun, dim and blue, at 4% of
  noon. Bright light rolls off toward white rather than clipping.
- **The night sky**: 1,800 stars and a band of the Milky Way come out at
  dusk, twinkle, fade into the haze at the horizon, and turn about the
  pole once a day; the moon rises opposite the sun.
- **A held torch** (or any light you carry) lights what is in front of
  you, falling off with distance, and flickers like the placed one. The
  torch is a small 3D model with a glowing ember, a layered flame and
  rising sparks.
- **Fog** takes the light where you stand: dark in a cave, warm beside a
  fire, the sky's colour in the open.
- **The GPU samples it**: each section's light is one 18³ box in a 3D
  texture (4 bits a channel where the GPU can filter that format),
  filtered between cells, so light falls off smoothly across a face.
  Items, mobs and players take the light of the cell they're in.

## Health

<img align="right" width="42%" src="docs/health.png" alt="the H panel">

The player is a 75 kg adult simulated in real time: a circulation model
(blood volume, heart rate, stroke volume, vascular resistance, a
baroreflex), breathing driven by CO₂ and O₂, an oxygen store with a real
dissociation curve, core and skin temperature, water and energy balance,
and stamina as an anaerobic reserve. Slow processes (infection, healing,
thirst, hunger) run on the survival clock.

- **The HUD** shows heart rate, blood pressure and SpO₂ with a live ECG
  strip, bars for blood, water, food and stamina, the air temperature and
  whether you are wet, and alerts that slide in and fade out. Failing
  brain oxygen narrows vision; fainting blacks the screen out.
- **An inner voice** puts what the body feels into words above the
  hotbar: thoughts ("That hurts.", "I don't feel well.", "I need air!")
  and sensations ("You feel cold.", "Your fingers are going numb."). It
  speaks when a feeling sets in or worsens, again now and then while it
  lasts, with relief when a bad one clears, and cries out at a fresh
  injury. It goes quiet while you are out cold. Each line takes the colour
  of what it is about (icy blue for cold, red for pain, violet on
  opioids), the words swim when you are drunk, drugged or about to faint,
  glitch when the brain is short of oxygen, and come out garbled, worse
  the more of it is lost, after brain damage. Settings, Controls, Inner
  voice turns it off.
- **The H panel** has a body diagram and the status of each of the seven
  parts, advice for the selected one, the organs (brain, heart, lungs,
  liver, kidneys, gut), needs, lab-style numbers (Hb, lactate, cardiac
  output, blood gases), and a bedside monitor with ECG, arterial pressure,
  pleth and capnography traces.
- **Injuries come from the physics**: landings (softened by leaves, snow
  or sand), running into walls, sliding on rough ground, falling blocks by
  mass and speed, blocks pinning you down, smashing glass by hand, fire and
  cold. The body can suffer bruises, sprains, closed and open fractures,
  dislocated shoulders and elbows, venous and arterial cuts, abrasions,
  internal bleeding, concussion (with blurred and double vision while
  the confusion lasts) and bleeding inside the skull,
  pneumothorax, crush injury and crush syndrome, burns, frostbite,
  infection and sepsis.
- **Treatment uses supplies** from a starting kit and from the world:
  leaves give plant fibre and apples, planks give sticks, two fibres make
  an improvised bandage, and two sticks and a fibre make a splint. A
  defibrillator vest comes from the medical bag (G): it takes about 3
  seconds to put on, longer out of breath, and won't go on in water. Worn,
  it runs like a fully automatic AED, analysing the rhythm and shocking
  ventricular fibrillation by itself (150 J, then 200 J). Turned to
  manual, you read the trace, choose the energy, charge and shock;
  synchronised, the shock lands on the R wave, which cardioverts atrial
  fibrillation or VT without starting VF. A shock works less often on
  fine (old) fibrillation, after a long pause in compressions, with
  potassium or acidity out of range or a cold heart, and burns the skin
  more the more energy it carries.
- **The compression device** (U, from the medical bag) straps round the
  chest in about 4 seconds and, started (Z), pushes 102 times a minute.
  Each push squeezes the heart in the simulated circulation, so the flow
  is its own: about a quarter of normal output at 5 cm, a fifth at 4 cm,
  nearly a third at 6 cm, enough to keep fibrillation coarse and slow the
  brain's oxygen running out. Deeper cracks more ribs (about a third of
  chests in ten minutes at 5 cm, two in three at 6), and a broken rib can
  collapse a lung. With the vest's AED it holds still while the AED
  analyses or counts down, and after each shock the AED lets it run two
  minutes before analysing again.
- **A code costs something.** Shocks (more at higher energy) and minutes
  without flow stun the heart, which pumps weakly and tops out lower for
  hours, and leave a little scar for good. Minutes of poor brain flow
  bring confusion, gaps where the HUD forgets what it showed, slow hands
  and weak legs, healing over days. Once the pulse is back, a spell of
  low pressure follows: rest, keep warm and drink, because hard work,
  cold or thirst make another arrest likelier. All of it resets with a
  new body.
- **When the heart stops** the screen's edge beats red and says so. The
  brain's own oxygen keeps you awake for about 10 to 15 seconds at rest,
  less after hard work: time to get the vest on. Passing out is no black
  circle: the edges go dark unevenly and pulse with the heartbeat, colour
  and sound go first, and out cold the screen is near black with
  glimpses, faint dreams and a word for how deep you are. Coming round
  is slow and blurred, on the ground where you fell.
- **Vitals respond to what you do**: sprinting raises heart rate, pressure
  and breathing and spends stamina; bleeding drops pressure while the
  heart races; holding your breath under water slows the heart (the diving
  reflex) until you black out and inhale water.

You can die of blood loss, drowning, suffocation, head injury, cardiac
arrest, sepsis, dehydration, starvation, hypothermia, heatstroke, trauma
or burns.

## Crafting

<p align="center"><img src="docs/inventory.png" alt="inventory and crafting" width="70%"></p>

| Makes | From | Needs |
|---|---|---|
| 4 planks | 1 log | |
| 4 sticks | 2 planks | |
| 1 splint | 2 sticks, 1 plant fibre | |
| 1 bucket | 3 planks, 1 plant fibre | |
| 1 campfire | 4 sticks, 1 log | |
| 4 torches | 1 stick, 1 coal or charcoal | |
| 2 oil lamps | 1 glass, 1 copper ingot, 1 bucket of crude oil | |
| 1 glass | 2 sand | a burning campfire nearby |
| 1 brick | 2 dirt, 1 sand | a burning campfire nearby |
| 1 furnace | 8 stone | |
| 1 copper ingot | 1 raw copper, 1 coal | a furnace nearby |
| 1 iron ingot | 1 raw iron, 2 coal | a furnace nearby |
| 1 tin, lead, silver or gold ingot | 1 of its raw ore, 1 coal | a furnace nearby |
| 1 zinc or nickel ingot | 1 of its raw ore, 2 coal | a furnace nearby |
| 4 bronze ingots | 3 copper ingots, 1 tin ingot | a furnace nearby |
| 3 brass ingots | 2 copper ingots, 1 zinc ingot | a furnace nearby |
| 1 steel ingot | 1 iron ingot, 1 charcoal | a furnace nearby |
| 2 charcoal | 1 log | a burning campfire nearby |
| 1 quicklime | 1 limestone, 1 coal | a furnace nearby |
| 2 bricks | 1 clay | a burning campfire nearby |
| 1 pickaxe or axe | 3 of the material, 2 sticks | |
| 1 shovel | 1 of the material, 2 sticks | |
| 1 knife | 1 of the material, 1 stick | |
| 1 sword | 2 of the material, 1 stick | |
| 1 cooked meat | 1 raw meat | a burning campfire nearby |
| 2 gunpowder | 2 coal, 1 ash | |
| 4 gunpowder | 3 saltpeter, 1 charcoal, 1 sulfur | |
| 4 cartridges | 1 copper ingot, 1 gunpowder | |
| 1 rifle | 4 iron ingots, 2 planks | a furnace nearby |

**Creatures.** Boars graze on grass by day and run when hurt; killed,
they leave 2 to 3 raw meat (200 kcal each, or 350 cooked over a fire).
Wolves come out at night, at most two near you, stalking at a walk and
charging the last 8 m; their bites cut arms and legs and are dirty, so
clean them. A wolf you hurt hunts you by day too. Creatures spawn out
of sight, 24 to 44 m from a player, and are not saved. They are drawn
in hand-made pixel art at 16 texels per metre: a creature turns its head
to look at you when you come within 8 m, a boar standing alone drops
its snout to graze, and a stalking wolf carries its head low.

**Weapons.** A blow does 1 with a fist, 3 to 5 with a knife, 5 to 9
with a sword and 3 to 6 with an axe; a boar has 20, a wolf 16. A
creature or player in reach takes the blow instead of the block behind
it. The rifle fires a bullet at 400 m/s that drops under gravity, wounds
the first creature or player in its path (cuts, deep enough to bleed
hard) and stops at a block, shattering glass and ice. It uses a
cartridge a shot (1 copper ingot and 1 gunpowder make 4; 2 coal and 1
ash make 2 gunpowder) and takes 1.2 s to work the action.

Tools and blades come in four materials: planks (wooden), stone, copper
ingots and iron ingots. The right tool breaks a block 2 (wood), 4
(stone), 5 (copper) or 6.5 (iron) times faster than a bare hand: a
pickaxe for rock, ore, stone, brick and ice, an axe for wood, a shovel
for soil, sand, gravel and snow. Rock, ore and masonry yield nothing
without a pickaxe (and take three times as long by hand). Soft deposits
(coal, bauxite, sulfur, saltpeter, rock salt, graphite) give to any
pickaxe; copper, iron, tin, zinc, lead, silver and gold ore need one of
stone or better, nickel, uranium and lithium ore copper, and titanium
ore and quartz iron. Every block broken wears the tool
in hand by one use: wooden tools last 60, stone 130, copper 180 and iron
250. A bar under the slot shows what is left; a worn-out tool is gone.
The mouse wheel scrolls the crafting list while the inventory is open.

Rock, the stone the world is made of, breaks into stone blocks; coal ore
gives coal, and copper and iron ore give raw metal to smelt. A campfire
cannot reach the 1085–1540 °C copper and iron melt at; a furnace burning
the coal can. Rock in place holds together as one mass, so a cave roof
stays up when you dig into it, while a stone block you set yourself can
only hang as far as any masonry (see [Physics](#physics)).

## Game modes

Each world is made in one mode, chosen on the Create World screen:

| Mode | What it is |
|---|---|
| Survival | The whole game: the body is simulated, blocks are dug and placed from the inventory, and flying is off. |
| Creative | Fly (F), place blocks without using them up, break any block in one click with nothing dropped, and no body to feed, warm or heal: the body waits, frozen, until you switch back. |
| Hardcore | Survival with one life. Death ends it for good: the world stays open, but only to watch, as a spectator from where you fell. |
| Spectator | Fly through blocks to look around, with no hands and no body. Reached by switching, or after a hardcore death. |

**Allow cheats** on the same screen lets the world switch modes later:
a **Mode** button in the pause menu cycles survival, creative and
spectator, and a host's switch takes every player with it. A world made
without cheats keeps its mode, and hardcore never allows them. The mode
and the cheats flag are stored in the world, and the world list shows
each world's mode.

## Saves

**Play** on the title screen opens the world list: every world under the
worlds folder (see "Where files live"), most recently played first, with
its seed and when it was last played. From there you can play, create
(a name, and a seed: a number, any text, which always gives the same
world, or empty for a random one), rename or delete a world. Deleting
asks first. The menus sit over a fixed backdrop world that is never
saved, so no world of yours is open while you manage them. `--play`
skips the menus and plays the default world, `worlds/world`, or the one
`--world DIR` names.

Each world is one SQLite database, `world.db`, in its own folder. The
folder name comes from the world's first name and stays put when you
rename it. A world records the terrain generator version it was made
with, and a build only plays worlds from its own generator: new terrain
would not join the old without seams. Worlds made by an older or newer
generator, and folders written by builds from before the database
(`level.dat`, `player.dat`, `c.X.Z.bin`), are listed but can't be
played. A world saved in an older database format is upgraded when it
is opened, after a copy of the original is kept beside it as
`world.db.format<N>`; a newer format is refused, as is a database that
fails SQLite's integrity check.

Opening a world to play first copies it to `backups/backup-<time>.db` in
its folder, unless the newest copy is under ten minutes old. The three
newest copies are kept, plus the newest of each of the last seven days.
**Backups** in the world list lists them and restores one; the world as
it is gets copied first, so a restore can be undone. Copies are checked
like any world before they are restored, and deleting a world deletes
its backups. Only one running game can hold a world's database open at a
time: the list shows such a world as open in another game, and pointing a
second instance at the same directory disables saving for it instead of
touching the world.

## Settings

<p align="center"><img src="docs/settings.png" alt="the settings screen" width="70%"></p>

Settings are saved in `hemalith.cfg` under the config directory (or
the file given with `--config`) as one `key value` pair per line. See
"Where files live" below for the exact path. Unknown keys and
out-of-range values are ignored. A file the game can't use (a symlink or
anything else that isn't a regular file, one it can't read, one over
64 KiB, or one without a single setting in it) is left alone: the game
starts with the defaults and doesn't save changes over it.

| Tab | Setting | Range |
|---|---|---|
| Video | Field of view | 50–110° (default 70) |
| Video | Render distance | 2–32 columns; applies at once, loading or dropping terrain as it changes |
| Video | Texture filtering (distance) | on (default): trilinear between mipmaps, with up to 8× anisotropic filtering where the GPU supports it; off: the nearest texel of the nearest mipmap, sharper but shimmering in the distance. Up close textures stay pixel-sharp either way |
| Video | View bobbing, FOV effects | on/off |
| Video | Smooth lighting | on (default): light blends across each face from the cells around it; off: each face takes the light of the cell in front of it, in flat steps |
| Video | Sun shadows | Auto (default): on where the GPU's timestamps show the shadow map costing under 0.5 ms a frame, off on integrated GPUs and without timestamps or a filterable depth format; On; Off. Trees, walls and overhangs cast the sun's (by night the moon's) shadow within 64 m, and light shafts show through the air where it is broken |
| Video | Bloom | Auto (default): on where the GPU's timestamps show it costing under 0.3 ms a frame, off without timestamps; On; Off. A soft glow around fire, lava, torches, foxfire and the moon |
| Video | Light flicker | on (default)/off: flames, torches and other fire waver; off, they burn at a steady level |
| Video | Leaves and grass sway | on (default)/off: leaves, grass and flowers move in the wind; off, they stand still |
| Video | Brightness (nights) | 0–100% (default 0): a floor under all light, for dark nights and caves; daylight is unchanged |
| Video | Third-person distance | 2–8 m (default 4): how far behind or in front of the head the F5 camera sits; walls bring it closer |
| Video | Third-person shoulder | Right (default), Left or Centre (also V): the camera behind looks over that shoulder, turned in so the crosshair marks what the look hits |
| Display | Fullscreen | on/off (also F11): borderless at the monitor's own resolution |
| Display | VSync | on/off |
| Display | Frame limit | unlimited (default), 30, 60, 90, 120, 144, 165 or 240 fps; used while VSync is off |
| Display | GUI scale | automatic, or 1–4 |
| Display | GPU | Auto (default): the fastest GPU that can draw to the window; or one by name. Applies at once: the renderer starts again on the new GPU and the terrain is rebuilt; `--gpu N` overrides it for one run |
| Controls | Mouse sensitivity | 10–300% |
| Controls | Invert Y, sprint toggle, key hints | on/off |
| Controls | Inner voice | on (default)/off: thoughts and body sensations above the hotbar |
| Controls | Camera on collapse | Stay in head (default): glimpses through the eyes while unresponsive; Behind the body: the camera leaves the head and watches the body while it is down or dead; Look around: the same, and the mouse turns the camera around the body. Watched from outside, the world is greyer and dimmer instead of dark |
| Controls | Discord status | off (default)/on: shows Discord friends how the body is doing ("Badly hurt (Bleeding 40 mL/min)", "Dead man walking"), the world's name and the time played, or "In the menus". Only in builds made with `HM_DISCORD_APP_ID` (see BUILDING.md); needs the Discord app running on the same machine |
| Audio | Master, effects, ambience volume | 0–100% |
| Audio | Interface, body (heartbeat, breathing) volume | 0–100%, on top of effects |
| Audio | Mute in background | on (default)/off: silent while the window is not focused |
| Audio | Output | Headphones (default): binaural, through a model of the head and ears; Stereo, 5.1 or 7.1 speakers. Every sound is placed in a third-order ambisonic field and decoded for this output |

## Sound

There are no audio files. At start-up (in about 50 ms) the game
synthesizes every effect from noise, filters, resonant modes and
envelopes, shaped per material: stone knocks, wood thuds, glass rings,
sand hisses, water splashes. Wind, running water and fire are seamless
loops. A software mixer plays up to 48 voices with distance attenuation,
stereo panning, and a low-pass filter that muffles everything under water.
It runs on the audio thread with no locks or allocation, and the game
talks to it through a lock-free queue. Output goes through an
[SDL3](https://libsdl.org) audio stream, which picks PipeWire,
PulseAudio, ALSA or CoreAudio at run time and follows the default device
when headphones are plugged in. `--no-sound` skips the audio device
entirely.

The sounds are being redesigned (#110): sound that travels through
rock, air and water, echoes in caves, and every effect remade to sound
like the real thing. The plan is in
[docs/design/sound.md](docs/design/sound.md).

## Built for low-end devices

| Technique | Why it matters on weak hardware |
|---|---|
| 4-byte vertices (position, face, AO, texture layer packed in one `uint32`) | 4–8× less vertex bandwidth than a naive float layout |
| Greedy meshing with baked ambient occlusion | Far fewer triangles; AO costs nothing at runtime |
| A few large vertex pool buffers for every chunk mesh, one shared index buffer; the pool grows when it fills and, once more than half lies idle, moves meshes out of a block a few MB a frame and gives it back | Few binds per frame; never hits `maxMemoryAllocationCount`; memory follows the render distance |
| Integrated GPUs write meshes straight into shared memory | No staging copy on UMA devices |
| Face groups facing away from the camera skipped per section | About half the terrain triangles never reach the GPU |
| Occlusion culling: each section records which of its faces see each other, and a search from the camera crosses only those, away from the camera and in view (`HM_NO_OCCLUSION=1` turns it off to compare) | Caves under the surface and the far side of hills are never drawn: on Intel UHD (ADL-N) 8–17% less GPU time on the surface, 60% less in a cave, for under 0.1 ms of CPU |
| Every entity is one instanced cube draw | Items, particles and falling blocks cost one draw per pass |
| Push constants instead of uniform buffers | No descriptor updates per frame |
| Reversed-Z projection with a float depth buffer | Stable depth at any distance |
| `discard` only in the cut-out pass (leaves and plants), drawn after the opaque pass; depth attachment never stored | The opaque terrain keeps early-Z, and so does on-chip depth on tile-based mobile GPUs |
| Plants are two crossed quads in the cut-out range, after the leaves, left out of the shadow map | A meadow costs four quads a plant and no shadow-map triangles |
| Upright bark cycles through four windows of a strip four blocks tall, picked by the block's height in the mesher; a per-tree tint from smooth noise over the world, worked out in the vertex shader and passed in four spare bits of the flat layer varying | Trunks with no seam and no repeat a block apart, and trees of one kind that still differ, at no cost in vertex size or texture memory |
| Camera-relative rendering, doubles for physics positions | No jitter far from spawn |
| CPU frustum culling per 16³ section, front-to-back opaque, back-to-front translucent | Less overdraw |
| Meshing and generation on worker threads from private snapshots | Main thread never waits, edits never race |
| Procedural textures with mipmaps and procedural sound, generated at startup | No asset files to ship or parse |
| Vulkan 1.0 core with zero required optional features, SPIR-V 1.0 shaders; newer features queried only where the negotiated version allows | Runs on any desktop driver, MoltenVK, lavapipe and the 1.0 and 1.1 drivers of older ARM boards and phones |
| Trilinear and up to 8× anisotropic texture filtering (`aniso`; trilinear only without it) | Distant ground stays sharp at grazing angles instead of blurring or shimmering |
| Multi-draw indirect (`mdi`): the terrain is one `vkCmdDrawIndexedIndirect` per pool block and pass, one draw per section otherwise | Recording 1400 sections takes 0.22 ms of CPU instead of 0.37 ms on Intel UHD (ADL-N); fewer draws for drivers with a cost per draw |
| Memory budget (`budget`, `VK_EXT_memory_budget`; on 1.0 through `VK_KHR_get_physical_device_properties2`) | The vertex pool stops growing at the driver's budget instead of evicting other memory (or, with shared memory, squeezing the system); F3 shows use against the budget |
| Relaxed FIFO with vsync on (`relaxed`, where the surface offers it) | A frame that misses a vblank tears briefly instead of waiting a whole refresh |
| One timeline semaphore paces the frames (`timeline`; 1.2, or `VK_KHR_timeline_semaphore`) | One counter tells which frames have finished, instead of a fence per frame to wait on and reset |
| Synchronization2 barriers and submits (`sync2`; 1.3, or the KHR extension below it) | The same synchronization through the newer API; dynamic rendering needs it |
| Dynamic rendering (`dynrend`; 1.3, or the KHR extension on 1.1 and 1.2; needs `sync2`) | No render pass or per-image framebuffers to create and rebuild on a resize |
| Host image copy for the block textures and the font (`hostcopy`, 1.4; only where the driver says device access stays optimal) | Textures go straight from the CPU into the image, with no staging buffer or upload command buffer |
| GPU timestamps around each frame (`timestamps`; reset from the CPU with `hostreset`, else in the command buffer) | F3 shows the GPU time of a frame next to the CPU time spent recording it |
| Light in a 3D texture of 18³ boxes, one per section, sampled once per pixel; B4G4R4A4 where the GPU filters it (`light4`), RGBA8 otherwise | Smooth coloured light for one texture fetch, with no per-vertex light in the 4-byte vertex; half the memory with `light4` |
| Bloom from the scene image's alpha, which marks glowing texels, blurred at a quarter of the resolution (9 bilinear fetches a pass) and added in the post pass; Auto keeps it where GPU timestamps measure it under 0.3 ms | Light sources glow without HDR targets or a second colour attachment, and weak GPUs don't pay for it |
| Sun shadows (`shadow`, where a 16- or 32-bit depth format filters linearly): one 2048² depth map 64 m around the eye, drawn from the sun with only the faces turned from it, its texels fixed in the world; 4 hardware-PCF taps in the shadowed terrain shader; Auto keeps it where GPU timestamps measure the map under 0.5 ms and leaves it off on integrated GPUs | Crisp shadows a sixteenth of a block across without acne on sunlit floors, shade at 30% of sunlight, and light shafts from 8 more taps per pixel; the unshadowed shaders are untouched, so weak GPUs pay nothing |
| Pipeline cache kept on disk between runs (`pcache`) | Pipelines build from it where the driver has no shader cache of its own (Intel with Mesa's cache off: 40 ms to 3 ms) |

By default the renderer negotiates the highest API version the loader,
the Vulkan headers it was built against and the renderer itself (1.4)
all support, down to 1.0. `HM_VK_API=1.0|1.1|1.2|1.3|1.4`
caps that, to test the fallbacks on a newer machine; an unrecognized value logs a warning and is
ignored, leaving the version uncapped, and a cap above what the GPU
offers is logged with the version used instead. The negotiated version shows up in
the startup GPU log line and in the F3 overlay.

Optional features the device offers at that version are enabled when the
device is created, and listed next to the version. `HM_VK_DISABLE` turns
them off for testing, as a comma list of `mdi`, `dynrend`, `sync2`,
`aniso`, `hostcopy`, `budget`, `timestamps`, `pcache`, `relaxed`, `light4`, `shadow`,
`timeline` and `hostreset`, or `all`; unknown names are logged and ignored.
`HM_VK_API=1.0 HM_VK_DISABLE=all` is the plainest path, the one a bare
1.0 driver takes: render passes, a fence per frame and 1.0 barriers.

<p align="center"><img src="docs/debug.jpg" alt="the F3 debug overlay" width="80%"></p>

## Building

[BUILDING.md](BUILDING.md) has the requirements, the steps for Debian,
Ubuntu, Alpine, Arch and macOS, the build presets, and
troubleshooting. The build uses LLVM throughout (clang, lld, and PGO
and BOLT for release builds when they are installed). In short, on Debian or Ubuntu:

```sh
sudo apt install clang lld llvm cmake ninja-build glslc libvulkan-dev \
                 libmimalloc-dev libsqlite3-dev libsodium-dev libenet-dev \
                 mesa-vulkan-drivers
cmake --preset native && cmake --build --preset native
./build/native/hemalith
```

### Running

```
hemalith [--seed N] [--radius 2-32] [--size WxH] [--no-vsync]
            [--threads N] [--pool-mb N] [--gpu N] [--world DIR | --no-save]
            [--config FILE] [--validate] [--no-sound]
            [--play] [--screen title|worlds|backups|create|multiplayer|pause|settings|controls|debug-health|inventory]
            [--debug] [--muscles] [--camera first|back|front|free] [--pose stand|crouch|sit|back|side|front|kneel|crawl|prone] [--time HH] [--mode NAME] [--give LIST] [--mobs LIST] [--npcs LIST] [--figures LIST] [--hurt LIST]
            [--frames N] [--screenshot F] [--look YAW,PITCH] [--spawn X,Z]
            [--demo] [--health-panel] [--bench] [--sound-render DIR] [--mem-stats]
            [--host [--port N] [--client-server] | --join ADDR[:PORT]] [--name NAME]
            [--help] [--version] [--list NAME] [--completions SHELL] [--color WHEN]
```

- `--play` skips the menus and plays the default world; `--screen` opens a menu at start and
  `--debug` turns F3 on, `--muscles` the F4 muscle view. `--camera back` (or `front`, or `free`) starts in
  that view, as if F5 had been pressed. `--pose sit` starts you sitting
  down (as if C had been pressed), `--pose kneel`, `crawl` or `prone`
  starts you that far down (as if X had been pressed), and `--pose crouch`
  holds a crouch the whole session, as if Shift were held.
- `--give log:8,sand:4` starts you with items (names as shown in game,
  lower case, spaces as underscores: `plant_fibre`).
  `--mobs wolf,boar` stands creatures side by side 4 m in front of you,
  `--npcs well,vfib` does the same with NPCs (people with the whole body and
  health model, well or with an injury `--hurt` takes, saved with the world), and
  `--figures walk,run,sneak` does the same with players' figures, moving on the spot.
  `--time 21` starts at 21:00, and `--mode creative` plays this session in
  a mode (survival, creative, hardcore or spectator) without changing the world's.
- `--hurt` starts you injured, to try treatments or take screenshots: a
  comma list of names (`--help` lists them all: bleeds, fractures, burns
  of each degree, frostbite, dislocation, crush, infection, hypothermia,
  hyperthermia, pain, shock, sepsis and cardiac arrest, plus `vest` and
  `cpr` to start with the defibrillator vest or the compression device
  on). The injury names, as buttons, are
  what the debug health menu (F3, then K) picks from, to trigger any of
  them on a live body and to heal.
- For very weak devices start with `--radius 4`. `--demo` builds a tower
  with a timber cantilever in front of you and knocks out its middle.
  `--bench` runs CPU benchmarks without opening a window.
- `--sound-render DIR` plays every sound through the mixer in fixed
  scenes (dry, in front, to the left, behind, above, far, distant, under
  water) and writes them as WAV files without opening a window or an
  audio device: `DIR/binaural`, `DIR/stereo` and `DIR/ambix` (16-channel
  third-order AmbiX, 32-bit float, for an ambisonic player), with
  `DIR/index.csv` listing each take's length, peak, loudness (LUFS),
  brightness and level difference between the ears. It is how a change
  to a sound is heard before and after.
- `--world` and `--config` default to the XDG paths described in "Where
  files live" below, instead of a fixed name in the working directory.
- `--host` opens the world you play to other players, and `--join` plays
  in someone else's; see "Multiplayer" below.
- `hemalith --help` lists everything, grouped, with each option's range
  and default. `hemalith --list` shows which names an option takes
  (`--list items` for `--give`, `--list injuries` for `--hurt`, and
  `screens`, `cameras`, `creatures`, `gaits`, `modes`). A misspelt option or
  name stops the game before a window opens and suggests the nearest one:
  `--give stonee` answers `did you mean stone?`. `--version` prints the
  version and how it was built.
- Tab completion for options and every name:
  `eval "$(hemalith --completions bash)"` in `~/.bashrc`, the same with
  `zsh` in `~/.zshrc`, or `hemalith --completions fish | source`.
- Help, errors and the log's `[warn]`/`[error]` tags are coloured on a
  terminal only. `NO_COLOR` turns colour off and `--color always|never`
  overrides both.

Headless (no GPU), with Mesa's software rasterizer:

```sh
xvfb-run -a env VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json \
  ./build/native/hemalith --frames 300 --screenshot shot.png --no-save --no-sound
```

## Multiplayer

<img align="right" width="42%" src="docs/multiplayer.png" alt="the Multiplayer screen">

One player hosts and the others join; there is no separate server.

From the title screen, **Multiplayer** asks for your name and the host's
address to join, or lets you pick a world to host (and whether players
connect to each other or only to you). A world you are already playing
opens to others from the pause menu (**Open to other players**). From the
command line:

```sh
hemalith --play --host --name Alice          # UDP port 27450, or --port N
hemalith --join 192.168.1.20 --name Bob      # or ADDR:PORT
```

To try it on one computer, give the second copy its own settings folder,
so it has its own identity key (two copies sharing a key cannot connect):

```sh
hemalith --play --host --name Alice
mkdir -p /tmp/bob && hemalith --config /tmp/bob/hemalith.cfg --join 127.0.0.1 --name Bob
```

- **The host is the authority.** It simulates the world and every
  player's body, health, inventory and hands from what each player does,
  and saves the world. Joining players predict their own movement so it
  feels immediate and are corrected by the host's snapshots. Their world
  comes from the host; nothing of it is saved on their side.
- **Peer to peer.** Joining the host is enough: it tells everyone who
  else is there, and players connect to each other directly (a mesh), so
  chat goes straight to each recipient. When routers keep two players
  apart, their chat travels through the host instead.
- **Client-server.** `--host --client-server` keeps players apart: they
  connect to the host only and are never told each other's addresses, so
  no player learns another's IP address. Chat then always goes through
  the host, still end-to-end encrypted. Use it for a session with people
  you do not know, or when players' routers would refuse the direct
  connections anyway.
- **Encrypted.** Every connection starts with an X25519 handshake and
  seals every packet after it with ChaCha20-Poly1305 (libsodium). Chat is
  end-to-end on top of that: each pair of players has its own keys, so a
  host relaying chat cannot read or change it. The host does vouch for
  which key belongs to whom, though, so a host you do not trust could swap
  keys to sit in the middle. To rule that out, type `/safety Bob` in the
  chat: it shows a 30-digit safety number for your key and the key you
  were given for Bob. Bob types `/safety Alice`, and you read the numbers
  to each other in person or by voice. If they match, nobody is in
  between. Join notices also show each player's key fingerprint (`Bob
  joined [1a2b3c4d]`), and the game warns in the chat when a name comes
  back with a different key.
- **Pinned keys.** Each player has an identity key, made on first use.
  The first time you join a host, its key is remembered for that address;
  if it is different next time (someone in the middle, or the host's key
  file was replaced) joining stops with a message instead of connecting.
  Other players' keys are remembered by name the same way.
- **Everyone roams.** The host's world loads around every player, not
  only the host, so each player can go anywhere: terrain is generated
  where they go, and creatures, physics and building work there as
  around the host. The host draws only its own surroundings.
- **Saved players.** The host saves each joined player's place and
  inventory with the world, by their identity key, so they get them back
  when they next join, in this session or a later one (health is not
  saved, the host's own included).
- **Playing across the internet.** When you host, the game asks your
  home router (UPnP) to open its port and shows in the chat where friends
  join: "friends join you at 203.0.113.5:27450 (your router opened the
  port)". Your friend types that address in Multiplayer and presses
  Join; nothing else is needed. The port is closed again when you stop
  hosting.

  If your router has UPnP off (the chat says so), hole punching still
  gets friends in: they join your shown address, their game keeps trying
  for a minute and prints its own address in its log ("the world sees
  this game at 198.51.100.7:41234"), they send it to you, and you type
  `/punch 198.51.100.7:41234` in the chat (T) within that minute. That
  works across most home routers, not when either side is behind a
  symmetric NAT (some mobile and corporate networks); then forward UDP
  port 27450 on the host's router by hand, or use a VPN.
- **Limits.** When the host leaves, the session ends. Players need an address the others can reach: the same network,
  a forwarded UDP port or a VPN.

## Where files live

hemalith follows the XDG Base Directory Specification:

- Settings: `$XDG_CONFIG_HOME/hemalith/hemalith.cfg`, falling back
  to `~/.config/hemalith/hemalith.cfg`.
- Worlds: `$XDG_DATA_HOME/hemalith/worlds/world/`, falling back to
  `~/.local/share/hemalith/worlds/world/`.
- Multiplayer keys, next to the settings file: `identity.key` (this
  player's secret key, readable only by you), `known_hosts` (the keys
  of hosts joined before) and `known_players` (other players' keys, by
  name).
- The Vulkan pipeline cache:
  `$XDG_CACHE_HOME/hemalith/hemalith.pipelines`, falling back to
  `~/.cache/hemalith/hemalith.pipelines`.

An `XDG_*` variable is ignored when it is empty or not an absolute path,
as the spec requires; the game then falls back to the `$HOME`-based path
above. `--world` and `--config` still take any path directly.

The first time the game finds a settings file or world where older
builds kept them (`./hemalith.cfg`, `./world`), it copies them into
the new location once and keeps using it from there on; the originals
are left in place, so an older build run from the same directory still
finds its own copy.

## Memory allocation

Game code allocates through `src/core/mem.h`, which wraps mimalloc's `mi_*` API
and aborts cleanly on out-of-memory. mimalloc is linked first, so on Linux
its shared library also overrides `malloc` for SDL3, the Vulkan loader and
the GPU driver (`LD_DEBUG=bindings` confirms they bind to
`libmimalloc.so`). Explicit `VkAllocationCallbacks` backed by mimalloc are
available with `HM_VK_ALLOC=1` for platforms without the override. They
are off by default because some drivers (Mesa lavapipe) free memory they
did not allocate through the callbacks.

The game sizes itself to the machine at start-up (`src/core/sysinfo.c`) and
logs what it found: cores, RAM and the memory available, and the CPU's
cache sizes (from `/proc` and `/sys` on Linux, `sysctl` on macOS). From
those it picks the number of worker threads (every core but the main
thread's, as long as there is memory for them), the SQLite page cache
(1/512 of the available memory, 2–64 MB), mimalloc's reservation step,
and, on a first run without a settings file, the render distance (6–16
columns; the setting goes up to 32). `--threads N` and the settings file
override them.

## Tests

```sh
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
tools/lint.sh      # -Werror clang build, clang-tidy, cppcheck, shaders, clang-format
```

`ctest` runs the unit tests, `--bench`, and, when `xvfb-run` and Mesa's
lavapipe are installed, a 120-frame render with the validation layer.

The unit tests (about 2400 checks, no window or GPU needed) cover:

- **engine**: the vertex-pool allocator, save round-trips and corruption
  rejection, the settings file, the mesher (greedy merging, worst case,
  water), world edits and mesh invalidation, and the Vulkan feature
  selection (`gpucaps`);
- **physics**: free fall against √(2h/g), no tunnelling at 60 m/s, wall
  collision, jump height, friction on ice and stone, sprinting and
  sneaking, cantilever limits, tree felling, sand, buoyancy, water volume
  conservation, bodies that bounce, slide, tumble, shatter, splash, shove
  and pin the player, dropped items and raycasting;
- **heat**: the sun and air temperature, fires heating the air and
  radiating, fuel, melting and freezing;
- **health**: resting and exercising vitals, arterial bleeding with and
  without a dressing, breath-holding and drowning, fractures and splints,
  dislocations, abrasions, crush injuries, burns and cooling them, cold
  and wet clothing, infection, thirst and hunger, defibrillation of
  ventricular fibrillation and landings through the player physics;
- **interface and sound**: the UI batch (text metrics, wrapping,
  overflow), the menus, the inventory and crafting, the HUD, the view
  model's animations, the camera, the synthesized sound bank and the
  mixer (distance, panning, underwater, more sounds than voices, loops).

## Documentation

- [BUILDING.md](BUILDING.md): requirements, building on each platform,
  and troubleshooting.
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): the frame loop, the
  threads, and how the modules fit together.
- [AGENTS.md](AGENTS.md): the rules for changing the code (for people and
  AI coding agents). [CONTRIBUTING.md](CONTRIBUTING.md) covers issues and
  pull requests.
- [SECURITY.md](SECURITY.md): what counts as a vulnerability and how to
  report one.
- [TODO.md](TODO.md): what is being built, what comes next and what is
  planned, with the design notes in [docs/design/](docs/design/README.md).
- Each header in `src/` starts with a description of its module.

## Layout

```
src/              one folder per subsystem, each header beside its source
  core/           memory (mimalloc wrappers), OS layer, logging, thread pool,
                  machine sizing, paths, PNG, simplex noise, --bench
  world/          column streaming and block access, terrain generation,
                  trees, block materials, light propagation
  sim/            physics (player, bodies, items, structure, water), fluid,
                  heat and fire, the air, external ballistics
  health/         the body (circulation, breathing, injuries, treatment),
                  survival glue, the inner voice
  render/         Vulkan renderer and feature choice, greedy mesher, vertex
                  pool, sky, shadows, bloom, procedural textures, models
  audio/          mixer and voices, the synthesized bank, SDL3 audio output
  ui/             2D batch and font, HUD, menus, inventory screen, F3 overlay
  net/            multiplayer, encryption, message encoding, UPnP, Discord
  save/           world.db, column codec and file access, settings, backups,
                  the worlds list
  game/           main (the frame loop), hands, game modes, camera,
                  inventory and items, combat, recoil, creatures
shaders/          GLSL, compiled to SPIR-V and embedded at build time
tests/            unit tests and the save-file fuzzers
cmake/            dependencies, shaders, warnings, packaging, toolchain
tools/lint.sh     the lint gate CI runs
tools/release.*   the weekly release (version, changelog, tag, publish)
tools/pr_check.py the pull request rules (title, test ratio)
```
