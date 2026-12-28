# Design: Milestone 3A — Zákopové město, lesy, teplota a zamrzání bojiště, budovy s garrisonem a kantýnou, 7 tříd jednotek, počasí a zvuk hned zapnutý

**Datum:** 2026-12-28  
**Stav:** Návrh Milestone 3A — po builder checku, připraven ke schválení (1. ze 4 milníků: **3A** → **3B** Fog of War, trvalé jizvy bojiště, hierarchie velení, formace, POV AI → **3C** Rádiové pokrytí, radar, drony a sestřelovače dronů → **3D** Ženisté, polní nemocnice a materiální ekonomika)  
**Cílový repozitář:** [~/src/iso-sokol](file:///home/kof/src/iso-sokol) (nad `main` `2412826`)

---

## 1. Záměr a kontext (Intent & Why)
Milestone 3A přeměňuje bojiště v [~/src/iso-sokol](file:///home/kof/src/iso-sokol) z otevřeného pole se 3 jednotkami na **pochmurné zákopové město s vinohradskými činžovními domy u centrálního přechodu přes řeku a bahnitým vesnickým předměstím po okrajích**, lesy, obsaditelnými i zničitelnými budovami (včetně teplé polní kantýny), 7 pozemními taktickými rolemi (včetně kulometčíků, odstřelovačů, mediků a dělostřelectva), dynamickým počasím s teplotou a zamrzáním řeky i bahna a automaticky spouštěným SuperCollider audiem („sound on“).

Rozdělení na **3A → 3B → 3C → 3D** drží každý milník samostatně testovatelný pod ASan+UBSan, vizuálně ověřitelný a bez rizika obřího nepřehledného diffu.

### Vizuální a zvuková atmosféra (Pochmurná středoevropská fronta)
- **Tlumená pochmurná paleta:** desaturovaná chladná zatažená paleta (`#16191d` hluboké břidlicové pozadí, tlumená mokrá tráva, tmavé bahnité cesty, zvětralý vlhký beton bunkrů, ocelově šedá studená řeka, jemná zatažená viněta v `render.c`). Jediným výrazně teplým bodem je slabé jantarové světlo oken a kouřící komín polní kantýny (`BLDG_CANTEEN`).
- **Vinohradské činžáky, březové aleje a bahnité předměstí:** kolem centrálního mostu husté bloky detailních 3podlažních **vinohradských činžovních domů** (`32×34` px, 3 varianty tlumené okrové / cihlově červené / šedobéžové omítky, řady zapuštěných oken s římsami, mansardové břidlicové střechy s vikýři a komíny); příjezdové silnice lemují rytmické **březové a lipové aleje**; směrem od centra se město rozpadá do **bahnitého vesnického předměstí** s nižšími domky (`BLDG_COTTAGE`), dřevěnými ploty a kamennými zídkami, rozježděným bahnem (`TERRAIN_MUD`), zákopy (`TERRAIN_TRENCH`) a **smíšenými lesy s břízami, smrky a duby** (`TERRAIN_FOREST`).
- **Stalingradská atmosféra, chytré poškození budov a šrot (`scrap metal`):** budovy mají **4 plynulé fáze destrukce** — `INTACT` (`100–71 %`) → `DAMAGED` (`70–36 %`, praskliny, vybitá okna, díry ve střeše) → **`SHELL` (`35–1 %`, stalingradská vyhořelá skořápka s propadlou střechou, zubatými cihlovými stěnami, žhnoucími uhlíky a hustým kouřem — stále obsaditelná jako tvrdý opěrný bod pěchoty!)** → `COLLAPSED` (`0 %`, průchozí `TERRAIN_RUBBLE` + roztroušený pokroucený **kovový šrot**). Okolí centrálního přechodu a břehů řeky obsahuje už v základu stalingradské prvky: pár rozstřílených skořápek, ohořelé hromady kovového šrotu (`PROP_SCRAP`) a rozštípané pařezy mezi zákopy. Zničená vozidla i budovy zanechávají na dlaždicích zřetelný kovový šrot (`map->scrap[MAP_MAX_CELLS]`), který v 3A dává lehké krytí pěchotě (`0.78×`) a v 3D poslouží ženistům jako těžitelný materiál!
- **Akustická atmosféra v SuperCollideru:** i za „jasného“ pochmurného dne běží tichý nízký podklad chladného větru (`\iso_weather`), který při dešti/sněžení/vánici zesiluje a doplňuje se o déšť, vítr a vzdálené hromy.

---

## 2. Cíle, necíle a anti-cíle

### Cíle
- Čistý C11 (`-std=c11 -Wall -Wextra`), **nulové alokace za běhu** (`malloc`/`free` v tiku/snímku zakázáno), čistý build pro `BACKEND=gles3` (výchozí `t520`) i `BACKEND=glcore`.
- Všechny nové sprity v jediném `512×512` atlasu (`y = 172..511`), 1 transient upload za snímek (`RENDER_MAX_INSTANCES = 65536`).
- Zachování všech stávajících 32 ASan+UBSan testů beze změny základních statistik `SOLDIER`/`TANK`/`SUPPLY` a bez rozbití `WASD`, `[F]`, `[X]`, `[V]` (s nutnou dvourádkovou adaptací `test_500_unit_simulation_stability` pro posádku v bunkru `u->garrison_bldg >= 0 || map_is_passable(...)` a `test_enemy_line_formation_and_return` pro výběr neposádkového vojáka na volném prostranství) + nové deterministické testy pro všechny M3A subsystémy.
- Výkon na `t520`: `500` jednotek `< 3.0 ms/tik`, `1000` jednotek `< 8.5 ms/tik`.

### Necíle (vyhrazeno pro 3B, 3C a 3D)
- 3stavový Fog of War a poctivá POV AI přeskupující pluky (Milestone 3B).
- Trvalá per-tile mapa krve a oddělené 8192/4096 scar buffery s hrůzou starých bojišť (Milestone 3B).
- Hierarchie velení Generál → Kapitáni → Četaři a formace (Milestone 3B).
- Rádiové pokrytí, `BLDG_RADAR`, létající `UNIT_DRONE` a sestřelovače dronů (Milestone 3C).
- Ženisté, polní nemocnice a základní materiální ekonomika (Milestone 3D).

### Anti-cíle
- Sirotčí procesy `sclang`/`scsynth` po zavření `./iso-sokol`.
- Spouštění audio procesu během `--smoke-frames` nebo `--no-audio`.
- Zaseknutí pěchoty uvnitř zřícené budovy nebo na tající řece bez cesty zpět na břeh.

---

## 3. Zvažované přístupy (Approaches)
1. **Zvolený přístup — 3fázový rozvoj `3A → 3B → 3C` nad plochou 2D mřížkou:**
   - M3A rozšiřuje `map_t` o `TERRAIN_FOREST`, `TERRAIN_RUBBLE`, `TERRAIN_TRENCH`, `TERRAIN_ICE`, teplotní/ledovou vrstvu a pole `buildings[64]` (`HOUSE`, `BUNKER`, `WAREHOUSE`, `CANTEEN`) s garrisoningem.
   - `units.c` zavádí `unit_is_vehicle()`, 4 nové třídy (`MG`, `SNIPER`, `MEDIC`, `ARTILLERY`), dynamické počasí + teplotu (zamrzání bahna a řeky, sněžení/vánice, prochladnutí) a přímé i nepřímé cílení budov.
   - `osc_audio.c` automaticky spouští a uklízí `pw-jack sclang audio/iso_sokol_audio.scd` (s novými SynthDefy pro zbraně, zřícení, déšť/sníh/vítr a hrom).
2. **Odmítnutá alternativa — Vše (3A+3B+3C) v jediném obřím diffu:** příliš vysoké riziko regresí a ztráta fokusované revize.
3. **Odmítnutá alternativa — Budovy bez garrisonu:** uživatel výslovně požadoval obsazování budov i zákopové městské boje.

---

## 4. Podrobná specifikace subsystémů (Milestone 3A)

### 4.1 Terény, lesy, zákopy a zamrzání bojiště (`src/map.h/.c`, `src/astar.h/.c`)
Rozšíření `terrain_t` (`TERRAIN_COUNT = 10`):
- `0..6`: `ROAD`, `DEPOT`, `GRASS`, `SAND`, `MUD`, `WATER`, `ROCK` (beze změny čísel!)
- `TERRAIN_FOREST = 7` (les)
- `TERRAIN_RUBBLE = 8` (průchozí ruiny po zřícení budov)
- `TERRAIN_TRENCH = 9` (zákopy s dřevěnou výdřevou)

Ledová/teplotní stavová vrstva uvnitř `map_t`:
- `float temperature_c;` (výchozí `+10.0f °C`, rozsah `-20.0f .. +25.0f °C`)
- `float freeze_level;` (`0.0f .. 1.0f`, plynule roste při `temperature_c < 0.0f` a taje při `temperature_c > 0.0f`)
- `uint8_t ice_broken[MAP_MAX_CELLS];` (`0` = intaktní led/normální, `1` = proražená díra v ledu po výbuchu granátu — neprůchozí voda, znovu zamrzne po `25 s` silného mrazu `<= -6 °C`)
- **Pravidla zamrzání (deterministická s rovnovážným stropem dle teploty):**
  - Cílová rovnovážná úroveň `target_freeze(temperature_c)`:
    - `temperature_c >= 0.0f` → `0.0f` (taje rychlostí `0.08/s`).
    - `-6.0f < temperature_c < 0.0f` → `clamp(0.18f + (-temperature_c) * 0.08f, 0.0f, 0.62f)` (při `-3 °C` se ustálí na `0.42` — bahno ztvrdne, ale řeka zůstává tekoucí!).
    - `temperature_c <= -6.0f` → `clamp(0.70f + (-temperature_c - 6.0f) * 0.05f, 0.70f, 1.00f)` (při `-12 °C` dosáhne `1.00` — řeka pevně zamrzne!).
  - `freeze_level` sleduje `target_freeze` plynule rychlostí `0.12/s` (zmrzlé bahno za ~3.5 s, zamrzlá řeka za ~6 s).
  - `bool map_is_mud_frozen(const map_t* m)`: `m->freeze_level >= 0.35f` (bahno ztvrdne: A\* `105/105`, rychlost `0.95× / 0.92×`).
  - `bool map_is_river_frozen(const map_t* m)`: `m->freeze_level >= 0.70f` (`TERRAIN_WATER` bez `ice_broken[c]` se stane průchozím ledem!).
  - **Jednotná sémantika `map_is_passable(m, tx, ty)`:** vrací `false` na dlaždici aktivní budovy (`m->bldg_at[c] >= 0`) a `true` na neprolomeném zamrzlém ledu (`TERRAIN_WATER && map_is_river_frozen(m) && !m->ice_broken[c]`). Všichni stávající volající v `astar.c` i `units.c` tak automaticky respektují budovy i zamrzlou řeku.
  - Přechod `river_frozen` (zamrznutí/obleva) i proražení díry v ledu zvýší **`m->generation++`**, takže A\* okamžitě najde nové přechody přes led (nebo při oblevě přesměruje zpět na 3 mosty).
  - **Průchodnost na zamrzlé řece (`TERRAIN_WATER` při `river_frozen && !ice_broken`):** pěchota `speed 0.78×` (A\* `130`), vozidla `speed 0.60×` (A\* `175`, riziko proražení pod granáty). Při oblevě (`river_frozen` přejde `true → false`) jsou jednotky stojící na vodě bezpečně odsunuty na nejbližší průchozí břeh (`astar_find_nearest_passable`) s `-15` morálky a `+25` potlačení (nikdo neuvízne ve vodě).
  - Výbuch tankového/dělostřeleckého granátu na zamrzlé vodě nastaví `ice_broken[c] = 1` (a u dělostřelectva i sousední vodní dlaždice v `r <= 1.2`), okamžitě zvýší `m->generation++` a případné jednotky na proražené dlaždici poškodí (`-35 HP`, `+40 supp`) a odhodí na sousední pevnou dlaždici.

| Terén (při normální teplotě) | A\* náklad (Pěch / Voz) | Rychlost (Pěch / Voz) | Spotřeba zásob (P / V) | Krytí přímé škody (P / V) | Krytí potlačení (P / V) | Realistický taktický účinek |
|---|---:|---:|---:|---:|---:|---|
| `TERRAIN_ROAD` | `75 / 75` | `1.33 / 1.33` | `0.75 / 0.75` | `1.20 / 1.05` | `1.30 / 1.10` | Odkrytý asfalt/dlažba — rychlý přesun, smrtící pod palbou `MG` (s intaktní alejí na okraji `0.75×`) |
| `TERRAIN_DEPOT` | `75 / 75` | `1.15 / 1.15` | `0.00 / 0.00` | `1.00 / 1.00` | `0.90 / 0.90` | Zásobovací plocha a týl |
| `TERRAIN_GRASS` | `100 / 100` | `1.00 / 1.00` | `1.00 / 1.00` | `1.00 / 1.00` | `1.00 / 1.00` | Otevřená louka |
| `TERRAIN_SAND` | `115 / 125` | `0.85 / 0.82` | `1.25 / 1.35` | `1.05 / 1.00` | `1.10 / 1.00` | Odkryté písčité břehy |
| `TERRAIN_MUD` *(nezmrzlé)* | `190 / 260` | `0.50 / 0.38` | `1.75 / 2.20` | `0.75 / 1.00` | `0.80 / 1.00` | Hluboké bahno předměstí — tanky váznou až do mrazu (`freeze >= 0.35` → `0.95×`) |
| `TERRAIN_FOREST` *(stojící stromy)* | `145 / 340` | `0.65 / 0.28` | `1.25 / 2.30` | `0.48 / 0.85` | `0.50 / 0.85` | Smíšený les (břízy/smrky/duby): silné krytí pěchoty, tank uvnitř pomalejší palba (`cd × 1.35`). Po zničení stromů na pařezy krytí padá na `0.82×`! |
| `TERRAIN_RUBBLE` | `165 / 300` | `0.55 / 0.32` | `1.35 / 2.20` | `0.40 / 0.80` | `0.45 / 0.80` | Městské trosky — pevné krytí pěchoty, tanky lezou krokem |
| `TERRAIN_TRENCH` | `120 / 380` | `0.78 / 0.25` | `1.05 / 2.50` | `0.28 / 0.90` | `0.30 / 0.90` | Zákop: pěchota stabilnější palba (`cd × 0.88`), chráněna proti přímé palbě, ale zranitelná nepřímou artilerií (`0.75×` místo `0.28×`)! |
| `TERRAIN_WATER` *(led)* | `130 / 185` | `0.76 / 0.56` | `1.30 / 1.60` | `1.25 / 1.10` | `1.25 / 1.05` | Zcela odkrytý kluzký led — riziko proražení granátem |
| `TERRAIN_WATER` *(tekoucí)* / `ROCK` | `0 / 0` | neprůchozí | — | — | — | Neprůchozí |

- **Zničitelné sprity a kovový šrot (`prop_kind[MAP_MAX_CELLS]`, `prop_hp[MAP_MAX_CELLS]`, `scrap[MAP_MAX_CELLS]` v `map_t`):**
  - `typedef enum { PROP_NONE=0, PROP_BIRCH=1, PROP_PINE=2, PROP_OAK=3, PROP_ALLEY_BIRCH=4, PROP_ALLEY_LINDEN=5, PROP_FENCE=6, PROP_WALL=7, PROP_STUMP=8, PROP_RUINED_WALL=9, PROP_SCRAP=10 } map_prop_t;`
  - Každá dlaždice `TERRAIN_FOREST` dostane smíšený strom (`PROP_BIRCH` ~40 %, `PROP_PINE` ~35 %, `PROP_OAK` ~25 %, `hp 45..60`).
  - Okraje hlavních příjezdových cest (přilehlé dlaždice podél silnic) dostávají pravidelné **aleje** (`PROP_ALLEY_BIRCH` / `PROP_ALLEY_LINDEN`, `hp 40`) — pěchota kryjící se na dlaždici s intaktní alejí, zídkou (`PROP_FENCE`/`PROP_WALL`, `hp 35..80`) nebo hromadou kovového šrotu (`PROP_SCRAP`) získává krytí `0.75–0.78×` škod a `0.78×` potlačení!
  - **Destrukce spritů:** výbuchy tanku/dělostřelectva (přímý zásah i splash), těžká palba i **přejetí tankem/dělostřelectvem** ubírají `prop_hp`; při `0` se strom rozštípne na `PROP_STUMP` (`SPR_TREE_STUMP`) a plot/zídka na `PROP_RUINED_WALL` (`SPR_PROP_WALL_RUINED`) s částicemi třísek/cihel (`PARTICLE_DEBRIS`) a prasknutím dřeva/zdiva. **Zničený lesní strom přestává blokovat LOS i dávat hluboké lesní krytí!**
  - **Šrot (`scrap[MAP_MAX_CELLS]`):** zničení tanku/dělostřelectva/náklaďáku přidá `+40..+80` kovu na dlaždici a položí `PROP_SCRAP` (pokud prázdno); zřícení budovy/skladu přidá `+30..+60` šrotu na sutiny (přímá příprava pro těžbu ženisty v Milestone 3D!). Heavy scrap mírně zpomaluje vozidla (`0.84×`).
- **`UNIT_SNIPER` v lese:** rychlost v `TERRAIN_FOREST` má podlahu `0.90×`.
- **Realismus protipancéřové balistiky:** ruční palné zbraně (`SOLDIER`, `MG`, `SNIPER`) proti těžkému pancíři `UNIT_TANK` působí jen minimální odražené poškození (`0.15×`, jiskra odrazu) — proti tankům je nutný vlastní `TANK` nebo `ARTILLERY`; `SNIPER` má naopak ničivý zásah na pěchotu (`44` dmg, `-22` morálky).
- **A\* kompatibilita:** `terrain_move_cost(t)` zůstává nezměněným aliasem (`is_vehicle = false`, bez mrazu); nová `map_tile_move_cost(const map_t* m, int tx, int ty, bool is_vehicle)` a `astar_find_path_ex(..., bool is_vehicle, ...)` respektují aktivní budovy, zamrzlé bahno, zamrzlou řeku i třídu vozidla (`path_req_t.is_vehicle`). `ASTAR_MIN_TERRAIN_COST` zůstává `75u` (přípustná heuristika pro všechny stavy).
- **Přímá viditelnost (`astar_los_clear_ex`):**
  - `bool astar_los_clear_ex(const map_t* m, float x0, float y0, float x1, float y1, int ignore_bldg_a, int ignore_bldg_b);` (`astar_los_clear` volá `-1, -1`).
  - Blokují: okraje mapy, `TERRAIN_ROCK`, aktivní budovy kromě `ignore_bldg_a`/`ignore_bldg_b`, a **stojící stromy hlubokého lesa** (`> 2` mezilehlé dlaždice se stojícím stromem `PROP_BIRCH/PINE/OAK` mimo koncové dlaždice — rozstřílené pařezy `PROP_STUMP` výhled neblokují!).
- **Zákopové město, vinohradské domy a bahnité vesnické předměstí (`map_generate_demo`):**
  - `10–14` tmavých lesních hájů po okrajích (před kreslením silnic).
  - **Centrální městské jádro u středního mostu:** husté bloky detailních **vinohradských činžovních domů** (`BLDG_HOUSE`, 3 fasádní varianty v `building_t.variant`, `12–16` domů) lemující hlavní třídy a náměstí před mostem.
  - **Bahnité vesnické předměstí na okraji a u severního/jižního mostu:** širší pruhy rozježděného `TERRAIN_MUD`, vesnické domky (`BLDG_COTTAGE`, `8–10` nižších domků), `6` betonových bunkrů (`BLDG_BUNKER`, frakce 1) na východních předmostích, `4` sklady (`BLDG_WAREHOUSE`, `2` západ frakce 0, `2` východ frakce 1), `2` polní kantýny (`BLDG_CANTEEN`, `1` západ frakce 0, `1` východ frakce 1).
  - **Zákopové linie (`TERRAIN_TRENCH`):** klikatící se propojená zákopová linie podél východního předmostí mezi bunkry a domy + předsunutá západní zákopová linie, takže přímý čelní průlom městem je obtížný bez potlačení, dělostřelectva a mediků.

---

### 4.2 Zničitelné a obsaditelné budovy + polní kantýna (`src/map.h/.c`, `src/units.h/.c`, `src/render.c`)
V `map_t`:
- `#define MAP_MAX_BUILDINGS 64`
- `typedef enum { BLDG_HOUSE = 0, BLDG_BUNKER = 1, BLDG_WAREHOUSE = 2, BLDG_CANTEEN = 3, BLDG_COTTAGE = 4 } building_kind_t;`
- `building_t`: `int16_t tx, ty; uint8_t w, h; uint8_t kind; uint8_t variant; uint8_t faction; uint8_t occupant_faction; uint8_t occupant_count; uint8_t capacity; float hp, hp_max; float smoke_timer; bool active;`
- `int8_t bldg_at[MAP_MAX_CELLS];` (`-1` = bez budovy, `0..63` = index budovy).

| Typ budovy | Půdorys | HP | Kapacita posádky | Krytí posádky (škoda / potlačení) | Zvláštní efekt |
|---|---:|---:|---:|---|---|
| `BLDG_HOUSE` (0) | `1×1` | `200` | `5` pěšáků | `0.26× / 0.32×` | Detailní vinohradský činžovní dům (3 fasádní varianty), pevný městský opěrný bod a teplý úkryt |
| `BLDG_BUNKER` (1) | `1×1` | `360` | `4` pěšáci | `0.18× / 0.25×` | Betonový bunkr na předmostích, teplý úkryt |
| `BLDG_WAREHOUSE` (2) | `2×2` | `260` | `8` pěšáků | `0.30× / 0.35×` | Sklad v týlu, teplý úkryt |
| `BLDG_CANTEEN` (3) | `1×1` | `180` | `2` pěšáci | `0.35× / 0.40×` | **Polní kantýna:** v okruhu **`5.5` dlaždice** pro vlastní frakci obnovuje morálku `+8.0/s`, snižuje potlačení `-10.0/s`, doplňuje `supply +12.0/s` a **ruší efekt prochladnutí**! |
| `BLDG_COTTAGE` (4) | `1×1` | `120` | `3` pěšáci | `0.34× / 0.40×` | Nižší vesnický domek/stodola na bahnitém předměstí, teplý úkryt |

- **Obsazování (Garrison) a přebírání prázdných budov:**
  - Vstupovat smí jen pěchotní třídy (`!unit_is_vehicle(k)`: `SOLDIER`, `MG`, `SNIPER`, `MEDIC`).
  - Na `unit_t`: `int8_t garrison_bldg;` (`-1` nebo `0..63`), `int8_t enter_bldg;`, `int8_t target_bldg;`.
  - **Obsazení a převzetí prázdné budovy:** prázdnou aktivní budovu (`occupant_count == 0`, včetně vyčištěného nepřátelského bunkru, skladu nebo kantýny!) může pěchota obsadit a tím **převzít její `b->faction = u->faction`** (např. dobytí nepřátelské kantýny nebo bunkru v celku!).
  - **Bezpečnost smíšeného výběru při `RMB`:**
    - Pokud je vybraná skupina obsahující **pěchotu** a hráč klikne `RMB` na prázdnou neutrální/vlastní budovu nebo budovu s volným místem pro frakci 0: pěchota dostane `enter_bldg = bid`, zatímco případná doprovodná vozidla dostanou obyčejný přesun vedle budovy (**nikdy na ni nestřílejí!**).
    - Vozidla nastaví `target_bldg = bid` při `RMB` na budovu **obsazenou nepřítelem** nebo na **nepřátelskou budovu (`b->faction == 1`)**, případně pokud jsou vybrána **výhradně vozidla** a hráč záměrně klikne `RMB` na prázdný neutrální dům (demolice pro uvolnění palebného pole).
    - Při přiblížení pěchoty s `enter_bldg == bid` na `<= 1.65` dlaždice (a volné kapacitě) vstoupí (`garrison_bldg = bid`, `x/y` = střed budovy, `state = IDLE`, `occupant_faction = b->faction = u->faction`, `occupant_count++`).
  - **Výstup:** jakýkoli pohybový rozkaz (`units_order_move`) pro vybranou posádkovou jednotku, klávesa **`[K]`** (vysadit vybrané posádkové jednotky / posádku vybrané budovy) nebo panika **`PSYCH_ROUTED`** vysadí jednotku na nejbližší průchozí dlaždici (`astar_find_nearest_passable`); když `occupant_count == 0`, `occupant_faction = DEPOT_FACTION_NEUTRAL`.
  - **Výběr posádky:** `LMB` na budovu obsazenou frakcí 0 vybere všechny vlastní jednotky uvnitř; `render.c` kreslí drobný frakční štítek s počtem posádky a u `BLDG_CANTEEN` teplou jantarovou auru `5.5` dlaždice.
- **Palba na budovy a jednotná cesta zásahu `apply_building_hit()`:**
  - **Cílení (`target_bldg`):** jednotky s `target_bldg = bid` mimo dostřel/LOS se samy po A\* přiblíží na dostřel a pálí do zřícení (u dělostřelectva bez nutnosti LOS).
  - **Automatická palba:** tanky a dělostřelectvo pálí na nepřátelské budovy (`b->faction != u->faction && b->faction != DEPOT_FACTION_NEUTRAL`) v dosahu, pokud není v dostřelu žádná nepřátelská jednotka; všechny bojové jednotky mohou střílet na nepřátelskou posádku uvnitř budovy (posádka sama střílí ven s bonusem **`+1.5` k dostřelu**).
  - **Jednotná funkce `apply_building_hit()`:** každá přímá střela směřující na posádkovou jednotku (`tgt->garrison_bldg >= 0`) i na `target_bldg >= 0` prochází toutéž funkcí:
    1. Aplikuje strukturální škodu budově ze sloupce **`dmg_veh`** × násobič třídy: pěchota `0.20×` dům/sklad/kantýna/domek, `0.10×` bunkr; `TANK` `1.25×` (`72.5` dmg → 3 rány činžák, 5 bunkr); `ARTILLERY` `2.60×` (`143` dmg → 2 granáty činžák, 3 bunkr).
    2. Aplikuje krytou škodu posádce uvnitř: pěchotní zbraň zasáhne **1** obránce za `dmg_inf * bldg_cover_dmg`; tank/dělostřelectvo zasáhne primárního obránce za `dmg_inf * bldg_cover_dmg` a ostatní členy posádky za `0.50×` této snížené hodnoty (potlačení `supp * bldg_cover_supp` pro celou posádku).
    3. Tankový/dělostřelecký splash (`r = 2.5 / 3.2`) dopadající vedle nepoškozené budovy volá `apply_building_hit()` s faktorem `0.55×` (bez dvojího zásahu u budovy, která už byla přímým cílem).
  - **Chytrý 4fázový stav budovy (`building_damage_stage(b)`):**
    - `0 = INTACT` (`hp > 70 %`): plný sprite, plné krytí a tepelná izolace proti mrazu.
    - `1 = DAMAGED` (`36 % .. 70 %`): rozbitá okna, praskliny, slabý kouř; mírně oslabená tepelná izolace (`0.5×` ochrany proti mrazu).
    - `2 = SHELL` (`1 % .. 35 %`, stalingradská vyhořelá skořápka): propadlá střecha, zubaté cihlové zdi, žhnoucí uhlíky a hustý kouř; **stále obsaditelná pěchotou** jako zřícený pevný opěrný bod (krytí zůstává silné, ale bez ochrany před mrazem a bez bonusu kantýny — zničená kuchyňská střecha!).
    - `3 = COLLAPSED` (`hp <= 0`): `active = false`, `bldg_at[] = -1`, dlaždice půdorysu → `TERRAIN_RUBBLE` + `PROP_SCRAP` (`+30..+60` šrotu), **`m->generation++`**. Každý člen posádky uvnitř obdrží **`70 %` `hp_max`** + `+65` potlačení + `-30` morálky; přeživší jsou vysazeni na nové `TERRAIN_RUBBLE`, padlí zahynou (`kill_unit`). Okolí do `3.0` dlaždic obdrží `+35` potlačení, vzniknou částice cihlové suti/kouře/jisker a událost `AUDIO_EVT_COLLAPSE` (`/iso/collapse`).
- **Počáteční posádka východní linie:** `units_spawn_demo_army` umístí po `1–2` jednotkách frakce 1 (`MG`/`SOLDIER`) přímo do východních bunkrů a klíčových vinohradských domů u mostu (s `post_x/y` nastaveným na nejbližší volnou sousední dlaždici).

---

### 4.3 Sedm pozemních typů jednotek (`src/units.h/.c`, `src/atlas.h/.c`)
Zachováváme beze změny stávající M1/M2 statistiky pro `SOLDIER`, `TANK` a `SUPPLY` (nulová regrese stávajících 32 testů!) a přidáváme 4 nové třídy (`MG`, `SNIPER`, `ARTILLERY`, `MEDIC`). Jednotný predikát `unit_is_vehicle(k)`: `true` pro `TANK`, `SUPPLY`, `ARTILLERY`; `false` pro `SOLDIER`, `MG`, `SNIPER`, `MEDIC`.

| Typ (`unit_kind_t`) | Třída / Sprite | HP | Rychlost | Dostřel (min–max) | Kadence | Škoda (pěch / voz) | Potlačení (přímé / splash) | Morálka | Munice / Náklad | Podíl v armádě |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `UNIT_SOLDIER` (0) | Pěchota `6×8` | `100` | `2.10` | `0–5.5` | `0.75 s` | `14 / 8` | `+22 / —` | `-7` | `30` | `46 %` |
| `UNIT_TANK` (1) | Vozidlo `20×16` | `300` | `2.80` | `0–9.0` | `2.10 s` | `58 / 58` | `+55 / +25 (r=2.5)` | `-24` | `24` | `14 %` |
| `UNIT_SUPPLY` (2) | Vozidlo `18×14` | `150` | `2.50` | `aura 2.5` | `—` | `—` | `—` | `—` | `600 sup / 400 ammo` | `7 %` |
| `UNIT_MG` (3) | Pěchota `7×8` | `95` | `1.45` | `0–7.5` | `0.34 s` | `8 / 3` | `+26 / —` | `-6` | `48` | `11 %` |
| `UNIT_SNIPER` (4) | Pěchota `6×8` | `80` | `2.25` | `0–10.5` | `2.40 s` | `44 / 6` | `+32 / —` | `-18` | `14` | `7 %` |
| `UNIT_ARTILLERY` (5) | Vozidlo `20×16` | `190` | `2.00` | `4.0–14.5` | `4.20 s` | `65 / 55` | `+75 / +40 (r=3.2)` | `-32` | `8` | `6 %` |
| `UNIT_MEDIC` (6) | Pěchota `6×8` | `85` | `2.15` | `léč. aura 2.5` | `—` | `—` | `—` | `—` | `cargo_supply 240` (lékárna) | `9 %` |

- **`UNIT_MG`:** při pohybu (`speed >= 0.35`) kadence `2.0×` pomalejší; stacionárně nebo v bunkru/zákopu masivně přibíjí pěchotu.
- **`UNIT_SNIPER`:** v lese rychlost `0.90×`, přesná ničivá palba proti pěchotě, slabý proti pancíři a budovám.
- **`UNIT_ARTILLERY`:** nepřímá parabolická palba (`tracer.kind == 4`, výškový oblouk) **přes skály, lesy i budovy** v rozsahu `[4.0, 14.5]`. Poškozuje budovy (`2.60×`) i proraží led na řece; jen `8` granátů → nutná podpora `UNIT_SUPPLY`.
- **`UNIT_MEDIC`:** neozbrojený zdravotník (bílý kříž na helmě/rukávu). V okruhu **`2.5` dlaždice** aktivně ošetřuje zraněnou vlastní pěchotu (`+14 HP/s`, spotřebovává `cargo_supply` lékárny, doplňované u depa / `SUPPLY` / `CANTEEN`), uklidňuje potlačení (`-12 supp/s`) a přidává `+1.5/s` morálky. Pokud stojí v klidu (`IDLE`) a do `6.0` dlaždic je zraněný vlastní pěšák (`hp < 0.85 * hp_max`), medik k němu automaticky přiběhne! Při výběru kreslí měkkou zelenobílou elipsu `2.5` dlaždice a při léčení vypouští mikro zelené částice `+`.

---

### 4.4 Dynamické počasí a teplota (`weather_state_t` v `unit_world_t`)
- `typedef enum { WEATHER_CLEAR = 0, WEATHER_RAIN = 1, WEATHER_FOG = 2, WEATHER_STORM = 3, WEATHER_COUNT = 4 } weather_kind_t;`
- Teplotní režim v `map_t` / `weather_state_t`: `temperature_c` se pozvolna mění v cyklu (`auto_temp`, perioda `90 s` mezi `+12 °C` a `-12 °C`), nebo ručně klávesou **`[Z]`** přes pevné stupně `+12 °C` (mírné) → `-3 °C` (mráz/zmrzlé bahno) → `-12 °C` (tuhý mráz/zamrzlá řeka + sníh) → `AUTO` (návrat na automatický cyklus). Stisk `[Z]` na pevný stupeň pozastaví `auto_temp`, aby teplota během boje sama neutekla. Klávesa **`[O]`** cykluje počasí `CLEAR → RAIN → FOG → STORM` (při `temperature_c <= 0 °C` se `RAIN` mění na **Sněžení** a `STORM` na **Vánici**).
- **Vyjmutí dělostřelectva z přímých postihů počasí:** koeficienty zkrácení dostřelu počasím platí **výhradně pro přímou palbu (`SOLDIER`, `MG`, `SNIPER`, `TANK`)**; balistický dostřel `UNIT_ARTILLERY` (`4.0–14.5`) počasí nezkracuje (v M3B jej přirozeně omezí kratší dohled průzkumníků v mlze/vánici).

| Počasí | Přímý dostřel (`range`) | Vlhký terén mimo silnice (P / V) *(nad 0 °C)* | Morálka odkrytých jednotek | Vizuál & SC audio |
|---|---:|---:|---:|---|
| `WEATHER_CLEAR` | `1.00×` | `1.00 / 1.00` | `0` | čistý obraz (při mrazu jinovatka/led) |
| `WEATHER_RAIN` / `SNOW` | `0.90×` (`0.82×` sníh) | `0.90 / 0.80` | `0` | šikmé kapky deště / padající bílý sníh + `\iso_weather` |
| `WEATHER_FOG` | `0.65×` | `0.96 / 0.94` | `0` | chladná mlžná clona + tichý vítr `\iso_weather` |
| `WEATHER_STORM` / `BLIZZARD` | `0.78×` (`0.68×` vánice) | `0.82 / 0.68` | `-0.8/s` (mimo kryt) | hustý déšť/vánice + blesky (`9–18 s`) + `\iso_thunder` |

- **Vliv mrazu (`temperature_c < 0 °C`) na bojiště:**
  - **Rychlost:** pod `-5 °C` zpomalení pěchoty v otevřeném poli `0.88×` (při `<= -10 °C` `0.82×`), zatímco **zmrzlé bahno zrychluje tanky na `0.92×`**!
  - **Viditelnost / dostřel:** tuhý mráz se sněhem/vánicí zkracuje přímý dostřel (`0.82×` / `0.68×`) a posouvá paletu terénu do chladné zimní jinovatky (`render.c`).
  - **Morálka & teplo:** odkryté jednotky mimo budovu, zákop, les, depo a kantýnu ztrácejí v mrazu `-0.5/s` (při `<= -10 °C` `-1.2/s`) morálky a spotřebovávají `+35 %` zásob; **uvnitř obsazené budovy nebo v okruhu `5.5` dlaždice u vlastní `BLDG_CANTEEN` je postih mrazu nulový**!

---

### 4.5 Automatické spuštění SuperCollideru („sound on“) a nové syntézy
- **`src/osc_audio.h/.c`:**
  - Přidáno `int sc_pid;` (`-1`, pokud aplikace proces nevlastní) a `bool osc_audio_launch_sc(osc_audio_t* a, const char* script_path)`.
  - Voláno z `main.c` při startu (když `!cli_no_audio && smoke_frames <= 0`) a při manuálním zapnutí `[U]` (mimo `osc_audio_set_enabled`, aby unit testy nikdy nespouštěly externí proces!).
  - Před spuštěním otestuje dočasným UDP `bind(127.0.0.1:port)`, zda port již nedrží externí `sclang`; pokud ne, najde `audio/iso_sokol_audio.scd` (CWD nebo relativně k `/proc/self/exe`), přes `fork()` + `setpgid(0, 0)` + `PIPEWIRE_LATENCY=1024/48000` + `QT_QPA_PLATFORM=offscreen` (log `/tmp/iso_sokol_sc.log`, stdin `/dev/null`) spustí `pw-jack sclang [-u <port>] <script>` (s fallbackem na `sclang`).
  - `osc_audio_shutdown()` + `atexit` pošle `SIGTERM` procesové skupině `-sc_pid`, čeká až `250 ms` přes `waitpid(WNOHANG)` a případně uklidí `SIGKILL`.
  - `[U]` při ztlumení pošle `/iso/weather [0, 0.0, 0]` pro okamžité utišení deště/větru.
- **Nové OSC zprávy a SynthDefy v `audio/iso_sokol_audio.scd`:**
  - `/iso/fire [kind, pan, amp]`: `0` rifle, `1` cannon, `2` `\iso_mg`, `3` `\iso_sniper`, `4` `\iso_arty`.
  - `/iso/collapse [kind, pan, amp]`: `\iso_collapse` (dunění zdiva + sypání trosek).
  - `/iso/weather [weather_kind, intensity, thunder_flag]`: spojitá stereofonní smyčka `\iso_weather` (hladký `Lag.kr` přechod déšť/vítr/vánice) + jednorázový `\iso_thunder` při `thunder_flag == 1`.

---

### 4.6 Klávesové zkratky bez kolizí (`src/main.c`)
- Zachováno: `WASD`/šipky (kamera), `LMB` (výběr / dvojklik stejný typ / klik na obsazenou budovu), `RMB` (pohyb / vstup do budovy / útok na budovu), `1–4` (velikost armády), `T` (útok frakce 0), `P` (čáry pohybu), `E` (dostřely nepřítele), `U` (zvuk), `G` (mřížka), `H` (HUD), `Space` (pauza), `F`/`X`/`V` (debug palba/zranění/zásoby), `B`/`R`/`M` (štětce rock/road/mud).
- **Nové klávesy (nulová kolize):**
  - **`[O]`** — přepnutí počasí (`CLEAR → RAIN → FOG → STORM`).
  - **`[Z]`** — přepnutí teploty (`+12 °C` → `-3 °C` mráz/tvrdé bahno → `-12 °C` tuhý mráz/zamrzlá řeka).
  - **`[K]`** — evakuace/výstup vybraných jednotek z budov (garrison).
  - **`[L]`** — štětec `TERRAIN_FOREST`, **`[N]`** — štětec `TERRAIN_TRENCH`.

---

## 5. Rozvržení atlasu `512×512` (`y = 172..511`)
- `y = 176`: `SPR_TILE_FOREST_FLOOR`, `SPR_TILE_RUBBLE`, `SPR_TILE_TRENCH`, `SPR_TILE_ICE` (4 × `32×16`), `SPR_TREE_BIRCH`, `SPR_TREE_PINE`, `SPR_TREE_OAK`, `SPR_TREE_LINDEN` (4 × `22×26`), `SPR_TREE_STUMP` (`18×12`), `SPR_PROP_FENCE`, `SPR_PROP_WALL`, `SPR_PROP_WALL_RUINED`, `SPR_PROP_SCRAP0`, `SPR_PROP_SCRAP1` (`24×14`).
- `y = 208`: `SPR_MG_WALK0/1/CRAWL` (`7×8` × 24 = `216` px), `SPR_SNIPER_WALK0/1/CRAWL` (`6×8` × 24 = `192` px).
- `y = 222`: `SPR_MEDIC_WALK0/1/CRAWL` (`6×8` × 24 = `192` px), `SPR_ICON_HEAL` (`3×3`), `SPR_ICON_GARRISON` (`5×5`), `SPR_ICON_COLD` (`3×3`).
- `y = 238`: `SPR_ARTY_BASE` (`20×16` × 16 směrů = `352` px), `SPR_WRECK_ARTY` (`20×16`).
- `y = 262`: 3 varianty vinohradských činžovních domů × 3 stavy (`OK`/`DMG`/`SHELL`, `32×34` × 9 = `306` px), `SPR_BLDG_COTTAGE_OK/DMG/SHELL` (`28×22` × 3 = `90` px).
- `y = 300`: `SPR_BLDG_BUNKER_OK/DMG/SHELL` (`32×22` × 3), `SPR_BLDG_CANTEEN_OK/DMG/SHELL` (`32×28` × 3), `SPR_BLDG_WAREHOUSE_OK/DMG/SHELL` (`56×38` × 3 = `174` px).
- Zůstává `> 160` px vertikální rezervy pro Milestone 3B/3C/3D (`RADAR`, `HOSPITAL`, `DRONE`, `AA`, `ENGINEER`, velitelské ikony, krátery); `test_atlas_integrity` kontroluje nulové překryvy všech spritů.

---

## 6. Ponecháno na implementátorovi (Left to Builder)
- Přesné pixelové barvy a stínování budov, kantýny, stromů, zákopů, ledu a 4 nových jednotek v `src/atlas.c`.
- Přesná poloha jednotlivých městských bloků, zákopových úseků a lesních hájů v `map_generate_demo` (při zachování průjezdnosti 3 mostů, dep a volných nástupních ploch).
- Přesné parametry filtrů a mixu nových SynthDefů v `audio/iso_sokol_audio.scd`.
- Kompaktní formát zobrazení teploty (`+10C`/`-12C`), počasí (`CLR/RAIN/SNOW/FOG/STRM/BLIZ`) a stavu ledu/posádek v HUD (`Semplice Regular 8px`).
