# Drugs

Every medicine, antidote, fluid and recreational substance the body
model knows, all running on one shared drug engine. Chosen with the
maintainer on 2026-11-29 (every option on three pages). Part of the
medical overhaul ([health.md](health.md), #122). The resuscitation
series ([resuscitation.md](resuscitation.md)) builds the engine and
the arrest drugs first.

## Why

Today each drug is a few hand-written lines in `health.c`:
- adrenaline (`catechol`);
- morphine and naloxone (`opioid_free`);
- spirits (`bac`);
- a generic painkiller and antibiotic.

Every new drug would add more. Saving a body for real takes a full
kit: aspirin for chest pain, adrenaline for an allergy, the right
antibiotic for an infected wound, and the price of each. With every
drug on the same rules, players can learn how they behave.

## Goals

- **Real pharmacokinetics:**
  - each drug has a route, onset, half-life and clearance by liver or
    kidney;
  - a failing organ lets doses build up.
- **Weight-based doses** where real ones are (lidocaine, ketamine); the
  guide works out the sum for this body.
- **Interactions** that matter:
  - opioids, sedatives and alcohol stop breathing together;
  - aspirin, heparin and a clot-buster bleed together;
  - a β-blocker with a calcium-channel blocker stops the heart.
- **Tolerance and dependence** for opioids, sedatives, nicotine,
  caffeine and alcohol, with withdrawal: sweats and shakes, and
  seizures for sedatives and alcohol.
- **The player handles drugs for real:**
  - **Pick a drug, set a dose, choose a route** in the medical bag,
    with the usual doses as quick picks.
  - **Labelled vials:** each pack shows its strength (1 mg in 10 mL),
    so dose maths matters. On None help, the player converts to mL
    themselves.
  - **A drug chart** in the health panel: what was given, when, and
    what is still active (blood levels as bars on Guided, hidden on
    None). It doubles as the death summary's drug list.
  - **The hotbar:** common oral drugs (painkillers, rehydration salts,
    caffeine) can also sit in the normal inventory and be taken with
    use; the bag holds the full set.
- **Every drug has something to treat when it lands:** drugs arrive
  alongside the condition they act on.

## Non-goals

- **Real brand names.** Drugs go by their generic names only, as
  guidelines do.
- **Real-world dosing advice.** The guide is game content. Doses follow
  published adult guidance so the game teaches nothing false, but the
  game never presents itself as medical advice.
- **Making drugs or their precursors.** Crafting stays abstract when it
  arrives, as with weapons ([ballistics.md](ballistics.md)).
- **Paediatric dosing** (every body is an adult).

## The engine

- **Drug table:**
  - one row per drug: routes allowed, bioavailability and onset per
    route, distribution, half-life, the share cleared by liver and by
    kidney, and dose limits;
  - an effect model: receptor occupancy as an Emax curve on named
    targets (β, α, opioid μ, GABA, platelet, coagulation, bacterial
    classes, and others);
  - interaction tags.
- **Body state:**
  - a small array of active drug amounts;
  - per-substance tolerance and dependence;
  - the chart log;
  - saved in a tagged, versioned section of the body.
- **Each physics step:**
  - absorb from each route's depot, distribute, and clear by
    `organ[ORG_LIVER]` and `organ[ORG_KIDNEYS]`;
  - sum the effects on each target and hand them to the physiology,
    which reads targets, not drug names. For example, the sinus rate
    reads the β occupancy from adrenaline, salbutamol and β-blockers
    together.
- **Drugs need blood flow:** in an arrest without compressions,
  nothing absorbs or reaches the heart.
- **Migration:** today's `catechol`, `opioid_free`, `bac`, painkiller
  and antibiotic move onto the engine first, with their existing tests
  as the check that behaviour holds.
- **Deterministic:** no randomness except seeded draws for allergies.
  Exact replay holds.

## The catalogue

Every group below was chosen. "Needs" names the condition or stage that
gives the drug something to act on, and so when it lands.

### Arrest and rhythm

| Drugs | Needs |
|---|---|
| Adrenaline, amiodarone, lidocaine, calcium chloride, sodium bicarbonate | Resuscitation series |
| Magnesium (torsades), adenosine (fast regular SVT, with seconds of standstill), atropine (slow heart) | Stage 4 rhythms |
| Noradrenaline and dopamine infusions at a set rate | The unstable spell after the pulse returns (resuscitation, step 3) |
| Metoprolol, esmolol | Fright, rate and pressure harms |

### Heart attack and blood

| Drugs | Needs |
|---|---|
| Aspirin 300 mg chewed; nitroglycerin under the tongue | A heart attack (illnesses: chest and heart) |
| Heparin, a clot-buster | Heart attack, lung clot; bleeding risk everywhere, brain included |
| Tranexamic acid (within 3 h), vitamin K, protamine | Bleeding, blood thinners |
| Saline and Ringer's lactate (volume, dilution, cooling); blood transfusion with matching | Blood loss. A transfusion changes the bled-out rule, since blood can now be put back. |

### Pain, sedation, consciousness

| Drugs | Needs |
|---|---|
| Paracetamol, ibuprofen (stomach, kidney, bleeding), codeine, morphine, fentanyl | Existing pain; stacking with alcohol kills |
| Ketamine (keeps breathing and pressure; dissociation distorts the view and controls) | Major injury |
| Midazolam, diazepam; flumazenil (can trigger seizures) | Seizures (neuromuscular series #132), panic |
| Naloxone, flumazenil, glucose, thiamine, activated charcoal | Overdoses, low sugar, poisoning |

### Breathing and allergy

| Drugs | Needs |
|---|---|
| Adrenaline 0.5 mg IM, an antihistamine, a steroid | Anaphylaxis (stings, foods, drug allergies): the auto-injector's real use |
| Salbutamol, ipratropium, steroids | Asthma (stage 2 lungs) |
| Oxygen at a set flow, a bag-valve mask, an airway adjunct | Stage 2 lungs; a rescuer breathing for a patient |

### Infection

| Drugs | Needs |
|---|---|
| A penicillin-type, a broad-spectrum, an anaerobe-covering, and an allergy-safe class | Wound infection and sepsis (exist). Each covers some germs; a full course is needed, and missed doses grow resistance. |
| Drug allergy: one class per body, seeded and unknown until the first reaction; records reveal it later | Anaphylaxis kit |
| Antiseptics (the existing disinfect), a tetanus shot | Tetanus as an illness: jaw stiffness, spasms |
| Antivenoms, antitoxins (species-specific, can themselves cause anaphylaxis) | Venomous animals |

### Gut, fluids, metabolism

| Drugs | Needs |
|---|---|
| Oral rehydration salts, ondansetron | Diarrhoea, heat, vomiting (vomiting already loses water and oral drugs) |
| Glucose gel or IV, insulin | Stage 5 glucose model |
| Potassium, magnesium and calcium replacement; insulin with glucose for high potassium; furosemide | Stage 5 kidneys and potassium |
| Antacids and proton-pump inhibitors, loperamide, laxatives | Stomach bleeding from aspirin and ibuprofen; the gut |

### Environment and recreation

| Drugs | Needs |
|---|---|
| Warm IV fluids, active rewarming (with the rewarming-collapse risk), cooling for heatstroke | The thermo model (exists) |
| Acetazolamide, dexamethasone | Altitude sickness. The world's height has to make altitude matter; the builder checks this. |
| Caffeine (tablets, a coffee crop); stimulants later with heavy costs | Tiredness, sleep |
| Nicotine, beer and wine beside spirits, cannabis-like plants | Farming; dependence, withdrawal, effects on the body and the view |

### Long-term

| Drugs | Needs |
|---|---|
| Daily aspirin, a statin, a β-blocker, an ACE inhibitor | After a code or heart attack: lowers the re-arrest risk that scars bring, so stacked damage can be managed |
| ACE inhibitors, calcium-channel blockers, diuretics (daily; missed doses let pressure creep back) | Rate and pressure harms |
| Dexamethasone, prednisolone (sugar up, slower healing, weaker immunity with long use) | Allergy, asthma, swelling around a head injury |
| Sleep aids, anti-anxiety drugs (dependence) | Sleep and stress, once modelled (beds exist) |

## Order

1. **The engine and the arrest drugs,** inside the resuscitation
   series (its step 5), with the old drug code migrated onto the
   engine.
2. **Then themed pull requests next to the illness each group needs:**
   - heart attack with aspirin and nitroglycerin;
   - anaphylaxis with its kit and drug allergy;
   - infections with the antibiotic classes;
   - the pain ladder with the gut drugs;
   - and so on.

   Stage-gated drugs land with their stage (2 lungs, 4 rhythms, 5
   metabolism).

## Credit

Each drug's numbers (doses, half-lives, effect sizes) are cited in
`CREDITS.md` from the source they come from, when it lands: the
ERC/AHA guidelines for resuscitation, and standard pharmacology
references or the drug's labelling for kinetics.
