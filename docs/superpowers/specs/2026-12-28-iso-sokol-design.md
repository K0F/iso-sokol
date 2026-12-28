# Design: `iso-sokol` — Izometrický 2D sprite engine (tiny pixel C&C styl) v C11 + Sokol

**Datum:** 2026-12-28  
**Stav:** Návrh (Milestone 1: Mapa + Jednotky s logisticko-taktickým modelem + Efektivní A\* + Instanced Render)  
**Cílový repozitář:** `~/src/iso-sokol` *(výchozí cesta; po schválení se tento dokument uloží do `docs/superpowers/specs/2026-12-28-iso-sokol-design.md`)*

---

## 1. Záměr a kontext

Cílem je čistý, bezbalastový 2D izometrický taktický RTS sprite engine v C11 nad knihovnou [Sokol](file:///home/kof/src/sokol), inspirovaný klasickými hrami Command & Conquer / Close Combat s **miniaturním „tiny pixel“ měřítkem** (voják má jen několik pixelů, stovky pěšáků a doprovodné techniky na jednom bojišti) a hlubším simulačním modelem jednotek (**omezená munice, zásobování, morálka, zkušenosti, zranění**).

První milník staví nosné jádro: **izometrickou terénní mapu se zásobovacími body, tiny-pixel jednotky s plným datovým modelem taktických atributů napojeným na pohyb/A\*, efektivní bezalokační A\* se spojitým steeringem a instanced sprite vykreslování** doplněné o RTS ovládání, debug vizualizace a sandbox příkazy pro živé otestování všech mechanik pohybu, logistiky a morálky.

---

## 2. Cíle, necíle a anticíle

### Cíle (Milestone 1)
1. **Izometrická 2:1 dimetrická mapa (`32×16` nativních px na dlaždici, výchozí zoom `2.0×` → `64×32` na obrazovce, rozsah zoomu `1×–4×`)** s výchozí velikostí `128×128` (max `256×256`), terénními vahami (silnice, tráva, písek, bahno), překážkami (voda, skála) a **zásobovacími depy** (`TERRAIN_DEPOT`).
2. **Tiny-pixel měřítko jednotek:**
   - **`UNIT_SOLDIER` (hlavní typ, ~80 % výchozí armády):** miniaturní voják o velikosti **`6×8` nativních pixelů** (8 směrů, 2 snímky chůze, snímek plazení/těžkého zranění), malý poloměr (`0.18` dlaždice) umožňující seskupit 4 pěšáky na jedinou dlaždici jako družstvo.
   - **`UNIT_TANK` (~12 %):** kompaktní tank **`20×16` nativních pixelů** (16 směrů, poloměr `0.36` dlaždice).
   - **`UNIT_SUPPLY` (~8 %):** zásobovací náklaďák **`18×14` nativních pixelů** (16 směrů, poloměr `0.32` dlaždice), pojízdný zdroj munice a zásob pro okolní jednotky.
3. **Takticko-logistický stav jednotek od prvního dne (v datovém modelu i napojený na pohyb/A\*):**
   - **Omezená munice (`ammo`, `ammo_max`):** sledována u každé jednotky, doplňuje se v dosahu depa nebo zásobovacího vozu (`UNIT_SUPPLY`), připravena pro budoucí bojovou vrstvu.
   - **Zásobování (`supply`, `supply_max`):** pozvolně ubývá při pohybu (rychleji v bahně/písku); při vyčerpání (`supply == 0`) klesá rychlost pohybu a morálka. Doplňuje se automaticky v dosahu `TERRAIN_DEPOT` nebo `UNIT_SUPPLY` (který má vlastní větší zásobník `cargo_supply`/`cargo_ammo` doplňovaný v depu).
   - **Morálka (`morale ∈ [0, 100]`):** ovlivněna zraněním, vyčerpáním zásob a blízkostí vlastních jednotek (sousedé ze spatial hashe morálku stabilizují). Při poklesu pod práh paniky (`morale < 20`) přechází jednotka do stavu `ROUTED` a **automaticky přes A\* ustupuje k nejbližšímu zásobovacímu depu**, dokud se morálka nezotaví (`>= 45`).
   - **Zkušenosti (`xp`, `rank`: `0=nováček`, `1=zkušený`, `2=veterán`, `3=elita`):** zvyšují odolnost proti ztrátě morálky, rychlost zotavení morálky a mírně efektivitu přesunu (`+0/+4/+8/+12 %`).
   - **Zranění (`hp`, `hp_max`, `injury`: `0=zdravý`, `1=lehce zraněný`, `2=těžce zraněný`):** lehké zranění snižuje rychlost na `70 %`, těžké na `35 %` (u pěšáka přepíná na plazící sprite), snižuje morálku; v dosahu depa / zásobovacího bodu se lehce/těžce zranění postupně ošetřují.
4. **Vykreslování stovek jednotek (300–1024) v 60 FPS na `t520`** přes hardware instancing (`sokol_gfx`), frustum culling terénu a hloubkové řazení entit podle `(x + y)`.
5. **Efektivní bezalokační mřížkový A\*:**
   - předalokované ploché pole uzlů s generačním razítkem (`O(1)` reset bez `memset`/`malloc`),
   - 8směrný pohyb s přípustnou váženou oktilovou heuristikou a striktním zákazem sekání rohů překážek,
   - binární min-halda s indexovaným `decrease-key`,
   - bezpečné vyhlazení cesty (supercover LOS string-pulling respektující ceny terénu),
   - časově rozpočtovaná fronta dotazů na snímek (`path_queue_t`) s deduplikací na jednotku,
   - spirálové BFS přidělování cílových pozic (pro pěchotu balení 2×2 pod-sloty na dlaždici, pro vozidla 1 dlaždice na vozidlo).
6. **Procedurální pixel-art atlas při startu** (`512×512` RGBA8, `SG_FILTER_NEAREST`) přes abstrakci `sprite_id -> sprite_rect_t`, snadno zaměnitelný za externí PNG/SHP spritesheet.
7. **Oddělené simulační jádro bez GPU/X11** + automatická headless testovací a benchmarkovací sada (`make test`, `make bench`) pod ASan/UBSan.

### Necíle (odloženo po Milestone 1)
- Aktivní střelba, projektily, linie viditelnosti (LOS) pro zbraně, výpočet zásahů, AI protivníka, stavba budov, ekonomika, mlha války (fog of war), zvuk, síťový lockstep. *(Atributy munice, zranění, morálky a XP lze v Milestone 1 testovat přes dedikované sandbox klávesy pro simulaci palby/potlačení/zranění/udělení XP na vybraných jednotkách.)*
- Načítání map nebo PNG/SHP ze souborů z disku.
- Plnohodnotné RTS menu / minimapa (v1 používá jen kompaktní `sokol_debugtext` telemetrii a inspektor vybrané jednotky).

### Anticíle (co by znamenalo selhání)
- Zasekávání snímků při hromadném rozkazu pro 500–1000 jednotek najednou.
- Jakékoliv `malloc`/`free` nebo celomapový `memset` uvnitř herního snímku nebo jednotlivého dotazu A\*.
- Procházení jednotek skrz vodu/skálu, sekání rohů překážek nebo kolaps davu na jediný bod.
- Přeplácaný vizuál (obří healthbary přebíjející miniaturní `6×8` px vojáky) — stavové indikátory na mapě musí zůstat miniaturní (`1–3` px) a čitelné.
- Neschopnost spustit binárku nativně na `t520` (Intel HD 3000) bez `MESA_GL_VERSION_OVERRIDE`.
- Externí build závislosti (žádný CMake, SDL ani C++).

---

## 3. Hardwarová a technická omezení

- **Primární cílový uzel `t520`:** Arch Linux `x86_64`, Mesa Intel HD Graphics 3000 (SNB GT2). Podporuje maximálně **OpenGL 3.3 Core** a **OpenGL ES 3.0 (EGL/X11)** — nepodporuje OpenGL 4.1/4.3.
- **Sokol:** lokální checkout [~/src/sokol](file:///home/kof/src/sokol) (revize `09558a10`, `sg_view` API, `sokol_app.h`, `sokol_gfx.h`, `sokol_glue.h`, `sokol_log.h`, `sokol_time.h`, `util/sokol_gl.h`, `util/sokol_debugtext.h`).
- **Shader kompilátor:** `/home/kof/.local/bin/sokol-shdc` podporuje `glsl410` (`SOKOL_GLCORE`) a `glsl300es` (`SOKOL_GLES3`), nikoliv `glsl330`. Stejně tak vestavěné shadery `sokol_gl.h` a `sokol_debugtext.h` používají `glsl410` pro `SOKOL_GLCORE` a `glsl300es` pro `SOKOL_GLES3`.
- **Volba backendu *(moje rozhodnutí)*:**
  - Výchozí build (`BACKEND=gles3`) používá **`SOKOL_GLES3`** s explicitním `.gl.major_version = 3, .gl.minor_version = 0` v `sapp_desc` (`-lEGL -lGLESv2 -lX11 -lXi -lXcursor -ldl -lm -lpthread`). OpenGL ES 3.0 nativně podporuje `glDrawElementsInstanced` / `SG_VERTEXSTEP_PER_INSTANCE` i všechny utility Sokolu a běží nativně na `t520`, `bazina`, `boxC` (RPi4) i `kapr`.
  - Volitelný `make BACKEND=glcore` přepíná na `SOKOL_GLCORE` (`-lGL ...`) pro desktopové GL 4.1+ karty (`bazina`).
  - Jediný `src/sprite.glsl` se překládá přes `sokol-shdc -l glsl410:glsl300es -f sokol --ifdef` do commitovaného `src/sprite.glsl.h`, takže `make` funguje i bez nainstalovaného `sokol-shdc`.
- **Jazyk a build:** čisté C11 (`-std=c11 -Wall -Wextra`), jednoduchý `Makefile`.

---

## 4. Zvažované přístupy

| Přístup | Popis | Kompromisy | Stav |
|---|---|---|---|
| **A — Instanced Sokol + bezalokační rozpočtovaný A\*** | Vlastní GLSL instanced sprite pipeline (`sokol-shdc`), plochý A\* s generačním razítkem, indexovanou min-haldou, časovým rozpočtem na snímek, LOS vyhlazením a spatial-hash oddělováním. Modulární C11 + headless testy. | Trochu více úvodní infrastruktury (shader + fronta A\*), ale čisté škálování na 1000+ miniaturních spritů v 60 FPS na HD 3000 bez technického dluhu. | **Zvoleno uživatelem** |
| **B — Hierarchický HPA\* + instanced Sokol** | Rozdělení mapy na clustery s hraničními portály a dvoustupňový A\*. | Výhodné pro obří mapy `512×512+`; na klasických C&C rozměrech (`64×64`–`256×256`) přidává složitou invalidaci grafu bez reálného přínosu oproti A. | Zamítnuto |
| **C — Jednosouborový `sokol_gl` prototyp + synchronní A\*** | Vykreslování quadů z CPU přes `sokol_gl` bez shaderu, synchronní A\* na klik. | Nejrychlejší prototyp, ale slabší propustnost CPU→GPU a záseky při hromadném rozkazu. | Zamítnuto |

---

## 5. Architektura modulů

### Rozdělení souborů (`~/src/iso-sokol/`)
```
iso-sokol/
├── Makefile
├── docs/superpowers/specs/2026-12-28-iso-sokol-design.md
├── src/
│   ├── iso.h           # 2:1 dimetrická projekce (32×16 nativně), inverzní picking, frustum bounds
│   ├── map.h / map.c   # terénní mřížka, ceny průchodu, depa, deterministický generátor, živá editace
│   ├── astar.h / astar.c # bezalokační A* (generační razítko, min-halda), LOS vyhlazení, fronta, BFS sloty
│   ├── units.h / units.c # simulace jednotek (munice, zásoby, morálka, XP, zranění), spatial hash, steering
│   ├── atlas.h / atlas.c # procedurální 512×512 tiny pixel-art atlas + tabulka sprite_rect_t
│   ├── sprite.glsl     # Vulkan-GLSL instanced sprite shader
│   ├── sprite.glsl.h   # předgenerovaný sokol-shdc výstup (glsl410 + glsl300es)
│   ├── render.h / render.c # Sokol GFX pipeline, frustum-cull terén, depth-sorted entity, mini indikátory, HUD
│   └── main.c          # sokol_app smyčka, fixní 60 Hz tick, kamera, výběr, rozkazy, sandbox testy
└── tests/
    └── test_engine.c   # headless ověřovací testy (ASan/UBSan) + A* / simulace benchmark
```

---

### 5.1 Souřadnicový systém a projekce (`iso.h`)
- **Světový prostor:** spojité souřadnice dlaždic `(wx, wy) ∈ [0, W) × [0, H)`. Dlaždice `(tx, ty)` pokrývá `[tx, tx+1) × [ty, ty+1)`, střed `(tx + 0.5f, ty + 0.5f)`.
- **Dimetrická 2:1 projekce** (`TILE_W = 32.0f`, `TILE_H = 16.0f`, `HALF_W = 16.0f`, `HALF_H = 8.0f`), osa Y dolů:
  - `iso_x = (wx - wy) * HALF_W`
  - `iso_y = (wx + wy) * HALF_H`
- **Inverzní projekce (kurzor → svět):**
  - `wx = 0.5f * (iso_x / HALF_W + iso_y / HALF_H)`
  - `wy = 0.5f * (iso_y / HALF_H - iso_x / HALF_W)`
- **Hloubkový klíč (painter's order):** `depth = wx + wy` vzestupně odzadu dopředu.

### 5.2 Mapa, terén a zásobovací depa (`map.h` / `map.c`)
- Max. rozměr `MAP_MAX_W = 256`, `MAP_MAX_H = 256`; výchozí demo mapa `128×128`.
- Plochá pole `terrain[W * H]` (`uint8_t`), `variant[W * H]` (`uint8_t`), seznam pozic zásobovacích dep (`depot_x/y`, max `16` dep na mapě) a čítač `uint32_t generation` (inkrementovaný při každé změně dlaždice).
- Typy terénu (celočíselné ceny `×100` pro přesnost A\*):
  - `TERRAIN_ROAD` (`0`): cena `75`, rychlost `1.33f`, spotřeba zásob `0.75×`
  - `TERRAIN_DEPOT` (`1`): cena `75`, rychlost `1.15f`, průchozí zásobovací uzel (doplňuje munici, zásoby a ošetřuje zranění v okruhu `3.0` dlaždic)
  - `TERRAIN_GRASS` (`2`): cena `100`, rychlost `1.00f`, spotřeba zásob `1.00×`
  - `TERRAIN_SAND` (`3`): cena `115`, rychlost `0.87f`, spotřeba zásob `1.25×`
  - `TERRAIN_MUD` (`4`): cena `180`, rychlost `0.55f`, spotřeba zásob `1.70×`
  - `TERRAIN_WATER` (`5`): neprůchozí (`0`)
  - `TERRAIN_ROCK` (`6`): neprůchozí (`0`)
- **Deterministický generátor demo mapy:** řeka se 3 mosty/silničními přechody, silniční síť spojující **2 zásobovací depa** (západní základna a východní předsunuté depo), skalní průsmyky a bahenní pole.

### 5.3 Efektivní A\* a fronta cest (`astar.h` / `astar.c`)
- **Jednorázově alokovaný kontext (`astar_ctx_t`)** pro `N = W * H` buněk:
  - `g_score[N]` (`uint32_t`), `parent[N]` (`int32_t`), `stamp[N]` (`uint32_t`), `state[N]` (`uint8_t`: `0=none, 1=open, 2=closed`), `heap_pos[N]` (`int32_t`).
  - **Reset v `O(1)`:** `ctx->gen++` (při přetečení zpět na `1` jednorázový `memset(stamp, 0)`). Žádné alokace ani `memset` při hledání.
  - **Indexovaná binární min-halda:** `{ uint32_t f; uint32_t h; int32_t cell; }` s `decrease-key` v `O(log N)` přes `heap_pos[cell]`. Tie-break preferuje nižší `h` (vyšší `g`).
- **Náklad hrany a přípustná heuristika:**
  - Cena kroku do `next`: `move_cost = ((diag ? 141u : 100u) * terrain_cost(next)) / 100u`.
  - Přípustná oktilová heuristika s `MIN_TERRAIN_COST = 75` (cena silnice/depa):  
    `h(a, b) = (75u * (100u * max(dx, dy) + 41u * min(dx, dy))) / 100u`.  
    Zaručuje optimálnost A\* i při přítomnosti silnic.
- **Striktní zákaz sekání rohů:** diagonální krok `(x, y) → (x+dx, y+dy)` je povolen pouze tehdy, jsou-li průchozí cílová buňka i obě sousední ortogonální buňky `(x+dx, y)` a `(x, y+dy)`.
- **Ošetření neprůchozích a nedosažitelných cílů:**
  - Neprůchozí cíl (klik do vody/skály): ohraničené spirálové hledání nejbližší průchozí buňky (poloměr `16`).
  - Nedosažitelný ostrov: režim `ASTAR_MODE_EXACT` (vrátí `ASTAR_NO_PATH`) a `ASTAR_MODE_PARTIAL` (vrátí cestu k dosaženému uzlu s nejmenším `h` k cíli — výchozí pro rozkazy jednotkám).
- **Bezpečné vyhlazení cesty (supercover LOS string-pulling):**
  - Zkratka `A → C` projde supercover mřížkovou úsečkou (včetně rohových sousedů při současném X/Y kroku). Přijme se pouze tehdy, jsou-li všechny dotčené buňky průchozí **a zároveň** vážená cena přímého úseku nepřevyšuje součet cen původního podúseku A\*.
- **Časově rozpočtovaná fronta (`path_queue_t`):**
  - Fixní kruhový buffer (`2048` slotů) s tabulkou `unit_slot[MAX_UNITS]` pro **`O(1)` deduplikaci** (nový rozkaz téže jednotce přepíše čekající požadavek; prioritní příznak pro panický ústup `ROUTED`).
  - Rozpočet na jeden 60 Hz tick: max `12 000` expandovaných uzlů (nebo max `64` dokončených cest za tick).
- **Spirálové BFS přidělování cílových slotů (`astar_assign_goal_slots`):**
  - Jedno BFS z cílové průchozí buňky `(gx, gy)` najde dostupné průchozí buňky.
  - **Pěchota (`UNIT_SOLDIER`):** využívá až **4 sub-sloty na dlaždici** (`(tx+0.28, ty+0.28)`, `(tx+0.72, ty+0.28)`, `(tx+0.28, ty+0.72)`, `(tx+0.72, ty+0.72)`), takže stovka malých vojáků utvoří kompaktní družstva místo roztáhnutí přes půl mapy.
  - **Vozidla (`UNIT_TANK`, `UNIT_SUPPLY`):** 1 celá dlaždice (`(tx+0.5, ty+0.5)`) na vozidlo.

### 5.4 Jednotky, taktické atributy, pohyb a oddělování (`units.h` / `units.c`)
- Kapacita `MAX_UNITS = 1024`, 3 třídy jednotek (`unit_kind_t`):
  | Třída | Velikost spritu (nativní px) | Směry | Poloměr (dlaždice) | Zákl. rychlost (dlaždic/s) | HP | Munice | Zásoby |
  |---|---|---|---|---|---|---|---|
  | `UNIT_SOLDIER` | `6×8` (tiny!) | 8 (+ 2 snímky chůze + plazení) | `0.18` | `2.1` | `100` | `30` | `100` |
  | `UNIT_TANK` | `20×16` | 16 | `0.36` | `2.8` | `300` | `24` | `100` |
  | `UNIT_SUPPLY` | `18×14` | 16 | `0.32` | `2.5` | `150` | `0` (`cargo_ammo=400`) | `100` (`cargo_supply=600`) |
- **Datový model jedné jednotky (kompaktní pole v `unit_world_t`):**
  - **Pohyb:** `x, y, vx, vy, theta`, `uint8_t facing`, `float anim_phase`, `unit_state_t state` (`IDLE`, `MOVING`, `ROUTED`), `float stuck_timer`.
  - **Cesta:** `float wp_x[256], wp_y[256]`, `uint16_t wp_idx, wp_count`, `int16_t goal_tx, goal_ty`, `uint32_t map_gen_seen`, `bool path_pending`.
  - **Takticko-logistický stav:**
    - `float hp, hp_max` + odvozený `injury_level_t` (`INJURY_NONE` `>65%`, `INJURY_LIGHT` `30..65%`, `INJURY_HEAVY` `1..29%`; `hp <= 0` → `INJURY_DOWNED`/neaktivní nebo odstranění při testu).
    - `uint16_t ammo, ammo_max` (a pro `UNIT_SUPPLY`: `uint16_t cargo_ammo, cargo_ammo_max`).
    - `float supply, supply_max` (a pro `UNIT_SUPPLY`: `float cargo_supply, cargo_supply_max`).
    - `float morale` (`0.0..100.0`).
    - `uint16_t xp`, `uint8_t rank` (`0=nováček <100`, `1=zkušený 100..299`, `2=veterán 300..699`, `3=elita >=700`).
  - **Identita/UI:** `uint8_t kind`, `uint8_t faction` (`0` = olivy/písková, `1` = ocel/červená), `bool selected`, `bool active`.
- **Simulační tick (`dt = 1/60s`):**
  1. **Detekce změny mapy:** pohybující se jednotky s `map_gen_seen != map->generation` zkontrolují zbývající cestu a při zablokování buňky automaticky vyžádají přepočet A\*.
  2. **Odbavení rozpočtu A\* fronty:** zapsání hotových tras do jednotek.
  3. **Stavba uniformního spatial hashe (bez alokací):** `cell_head[W * H]` + `unit_next[MAX_UNITS]`, `O(N)`.
  4. **Aktualizace logistiky, morálky a zranění:**
     - **Spotřeba zásob:** při pohybu (`speed > 0.1`) klesá `supply` poměrem k rychlosti a terénu (`0.45 * terrain_supply_mult * dt`, takže plná zásoba vydrží ~3–4 minuty nepřetržitého pochodu a v bahně znatelně rychleji).
     - **Doplňování (resupply & ošetření):** v dosahu `3.0` dlaždic od `TERRAIN_DEPOT` se doplňuje `supply`, `ammo`, `cargo_*` i postupně léčí `hp` (zranění ustupuje). V dosahu `2.5` dlaždic od `UNIT_SUPPLY` (pokud má `cargo > 0`) se okolním jednotkám stejné frakce plynule doplňují `supply` a `ammo` z nákladu vozu.
     - **Morálka & ústup (`ROUTED`):**
       - Zotavení: bazálně `+1.2/s` + bonus za okolní zdravé spojence ze spatial hashe (`+0.5/s` na spojence v okruhu `2.0`, max `+3.0/s`) + rank bonus (`+0.4 * rank/s`).
       - Tlak dolů: při `supply == 0` (`-2.0/s`), při `INJURY_HEAVY` (`-2.5/s`).
       - **Spuštění paniky:** pokud `morale < 20.0f` a `state != ROUTED`, jednotka přejde do `ROUTED` (zruší manuální cíl) a zařadí A\* dotaz na nejbližší `TERRAIN_DEPOT`. Jakmile `morale >= 45.0f`, vrací se k běžnému chování (`IDLE`).
     - **Výsledný násobitel rychlosti:**  
       `eff_speed = base_speed * terrain_speed * injury_mult * supply_mult * morale_mult * rank_mult`  
       kde `injury_mult ∈ {1.0, 0.70, 0.35}`, `supply_mult = (supply > 0 ? 1.0 : 0.55)`, `morale_mult = (ROUTED ? 1.15 : (morale < 35 ? 0.78 : 1.0))`, `rank_mult = 1.0 + 0.04 * rank`.
  5. **Steering, separace a kolize s terénem:**
     - Sledování waypointu (`0.35` přechod, plynulé brzdění v `0.6`, zastavení v `0.14`, `stuck_timer > 0.6s` u obsazeného cíle → `IDLE`).
     - Párová separace ve 3×3 okolí spatial hashe (respektuje odlišné poloměry pěšák `0.18` vs tank `0.36`; tank má vyšší „hmotnost“ než pěšák, takže pěšáci přirozeně uhýbají tanku!).
     - Tvrdý geometrický odstrk `circle vs. tile AABB` od okolních neprůchozích buněk (`TERRAIN_WATER`, `TERRAIN_ROCK`) a okrajů mapy — nulové vnikání do překážek.
  6. **Projekce směru do obrazovky:** `(vx, vy)` se promítne do `(iso_vx, iso_vy)` před výpočtem `theta` a `facing` (8 směrů u pěšáka, 16 směrů u vozidel).

### 5.5 Procedurální tiny pixel-art atlas (`atlas.h` / `atlas.c`)
- Jedna `512×512` RGBA8 textura vygenerovaná deterministicky v C při startu, `SG_FILTER_NEAREST`, `SG_WRAP_CLAMP_TO_EDGE`, mapovaná přes `sprite_rect_t { u0, v0, u1, v1, w, h, pivot_x, pivot_y }`.
- Obsah:
  - **Dlaždice `32×16`:** tráva (2 varianty), cesta (2 varianty), písek, bahno, voda, skála (vyvýšený `32×24` blok), zásobovací depo (`32×22` se značkou muničních beden / střešního kříže).
  - **Tiny voják (`6×8` px, 8 směrů × 2 snímky chůze + 8 směrů plazení/zraněný):** jasně čitelná hlava/helma (`2×2` px), trup ve frakční barvě (`2×3` px), puška (`2–3` px směrový pixel), animované nohy (`2` px krok).
  - **Tank (`20×16` px, 16 směrů)** a **Zásobovací vůz (`18×14` px, 16 směrů)** vykreslené 2.5D projekcí kvádrů s ostrými pixely a horním osvětlením.
  - **Mikro indikátory (neinvazivní):** poloprůhledný stín, drobný výběrový podklad/kroužek, `3×3` pixelové piktogramy (žlutý = nízké zásoby/munice, bílý/oranžový = panika `ROUTED`, červený = těžké zranění), `1`px proužek HP jen u vybraných jednotek.

### 5.6 Instanced Sokol renderer (`render.h` / `render.c` + `sprite.glsl`)
- Jedna instanced pipeline (`sprite_instance_t`: 36 B/sprite, kapacita `32 768` instancí v jednom stream bufferu).
- Všechny 3 dávky (frustum-cullovaný terén → stíny/výběry → hloubkově seřazené entity + vyvýšené skály + mikro indikátory) se nahrají **jediným `sg_update_buffer`** do tří souvislých rozsahů a vykreslí 3× `sg_draw` pomocí `sg_bindings.vertex_buffer_offsets[1]` (plná kompatibilita s GLES 3.0 bez `BaseInstance`).
- `sokol_gl` + `sokol_debugtext`: výběrový obdélník myši, volitelné A\* cesty (`[P]`), mřížka (`[G]`), kompaktní telemetrie + **inspektor vybrané jednotky/skupiny** (typ, počet, průměrné/přesné HP/zranění, munice, zásoby, morálka, XP/hodnost, stav `IDLE/MOVING/ROUTED`).

### 5.7 Ovládání a interaktivní sandbox (`main.c`)
- **Kamera:** `WASD`/šipky posun, MMB tažení, kolečko zoom (`1.0×`–`4.0×`, výchozí `2.0×`).
- **Výběr a rozkazy:** `LMB` klik/box výběr (`Shift` přičtení, `Ctrl+A` vše), `RMB` pohyb do spirálové formace (pěchota 2×2 na dlaždici, vozidla 1 na dlaždici).
- **Scény a stresové testy:** `1`/`2`/`3`/`4` → `100` / `300` / `600` / `1000` jednotek (výchozí start `300`: ~240 tiny vojáků, ~36 tanků, ~24 zásobovacích vozů); `T` → hromadný pochod přes celou mapu.
- **Testovací sandbox klávesy pro taktické atributy (na vybrané jednotky):**
  - `F` — simulace střelby (ubere munici + přidá XP).
  - `X` — simulace zranění (ubere HP → přechod do lehce/těžce zraněného stavu, viditelné zpomalení a plazení).
  - `C` — simulace potlačení / zásahu morálky (`-35` morálky → spuštění panického ústupu `ROUTED` přes A\* k depu).
  - `V` — vyčerpání zásob (`supply = 0`) pro ověření zpomalení a automatického doplňování u depa / zásobovacího vozu.
- **Živá editace terénu:** `B` (skála/tráva), `R` (silnice), `M` (bahno) — přepíná štětec pro LMB (ESC nebo opětovný stisk vrací režim výběru).
- **Debug přepínače:** `P` (A\* cesty), `G` (mřížka), `H` (HUD/nápověda), `SPACE` (pauza), `Q`/`ESC` (konec).

---

## 6. Ověření a testování

1. **Headless C11 testy (`make test`, `-fsanitize=address,undefined`):**
   - Přesnost dimetrické projekce `32×16` (`< 1e-5`).
   - Optimálnost A\* (ortogonální, diagonální, preference silnice/depa, vyhýbání se bahnu).
   - Zákaz sekání rohů u diagonálních průchodů kolem vody/skály.
   - Neprůchozí cíl a izolovaný ostrov (`ASTAR_MODE_EXACT` vs `PARTIAL`), konsistence generačního resetu (`10 000+` dotazů i wrap `UINT32_MAX`).
   - Bezpečnost supercover LOS vyhlazení (žádný průnik překážkou, nezhoršená vážená cena).
   - Spirálové BFS sloty (pěchota 2×2 sub-sloty vs vozidla 1 slot/dlaždice).
   - **Takticko-logistické testy:** pokles rychlosti při zranění a `supply == 0`, spotřeba a doplňování `ammo`/`supply` u depa i mobilního `UNIT_SUPPLY`, přechod do `ROUTED` pod morálkou `< 20` s automatickým A\* ústupem k depu a zotavení nad `45`, povýšení `rank` z `xp`.
   - 600-ticková simulace 500 smíšených jednotek (vojáci + tanky + zásobovací vozy) přes řeku a mosty: nula `NaN/Inf`, nula průniků do neprůchozích buněk, konvergence k cílům.
2. **Benchmark (`make bench`, `-O2`):** průměrný a p99 čas A\* na `128×128` a `256×256`, čas ticku pro `500` a `1000` jednotek.
3. **Živé ověření na `t520` (`DISPLAY=:0`):** GLES 3.0 init bez chyb v `slog_func`, kontrola FPS a vizuální čitelnosti tiny vojáků (`6×8` px) a terénu.

---

## 7. Ponecháno na implementátorovi

- Přesná paleta barev terénu, stínování pixel-artu a tvary `6×8` vojáka / `20×16` tanku / `18×14` zásobovacího vozu (čitelné a kontrastní v C&C stylu).
- Jemné doladění konstant steeringu (tuhost separace, hmotnostní poměr tank/pěšák, tlumicí poloměr), pokud projde 500-jednotkový simulační test bez zácp a kmitání.
- Přesné pojmenování uniforem/atributů v `src/sprite.glsl` a struktura cílů v `Makefile`.
