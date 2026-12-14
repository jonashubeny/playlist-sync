# playlist-sync

CLI v C++, který stáhne písničky ze Spotify playlistů jako mp3 (přes `yt-dlp`
z YouTube) a otaguje je (Deezer, záložně iTunes). Server se sdíleným seznamem
zůstává v Node.js. Uživatelská dokumentace je v `README.md` (krátký
rozcestník) a v návodech v `docs/` (`instalace`, `pouziti`, `jak-to-funguje`,
`server`, `vyvoj`, `problemy`, diagramy v Mermaidu). Při změně chování upravit
příslušný návod. Tady jsou jen věci pro práci na kódu.

## Struktura

- Klient je jeden soubor `src/main.cpp` (C++20, vše v `namespace ps`), bez
  vlastních hlaviček. Je rozdělený na části `// ========== jmeno ==========`
  v pořadí závislostí (část používá jen to, co je nad ní, dopředné deklarace
  nejsou): `vypis`, `json`, `text`, `proces`, `soubory`, `http`, `pisnicka`,
  `server` (`Server`, `ZaznamServeru`, `ChybaServeru`), `preskakovane`,
  `spotify`, `youtube`, `metadata` (`Hledac`: Deezer/iTunes + skóre), `tagy` (`Tagovac` + TagLib), `prepinace` (`getopt_long`,
  nápověda), `main` (config, `ulozNastaveniServeru`, `stahujZPlaylistu`,
  `synchronizujSeServerem`, `jenTaguj`, `main`).
  Pomocné věci každé části v jejím anonymním namespace. Všechny `#include`
  jsou nahoře v souboru. Sestavení `cmake -B build &&
  cmake --build build` (s `-Wall -Wextra -Wpedantic -Wconversion`, musí
  projít bez varování), binárka `./playlist-sync` vznikne v kořeni projektu
  (`RUNTIME_OUTPUT_DIRECTORY` v `CMakeLists.txt`). Bez přepínačů = stahování
  z playlistů.
- Binárka hledá `config.json`, `playlist.json` a `preskocit.txt` ve své
  složce (`/proc/self/exe`, takže symlink funguje, kopie ne).
- `playlist-sync.js` + `package.json` je původní Node verze, ponechaná pro
  porovnání. C++ verze se proti ní ověřila: stejné `playlist.json` (bajtově),
  stejné názvy souborů, stejné výpisy a hodnoty tagů. Při přepisu do `src/`
  se stejně ověřilo i proti původnímu jednosouborovému `playlist-sync.cpp`
  (je v gitu, commit `86058ab`). Rozdělení do modulů je v commitu `0e3d6f6`,
  pak se zase sloučilo do `src/main.cpp`. Až uživatel schválí smazání Node verze,
  smazat i `package.json`, `package-lock.json` a odkazy v README a `docs/vyvoj.md`.
- `server/seznam-server.js` je server se sdíleným seznamem písniček (čistý
  `node:http`, bez Express), `server/docker-compose.yml` ho pouští
  v kontejneru `node:22-alpine` na jonas-serveru (`server/package.json` jen
  kvůli `"type": "module"`, mounty s `:z` kvůli SELinuxu). Port se publikuje
  na `TAILSCALE_IP` z `server/.env` (`PORT` volitelně), `.env` zapisuje
  `server/nasad.sh` (deploy + tokeny). `server/spust-lokalne.sh` = lokální
  server s tokenem `test-token`. Viz „Aktuální práce“.
- `config.json` (vzor `config-example.json`): `playlist_url` (string nebo pole),
  `slozka_mp3` (`~` se rozbalí přes `rozbalCestu`), volitelně `server`
  a `token` (zapisuje `--server-url` / `--token`, soubor pak má práva 600).
- `playlist.json`: poslední načtený obsah playlistů (`id`, `nazev`,
  `interpret`, `delka`). `to_json`/`from_json` pro `Pisnicka`
  v části `pisnicka`, zápis přes `nlohmann::ordered_json` (pořadí klíčů),
  `delka` jako celé sekundy (`std::chrono::seconds`).
- Knihovny: libcurl (HTTP), TagLib 2 (ID3v2.3), utf8proc (NFKD, malá písmena),
  nlohmann/json. Na Fedoře `gcc-c++ cmake libcurl-devel taglib-devel
  utf8proc-devel json-devel`. Kompilátor s `std::format` (GCC 13+).
  Externí programy: `yt-dlp`, `ffmpeg`/`ffprobe`.
- Testy nejsou, ověřuje se ručně, typicky přes `-n` / `--dry-run`. Na
  porovnání s Node verzí pustit obě nad stejnou složkou ve scratchpadu
  (Node verze potřebuje `npm ci` v kopii).

## Konvence

- Identifikátory, výpisy i komentáře česky. Komentáře bez diakritiky,
  texty pro uživatele s diakritikou.
- 4 mezery, `std::format` + `vypis(...)` / `vypisChybu(...)` místo `printf`.
- Do JSON z webu se sahá jen přes `hodnota<T>(j, {"album", "title"})`,
  `pole(j, {...})`, `najdi` a `neprazdny` z části `json` (nikdy nehází,
  chybějící klíč nebo jiný typ = `nullopt` / prázdné pole). JSON se hned
  převede na struktury, dál se nepředává.
- Žádné globální proměnné se stavem: nastavení jde přes `Volby` /
  `NastaveniTagovani`, stav drží objekty (`Http`, `Hledac`, `Tagovac`,
  `Statistika`). Zdroje přes RAII (`Fd`, `unique_ptr` s deleterem).
- Délky jako `std::chrono` (`Pisnicka::delka` v `seconds`, `Sekundy` =
  `duration<double>` pro porovnávání).
- Chyby: výjimky. `ChybaUzivatele` (špatný config, neexistující složka)
  `main` vypíše bez předpony, ostatní jako `Chyba: …`, `ChybaPrepinacu`
  jako `Špatné přepínače: …`.
- Programy se spouštějí přes `spust(program, argumenty)` bez shellu
  (`posix_spawnp`), vrací `{ kod, vystup, chyby }`.
- Stahuje se postupně, jedna písnička po druhé.
- Chyba jedné písničky nesmí shodit celý běh: vypsat a pokračovat
  (`Tagovac::otaguj` chytá výjimky z tagování).

## Důležité funkce v `src/main.cpp`

- `jmenoSouboru(p)`: `"Interpret - Název"` bez `.mp3`, zakázané znaky
  `/ \ : * ? " < > |` nahrazuje `_`, ořezává přes `orizni` (bílé znaky
  včetně Unicode mezer, sada se nesmí měnit). **Podle názvu souboru se pozná, jestli
  písnička už je stažená**, takže každá změna tady změní porovnávání
  s existujícími soubory na všech zařízeních.
- `pisnickaZNazvu(jmeno)`: opačný směr, z `"Interpret - Název.mp3"` udělá
  `Pisnicka{ spotifyId, nazev, interpret, delka }`; bez ` - ` dá celé jméno do
  `nazev` a prázdný `interpret`.
- `nactiZeSpotify(http, adresy)` (`spotify`): čte JSON z bloku
  `__NEXT_DATA__` na `open.spotify.com/embed/<typ>/<id>`. Když Spotify změní
  stránku, rozbije se tady.
- `stahniMp3(p, slozka, soubor)` (`youtube`): vrací cestu k souboru nebo
  `nullopt`, `%` v šabloně `yt-dlp` escapuje na `%%`. S `soubor` (ze serveru)
  uloží přesně pod tímhle jménem (i `.MP3`, přejmenuje), jinak
  `jmenoSouboru(p)`. Bez interpreta hledá jen podle názvu.
- `klicSouboru` (`maleZnaky`, utf8proc) porovnává názvy se serverem bez
  ohledu na velikost písmen; `platnyNazevSouboru` odmítne názvy ze serveru
  s `/`, začínající `.` apod. (stejná kontrola je i na serveru).
- `nactiPlaylist` / `ulozPlaylist` (`pisnicka`): `playlist.json`.
- `mp3VeSlozce(slozka)` rekurzivně, `jmenaVeSlozce(slozka)` jen kořen,
  `mp3VKoreni(slozka)` jen mp3 soubory v kořeni (nahrávání na server).
- `Hledac::dohledej` (`metadata`): Deezer, při slabé shodě nebo
  kompilaci iTunes; kandidát nese `std::variant<OdkazDeezer, Info>` (detail
  z Deezeru se dotahuje až pro vítěze).
- `zapisTagy` (`tagy`): prázdná hodnota = rámec nechat beze změny.
  Ukládá ID3v2.3, rok jako `TDRC`, TagLib z něj udělá `TYER`.
- `SeznamPreskakovanych` (`preskakovane`): vzory s `*` a `?` (po
  znacích Unicode), ostatní znaky včetně `[ ]` doslova.
- Přepínače: `nactiPrepinace` přes `getopt_long` (skupiny `-nf`, `-dX`,
  `--dir=X`, `--`, zkrácené dlouhé přepínače); hodnota v dalším argumentu
  začínající `-` = chyba.
- `spust(volby)` v části `main` větví na `jenTaguj` / `stahujZPlaylistu`,
  `main` jen načte přepínače a chytá výjimky.

## Aktuální práce: sdílený seznam písniček na serveru

GitHub issue #1 (`gh issue view 1 --comments`). Platí komentář s plánem,
původní popis issue je zastaralý. Plán v issue ještě počítá s moduly
(`server.hpp`, `prepinace.cpp`), klient je ale jeden soubor `src/main.cpp`.

Stav (2026-12-07): server i klient hotové a ověřené lokálně (i v kontejneru
přes podman). Zbývá nasazení na jonas-serveru (`./server/nasad.sh JMENO`,
krok 3 v issue), to dělá uživatel ručně.

Na jonas-serveru běží jedna oficiální verze seznamu písniček. Každé zařízení
při běžném spuštění nahraje na server všechny svoje lokální písničky, které
tam ještě nejsou. Na požádání (`--server`) stáhne písničky, které jsou na
serveru, ale lokálně chybí. Mazat ze seznamu jde jen na webu (lokální
soubory zůstanou). Server má i jednoduchý web (viz níž).

### Server (`server/seznam-server.js`)

- Zůstává na čistém `node:http`, bez Express a bez závislostí.
- „Databáze“ je `seznam.json` v `DATA_SLOZKA`, zápis přes `.tmp` + `rename`,
  požadavky se zpracovávají ve frontě jeden po druhém.
- `GET /pisnicky` vrátí celý seznam.
- `POST /pisnicky/odkaz` `{ soubor, odkaz }` nastaví / smaže (`null`, `""`)
  odkaz, odkud se písnička stahuje (jen http/https). `stahniZeServeru` ho
  předá `stahniMp3` místo hledání na YouTube. Na webu značka `odkaz` /
  `bez odkazu` (bez alba v `alba.json`).
- `GET /pisnicky/smazane` vrátí `[{ soubor, id }]` ze `smazane.json`
  (smazané na webu). `POST /pisnicky` je bere jako už uložené, klient
  (`Server::stahniSmazane`) je v `nahrajNaServer` nenabízí.
- `POST /pisnicky` přijme **pole** písniček, ty už uložené (stejné `id` nebo
  `soubor` bez ohledu na velikost písmen) tiše přeskočí a vrátí
  `{ pridano, celkem }`. Duplicita není chyba.
- Přihlášení: `Authorization: Bearer <token>`, **token pro každého uživatele**.
  `tokeny.json` v `DATA_SLOZKA` mapuje SHA-256 hash tokenu na jméno. Čte se
  při každém požadavku, takže přidání uživatele nevyžaduje restart. Nový
  uživatel: `node seznam-server.js --novy-token JMENO` vypíše token jednou
  a uloží jeho hash. `SEZNAM_TOKEN` odpadá.
- Server sám doplní `pridano` (ISO čas) a `pridal` (jméno podle tokenu),
  hodnotám od klienta v těchto polích nevěří.
- Web (stejný soubor, HTML skládané na serveru, bez JS v prohlížeči): heslo
  `HESLO` z `server/.env` (bez něj je web vypnutý), relace v paměti
  (cookie `relace`, `SameSite=Strict`). `/` = alba jako dlaždice (otočení
  po najetí jen v CSS), `/?q=` hledání, `/album?id=` písničky alba
  (`<details>` s odkazem a smazáním), `id=bez-alba` = neotagované,
  `/admin` = vytvoření tokenu a smazání uživatele. Vzhled: jen CSS
  v konstantě `CSS`, světlý i tmavý motiv, vlna na tlačítku přes
  `radial-gradient` + `:active`. Alba dohledává
  `doplnAlba` na pozadí na Deezeru do `alba.json` (klíč = `klicSouboru`),
  API `/pisnicky` se to netýká.
- Dostupný jen přes Tailscale: v `docker-compose.yml` publikovat port jen na
  Tailscale IP serveru (`"100.x.y.z:3456:3456"`). HTTPS netřeba, Tailscale
  provoz šifruje.

Záznam v `seznam.json` (české klíče jako v `playlist.json`):

```json
{
    "id": "3eibuD91myd82Uc8jruuzM",
    "nazev": "Stereoid",
    "interpret": "Vypsana Fixa",
    "delka": 220,
    "soubor": "Vypsana Fixa - Stereoid.mp3",
    "odkud": "spotify",
    "odkaz": null,
    "pridano": "2026-11-05T10:00:00.000Z",
    "pridal": "jonas"
}
```

`soubor` je klíč pro porovnání (vždy přes `.toLowerCase()`). `id` je Spotify
ID nebo `null`. `odkud` je `"spotify"` nebo `"local"`.

### Klient (`src/main.cpp`)

Přepínače:

| Přepínač | Co dělá |
|---|---|
| `--server-url URL`, `--token TOKEN` | zapíše `server` / `token` do `config.json` (ostatní klíče zachová) a skončí, stejně jako `-x` |
| *(bez přepínačů)* | stáhne nové ze Spotify a pak nahraje lokální písničky na server, když je server nastavený |
| `--server` | navíc stáhne písničky, které jsou na serveru a lokálně chybí |
| `-n`, `--dry-run` | jen vypíše, co by se nahrálo / stáhlo |
| `--odkaz SOUBOR URL` | nastaví na serveru odkaz (`POST /pisnicky/odkaz`), `""` smaže, a skončí |

Pořadí běžného běhu:

1. Spotify → stáhnout nové (jako dnes).
2. Je-li v configu `server`: `GET /pisnicky`.
3. S `--server`: záznamy, jejichž `soubor` lokálně chybí, stáhnout
   a otagovat. Postupně, jedna po druhé, chyba jedné písničky =
   vypsat a pokračovat.
4. Lokální `.mp3`, které na serveru nejsou, poslat **jedním** `POST`.
   Když název souboru odpovídá písničce z `playlist.json`, poslat ji
   s `id` a `odkud: "spotify"`, jinak `odkud: "local"` a `nazev`/`interpret`
   z `pisnickaZNazvu`.

Pravidla:

- Krok 4 nahrazuje „přidat po každém stažení“: nahrává se na konci běhu podle
  toho, co je ve složce, takže se přenese i to, co se stáhlo právě teď. Když
  běh spadne, další ho doplní. Opakované spuštění nevytvoří duplicity.
- Lokální písničky = jen kořen `slozka_mp3` (`readdir`), ne podsložky, stejně
  jako kontrola při stahování ze Spotify.
- Server nedostupný: jen varování, stahování ze Spotify proběhne normálně.
  `401` → srozumitelná hláška, ať si uživatel nastaví `--token`. `--server`
  bez nastaveného serveru = chyba.
- `-d` a `-s` (jen tagování) se serveru nedotýkají.
- Názvy souborů dál dělá `jmenoSouboru` (zakázané znaky → `_`). Neměnit, jinak
  se rozbije porovnání s už staženými soubory.
- `stahniMp3` musí umět uložit soubor **přesně pod názvem `soubor` ze
  serveru**. Jinak se lokální písnička bez ` - ` v názvu uloží pod jiným
  jménem a bude se stahovat při každém běhu znovu. Hledá se na YouTube
  podle `interpret - nazev`, bez interpreta jen podle `nazev`.
- Token je v `config.json`, takže `config.json` nesmí být v gitu.

### Mimo rozsah

Mazání lokálních souborů na zařízeních, sync na flashku.

### Hotovo, když

- `-n` vypíše, co by se nahrálo a stáhlo, a nic nezmění.
- Po běžném běhu je každá lokální písnička na serveru a další běh už nic
  nenahraje.
- Ručně vložený soubor se po běhu objeví v `GET /pisnicky` s `odkud: "local"`
  a správným `pridal`.
- Písnička stažená ze Spotify je po běhu na serveru s `id`.
- Soubor smazaný ze složky se po `--server` znovu stáhne pod stejným názvem
  a další `--server` už nic nestahuje.
- Bez tokenu nebo se špatným tokenem server vrací `401`.
- Dvojí spuštění čehokoli nevytvoří v seznamu duplicity.

## Pozor v repu

- `deno.lock` s projektem nesouvisí.
