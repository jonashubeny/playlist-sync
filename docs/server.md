# 🖥️ Sdílený seznam na serveru

[← zpět na README](../README.md)

Na jonas-serveru běží jeden společný seznam písniček. Každé zařízení na něj
nahraje svoje písničky a s `--server` si stáhne ty, které přidali ostatní.

```mermaid
flowchart LR
    subgraph T[🔒 Tailscale]
        R[(seznam.json<br/>na jonas-serveru)]
    end
    A[💻 notebook] <-->|GET / POST /pisnicky| R
    B[🖥️ desktop] <-->|GET / POST /pisnicky| R
    C[💻 Petr] <-->|GET / POST /pisnicky| R
```

## Na zařízení

Když je v `config.json` nastavený `server` a `token`:

```bash
./playlist-sync --server-url http://100.x.y.z:3456    # adresu vypíše nasad.sh
./playlist-sync --token TVŮJ_TOKEN
./playlist-sync -n                                    # vyzkoušej, co by se nahrálo
```

```mermaid
sequenceDiagram
    participant K as playlist-sync
    participant S as server
    K->>K: stáhne nové ze Spotify
    K->>S: GET /pisnicky
    S-->>K: celý seznam
    opt s --server
        K->>K: stáhne a otaguje, co lokálně chybí
    end
    K->>S: POST /pisnicky (lokální, které na serveru nejsou)
    S-->>K: { pridano, celkem }
```

1. Po stažení ze Spotify si program načte seznam ze serveru.
2. S `--server` stáhne a otaguje písničky, které jsou na serveru, ale ve
   `slozka_mp3` chybí. Uloží je **přesně pod stejným názvem souboru**, takže
   se příště nestahují znovu. Má-li písnička na serveru **odkaz** (viz níž),
   stáhne přímo ten. Jinak hledá na YouTube podle `Interpret - Název`,
   u souborů bez ` - ` v názvu jen podle názvu (tam se občas trefí špatné
   video).
3. Nakonec nahraje na server všechny `.mp3` z kořene `slozka_mp3` (ne
   z podsložek), které tam ještě nejsou, i ručně přidané. Písnička
   z playlistu jde i se Spotify ID, ostatní s interpretem a názvem
   z názvu souboru.

Opakované spuštění nic nezdvojí, server stejný soubor (bez ohledu na velikost
písmen) ani stejné Spotify ID podruhé nepřidá. Když server neodpovídá,
vypíše se jen varování a všechno ostatní proběhne normálně. Když server
odmítne token, program skončí s návodem, jak nastavit nový. Mazání zatím
není: smazaný soubor se s `--server` stáhne znovu.

## Odkaz, odkud se písnička stahuje

Ručně přidané písničky (třeba z YouTube, nejsou na Spotify) a písničky, které
Deezer nezná, se na ostatních zařízeních hledají jen podle názvu souboru, takže se může stáhnout jiné video.
Proto jde písničce na serveru nastavit odkaz a ostatní zařízení s `--server`
pak stáhnou přesně ten:

```bash
./playlist-sync --odkaz speedy https://www.youtube.com/watch?v=...
./playlist-sync --odkaz "Mnaga a Zdorp - Speedy Gonzales.mp3" ""   # odkaz smazat
```

Písnička se vybere stejně jako u `-s`: přesný název souboru (i s cestou),
nebo část názvu, na diakritice a velikosti písmen nezáleží. Když odpovídá
víc písničkám, program je vypíše a nic nezmění. Jde to i na webu (viz níž).

Odkaz platí jen pro stahování. Na zařízeních, kde už písnička je, se nic
nezmění. Když se tam dřív stáhlo špatné video, smaž soubor a spusť
`--server`.

## Nasazení serveru

Server je `server/seznam-server.js` (Node.js bez závislostí). Na jonas-serveru
běží v Dockeru a je dostupný **jen přes Tailscale**: port se publikuje jen na
Tailscale IP serveru, z internetu ani z domácí sítě vidět není. HTTPS netřeba,
Tailscale provoz šifruje.

Na serveru musí běžet Docker (s `docker compose`) a Tailscale.

```bash
ssh jonas-server
git clone https://github.com/jonashubeny/playlist-sync.git   # poprvé
cd playlist-sync
git pull                                                      # příště
./server/nasad.sh jonas                 # spustí server a vytvoří token pro jonas
```

`nasad.sh`:

- zjistí Tailscale IP (`tailscale ip -4`) a uloží ji do `server/.env`
  (z ní maže i starý `SEZNAM_TOKEN`, ten se už nepoužívá),
- spustí `docker compose up -d` a ověří, že server odpovídá,
- pro každé jméno za ním vytvoří token a **jednou ho vypíše**, ulož si ho.
  Kdo už token má, toho přeskočí,
- vypíše, co zadat na zařízeních.

Spouštěj ho znovu po každém `git pull`, data zůstanou. Jiný port než 3456:
`PORT=4000` do `server/.env`.

### Uživatelé

Další uživatel kdykoli později (bez restartu), přes web (viz níž) nebo:

```bash
./server/nasad.sh petr
# nebo ve složce server/:  docker compose exec seznam node seznam-server.js --novy-token petr
```

Data jsou v `server/data/` na serveru: `seznam.json` (seznam písniček),
`tokeny.json` (SHA-256 hashe tokenů → jméno, samotné tokeny se
neukládají) a `alba.json` (alba a obaly pro web). Uživatele odebereš na webu,
nebo smazáním jeho řádku přes `sudo nano server/data/tokeny.json` (soubory
vytváří kontejner jako root).

## Webové rozhraní

Na adrese serveru (`http://100.x.y.z:3456`, taky jen přes Tailscale) je
po přihlášení heslem:

- **Písničky**: celý seznam seřazený po albech, s obaly. U písničky se
  zeleně ukazuje `odkaz` (vede na něj), oranžově `bez odkazu` u písniček
  bez alba (Deezer je nezná, takže se neotagují a na YouTube se hledají jen
  podle názvu), které odkaz nemají. Odkaz „Bez alba a bez odkazu: N“ nahoře
  ukáže jen ty. Nastavit odkaz jde u každé písničky. Kliknutím na název se otevře detail, kde jde odkaz nastavit
  nebo smazat (prázdné pole).
- **Uživatelé**: vytvoření tokenu (zobrazí se jednou) a smazání uživatele.
  Smazání zneplatní všechny jeho tokeny, jeho písničky v seznamu zůstanou.

Web je vypnutý, dokud nenastavíš heslo. Do `server/.env` přidej řádek
`HESLO=...` a spusť znovu `./server/nasad.sh`. Přihlášení vydrží 30 dní,
restart serveru všechny odhlásí.

Alba a obaly server dohledává na pozadí na Deezeru (první výsledek pro
`Interpret Název`), takže nově přidané písničky chvíli patří pod
„Neznámé album“. Bere první shodu, takže písnička občas skončí na
kompilaci nebo soundtracku místo původního alba. Co Deezer nenajde, zůstane
pod „Neznámé album“ natrvalo. Hledání znovu spustíš smazáním
`server/data/alba.json`. Obaly načítá prohlížeč přímo z Deezeru.

## API

Všechny požadavky potřebují `Authorization: Bearer <token>`, jinak `401`.

- `GET /pisnicky`: celý seznam.
- `POST /pisnicky`: pole písniček. Uložené (stejné `id` nebo `soubor` bez
  ohledu na velikost písmen) přeskočí, vrátí `{ "pridano": 1, "celkem": 42 }`.
  `pridano` (čas) a `pridal` (jméno podle tokenu) doplní server.
- `POST /pisnicky/odkaz`: `{ "soubor": "...", "odkaz": "https://..." }`
  nastaví odkaz (jen `http://` a `https://`), `null` nebo `""` ho smaže.
  Vrátí `{ soubor, odkaz }`, neznámý soubor `404`, špatný odkaz `400`.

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

## Lokální zkoušení

```bash
./server/spust-lokalne.sh            # server na localhost:3456, token "test-token", heslo do webu "test"
./server/spust-lokalne.sh --reset    # totéž s prázdným seznamem
```

Skript vypíše příkazy `curl` na vyzkoušení a jak na server nasměrovat klienta.
Data jsou v `server/data/` (v `.gitignore`).
