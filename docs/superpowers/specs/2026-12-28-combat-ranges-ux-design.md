# Design: Enemy Line, Shooting Ranges, Tank Tracks, Battlefield Psychology, Animated Gore, SuperCollider Audio & RTS UX

**Datum:** 2026-12-28  
**Stav:** Rozšířený návrh (Milestone 2)  
**Cílový repozitář:** [~/src/iso-sokol](file:///home/kof/src/iso-sokol)

## Přístup
Všechny nové vrstvy zůstávají 100 % bezalokační v pevných polích C11 nad stávající architekturou:
- Boj, psychologie, stopy za tanky a animovaný gore běží v `src/units.c` nad pevnými ring-buffery (`decal_t[4096]`, `particle_t[1024]`, `tracer_t[512]`).
- Nové mikro-sprity (8směrné pásové stopy, 3fázové kaluže krve, 4fázová animace pádu vojáka, vraky vozidel, částice krve/jisker/kouře) jsou v hlavním `512×512` atlasu (`src/atlas.c`), takže renderer (`src/render.c`) vykreslí **všechny pozemní stopy, krev a padlé v jediném instanced draw callu PŘED stíny a živými jednotkami** (nulové překryvové chyby).
- Zvuk kroků, pásů, palby, zásahů a výbuchů posílá čistě POSIX UDP OSC modul (`src/osc_audio.c`, bez externích knihoven, non-blocking, rate-limited) do doprovodného SuperCollider skriptu `audio/iso_sokol_audio.scd` (`pw-jack sclang`).

## Specifikace
1. **Nepřátelská obranná linie (frakce 1 — východ):**
   - Frakce 0 (hráč, západ) se spawnuje na západním břehu; červená frakce 1 vytvoří obrannou linii podél východního břehu řeky se zesílením u všech 3 mostů (vpředu pěchota `2–5` dlaždic za řekou, za ní tanky `6–10`, v týlu zásobovací vozy `11–15`).
   - Jednotky frakce 1 si pamatují `post_x/y`: při panice (`ROUTED`, morálka `< 20`) ustoupí přes A\* k východnímu depu a po zotavení (`>= 45`) se přes A\* vrací zpět na linii.
   - Hráč vybírá a ovládá pouze frakci 0 (`LMB`, box, dvojklik, `Ctrl+A`; klávesa `T` pošle západní frakci 0 do útoku přes řeku na červenou linii).
2. **Dostřely, viditelnost přes vodu a palba:**
   - `astar_los_clear`: 2D supercover Amanatides-Woo DDA — **střílí přes `TERRAIN_WATER`**, blokuje pouze `TERRAIN_ROCK` a okraje mapy.
   - Zbraně:
     - `UNIT_SOLDIER`: dostřel `5.5`, kadence `0.75 s` (`1.4×` v běhu, `1.7×` v `PINNED`), poškození `14 HP`, potlačení `-7` morálky / `+22` suppression, `1` munice, žlutobílá trasírka.
     - `UNIT_TANK`: dostřel `9.0`, kadence `2.10 s`, poškození `58 HP`, potlačení `-24` morálky / `+55` suppression (+ plošný šok `+25` suppression v okruhu `2.5` dlaždice), `1` granát, oranžová trasírka + záblesk dopadu.
     - `UNIT_SUPPLY`: dostřel `0`, při výběru azurová zásobovací elipsa `2.5`.
   - 2:1 dimetrické elipsy dostřelu pro vybrané jednotky + přepínač `[E]` pro červené palebné zóny nepřátelské linie (přeskakuje panikařící a bezmuniciální jednotky, takže jsou vidět mezery v linii).
3. **Stopy za tanky a vozidly (`DECAL_TRACK`):**
   - Každý jedoucí `UNIT_TANK` (a slaběji `UNIT_SUPPLY`) ukládá každých `0.22` dlaždice pár paralelních stop pásů (`8` směrů) orientovaný po směru jízdy do kruhového bufferu `decals[4096]`.
   - Intenzita a odstín podle terénu: hluboké tmavé koleje v bahně, hnědé rýhy v písku, stlačená tmavá tráva na louce, slabé stopy na silnici (žádné na vodě).
4. **Základní bojištní psychologie (`psych_state_t`):**
   - Stavy: `PSYCH_STEADY` → `PSYCH_PINNED` (`suppression >= 40` nebo `morale < 42`, pěchota padá k zemi do plazení, rychlost `0.32×`, pomalejší palba `1.7×`; tank se zpomalí až při `suppression >= 75`) → `PSYCH_ROUTED` (`morale < 20`, ústup k depu).
   - Spouštěče: zásahy a blízké výbuchy granátů zvedají `suppression` (`0..100`, pozvolný útlum); **ztráta spolubojovníka** v okruhu `4.5` dlaždice sráží morálku (`-11`, zmírněno hodností a blízkostí tanku/veterána); **aura odvahy** od blízkého vlastního tanku (`4.5` dlaždice) a veteránů (`rank >= 2`); **izolace** pod palbou (`0` spojenců v `3.5`) zrychluje pokles morálky `1.5×`; **vyřazení nepřítele** dodá střelci `+8` a blízkým spojencům `+4` morálky.
5. **Animovaný tiny-pixel gore (`decals[]` + `particles[]`):**
   - Při zásahu/smrti pěšáka: balistické `1–2` px kapky krve (`PARTICLE_BLOOD` s výškou `z` a gravitací), při smrti **4snímková animace pádu vojáka** (`DECAL_CORPSE` ve frakčním odstínu) + **3fázově se rozlévající kaluž krve** (`DECAL_BLOOD_POOL` během `1.4 s`). Těžce zranění plazící se pěšáci za sebou zanechávají drobné kapky krve.
   - Při zásahu/zničení vozidla: jiskry (`PARTICLE_SPARK`), kouřové chomáče (`PARTICLE_SMOKE`) a trvalý ohořelý vrak (`DECAL_WRECK`) kouřící ještě `6 s`.
6. **Zvuk kroků a palby v SuperCollideru (`src/osc_audio.h/.c` + `audio/iso_sokol_audio.scd`):**
   - Čistě C11 non-blocking POSIX UDP OSC klient na `127.0.0.1:57120` (volitelně `ISO_SOKOL_OSC_PORT`, vypnutí `--no-audio`).
   - Prostorový stereo panning `[-1, +1]` a útlum vzdáleností od kamery + rate-limiter hlasů, aby stovky jednotek nezahltily `scsynth`.
   - Události: `/iso/step` (kroky pěšáků po trávě/silnici/písku/bahně a klapání pásů tanků navázané na `anim_phase`), `/iso/fire` (výstřel z pušky / výstřel tankového děla), `/iso/hit` (zásah/gore pěšáka a zásah/výbuch vozidla), `/iso/psych` (signál panického prolomení).
   - Doprovodný `audio/iso_sokol_audio.scd` (spouštění `make audio` přes `PIPEWIRE_LATENCY=1024/48000 pw-jack sclang`).
7. **RTS UX a typografie (`Semplice Regular 8px`):**
   - **Font HUD:** všechny texty (telemetrie, nápověda, inspektor jednotek) vykreslené nativním 1-bit pixelovým fontem **`Semplice Regular 8px`** (předpečeným z `/home/kof/.fonts/SempliceRegular.ttf` do `src/font_semplice8.h` s přesnými proporcionálními šířkami znaků a uloženým do `512×512` atlasu), vykresleným přímo přes instanced sprite pipeline v 1:1 screen-space pixelové mřížce (bez `sokol_debugtext`).
   - **Dvojklik `LMB`** (`<= 0.35 s`, `<= 10 px`) na vlastní jednotku vybere všechny viditelné vlastní jednotky stejného typu (`+Shift` přičítá).
   - **Dohasínající čáry pohybu:** `u->path_fade` (`1.0 → 0.0` za `2.5 s`, kvadratický útlum alfy), `[P]` cykluje `FADE` (výchozí) → `ALWAYS` → `OFF`.
