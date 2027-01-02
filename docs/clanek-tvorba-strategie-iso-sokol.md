# Tři dny, dvaadvacet markdownů a 21 tisíc řádků C11: Jak vznikala izometrická strategie `iso-sokol`

V pondělí 28. prosince 2026 v 11:26 přibyl do prázdného adresáře `~/src/iso-sokol` první commit (`099c757`). Neobsahoval ani řádek jazyka C — jen dva textové soubory v adresáři `docs/superpowers/`: návrhovou specifikaci a implementační plán. O padesát sedm hodin později, ve středu 30. prosince ve 20:24 (`6680df2`), měl repozitář za sebou 75 commitů, 21 126 řádků čistého C11 v devíti modulech, 7 054 řádků automatických testů pod ASan a UBSan, 439 řádků syntézy v SuperCollideru, nativní binárky pro Linux i Windows x86_64 (`1 016 777` bajtů v archivu `v0.6.0`) a živý dvouhráčový síťový multiplayer přes LAN i přímou IP.

Celý vývoj zanechal nezvykle podrobnou stopu: přesně **11 návrhových specifikací** (`1 651` řádků) a **11 implementačních plánů** (`2 762` řádků), dohromady **`4 413` řádků** v Markdownu. Každá větší vrstva hry nejprve existovala jako stručný technický kontrakt — se seznamem cílů, zamítnutých alternativ a anti-cílů — a teprve poté jako kód. Při zpětném čtení těchto dvaadvaceti dokumentů není nejzajímavější to, co se podařilo napoprvé, ale místa, kde se původní předpoklady po prvním spuštění zhroutily a musely se přepsat.

---

## 1. Tvrdé mantinely: Intel HD 3000, nula alokací a `6×8` pixelů

První specifikace (`2026-12-28-iso-sokol-design.md`) začala hardwarovým omezením, nikoli seznamem herních přání. Primárním vývojovým strojem byl ThinkPad T520 s integrovanou grafikou Intel HD Graphics 3000. Karta z roku 2011 umí nanejvýš OpenGL 3.3 Core nebo OpenGL ES 3.0; shaderový kompilátor `sokol-shdc` přitom negeneruje `glsl330`, nýbrž `glsl410` a `glsl300es`. Výchozím grafickým backendem se proto stal **`SOKOL_GLES3`** s explicitní verzí 3.0 (`-lEGL -lGLESv2`), který běží nativně bez proměnné `MESA_GL_VERSION_OVERRIDE` jak na starém ThinkPadu, tak na Raspberry Pi 4, zatímco `BACKEND=glcore` a později Windows `SOKOL_D3D11` sdílejí tentýž zdrojový shader (`sprite.glsl`, 46 řádků).

Druhým mantinelem byla absence balastu: žádné CMake, žádné SDL, žádné C++, žádné externí knihovny za běhu a žádný `malloc` či celomapový `memset` uvnitř herního tiku. Mřížkový A\* (`src/astar.c`, 782 řádků) proto od prvního dne pracuje nad jednorázově alokovaným polem s generačním razítkem (`O(1)` reset), indexovanou binární min-haldou a rozpočtem maximálně 12 000 expandovaných uzlů na 60Hz snímek.

Třetí rozhodnutí určilo měřítko celého projektu: pěšák má v nativním atlasu rozměr **`6×8` pixelů** (hlava 2×2, trup 2×3, puška 2–3 pixely, osm směrů chůze a plazení), tank `20×16` a zásobovací náklaďák `18×14`. Na jedinou dlaždici `32×16` se vejdou čtyři vojáci ve formaci 2×2, takže na obrazovce operují stovky drobných figur. Už v prvním milníku nesla každá jednotka omezenou munici, zásoby, morálku, zkušenosti a tři stupně zranění — zpočátku ovšem bez jediné funkční zbraně, zkoušené jen přes debug klávesy `F`, `X`, `C` a `V`.

---

## 2. Od abstraktních panáčků k pochmurnému zákopovému městu

Během jediného pondělního odpoledne prošel engine pěti navazujícími specifikacemi (`M2`, `M3A`, `M3A+`, `M3A++`, `M3B-1`), které postupně přetvořily prázdnou zelenou mapu v husté bojiště:

1. **Střelba, stopy, psychologie a SuperCollider (`2026-12-28-combat-ranges-ux-design.md`):** Přibyla obranná linie východní frakce, 2D supercover DDA viditelnost (střílí přes vodu, zastaví se o skálu), stopy pásů uložené v pevném kruhovém bufferu (`decal_t[4096]`), animovaný pád vojáka a rozlévání krve, stavy `STEADY → PINNED → ROUTED` a čistě C11 UDP OSC klient (`src/osc_audio.c`) napojený na SuperCollider (`audio/iso_sokol_audio.scd`). Veškerý text HUD přešel z `sokol_debugtext` na předpečený 1-bitový pixelový font `Semplice Regular 8px` vykreslovaný přímo instanced pipeline.
2. **Vinohrady, mráz a 4fázové budovy (`2026-12-28-m3a-terrain-buildings-units-weather-temp-design.md`):** Specifikace zavedla pochmurnou středoevropskou paletu (`#16191d`), bloky třípodlažních vinohradských činžáků u centrálního mostu, bahnité předměstí, smíšené lesy, zákopy a teplotní fyziku (`+25 °C` až `-20 °C`). Při `-3 °C` ztvrdne bahno a pustí tanky, při `-12 °C` zamrzne řeka — dokud led nerozbije granát a neodhodí jednotky zpět na břeh. Budovy dostaly čtyři fáze ničení včetně stalingradské vyhořelé skořápky (`SHELL`, 1–35 % HP), která zůstává obsaditelná pěchotou, ale přestává chránit před mrazem. Počet tříd vzrostl na sedm (`MG`, `SNIPER`, `ARTILLERY`, `MEDIC`) a SuperCollider se začal spouštět automaticky se hrou.
3. **Konec vizuálního „copy-paste“ a kryt z trosek (`2026-12-28-m3app-rich-terrain-buildings-cover-design.md`):** Původní atlas `512×512` přestal stačit a zdvojnásobil se na **`512×1024`** (`2 MB` RGBA8). Přibyly kostely, továrny, stodoly, nárožní bloky, propojené zákopy a dynamické krátery po dělostřeleckých granátech. První bojové testy ukázaly, že pěchota pod palbou příliš snadno propadá panice a utíká přes půl mapy k depu; specifikace `M3A++` proto snížila práh úprku a naučila přibité vojáky vyhledávat lokální kryt v kráterech, sutinách a za vraky zničených tanků.
4. **Čtrnáct tříd, drony, mlha války a letectvo (`2026-12-28-m3b1-combined-arms-drones-fow-air-design.md`):** Armáda se rozrostla o granátníky, průzkumníky, bazooky `AT`, lehké a těžké tanky, těžké dělostřelectvo a létající průzkumný dron (`UNIT_DRONE`, dohled 15 dlaždic přes překážky). Zásadní změnou byla **třístavová mlha války** (`UNEXPLORED` / `EXPLORED` / `VISIBLE`) počítaná zvlášť pro obě strany (`32 KB` v `unit_world_t`, 10 Hz), která donutila i nepřátelskou AI jednat poctivě pouze podle vlastního průzkumu, a přivolatelný letecký nálet (`[J]`, čtyři bomby s Dopplerovým průletem v SuperCollideru).

---

## 3. Tři klíčové obraty, které odhalilo až hraní

Kdyby člověk četl jen závěrečné `README.md`, vypadal by vývoj přímočaře. Právě sled specifikací v `docs/superpowers/specs/` ale dokládá tři zásadní revize původních rozhodnutí.

### Obrat první: Odmítnutý 3D mesh, který se druhý den vrátil

V podvečer 28. prosince (`2026-12-28-m3ap-terrain-elevation-design.md`) zavedl engine terénní převýšení. Specifikace tehdy v sekci *Approaches Considered* **výslovně zamítla** triangulovanou 3D výškovou síť s tím, že narušuje pixel-artový atlas, a zvolila schodovité terasy `0..3` po šesti pixelech (`18 px` celkového převýšení).

Už o osmnáct hodin později vznikl dokument `2026-12-29-smooth-elevated-detailed-terrain-design.md`. Ploché stupňovité diamanty s ostrým šestipixelovým schodem na každé změně výšky vypadaly hranatě a nedokázaly vykreslit souvislá údolí ani svahy. Původní zamítnutí padlo: přibyl samostatný shader `src/terrain.glsl` (42 řádků), plynulé výškové pole vrcholů `vheight` v rozsahu `0..8` (`52 px` převýšení), 4-trojúhelníkový středový vějíř na dlaždici, 33 neprůhledných čtvercových textur `24×24` bez alfa prasklin, směrové 3D stínování svahů od slunce ze severozápadu a předpočítané vržené stíny `vshadow` (0 ms/snímek mimo změnu terénu).

Nejsložitější detail neležel v shaderu, ale v topologii rohů (`map_tile_corner_heights`): u mírných svahů (`|dh| <= 1`) a přirozených říčních břehů musí sousední dlaždice sdílet totožnou výšku vrcholu, zatímco u skalních srázů (`|dh| >= 2`) a kamenných mostů přes vodu se musí hrana čistě rozdělit a překlenout svislou stěnou. Vyřešily to komponenty souvislosti přes čtyři dlaždice kolem každého rohu.

### Obrat druhý: Kampaň, veteráni, kteří nepřežili první dávku, a smyčka ústupu

Dne 29. prosince (`2026-12-29-campaign-menu-hq-economy-design.md`) přestala být hra čistým sandboxem. Přibyl modul `src/campaign.c`, hlavní menu v pixelovém fontu, zničitelná velitelství `BLDG_HQ`, ekonomika rekvizic (příjem ze základen, skladů, továren, odměny za zničení a sběr šrotu zásobovacím vozem), 12slotová výrobní fronta, přenos přeživších veteránů mezi pěti misemi a atomické ukládání do `campaign.sav`. Večer téhož dne prošel první nativní cross-compile pro Windows x86_64 přes MinGW-w64 (`v0.4.0`).

Jakmile však šlo o udržení cenných veteránů naživu napříč misemi, vyplaval zásadní nedostatek bojového modelu. Specifikace z téhož večera (`2026-12-29-damage-survival-retreat-design.md`) pojmenovala pět konkrétních příčin, proč jednotky na frontě mizely bez šance na záchranu:
- těžké zranění (`< 30 % HP`) srazilo rychlost na **35 %** (u přibité pěchoty zhruba na 11 %), takže zasažená jednotka z palebné zóny nedokázala odejít;
- jednorázová salva veteránské bazooky či těžkého tanku zabila jednotku z 50 % HP okamžitě;
- nepřítel pálil na ustupující vrak se stejnou prioritou jako na aktivního střelce;
- přátelské budovy `HQ`, `FACTORY` a `CANTEEN` vůbec neopravovaly HP;
- vyplašené jednotky se po zotavení morálky vrhaly zpět do boje s 15 % životů.

Výsledkem (vydaným jako `v0.5.0`) byl jednorázový tlumič smrtelného přímého zásahu (pokud měla jednotka nad `25 % HP`, smrtící špička ji zarazila na `15 % HP`, obrněnci odpálili dýmovnici a tlumič se resetoval až po opravě nad `65 % HP` — nepřímé dělostřelectvo a nálety jej obcházejí), pokles poškození přímé palby za `65 %` dostřelu, přísně dvoustupňová deprioritizace ustupujících cílů (`+1000` k cílovému skóre), nouzová rychlost ústupu minimálně `80 %`, rozšíření opravárenských stanic (`BLDG_HQ` 20 HP/s, `BLDG_FACTORY` 22 HP/s, `BLDG_CANTEEN` 14 HP/s) a autonomní i ruční ústup (`R` / `Shift+R`) s osmisekundovou předností explicitního hráčova rozkazu.

### Obrat třetí: Od jedné šablony mapy k pěti odlišným operacím a masovým bitvám

První verze kampaně (`v0.4.0`) měla slabé místo přiznané už v původní tabulce kompromisů: všech pět misí volalo tentýž říční generátor `map_generate_demo`, na mapě stálo nejvýš 64 budov a jediný `BLDG_HQ` stavěl všech dvanáct typů jednotek sériově. Ráno 30. prosince proto vznikl návrh `2026-12-30-massive-missions-production-detail-design.md`:

- `MAP_MAX_BUILDINGS` narostl z 64 na **120** (stále bez změny `int8_t` indexů);
- přibyla samostatná `2×2` kasárna (`BLDG_BARRACKS`, výroba pěchoty + léčení 16 HP/s) a tanková továrna (`BLDG_TANK_FACTORY`, výroba techniky + opravy 24 HP/s), takže všechny tři větve základny vyrábějí souběžně a zničení nepřátelských kasáren či továrny reálně odřízne příslušný druh vojsk;
- místo jediné říční mapy vznikl generátor `map_generate_campaign` s pěti rozdílnými geografiemi a osami útoku (`OP.01` město u řeky `128×128`, `OP.02` zalesněný močál bez řeky `144×144` JZ→SV, `OP.03` zamrzlé jezero s opevněným ostrovem `144×144` J→S, `OP.04` horský hřeben se třemi průsmyky v mlze `160×160` bez řeky, `OP.05` hustá stalingradská metropole `160×160` s až 480 jednotkami současně);
- všechny čtyři druhy stromů prošly překreslením a dostaly po třech siluetách (12 stromových spritů), městské bloky dostaly římsy, arkýře, markýzy, čtvrtý typ činžáku a pouliční doplňky (lampy, barikády, kiosky, kašny).

---

## 4. Multiplayer přes LAN a IP: Proč lockstep neprošel

Poslední specifikace ze 30. prosince (`2026-12-30-multiplayer-2p-lobby-design.md`) řešila reálný dvouhráčový PvP multiplayer (`Západ` vs. `Východ`) s funkčním cross-playem mezi Linuxem a Windows bez jediné externí síťové knihovny.

V klasických RTS bývá první volbou deterministický lockstep (přenášejí se jen příkazy hráčů, datový tok 1–2 KB/s). Dokument ho ale zamítl na základě jediného technického faktu: simulační jádro obsahuje přes **190 volání transcendentních funkcí** (`sinf`, `cosf`, `atan2f`, `hypotf`, `powf`). Mezi linuxovou `glibc` a windowsovou MinGW `libm` se tyto funkce liší v posledním bitu mantisy — jediný odlišný výsledek zásahu nebo kolize by během minut rozbil celou bitvu bez možnosti zotavení. Navíc v lockstepu má klient v paměti celou nepřátelskou armádu.

Zvítězila architektura **Host-Authoritative 60 Hz + 20Hz delta snapshoty** nad neblokujícím `TCP_NODELAY` (port `27450`, rámec `[u32 len][u8 type][payload]`) a UDP LAN auto-discovery (port `27451`):
- při startu zápasu pošle host jednou RLE komprimovaný `NET_MSG_MAP_INIT` včetně kvantizovaného `vheight` — klient negeneruje mapu vlastním `libm` a dostane jen vlastní ekonomiku;
- klient odesílá pouze diskrétní příkazy (`MOVE`, `BLDG_INTERACT`, `RETREAT`, `EJECT`, `PRODUCE`, `CANCEL`, `RALLY`, `AIRSTRIKE`), které host ověřuje výhradně pod autentickou frakcí klienta;
- každých 50 ms reálného času posílá host kompaktní deltu jednotek, budov, dlaždic, trasírek, kráterů, zvuku a náletů **přísně filtrovanou mlhou války už na straně hosta** (skryté jednotky na drátě vůbec neexistují, nepřátelské `E-BRK`/`E-TFAC` mimo přímý dohled zamrazují HP a posádku, neobjevené nepřátelské HQ hlásí `ENEMY HQ: ????`);
- klient mezi snapshoty plynule interpoluje pozice v 60 FPS a lokálně si počítá vlastní mlhu války za nula bajtů přenosu.

Během implementace přibyl ještě požadavek na rychlý chat s oponentem (`NET_MSG_CHAT`, klávesa `Enter` otevře řádek, `Enter` odešle, `Esc` zruší bez opuštění zápasu) v lobby i v rozehrané bitvě, plus okamžitý rematch přes `NET_MSG_RETURN_LOBBY` nad stejným TCP spojením. Cenou zvoleného modelu je vyšší datový tok (`40–150 KB/s` ve špičce 480 jednotek) a latence jednoho RTT na příkazech klienta — na LAN či VPN přijatelná výměna za nulový desync mezi operačními systémy.

---

## 5. Co zachytila review a sanitizery (bez přikrašlování)

Součástí disciplíny ze složky `docs/superpowers/` byl po každém dokončeném milníku nezávislý průchod celého diffu a opravy formou TDD (nejprve padající test, pak oprava). Git historie ukazuje, že tento krok nebyl formalitou — zachytil řadu konkrétních chyb, které při prvním spuštění unikly:

- **Milník 1 (`a0e5a5b`):** pět chyb v základní smyčce, mimo jiné ztráta znovu zařazeného požadavku v A\* frontě a sekání skalních rohů při přepočtu úseku.
- **Milník 3A (`aa5d8c4`, `0f13a3b`):** v SuperCollideru nefunguje operátor `==` na objektu `OutputProxy` (UGen v `\iso_weather` se musel přepsat na `Select.kr`); dělostřelecký splash přehlížel minimální dostřel a přátelská palba dokázala poškodit vlastní budovu.
- **Ústup a opravy (`cf95560`):** při neúspěšném A\* k jednotce za nebroditelnou řekou se čítač selhání přičítal dvakrát a útočné vlny AI dokázaly sebrat vlastní zraněné tanky, které se právě opravovaly u HQ.
- **Masivní mise (`1fbe3b4`):** na `OP.05` přesahovaly startovní budovy k okraji a pod mlhou války (`FOG_EXPLORED`) prosvítalo živé HP nepřátelských kasáren.
- **Multiplayer (`ad38bf9`):** závěrečné review a ASan odhalily osm závažných chyb najednou:
  1. souřadnice `NaN`/`Inf` v `NET_CMD_AIRSTRIKE` obcházely IEEE-754 hraniční podmínky (`NaN < 0` je `false`), vyvolávaly nedefinované chování při převodu na `int` a trvale obsadily všech osm slotů leteckých náletů;
  2. funkce `osc_audio_emit_events` měla napevno zapsanou mlhu frakce `0`, takže východnímu hráči ztlumila veškerý poziční zvuk a hostovi hrajícímu za východ prozrazovala aktivitu západu;
  3. příchod `NET_MSG_BYE` po skončení zápasu přepisoval klientovi zasloužené vítězství na nápis `MULTIPLAYER DEFEAT`;
  4. zničení stromů, kráterů a šrotu nezvedalo generační čítač mapy (`visual_gen`), takže tyto změny terénu na klientovi zamrzaly;
  5. při simulaci odmítnutého klienta zachytil AddressSanitizer **přetečení zásobníku**: `net_flush` na rozbitém socketu zavolal `net_handle_peer_drop → net_disconnect → net_send_frame(BYE) → net_flush` v nekonečné rekurzi.

---

## 6. Bilance v číslech (`v0.6.0`)

| Ukazatel | Hodnota (`2026-12-30`, commit `6680df2`) |
|---|---|
| Kalendářní rozpětí | 57 hodin (`2026-12-28 11:26` → `2026-12-30 20:24`) |
| Dokumentace v `docs/superpowers/` | 11 specifikací (`1 651` ř.) + 11 plánů (`2 762` ř.) = `4 413` řádků |
| Zdrojový kód C11 (`src/*.c`) | `21 126` řádků (`units.c` 4 827, `atlas.c` 3 242, `render.c` 2 937, `map.c` 2 867, `net.c` 2 522, `main.c` 1 918, `campaign.c` 1 398, `astar.c` 782, `osc_audio.c` 633) |
| Shadery & audio | `88` řádků GLSL (`sprite.glsl`, `terrain.glsl`), `439` řádků SuperCollider (`iso_sokol_audio.scd`) |
| Testovací sada (`tests/test_engine.c`) | `7 054` řádků, `85` testů (`85/85` Linux ASan+UBSan i Wine `test_engine.exe`, 0 varování) |
| Síťový smoke test (2 procesy Linux) | `45/45` synchronizovaných snímků (Host `112` jednotek, Client `56` díky FOW, `slog_errors=0`) |
| Distribuční archiv Windows x86_64 | `iso-sokol-v0.6.0-win64.zip` (`1 016 777` B: D3D11 + GLCore binárky, audio skript, README) |

### Otevřené limity do další fáze

Stav `v0.6.0` vědomě nedořešil několik oblastí zanesených v posledních specifikacích a poznámkách z review: multiplayer pokrývá pouze fázi A (LAN a přímá IPv4 adresa, bez veřejného internetového lobby/relay serveru, bez IPv6, bez šifrování TLS a bez napojení zpět po výpadku spojení). Ve hře chybějí i dříve zmíněné větve M3C/M3D (rádiové sítě, radary, ženisté se stavbou budov) a několik drobných kosmetických detailů v klientu lobby (`PORT:0` v hlavičce klienta, krátké bliknutí `0/0` u nepřátelského HQ před prvním snapshotem při vypnuté mlze). Právě díky tomu, že jsou všechny limity i odmítnuté cesty zapsané přímo v markdownových specifikacích vedle zdrojového kódu, zůstává další krok čitelný bez nutnosti hádat, proč byl který řádek napsán tak, jak je.

`--τέχνη & kof`
