#!/usr/bin/env bash
# Vytvori 6 issues pro sdileny seznam (#1). Spustit jednou: bash vytvor-issues.sh
set -euo pipefail
REPO=jonashubeny/playlist-sync

gh issue create -R "$REPO" --label bug --title 'Server: ověřovat token a doplňovat pridano/pridal' --body-file - <<'KONEC_1'
Část #1.

`seznam-server.js` umí vytvořit token (`--novy-token`) a uložit jeho hash do `tokeny.json`, ale `zpracuj()` hlavičku `Authorization` vůbec nečte. Kdokoli, kdo se dostane na port, může seznam číst i zapisovat.

## Co udělat

- Na začátku `zpracuj()` přečíst `Authorization: Bearer <token>`, spočítat `hashTokenu(token)` a najít jméno v `nactiTokeny()`.
- Chybějící nebo neznámý token → `401` s `{ chyba: "neplatný token" }`. Platí pro `GET` i `POST`.
- Jméno uživatele předat do `pridej()` a u každé nové písničky doplnit:
  - `pridano`: `new Date().toISOString()`
  - `pridal`: jméno podle tokenu
- Hodnotám `pridano` / `pridal` od klienta nevěřit (přepsat je).

## Hotovo, když

- `curl http://server:3456/pisnicky` bez tokenu → `401`
- se špatným tokenem → `401`
- se správným tokenem → `200` a seznam
- nový záznam po `POST` má `pridano` a `pridal` podle tokenu, i když klient poslal něco jiného
KONEC_1

gh issue create -R "$REPO" --label bug --title 'Server: čtení těla požadavku rozbíjí UTF-8 znaky' --body-file - <<'KONEC_2'
Část #1.

`prectiTelo` skládá tělo požadavku jako `text += kus`. `kus` je `Buffer` a každý se převádí na string zvlášť. Když se vícebajtový UTF-8 znak (ř, ě, ů… v názvech písniček) rozdělí mezi dva kusy, rozbije se na `�` a do `seznam.json` se uloží poškozený název. Pak nesedí porovnání `soubor` s lokálními soubory a písnička se stahuje pořád dokola.

U malých požadavků se to skoro neprojeví, ale klient pošle všechny lokální písničky jedním `POST`, takže tělo bude mít víc kusů.

## Co udělat

Sbírat Buffery a spojit je až na konci:

```js
const kusy = [];
let velikost = 0;
for await (const kus of req) {
    velikost += kus.length;
    if (velikost > 5_000_000) throw new Error("moc velký požadavek");
    kusy.push(kus);
}
return JSON.parse(Buffer.concat(kusy).toString("utf8"));
```

(Případně `req.setEncoding("utf8")` před čtením.)

## Hotovo, když

- `POST` s velkým polem písniček s diakritikou uloží všechny názvy beze změny.
KONEC_2

gh issue create -R "$REPO" --label enhancement --title 'Server: Dockerfile a publikování portu jen na Tailscale IP' --body-file - <<'KONEC_3'
Část #1. Navazuje na ověřování tokenu (nasadit až s ním).

Teď `server/docker-compose.yml` pouští obecný `node:22-alpine` s připojeným skriptem a port publikuje na všech rozhraních (`"3456:3456"`). Chceme vlastní image a přístup jen přes Tailscale.

## Co udělat

`server/Dockerfile`:

```dockerfile
FROM node:22-alpine
WORKDIR /app
COPY seznam-server.js .
ENV DATA_SLOZKA=/data PORT=3456
RUN mkdir /data && chown node:node /data
USER node
VOLUME /data
EXPOSE 3456
CMD ["node", "seznam-server.js"]
```

`server/docker-compose.yml`:

```yaml
services:
  seznam:
    build: .
    container_name: playlist-seznam
    restart: unless-stopped
    volumes:
      - ./data:/data
    ports:
      - "100.x.y.z:3456:3456"   # Tailscale IP jonas-serveru
```

- `server/data/` přidat do `.gitignore` (je tam `tokeny.json`).
- Do README: nasazení (`docker compose up -d --build`), nový uživatel (`docker compose exec seznam node seznam-server.js --novy-token JMENO`), `./data` musí patřit UID 1000 (uživatel `node` v kontejneru).

## Hotovo, když

- `docker compose up -d --build` na jonas-serveru server spustí a data přežijí restart kontejneru.
- Z jiného zařízení v Tailnetu je server dostupný, z LAN mimo Tailscale ne.
- Kontejner neběží jako root.
KONEC_3

gh issue create -R "$REPO" --label enhancement --title 'Klient: nastavení serveru a tokenu, POST v Http' --body-file - <<'KONEC_4'
Část #1. Základ pro další dvě klientské issues.

C++ klient o serveru zatím neví nic. Potřebuje nastavení serveru a tokenu a umět poslat `POST`.

## Co udělat

- `config.json`: nové klíče `server` (URL, např. `http://100.x.y.z:3456`) a `token`. Načíst do `Konfigurace` jako `std::optional<std::string>`, doplnit `config-example.json`.
- Přepínače `--server-url URL` a `--token TOKEN` (`prepinace.cpp`, `Volby`, nápověda): zapíšou hodnotu do `config.json`, ostatní klíče zachovají (`nlohmann::ordered_json`) a program skončí, stejně jako `-x`.
- `Http`: přidat `postJson(adresa, telo, hlavicky)` a možnost poslat `Authorization: Bearer <token>` i u `GET`. Vrací `OdpovedHttp`, ať jde rozlišit `401` od síťové chyby (`nullopt`).
- Malý modul `server.cpp` / `server.hpp` (přidat do `CMakeLists.txt`) s třídou nad `Http`:
  - `stahniSeznam()` → `std::vector<ZaznamServeru>` (JSON hned převést na strukturu, přes `hodnota<T>` / `pole`)
  - `nahraj(const std::vector<ZaznamServeru>&)` → `{ pridano, celkem }`
- `401` → `ChybaUzivatele` s hláškou, ať si uživatel nastaví `--token`.

## Hotovo, když

- `--server-url` a `--token` zapíšou do `config.json` a nic jiného v něm nezmění.
- Build projde bez varování (`-Wall -Wextra -Wpedantic -Wconversion`).
KONEC_4

gh issue create -R "$REPO" --label enhancement --title 'Klient: na konci běhu nahrát lokální písničky na server' --body-file - <<'KONEC_5'
Část #1. Potřebuje: konfiguraci serveru a `POST` v klientovi.

Na konci běžného běhu (bez přepínačů) nahrát na server všechny lokální písničky, které tam ještě nejsou. Nahrazuje původní nápad „přidat po každém stažení“.

## Co udělat

Ve `stahujZPlaylistu`, po stahování ze Spotify, když je v configu `server`:

1. `GET /pisnicky`
2. Lokální soubory = `jmenaVeSlozce(slozka_mp3)` (jen kořen, ne podsložky).
3. Vybrat ty, jejichž název (`toLowerCase`) na serveru není.
4. Pro každý sestavit záznam:
   - název odpovídá `jmenoSouboru(p) + ".mp3"` písničky z `playlist.json` → `id`, `nazev`, `interpret`, `delka`, `odkud: "spotify"`
   - jinak → `pisnickaZNazvu(jmeno)`, `id: null`, `odkud: "local"`
   - `soubor` = přesný název souboru
5. Poslat **jedním** `POST`, vypsat `Nahráno na server: X (celkem Y)`.

Pravidla:

- Server nedostupný → jen varování, zbytek běhu proběhne normálně.
- `-n` / `--dry-run` → jen vypsat, co by se nahrálo, nic neposílat.
- `-d` a `-s` se serveru nedotýkají.

## Hotovo, když

- Po běžném běhu je každá lokální písnička na serveru a další běh nahraje 0.
- Ručně vložený soubor je v `GET /pisnicky` s `odkud: "local"` a správným `pridal`.
- Písnička stažená ze Spotify je na serveru s `id`.
KONEC_5

gh issue create -R "$REPO" --label enhancement --title 'Klient: --server stáhne písničky, které lokálně chybí' --body-file - <<'KONEC_6'
Část #1. Potřebuje: konfiguraci serveru a `POST` v klientovi.

Nový přepínač `--server`: stáhne písničky, které jsou na serveru, ale lokálně chybí.

## Co udělat

- Přepínač `--server` v `Volby` a nápovědě. Bez `server` v configu → `ChybaUzivatele`.
- Pořadí běhu: Spotify → `GET /pisnicky` → **stáhnout chybějící** → nahrát lokální (krok 4), aby se nahrálo i to, co se stáhlo právě teď.
- Chybějící = záznamy, jejichž `soubor` (`toLowerCase`) není v `jmenaVeSlozce(slozka_mp3)`.
- Stahovat postupně, jednu po druhé, chyba jedné písničky = vypsat a pokračovat. Po stažení otagovat (`Tagovac::otaguj`).
- **`stahniMp3` musí umět uložit soubor přesně pod `soubor` ze serveru.** Teď si název vždycky skládá přes `jmenoSouboru(p)`, takže lokální písnička bez ` - ` v názvu by se uložila jinak a stahovala by se při každém běhu znovu. Návrh: přidat parametr s cílovým názvem (bez `.mp3`), výchozí `jmenoSouboru(p)`.
- Hledání na YouTube: `interpret - nazev`, bez interpreta jen `nazev`.
- `jmenoSouboru` neměnit (rozbilo by porovnání s už staženými soubory).
- `-n` → jen vypsat, co by se stáhlo.

## Hotovo, když

- Soubor smazaný ze složky se po `--server` znovu stáhne pod stejným názvem a další `--server` už nestahuje nic.
- Lokální písnička bez ` - ` v názvu (z jiného zařízení) se stáhne pod přesně stejným názvem.
KONEC_6
